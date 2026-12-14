#!/usr/bin/env python3
"""Reviews the apps developers send to the Deki store, on the store owner's
computer, and puts the approved ones into the catalog.

The developer API (deki-store-api) only takes uploads: it keeps each file in
KV and a row about it in D1, and it can never publish. This tool reads both
through Cloudflare's own API, with a token from the CLOUDFLARE_API_TOKEN
environment variable (never an argument, never written anywhere):

    list                    the uploads waiting for review
    fetch <upload id>       download one, check its bytes against what the
                            developer declared, write its screenshots out
                            again, look inside the file, and write a report
    approve <upload id>     put a fetched upload in the files folder and the
                            catalog, and mark it approved
    reject <upload id> --note <why>
                            mark it rejected and delete its bytes
    pull <app id> --reason <why>
                            take a published app out of the catalog
    verify <app id> <family> [--target <system>]
                            mark that the store ran the app on this device
                            family (the store page shows it as Verified on
                            every model of the family)
    unverify <app id> <family> [--target <system>]
                            take that mark back
    publish                 what the owner approved on the admin page
                            (admin.dekiengine.com): fetch and check each
                            again, add it to the catalog, change the device
                            lists developers asked to change, and do the
                            pulls asked for there

Everything that comes from D1 and KV is treated as hostile: the Worker in
front of them is not what the store trusts. Ids, sizes and text are checked
again here, a local path is never built from a value that was not checked,
and a file is judged by the bytes downloaded, not by who appears to have
sent it.

The tool never signs. After approve or pull, sign the catalog with the
owner's store-sign (deki-store-app/tools), then commit and push deki-store-files: its
check runs and it deploys (deki-store-files/README.md).

Settings live in <workspace>/review.json:

    {
      "accountId": "...", "databaseId": "...", "namespaceId": "...",
      "filesFolder": "C:/path/to/deki-store-files/files"
    }

Python 3.10 or later, standard library only.
"""

import argparse
import binascii
import hashlib
import http.client
import io
import json
import os
import re
import struct
import sys
import tarfile
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request
import zipfile
import zlib

API_BASE = 'https://api.cloudflare.com/client/v4'

# What the Worker allows, checked again here.
MAX_FILE_BYTES = 25 * 1024 * 1024
MAX_SHOT_BYTES = 1024 * 1024
MAX_SHOTS = 4
NAME_CHARACTERS, NAME_BYTES = 60, 240
SUMMARY_CHARACTERS, SUMMARY_BYTES = 200, 800
NOTE_CHARACTERS, NOTE_BYTES = 500, 2000

# What the catalog allows (StoreCatalog.h).
CATALOG_MAX_IMAGE_BYTES = 2 * 1024 * 1024
CATALOG_MAX_SHOTS = 6
CATALOG_MAX_FILES = 32
CATALOG_MAX_APPS = 2000
CATALOG_MAX_TESTED_ON = 16
CATALOG_MAX_BYTES = 512 * 1024

ID_PART = r'[a-z0-9](?:[a-z0-9_-]*[a-z0-9])?'
STORE_ID = re.compile(rf'^{ID_PART}(?:\.{ID_PART})*\Z')
APP_ID = re.compile(rf'^{ID_PART}(?:\.{ID_PART})+\Z')
UPLOAD_ID = re.compile(r'^[0-9a-f]{32}\Z')
SHA256 = re.compile(r'^[0-9a-f]{64}\Z')
VERSION = re.compile(r'^[0-9A-Za-z][0-9A-Za-z.+-]{0,31}\Z')
NEEDS = re.compile(r'^[a-z0-9 -]*\Z')
SCREEN = re.compile(r'^([1-9][0-9]{0,3})x([1-9][0-9]{0,3})\Z')
LOGIN = re.compile(r'^[A-Za-z0-9](?:[A-Za-z0-9-]{0,38})\Z')

# The store app's throwaway test key (StoreKeys.cpp; its seed is 7 and then
# zeros, known to anyone). A build that has it takes a catalog anyone can sign,
# so a file holding it is never published.
TEST_PUBLIC_KEY = bytes.fromhex('a2fa2f4a355ba2e907a53009e9e37caddf7ac7e66a08ba07631f553072b3f24c')

# Letters that show as nothing, though they are not spaces.
BLANK_LETTERS = {0x115F, 0x1160, 0x2800, 0x3164, 0xFFA0}


class ReviewError(Exception):
    """Something the owner has to see; the command stops."""


# ------------------------------------------------------------------ checks

def is_store_id(text):
    return isinstance(text, str) and len(text) <= 64 and bool(STORE_ID.match(text))


def is_app_id(text):
    return isinstance(text, str) and len(text) <= 64 and bool(APP_ID.match(text))


def is_store_path(path):
    """IsSafeStorePath in deki-store: lowercase parts joined by '/', no device names."""
    if not isinstance(path, str) or not path or len(path) > 200:
        return False
    for part in path.split('/'):
        if not re.match(r'^[a-z0-9](?:[a-z0-9._-]*[a-z0-9])?\Z', part):
            return False
        stem = part.split('.')[0]
        if stem in ('con', 'prn', 'aux', 'nul') or re.match(r'^(com|lpt)[0-9]\Z', stem):
            return False
    return True


def clean_text(value, min_characters, max_characters, max_bytes, needs_letter):
    """The Worker's text rule (cleanText in deki-store-api), applied again.

    Returns the text as the catalog will hold it, or None when it is refused:
    anything invisible or that changes direction, spaces other than the plain
    one, letters that show as nothing, marks piled on one letter, runs of
    spaces, and (for a name) nothing to read."""
    if not isinstance(value, str):
        return None
    text = unicodedata.normalize('NFC', value).strip(' ')
    if not min_characters <= len(text) <= max_characters or len(text.encode('utf-8')) > max_bytes:
        return None
    marks = 0
    for character in text:
        category = unicodedata.category(character)
        if category in ('Cc', 'Cf', 'Cs', 'Co', 'Cn', 'Zl', 'Zp'):
            return None
        if (category == 'Zs' and character != ' ') or ord(character) in BLANK_LETTERS:
            return None
        marks = marks + 1 if category.startswith('M') else 0
        if marks >= 3:
            return None
    if '  ' in text:
        return None
    if needs_letter and not any(unicodedata.category(c)[0] in 'LN' for c in text):
        return None
    return text


def is_model_list(text):
    if not isinstance(text, str):
        return False
    if text == '':
        return True
    ids = text.split(' ')
    return len(ids) <= CATALOG_MAX_TESTED_ON and all(is_store_id(i) for i in ids) and len(set(ids)) == len(ids)


def model_lists_agree(tested_on, not_on):
    """True when no model is both tried and said not to run (the catalog
    refuses that)."""
    return not set(tested_on.split()) & set(not_on.split())


def is_screen(text):
    match = SCREEN.match(text) if isinstance(text, str) else None
    return bool(match) and int(match.group(1)) <= 4096 and int(match.group(2)) <= 4096


def check_upload_row(row):
    """Every field of an upload row, checked as if a stranger wrote it. Returns
    a list of what is wrong; empty when the row is fine."""
    wrong = []

    def need(ok, what):
        if not ok:
            wrong.append(what)

    need(isinstance(row.get('id'), str) and bool(UPLOAD_ID.match(row['id'])), 'upload id')
    need(is_app_id(row.get('app_id')), 'app id')
    need(is_store_id(row.get('target')) and '.' not in str(row.get('target')), 'target')
    need(isinstance(row.get('version_code'), int) and 1 <= row['version_code'] <= 2000000000, 'version code')
    need(isinstance(row.get('version'), str) and bool(VERSION.match(row['version'])), 'version')
    need(clean_text(row.get('name'), 1, NAME_CHARACTERS, NAME_BYTES, True) == row.get('name'), 'name')
    need(clean_text(row.get('summary'), 0, SUMMARY_CHARACTERS, SUMMARY_BYTES, False) == row.get('summary'), 'summary')
    need(row.get('category') in ('game', 'app'), 'category')
    needs = row.get('needs')
    need(isinstance(needs, str) and len(needs) <= 300 and bool(NEEDS.match(needs)), 'needs')
    need(row.get('min_screen') == '' or is_screen(row.get('min_screen')), 'smallest screen')
    need(is_model_list(row.get('tested_on')), 'tested on')
    need(is_model_list(row.get('not_on')) and is_model_list(row.get('tested_on')) and
         model_lists_agree(row['tested_on'], row['not_on']), 'left out')
    need(isinstance(row.get('size_bytes'), int) and 1 <= row['size_bytes'] <= MAX_FILE_BYTES, 'size')
    need(isinstance(row.get('sha256'), str) and bool(SHA256.match(row['sha256'])), 'sha256')
    need(isinstance(row.get('login'), str) and bool(LOGIN.match(row['login'])), 'developer login')
    need(isinstance(row.get('developer_id'), int) and row['developer_id'] > 0, 'developer id')
    return wrong


# ------------------------------------------------------------- Cloudflare

class Cloudflare:
    """The two Cloudflare APIs the review needs: D1 queries and KV values."""

    def __init__(self, settings, token, base=API_BASE):
        for key in ('accountId', 'databaseId', 'namespaceId'):
            if not re.match(r'^[0-9a-f-]{32,36}\Z', str(settings.get(key, ''))):
                raise ReviewError(f'review.json: "{key}" is not a Cloudflare id')
        parsed = urllib.parse.urlparse(base)
        local = parsed.hostname in ('127.0.0.1', 'localhost')
        if parsed.scheme != 'https' and not (parsed.scheme == 'http' and local):
            raise ReviewError('the Cloudflare API is only reached over HTTPS')
        if not token:
            raise ReviewError('set CLOUDFLARE_API_TOKEN to a token with D1 Write and Workers KV Storage Write '
                              'on the account (the token is read from there only)')
        self.settings = settings
        self.token = token
        self.base = base.rstrip('/')

    def _request(self, method, path, body=None, limit=None):
        data = None if body is None else json.dumps(body).encode('utf-8')
        request = urllib.request.Request(self.base + path, data=data, method=method)
        request.add_header('Authorization', 'Bearer ' + self.token)
        if data is not None:
            request.add_header('Content-Type', 'application/json')
        try:
            with urllib.request.urlopen(request, timeout=120) as answer:
                if limit is None:
                    return answer.status, answer.read(4 * 1024 * 1024)
                out = bytearray()
                while len(out) <= limit:
                    chunk = answer.read(min(65536, limit + 1 - len(out)))
                    if not chunk:
                        break
                    out += chunk
                return answer.status, bytes(out)
        except urllib.error.HTTPError as error:
            return error.code, error.read(65536)
        except urllib.error.URLError as error:
            raise ReviewError(f'could not reach Cloudflare: {error.reason}') from None
        except (OSError, http.client.HTTPException) as error:
            raise ReviewError(f'the connection to Cloudflare broke: {error}') from None

    def query(self, sql, params=()):
        """Runs one statement in D1. Values are always bound, never joined into the SQL."""
        path = f"/accounts/{self.settings['accountId']}/d1/database/{self.settings['databaseId']}/query"
        status, raw = self._request('POST', path, {'sql': sql, 'params': [str(p) for p in params]})
        try:
            answer = json.loads(raw)
        except ValueError:
            answer = None
        if status != 200 or not isinstance(answer, dict) or answer.get('success') is not True:
            messages = '; '.join(str(e.get('message')) for e in (answer or {}).get('errors', []) if isinstance(e, dict))
            raise ReviewError(f'D1 refused a query ({status}): {messages or "no reason given"}')
        result = answer.get('result')
        if not isinstance(result, list) or len(result) != 1 or not isinstance(result[0], dict):
            raise ReviewError('D1 answered in a shape this tool does not know')
        rows = result[0].get('results') or []
        meta = result[0].get('meta') or {}
        if not isinstance(rows, list) or not all(isinstance(r, dict) for r in rows):
            raise ReviewError('D1 answered in a shape this tool does not know')
        return rows, meta

    def _value_path(self, key):
        return (f"/accounts/{self.settings['accountId']}/storage/kv/namespaces/{self.settings['namespaceId']}"
                f"/values/{urllib.parse.quote(key, safe='')}")

    def get_value(self, key, limit):
        """A KV value, refused when it is longer than `limit` bytes."""
        status, raw = self._request('GET', self._value_path(key), limit=limit)
        if status == 404:
            return None
        if status != 200:
            raise ReviewError(f'KV refused to give "{key}" ({status})')
        if len(raw) > limit:
            raise ReviewError(f'"{key}" in KV is longer than declared')
        return raw

    def delete_value(self, key):
        status, _ = self._request('DELETE', self._value_path(key))
        if status not in (200, 404):
            raise ReviewError(f'KV refused to delete "{key}" ({status})')


# --------------------------------------------------------------------- PNG

PNG_SIGNATURE = b'\x89PNG\r\n\x1a\n'


def read_png(data, max_side=4096):
    """Decodes a PNG into (width, height, RGBA bytes). Only what a screenshot
    needs: no interlacing, every standard colour type and depth. Any chunk
    the decoder does not use is dropped, which is the point of writing the
    picture out again."""
    if not data.startswith(PNG_SIGNATURE):
        raise ReviewError('not a PNG')
    position = len(PNG_SIGNATURE)
    header = None
    palette = None
    transparency = None
    idat = bytearray()
    ended = False
    while position + 12 <= len(data):
        length, kind = struct.unpack('>I4s', data[position:position + 8])
        if length > len(data):
            raise ReviewError('PNG chunk runs past the end')
        body = data[position + 8:position + 8 + length]
        crc = data[position + 8 + length:position + 12 + length]
        if len(body) != length or len(crc) != 4 or binascii.crc32(kind + body) != struct.unpack('>I', crc)[0]:
            raise ReviewError('PNG chunk is damaged')
        position += 12 + length
        if header is None and kind != b'IHDR':
            raise ReviewError('PNG does not start with its header')
        if kind == b'IHDR':
            if header is not None or length != 13:
                raise ReviewError('PNG header is not valid')
            header = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE':
            if length % 3 or not 3 <= length <= 768:
                raise ReviewError('PNG palette is not valid')
            palette = [tuple(body[i:i + 3]) for i in range(0, length, 3)]
        elif kind == b'tRNS':
            transparency = bytes(body)
        elif kind == b'IDAT':
            idat += body
        elif kind == b'IEND':
            ended = True
            break
        elif not (kind[0] & 0x20):
            raise ReviewError(f'PNG has a chunk it needs that this tool does not know: {kind!r}')
    if header is None or not ended:
        raise ReviewError('PNG ends early')

    width, height, depth, colour, compression, filtering, interlace = header
    allowed = {0: (1, 2, 4, 8, 16), 2: (8, 16), 3: (1, 2, 4, 8), 4: (8, 16), 6: (8, 16)}
    if colour not in allowed or depth not in allowed[colour] or compression or filtering:
        raise ReviewError('PNG colour type or depth is not valid')
    if interlace:
        raise ReviewError('PNG is interlaced: ask for a plain (not interlaced) picture')
    if not (1 <= width <= max_side and 1 <= height <= max_side):
        raise ReviewError(f'PNG is {width}x{height}; at most {max_side} a side')
    if colour == 3 and palette is None:
        raise ReviewError('PNG has no palette')

    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]
    bits = channels * depth
    stride = (width * bits + 7) // 8
    step = max(1, bits // 8)
    expected = height * (stride + 1)
    inflater = zlib.decompressobj()
    try:
        raw = inflater.decompress(bytes(idat), expected + 1)
    except zlib.error:
        raise ReviewError('PNG pixel data is damaged') from None
    if len(raw) != expected or inflater.unconsumed_tail:
        raise ReviewError('PNG pixel data is not the size its header says')

    rows = []
    previous = bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind = raw[start]
        line = bytearray(raw[start + 1:start + 1 + stride])
        if kind == 1:
            for i in range(step, stride):
                line[i] = (line[i] + line[i - step]) & 0xFF
        elif kind == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif kind == 3:
            for i in range(stride):
                left = line[i - step] if i >= step else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif kind == 4:
            for i in range(stride):
                a = line[i - step] if i >= step else 0
                b = previous[i]
                c = previous[i - step] if i >= step else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
        elif kind != 0:
            raise ReviewError('PNG uses a row filter that does not exist')
        rows.append(line)
        previous = line

    def samples(line):
        """The row's samples at their own depth."""
        if depth == 8:
            return list(line)
        if depth == 16:
            return [(line[i] << 8) | line[i + 1] for i in range(0, len(line), 2)]
        per_byte = 8 // depth
        mask = (1 << depth) - 1
        out = []
        for byte in line:
            for k in range(per_byte):
                out.append((byte >> (8 - depth * (k + 1))) & mask)
        return out[:width * channels]

    top = (1 << depth) - 1
    alphas = {}
    key = None
    if transparency is not None:
        if colour == 3:
            alphas = {i: a for i, a in enumerate(transparency)}
        elif colour == 0 and len(transparency) == 2:
            key = (struct.unpack('>H', transparency)[0],)
        elif colour == 2 and len(transparency) == 6:
            key = struct.unpack('>HHH', transparency)

    def eight(value):
        return value * 255 // top

    rgba = bytearray(width * height * 4)
    at = 0
    for line in rows:
        values = samples(line)
        for x in range(width):
            pixel = values[x * channels:(x + 1) * channels]
            if colour == 3:
                if pixel[0] >= len(palette):
                    raise ReviewError('PNG names a colour its palette does not have')
                r, g, b = palette[pixel[0]]
                a = alphas.get(pixel[0], 255)
            elif colour == 0:
                r = g = b = eight(pixel[0])
                a = 0 if key is not None and tuple(pixel) == key else 255
            elif colour == 2:
                r, g, b = (eight(v) for v in pixel)
                a = 0 if key is not None and tuple(pixel) == key else 255
            elif colour == 4:
                r = g = b = eight(pixel[0])
                a = eight(pixel[1])
            else:
                r, g, b, a = (eight(v) for v in pixel)
            rgba[at:at + 4] = bytes((r, g, b, a))
            at += 4
    return width, height, bytes(rgba)


def write_png(width, height, rgba):
    """A new PNG holding only the pixels: RGB when nothing is see-through,
    else RGBA, eight bits, each row filtered the way that packs best."""
    opaque = all(rgba[i] == 255 for i in range(3, len(rgba), 4))
    channels = 3 if opaque else 4
    if opaque:
        pixels = bytearray(width * height * 3)
        pixels[0::3] = rgba[0::4]
        pixels[1::3] = rgba[1::4]
        pixels[2::3] = rgba[2::4]
    else:
        pixels = bytearray(rgba)
    stride = width * channels
    out = bytearray()
    previous = bytes(stride)
    for y in range(height):
        line = pixels[y * stride:(y + 1) * stride]
        sub = bytes((line[i] - (line[i - channels] if i >= channels else 0)) & 0xFF for i in range(stride))
        up = bytes((line[i] - previous[i]) & 0xFF for i in range(stride))
        choices = [(0, bytes(line)), (1, sub), (2, up)]

        def cost(choice):
            return sum(v if v < 128 else 256 - v for v in choice[1])

        kind, filtered = min(choices, key=cost)
        out.append(kind)
        out += filtered
        previous = line

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', binascii.crc32(kind + body))

    header = struct.pack('>IIBBBBB', width, height, 8, 2 if opaque else 6, 0, 0, 0)
    return PNG_SIGNATURE + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(bytes(out), 9)) + chunk(b'IEND', b'')


# ------------------------------------------------------- inside the file

def elf_undefined_symbols(data):
    """The names an ELF file takes from outside itself: its imports."""
    if len(data) < 52 or data[:4] != b'\x7fELF' or data[4] not in (1, 2) or data[5] not in (1, 2):
        raise ReviewError('not an ELF file')
    wide = data[4] == 2
    order = '<' if data[5] == 1 else '>'
    try:
        if wide:
            shoff, = struct.unpack_from(order + 'Q', data, 0x28)
            shentsize, shnum = struct.unpack_from(order + 'HH', data, 0x3A)
        else:
            shoff, = struct.unpack_from(order + 'I', data, 0x20)
            shentsize, shnum = struct.unpack_from(order + 'HH', data, 0x2E)
        sections = []
        for i in range(shnum):
            at = shoff + i * shentsize
            if wide:
                _, kind, _, _, offset, size, link, _, _, entsize = struct.unpack_from(order + 'IIQQQQIIQQ', data, at)
            else:
                _, kind, _, _, offset, size, link, _, _, entsize = struct.unpack_from(order + 'IIIIIIIIII', data, at)
            sections.append((kind, offset, size, link, entsize))
        names = set()
        for kind, offset, size, link, _ in sections:
            if kind not in (2, 11):  # SHT_SYMTAB, SHT_DYNSYM
                continue
            if link >= len(sections):
                raise ReviewError('ELF symbol table points nowhere')
            _, str_offset, str_size, _, _ = sections[link]
            strings = data[str_offset:str_offset + str_size]
            entry = 24 if wide else 16
            for at in range(offset, offset + size - entry + 1, entry):
                if wide:
                    name, _, _, shndx, _, _ = struct.unpack_from(order + 'IBBHQQ', data, at)
                else:
                    name, _, _, _, _, shndx = struct.unpack_from(order + 'IIIBBH', data, at)
                if shndx == 0 and 0 < name < len(strings):
                    end = strings.find(b'\0', name)
                    names.add(strings[name:end if end != -1 else len(strings)].decode('ascii', 'replace'))
        return sorted(names)
    except struct.error:
        raise ReviewError('ELF file is cut short') from None


def is_safe_member(name):
    """A name inside an archive that stays inside the folder it is unpacked to."""
    if name.startswith('./'):
        name = name[2:]
    if not name or name.startswith(('/', '\\')) or '\\' in name or re.match(r'^[A-Za-z]:', name):
        return False
    return all(part not in ('', '.', '..') for part in name.rstrip('/').split('/'))


def tar_header_problems(data):
    """What in a tar's own headers Tactility's untar and the store app could
    read two ways, which the store app refuses (TactilityInstall.cpp): pax and
    GNU headers, which rename the entry after them; an entry larger than what
    follows it; a second manifest.properties, which Tactility writes over the
    first. Python's tarfile reads the first two for us, so they are looked for
    in the bytes."""
    problems, manifests, at = [], 0, 0
    while len(data) - at >= 512:
        header = data[at:at + 512]
        if header[0] == 0:
            break
        digits = re.match(rb'[0-7]+', header[124:136].lstrip(b' '))
        if not digits:
            problems.append('an entry has a size the store app does not read')
            break
        size = int(digits.group(0), 8)
        kind = header[156:157]
        if kind in (b'x', b'g'):
            problems.append('a pax header, which renames the entry after it')
        elif kind in (b'L', b'K'):
            problems.append('a GNU long name, which renames the entry after it')
        blocks = -(-size // 512)
        if blocks > (len(data) - at - 512) // 512:
            problems.append('an entry is larger than the file holds')
            break
        name = header[:100].split(b'\0', 1)[0]
        if header[257:262] == b'ustar' and header[345] != 0:
            name = header[345:500].split(b'\0', 1)[0] + b'/' + name
        # Where Tactility writes it, on a card that ignores case.
        if b'/'.join(part for part in name.split(b'/') if part not in (b'', b'.')).lower() == b'manifest.properties':
            manifests += 1
        at += 512 + blocks * 512
    if manifests > 1:
        problems.append('more than one manifest.properties, of which Tactility keeps the last')
    return list(dict.fromkeys(problems))


def zip_shares_bytes(data, members, central_at):
    """Whether two entries of a zip share bytes, or one runs into the list of
    files: a small zip could then name the same bytes a thousand times and
    fill the card it is written to (StoredZip.cpp refuses it)."""
    spans = []
    for member in members:
        at = member.header_offset
        if at + 30 > len(data):
            return True
        name_length, extra_length = struct.unpack_from('<HH', data, at + 26)
        spans.append((at, at + 30 + name_length + extra_length + member.compress_size))
    spans.sort()
    return any(later[0] < earlier[1] for earlier, later in zip(spans, spans[1:])) or \
        bool(spans and spans[-1][1] > central_at)


def look_inside(target, data):
    """What the file holds, and anything that stops it being published.
    Returns (facts, errors, warnings)."""
    facts, errors, warnings = {}, [], []
    if TEST_PUBLIC_KEY in data:
        errors.append("the file holds the store app's test key: a test build, which trusts catalogs anyone "
                      'can sign')
    if target.startswith('tactility'):
        # A Tactility app is a tar with manifest.properties at its root.
        try:
            archive = tarfile.open(fileobj=io.BytesIO(data), mode='r:')
            members = archive.getmembers()
        except (tarfile.TarError, EOFError):
            return facts, ['the file is not a tar, which a Tactility app is'], warnings
        errors += tar_header_problems(data)
        if len(members) > 2000:
            errors.append('the app holds more than 2000 entries')
        names = []
        for member in members:
            names.append(member.name)
            # The app's own folder, as "/" or "./": Tactility's tt.py writes
            # it first in every app, and its untar and the store app both
            # read it as the folder the app is unpacked to.
            if member.isdir() and member.name in ('', '.', '/', './'):
                continue
            if not is_safe_member(member.name):
                errors.append(f'an entry would land outside the app folder: {member.name!r}')
            if not (member.isfile() or member.isdir()):
                errors.append(f'an entry is a link or a device, not a file: {member.name!r}')
        facts['entries'] = names[:200]
        manifest = next((m for m in members if m.name in ('manifest.properties', './manifest.properties')), None)
        if manifest is None or not manifest.isfile():
            errors.append('no manifest.properties at the root')
        elif manifest.size > 16384:
            errors.append('manifest.properties is larger than 16 KiB')
        else:
            facts['manifest'] = archive.extractfile(manifest).read().decode('utf-8', 'replace')
        imports = set()
        for member in members:
            if member.isfile() and member.size <= MAX_FILE_BYTES:
                head = archive.extractfile(member).read(4)
                if head == b'\x7fELF':
                    try:
                        imports.update(elf_undefined_symbols(archive.extractfile(member).read()))
                    except ReviewError as error:
                        errors.append(f'{member.name}: {error}')
        facts['imports'] = sorted(imports)
        warnings.append('the imports are listed for you to read; they are not yet checked against what an '
                        'app may call')
    else:
        # A handheld app is a zip. The store app writes the launch script
        # itself, so a developer never ships one.
        try:
            archive = zipfile.ZipFile(io.BytesIO(data))
            members = archive.infolist()
        except (zipfile.BadZipFile, ValueError):
            return facts, ['the file is not a zip'], warnings
        if len(members) > 2000:
            errors.append('the app holds more than 2000 entries')
        if zip_shares_bytes(data, members, archive.start_dir):
            errors.append('entries share their bytes')
        names = []
        for member in members:
            names.append(member.filename)
            if not is_safe_member(member.filename):
                errors.append(f'an entry would land outside the app folder: {member.filename!r}')
            mode = (member.external_attr >> 16) & 0o170000
            if mode == 0o120000:
                errors.append(f'an entry is a link: {member.filename!r}')
            if member.filename.lower().endswith(('.sh', '.bash', '.py', '.desktop')):
                errors.append(f'a script: {member.filename!r} (the store app writes the launch script)')
            if member.flag_bits & 0x1:
                errors.append(f'an entry is encrypted: {member.filename!r}')
        facts['entries'] = names[:200]
    return facts, errors, warnings


# ------------------------------------------------------------ passkey proofs
#
# The admin page keeps the passkey's signature of each decision. The page and
# its database are online, so before this computer publishes or pulls what
# they say was decided, it checks that signature itself, against the passkeys
# in review.json: a row written into the database without the passkey
# publishes nothing.

P256_P = 0xffffffff00000001000000000000000000000000ffffffffffffffffffffffff
P256_A = P256_P - 3
P256_B = 0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b
P256_N = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551
P256_G = (0x6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296,
          0x4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5)
# The DER of a P-256 public key up to its point: SubjectPublicKeyInfo,
# id-ecPublicKey, prime256v1, an uncompressed point.
P256_SPKI_PREFIX = bytes.fromhex('3059301306072a8648ce3d020106082a8648ce3d030107034200')


def _p256_add(a, b):
    if a is None:
        return b
    if b is None:
        return a
    if a[0] == b[0]:
        if (a[1] + b[1]) % P256_P == 0:
            return None
        slope = (3 * a[0] * a[0] + P256_A) * pow(2 * a[1], -1, P256_P) % P256_P
    else:
        slope = (b[1] - a[1]) * pow(b[0] - a[0], -1, P256_P) % P256_P
    x = (slope * slope - a[0] - b[0]) % P256_P
    return x, (slope * (a[0] - x) - a[1]) % P256_P


def _p256_multiply(k, point):
    result = None
    while k:
        if k & 1:
            result = _p256_add(result, point)
        point = _p256_add(point, point)
        k >>= 1
    return result


def p256_public_key(spki):
    """The point of a P-256 public key in SPKI form, or None. The point must
    be on the curve: a point off it can make a check pass that should not."""
    if len(spki) != len(P256_SPKI_PREFIX) + 65 or not spki.startswith(P256_SPKI_PREFIX):
        return None
    point = spki[len(P256_SPKI_PREFIX):]
    if point[0] != 4:
        return None
    x, y = int.from_bytes(point[1:33], 'big'), int.from_bytes(point[33:], 'big')
    if x >= P256_P or y >= P256_P or (y * y - (x * x * x + P256_A * x + P256_B)) % P256_P:
        return None
    return x, y


def der_signature(der):
    """(r, s) of an ECDSA signature in DER, read strictly; None otherwise."""
    if len(der) < 8 or der[0] != 0x30 or der[1] != len(der) - 2:
        return None
    values = []
    at = 2
    for _ in range(2):
        if at + 2 > len(der) or der[at] != 0x02:
            return None
        length = der[at + 1]
        body = der[at + 2:at + 2 + length]
        # Positive, shortest form: no sign bit set, no needless leading zero.
        if not 1 <= length <= 33 or len(body) != length or body[0] & 0x80 or (length > 1 and body[0] == 0 and not body[1] & 0x80):
            return None
        values.append(int.from_bytes(body, 'big'))
        at += 2 + length
    return tuple(values) if at == len(der) else None


def p256_verify(point, message, r, s):
    """ECDSA with SHA-256 over `message`, checked with the public `point`."""
    if not (1 <= r < P256_N and 1 <= s < P256_N):
        return False
    e = int.from_bytes(hashlib.sha256(message).digest(), 'big')
    w = pow(s, -1, P256_N)
    total = _p256_add(_p256_multiply(e * w % P256_N, P256_G), _p256_multiply(r * w % P256_N, point))
    return total is not None and total[0] % P256_N == r


def b64url(data):
    import base64
    return base64.urlsafe_b64encode(data).rstrip(b'=').decode('ascii')


def from_b64url(text):
    import base64
    if not isinstance(text, str) or not re.match(r'^[A-Za-z0-9_-]*\Z', text) or len(text) % 4 == 1:
        return None
    data = base64.urlsafe_b64decode(text + '=' * (-len(text) % 4))
    return data if b64url(data) == text else None


def challenge_for(nonce, purpose):
    """The admin page's challenge (challengeFor in deki-store-api/admin)."""
    return b64url(hashlib.sha256(f'deki-store admin v1\n{nonce}\n{purpose}'.encode('utf-8')).digest())


def purpose_text(parts):
    """A purpose as the admin page writes it: JSON.stringify of a list."""
    return json.dumps(parts, ensure_ascii=False, separators=(',', ':'))


def check_proof(settings, proof, purpose):
    """True when `proof` is a passkey from review.json signing exactly
    `purpose` on the admin page, unlocked by its owner."""
    keys = {k.get('id'): k.get('publicKey') for k in settings.get('passkeys') or [] if isinstance(k, dict)}
    origin = settings.get('adminOrigin') or 'https://admin.dekiengine.com'
    if not isinstance(proof, dict) or proof.get('purpose') != purpose or proof.get('credential_id') not in keys:
        return False
    spki = from_b64url(keys[proof['credential_id']])
    point = p256_public_key(spki) if spki else None
    client = from_b64url(proof.get('client_data'))
    data = from_b64url(proof.get('authenticator_data'))
    der = from_b64url(proof.get('signature'))
    nonce = proof.get('nonce')
    if point is None or client is None or data is None or der is None or len(data) < 37:
        return False
    if not isinstance(nonce, str) or not re.match(r'^[A-Za-z0-9_-]{43}\Z', nonce):
        return False
    try:
        fields = json.loads(client.decode('utf-8'))
    except (UnicodeDecodeError, ValueError):
        return False
    if (not isinstance(fields, dict) or fields.get('type') != 'webauthn.get' or fields.get('origin') != origin
            or fields.get('challenge') != challenge_for(nonce, purpose) or fields.get('crossOrigin') is True
            or 'topOrigin' in fields):
        return False
    if data[:32] != hashlib.sha256(urllib.parse.urlparse(origin).hostname.encode()).digest() or data[32] & 0x05 != 0x05:
        return False
    signature = der_signature(der)
    return signature is not None and p256_verify(point, data + hashlib.sha256(client).digest(), *signature)


# What the owner's passkey signs to approve an upload, as the admin page writes
# it (approvePurpose in deki-store-api/admin): every field of the upload that
# goes into the catalog, and its screenshots' SHA-256s, so a signature approves
# that one description of those bytes, and no row changed after it.
APPROVE_FIELDS = ('app_id', 'target', 'version_code', 'version', 'name', 'summary', 'category', 'needs',
                  'min_screen', 'tested_on', 'not_on', 'size_bytes', 'developer_id')


def approve_purpose(row, shots, note):
    return purpose_text(['approve', row.get('id'), row.get('sha256'), note] +
                        [row.get(field) for field in APPROVE_FIELDS] + [shots])


def devices_purpose(row, note):
    """What the passkey signs to approve a device change (devicesPurpose in
    deki-store-api/admin): the change, the one file it is for (its app,
    system, bytes and developer), and both lists."""
    return purpose_text(['approve-devices', row.get('id'), row.get('upload_id'), row.get('app_id'), row.get('target'),
                         row.get('sha256'), row.get('upload_developer_id'), row.get('tested_on'), row.get('not_on'),
                         note])


def proven(workspace, cloudflare, action, subject, purpose):
    """The nonce of a valid proof the admin page kept of this exact decision,
    or None. A proof used once is never taken again (Workspace.used_proofs),
    so a row put back in D1 cannot replay a decision."""
    if not workspace.settings.get('passkeys'):
        raise ReviewError('review.json: add "passkeys", the same list as the admin page\'s PASSKEYS secret, '
                          'so this computer can check what was decided online')
    rows, _ = cloudflare.query(
        'SELECT purpose, nonce, credential_id, client_data, authenticator_data, signature FROM admin_proofs '
        'WHERE action = ? AND subject = ? ORDER BY id DESC LIMIT 5', [action, subject])
    used = workspace.used_proofs()
    for row in rows:
        if row.get('nonce') not in used and check_proof(workspace.settings, row, purpose):
            return row['nonce']
    return None


# ---------------------------------------------------------------- folders

def load_json(path, fallback):
    if not os.path.exists(path):
        return fallback
    with open(path, 'rb') as file:
        return json.loads(file.read().decode('utf-8'))


def save_json(path, value):
    """Written as bytes with LF line ends, then moved into place, so a
    half-written file never replaces a good one."""
    text = json.dumps(value, indent=2, ensure_ascii=False) + '\n'
    temporary = path + '.new'
    with open(temporary, 'wb') as file:
        file.write(text.encode('utf-8'))
    os.replace(temporary, path)


def inside(folder, relative):
    """`relative` joined to `folder`, refused when it would leave it."""
    path = os.path.realpath(os.path.join(folder, *relative.split('/')))
    root = os.path.realpath(folder)
    if os.path.commonpath([path, root]) != root:
        raise ReviewError(f'"{relative}" is outside {folder}')
    return path


class Workspace:
    """The owner's private review folder: settings, who owns each app id, and
    each fetched upload with its report."""

    def __init__(self, folder):
        self.folder = os.path.abspath(folder)
        settings_path = os.path.join(self.folder, 'review.json')
        if not os.path.exists(settings_path):
            raise ReviewError(f'no review.json in {self.folder} (see the top of store_review.py)')
        self.settings = load_json(settings_path, {})
        files = self.settings.get('filesFolder')
        if not isinstance(files, str) or not os.path.isdir(files):
            raise ReviewError('review.json: "filesFolder" must be the folder the store files are published from')
        self.files = os.path.abspath(files)

    def upload_folder(self, upload_id):
        if not UPLOAD_ID.match(upload_id):
            raise ReviewError('an upload id is 32 lowercase hex characters')
        return os.path.join(self.folder, 'uploads', upload_id)

    def owners(self):
        return load_json(os.path.join(self.folder, 'owners.json'), {})

    def save_owners(self, owners):
        save_json(os.path.join(self.folder, 'owners.json'), owners)

    def used_proofs(self):
        """The nonces of the passkey proofs already acted on."""
        used = load_json(os.path.join(self.folder, 'used-proofs.json'), [])
        return set(n for n in used if isinstance(n, str)) if isinstance(used, list) else set()

    def remember_proof(self, nonce):
        used = self.used_proofs()
        used.add(nonce)
        save_json(os.path.join(self.folder, 'used-proofs.json'), sorted(used))

    def catalog_path(self):
        return os.path.join(self.files, 'catalog.json')

    def catalog(self):
        catalog = load_json(self.catalog_path(), None)
        if catalog is None:
            return {'format': 1, 'sequence': 0, 'apps': [], 'pulled': []}
        if not isinstance(catalog, dict) or catalog.get('format') != 1 or not isinstance(catalog.get('apps'), list):
            raise ReviewError('catalog.json is not a catalog this tool knows')
        catalog.setdefault('pulled', [])
        return catalog

    def published_path(self):
        """Where the catalog signed last is kept, with its signature: the
        signing tool checks the next one against it."""
        return os.path.join(self.folder, 'published', 'catalog.json')

    def save_catalog(self, catalog):
        # The first change after a signing keeps the signed catalog aside.
        signature = self.catalog_path() + '.sig'
        if os.path.exists(signature) and os.path.exists(self.catalog_path()):
            os.makedirs(os.path.dirname(self.published_path()), exist_ok=True)
            for source, target in ((self.catalog_path(), self.published_path()),
                                   (signature, self.published_path() + '.sig')):
                with open(source, 'rb') as file:
                    content = file.read()
                with open(target + '.new', 'wb') as file:
                    file.write(content)
                os.replace(target + '.new', target)
        catalog['sequence'] = int(catalog.get('sequence', 0)) + 1
        catalog['issued'] = int(time.time())
        ordered = {'format': 1, 'sequence': catalog['sequence'], 'issued': catalog['issued'],
                   'apps': catalog['apps'], 'pulled': catalog['pulled']}
        text = json.dumps(ordered, indent=2, ensure_ascii=False) + '\n'
        if len(text.encode('utf-8')) > CATALOG_MAX_BYTES:
            raise ReviewError('the catalog would be larger than a device reads (512 KiB)')
        # A signed catalog breaks if git changes its line ends.
        attributes = os.path.join(self.files, '.gitattributes')
        if not os.path.exists(attributes):
            with open(attributes, 'wb') as file:
                file.write(b'* -text\n')
        save_json(self.catalog_path(), ordered)
        stale = self.catalog_path() + '.sig'
        if os.path.exists(stale):
            os.remove(stale)


# --------------------------------------------------------------- commands

def select_upload(cloudflare, upload_id, status='pending'):
    rows, _ = cloudflare.query(
        'SELECT u.id, u.developer_id, d.login, u.app_id, u.target, u.version_code, u.version, u.name, u.summary, '
        'u.category, u.needs, u.min_screen, u.tested_on, u.not_on, u.size_bytes, u.sha256, u.status '
        'FROM uploads u JOIN developers d ON d.id = u.developer_id WHERE u.id = ?', [upload_id])
    if not rows:
        raise ReviewError(f'no upload {upload_id}')
    row = rows[0]
    if row.get('status') != status:
        raise ReviewError(f'upload {upload_id} is {row.get("status")!r}, not {status}')
    return row


def waiting_uploads(workspace, cloudflare):
    """The uploads waiting for review, oldest first: each row, what is wrong
    with it as it stands, and whether it was fetched to this computer."""
    rows, _ = cloudflare.query(
        "SELECT u.id, d.login, u.developer_id, u.app_id, u.target, u.version_code, u.version, u.name, u.summary, "
        "u.category, u.needs, u.min_screen, u.tested_on, u.not_on, u.size_bytes, u.sha256, u.created_at "
        "FROM uploads u JOIN developers d ON d.id = u.developer_id "
        "WHERE u.status = 'pending' ORDER BY u.created_at LIMIT 200")
    waiting = []
    for row in rows:
        fetched = bool(UPLOAD_ID.match(str(row.get('id')))) and \
            os.path.exists(os.path.join(workspace.folder, 'uploads', str(row.get('id')), 'report.json'))
        waiting.append({'row': row, 'wrong': check_upload_row(row), 'fetched': fetched})
    return waiting


def command_list(workspace, cloudflare, out):
    waiting = waiting_uploads(workspace, cloudflare)
    if not waiting:
        out.write('Nothing waits for review.\n')
        return 0
    for item in waiting:
        row, wrong, fetched = item['row'], item['wrong'], item['fetched']
        line = (f"{row.get('id')!s:32}  {row.get('app_id')!s} {row.get('version')!s} ({row.get('version_code')!s}) "
                f"for {row.get('target')!s}, {row.get('size_bytes')!s} bytes, by {row.get('login')!s}")
        out.write(ascii(line)[1:-1] + '\n')
        if wrong:
            out.write(f"    refused as it stands: {', '.join(wrong)}\n")
        elif fetched:
            out.write('    fetched: read its report, then approve or reject\n')
    return 0


def command_fetch(workspace, cloudflare, upload_id, out, status='pending', sha256=None):
    folder = workspace.upload_folder(upload_id)
    row = select_upload(cloudflare, upload_id, status)
    # Publishing what the admin page approved: the bytes the passkey approved.
    if sha256 is not None and row.get('sha256') != sha256:
        raise ReviewError('its SHA-256 is not the one the passkey approved')
    wrong = check_upload_row(row)
    if wrong:
        raise ReviewError(f"the upload's own description is not acceptable: {', '.join(wrong)}. Reject it.")
    images, _ = cloudflare.query(
        "SELECT n, size_bytes, sha256, status FROM upload_images WHERE upload_id = ? ORDER BY n", [upload_id])
    if len(images) > MAX_SHOTS:
        raise ReviewError('more screenshots than an upload may have')

    errors, warnings = [], []
    data = cloudflare.get_value(f'upload/{upload_id}', row['size_bytes'])
    if data is None:
        raise ReviewError('the file is not in KV any more (it is kept 60 days)')
    if len(data) != row['size_bytes']:
        errors.append(f"the file is {len(data)} bytes, not the {row['size_bytes']} declared")
    if hashlib.sha256(data).hexdigest() != row['sha256']:
        errors.append('the file does not hash to the SHA-256 declared')

    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, 'file'), 'wb') as file:
        file.write(data)

    shots = []
    for image in images:
        n = image.get('n')
        if not (isinstance(n, int) and 1 <= n <= MAX_SHOTS) or image.get('status') != 'stored':
            errors.append(f'screenshot {n!r} did not arrive whole')
            continue
        size = image.get('size_bytes')
        if not (isinstance(size, int) and 1 <= size <= MAX_SHOT_BYTES) or not SHA256.match(str(image.get('sha256'))):
            errors.append(f'screenshot {n} is not described correctly')
            continue
        raw = cloudflare.get_value(f'upload/{upload_id}/shot-{n}', size)
        if raw is None or len(raw) != size or hashlib.sha256(raw).hexdigest() != image['sha256']:
            errors.append(f'screenshot {n} is not the bytes declared')
            continue
        try:
            width, height, rgba = read_png(raw)
            fresh = write_png(width, height, rgba)
        except ReviewError as error:
            errors.append(f'screenshot {n}: {error}')
            continue
        if len(fresh) > CATALOG_MAX_IMAGE_BYTES:
            errors.append(f'screenshot {n} is larger than 2 MiB written out again')
            continue
        with open(os.path.join(folder, f'shot-{n}.png'), 'wb') as file:
            file.write(fresh)
        shots.append({'n': n, 'width': width, 'height': height, 'sizeBytes': len(fresh),
                      'sha256': hashlib.sha256(fresh).hexdigest()})

    facts, inside_errors, inside_warnings = look_inside(row['target'], data)
    errors += inside_errors
    warnings += inside_warnings

    owner = workspace.owners().get(row['app_id'])
    if owner is not None and owner != row['developer_id']:
        errors.append(f"the app id {row['app_id']} belongs to another developer (GitHub id {owner})")

    report = {'upload': {k: row[k] for k in row if k != 'status'}, 'screenshots': shots, 'inside': facts,
              'errors': errors, 'warnings': warnings, 'fetchedAt': int(time.time())}
    save_json(os.path.join(folder, 'report.json'), report)
    out.write(f"Fetched {upload_id}: {row['app_id']} {row['version']} for {row['target']}, by {row['login']}.\n")
    out.write(f"  Folder: {folder}\n")
    for error in errors:
        out.write(f'  Refuse: {error}\n')
    for warning in warnings:
        out.write(f'  Note: {warning}\n')
    if not errors:
        out.write('  Nothing stops it. Read the report, try it, then approve or reject.\n')
    return 1 if errors else 0


def file_name(target):
    return f'{target}.app' if target.startswith('tactility') else f'{target}.zip'


def version_of(path):
    """The version code in a published path apps/<id>/<code>/<name>."""
    parts = path.split('/')
    return int(parts[2]) if len(parts) == 4 and parts[2].isdigit() else 0


def remove_unreferenced(workspace, catalog, paths):
    """Deletes published files nothing in the catalog lists any more."""
    used = set()
    for app in catalog['apps']:
        used.update(f['path'] for f in app.get('files', []))
        used.update(s['path'] for s in app.get('screenshots', []))
    for path in paths:
        if path not in used and is_store_path(path):
            full = inside(workspace.files, path)
            if os.path.exists(full):
                os.remove(full)
            # Folders left empty go too, up to the files folder itself.
            folder = os.path.dirname(full)
            root = os.path.realpath(workspace.files)
            while folder != root and os.path.isdir(folder) and not os.listdir(folder):
                os.rmdir(folder)
                folder = os.path.dirname(folder)


def command_approve(workspace, cloudflare, upload_id, note, out, status='pending', sha256=None):
    folder = workspace.upload_folder(upload_id)
    report = load_json(os.path.join(folder, 'report.json'), None)
    if report is None:
        raise ReviewError('fetch the upload first, and read its report')
    if report['errors']:
        raise ReviewError('its report lists what stops it: reject it, or fetch it again')
    row = select_upload(cloudflare, upload_id, status)
    if sha256 is not None and row.get('sha256') != sha256:
        raise ReviewError('its SHA-256 is not the one the passkey approved')
    if check_upload_row(row) or any(row.get(k) != report['upload'].get(k) for k in report['upload']):
        raise ReviewError('the upload changed in D1 since it was fetched: fetch it again')
    with open(os.path.join(folder, 'file'), 'rb') as file:
        data = file.read()
    if len(data) != row['size_bytes'] or hashlib.sha256(data).hexdigest() != row['sha256']:
        raise ReviewError('the fetched file changed on this computer: fetch it again')
    shots = []
    for shot in report['screenshots']:
        with open(os.path.join(folder, f"shot-{shot['n']}.png"), 'rb') as file:
            picture = file.read()
        if hashlib.sha256(picture).hexdigest() != shot['sha256']:
            raise ReviewError(f"screenshot {shot['n']} changed on this computer: fetch it again")
        shots.append((shot, picture))

    owners = workspace.owners()
    if owners.get(row['app_id'], row['developer_id']) != row['developer_id']:
        raise ReviewError(f"the app id {row['app_id']} belongs to another developer")

    catalog = workspace.catalog()
    app_id, target, code = row['app_id'], row['target'], row['version_code']
    app = next((a for a in catalog['apps'] if a.get('id') == app_id), None)
    if app is None:
        if len(catalog['apps']) >= CATALOG_MAX_APPS:
            raise ReviewError('the catalog holds as many apps as a device reads')
        app = {'id': app_id, 'name': '', 'developer': '', 'summary': '', 'version': '', 'versionCode': 0,
               'category': 'app', 'priceCents': 0, 'files': [], 'screenshots': []}
        catalog['apps'].append(app)
    old = next((f for f in app['files'] if f.get('target') == target), None)
    if old is not None and version_of(old['path']) >= code:
        raise ReviewError(f'the catalog already has version {version_of(old["path"])} for {target}')
    if old is None and len(app['files']) >= CATALOG_MAX_FILES:
        raise ReviewError('the app has as many files as the catalog allows')

    path = f'apps/{app_id}/{code}/{file_name(target)}'
    if not is_store_path(path):
        raise ReviewError(f'"{path}" is not a path the catalog takes')
    entry = {'target': target, 'path': path, 'sizeBytes': len(data), 'sha256': row['sha256'], 'download': 'public'}
    for key, column in (('needs', 'needs'), ('minScreen', 'min_screen'), ('testedOn', 'tested_on'),
                        ('notOn', 'not_on')):
        value = ' '.join(row[column].split()) if key == 'needs' else row[column]
        if value:
            entry[key] = value
    # The store's own runs stay with a new version, until the owner takes one
    # back, except on a model the developer now says it does not run on.
    if old is not None and old.get('verifiedOn'):
        kept = [m for m in old['verifiedOn'].split() if m not in row['not_on'].split()]
        if kept:
            entry['verifiedOn'] = ' '.join(kept)

    before = json.loads(json.dumps(catalog))
    replaced = []
    if old is not None:
        replaced.append(old['path'])
        app['files'] = [entry if f is old else f for f in app['files']]
    else:
        app['files'].append(entry)
    newest = code >= app['versionCode']
    if newest:
        app.update({'name': row['name'], 'developer': row['login'], 'summary': row['summary'],
                    'version': row['version'], 'versionCode': code, 'category': row['category']})
        if shots:
            replaced += [s['path'] for s in app.get('screenshots', [])]
            app['screenshots'] = [{'path': f"apps/{app_id}/{code}/shot-{s['n']}.png", 'width': s['width'],
                                   'height': s['height'], 'sizeBytes': s['sizeBytes'], 'sha256': s['sha256']}
                                  for s, _ in shots][:CATALOG_MAX_SHOTS]
    catalog['pulled'] = [p for p in catalog['pulled'] if p.get('id') != app_id]

    # The published files first, then the catalog, then D1. If D1 refuses
    # (someone withdrew the upload meanwhile), the catalog goes back.
    written = []
    for relative, content in [(path, data)] + [(f"apps/{app_id}/{code}/shot-{s['n']}.png", p) for s, p in shots]:
        full = inside(workspace.files, relative)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, 'wb') as file:
            file.write(content)
        written.append(relative)
    catalog_text_before = signature_before = None
    if os.path.exists(workspace.catalog_path()):
        with open(workspace.catalog_path(), 'rb') as file:
            catalog_text_before = file.read()
    if os.path.exists(workspace.catalog_path() + '.sig'):
        with open(workspace.catalog_path() + '.sig', 'rb') as file:
            signature_before = file.read()
    workspace.save_catalog(catalog)

    now = int(time.time())
    if status == 'pending':
        _, meta = cloudflare.query(
            "UPDATE uploads SET status = 'approved', decided_at = ?, note = ?, published_at = ? "
            "WHERE id = ? AND status = 'pending' AND sha256 = ?", [now, note, now, upload_id, row['sha256']])
    else:
        # Approved on the admin page: it is published now.
        _, meta = cloudflare.query(
            "UPDATE uploads SET published_at = ? WHERE id = ? AND status = 'approved' AND published_at IS NULL "
            "AND sha256 = ?", [now, upload_id, row['sha256']])
    if meta.get('changes') != 1:
        if catalog_text_before is None:
            os.remove(workspace.catalog_path())
        else:
            with open(workspace.catalog_path(), 'wb') as file:
                file.write(catalog_text_before)
        if signature_before is not None:
            with open(workspace.catalog_path() + '.sig', 'wb') as file:
                file.write(signature_before)
        remove_unreferenced(workspace, before, written)
        raise ReviewError('D1 did not take the decision (it changed meanwhile); the catalog is as it was')

    owners[app_id] = row['developer_id']
    workspace.save_owners(owners)
    remove_unreferenced(workspace, catalog, replaced)
    cloudflare.delete_value(f'upload/{upload_id}')
    for shot in report['screenshots']:
        cloudflare.delete_value(f"upload/{upload_id}/shot-{shot['n']}")
    report['decision'] = {'approved': True, 'at': now, 'note': note}
    save_json(os.path.join(folder, 'report.json'), report)
    out.write(f"Approved {app_id} {row['version']} for {target}. The catalog is now sequence "
              f"{catalog['sequence']} and unsigned:\n"
              f"  sign it with store-sign, then commit and push {workspace.files}\n")
    return 0


def command_publish(workspace, cloudflare, out):
    """Publishes what the owner approved on the admin page. The admin page is
    online, so its decision is not taken on trust: each upload is fetched and
    checked here as if it had just arrived, and one that fails is rejected
    with the reason. Then the pulls asked for there are done."""
    rows, _ = cloudflare.query(
        "SELECT id, sha256, note FROM uploads WHERE status = 'approved' AND published_at IS NULL "
        "ORDER BY decided_at LIMIT 100")
    published = refused = unproven = 0
    for item in rows:
        upload_id = str(item.get('id'))
        if not UPLOAD_ID.match(upload_id) or not SHA256.match(str(item.get('sha256'))):
            out.write(f'Skipped a row whose id is not an upload id: {ascii(upload_id)}\n')
            continue
        # Approved on the admin page, with the passkey, for this description of
        # these bytes, as it stands now?
        note = item.get('note') if isinstance(item.get('note'), str) else ''
        try:
            row = select_upload(cloudflare, upload_id, 'approved')
        except ReviewError as error:
            out.write(f'Skipped {upload_id}: {error}\n')
            continue
        shots, _ = cloudflare.query('SELECT sha256 FROM upload_images WHERE upload_id = ? ORDER BY n', [upload_id])
        nonce = proven(workspace, cloudflare, 'approve', upload_id,
                       approve_purpose(row, [shot.get('sha256') for shot in shots], note))
        if nonce is None:
            unproven += 1
            out.write(f'NOT PUBLISHED {upload_id}: it is marked approved, but no passkey signature approves it. '
                      'Someone may have written to the database: look at the admin log.\n')
            continue
        workspace.remember_proof(nonce)
        text = io.StringIO()
        try:
            code = command_fetch(workspace, cloudflare, upload_id, text, status='approved', sha256=item['sha256'])
            if code == 0:
                command_approve(workspace, cloudflare, upload_id, '', text, status='approved', sha256=item['sha256'])
                published += 1
                out.write(text.getvalue())
                continue
            report = load_json(os.path.join(workspace.upload_folder(upload_id), 'report.json'), {})
            reasons = report.get('errors') or ['it did not pass the checks']
        except ReviewError as error:
            reasons = [str(error)]
        out.write(text.getvalue())
        note = clean_text('It did not pass the checks before publishing: ' + '; '.join(reasons)[:420],
                          1, NOTE_CHARACTERS, NOTE_BYTES, True)
        note = note or 'It did not pass the checks before publishing.'
        _, meta = cloudflare.query(
            "UPDATE uploads SET status = 'rejected', decided_at = ?, note = ? "
            "WHERE id = ? AND status = 'approved' AND published_at IS NULL",
            [int(time.time()), note, upload_id])
        if meta.get('changes') == 1:
            cloudflare.delete_value(f'upload/{upload_id}')
            for n in range(1, MAX_SHOTS + 1):
                cloudflare.delete_value(f'upload/{upload_id}/shot-{n}')
        refused += 1
        out.write(f'Refused {upload_id} at publishing: {"; ".join(reasons)}\n')

    pulls, _ = cloudflare.query(
        'SELECT id, app_id, reason FROM admin_pulls WHERE done_at IS NULL ORDER BY requested_at LIMIT 100')
    pulled = 0
    for pull in pulls:
        app_id = pull.get('app_id')
        reason = clean_text(pull.get('reason'), 1, NOTE_CHARACTERS, NOTE_BYTES, True)
        if not is_app_id(app_id) or reason is None or not isinstance(pull.get('id'), int):
            out.write(f'Skipped a pull that is not acceptable: {ascii(app_id)}\n')
            continue
        nonce = proven(workspace, cloudflare, 'pull', app_id, purpose_text(['pull', app_id, pull.get('reason')]))
        if nonce is None:
            unproven += 1
            out.write(f'NOT PULLED {app_id}: no passkey signature asks for it. Look at the admin log.\n')
            continue
        workspace.remember_proof(nonce)
        if any(a.get('id') == app_id for a in workspace.catalog()['apps']):
            command_pull(workspace, app_id, reason, io.StringIO())
            pulled += 1
            out.write(f'Pulled {app_id}.\n')
        cloudflare.query('UPDATE admin_pulls SET done_at = ? WHERE id = ? AND done_at IS NULL',
                         [int(time.time()), pull['id']])

    changed, refused_changes, unproven_changes = publish_device_changes(workspace, cloudflare, out)
    unproven += unproven_changes
    refused += refused_changes

    if unproven:
        out.write(f'{unproven} decision(s) had no valid passkey signature and were left alone.\n')
    if published or pulled or changed:
        catalog = workspace.catalog()
        out.write(f"Published {published}, changed the devices of {changed}, pulled {pulled}, refused {refused}. "
                  f"The catalog is now sequence "
                  f"{catalog['sequence']} and unsigned: sign it with store-sign, then commit and push "
                  f"{workspace.files}\n")
    else:
        out.write(f'Nothing new to publish (refused {refused}).\n')
    return 1 if unproven else 0


def publish_device_changes(workspace, cloudflare, out):
    """Puts the device lists the owner approved on the admin page into the
    catalog: which models a published file was tried on, and which it does
    not run on. Only those two lists of that one file change. The file is
    named by the SHA-256 its upload had, so a change asked for an older
    version never lands on a newer one. Returns (changed, refused, unproven)."""
    rows, _ = cloudflare.query(
        "SELECT c.id, c.upload_id, c.developer_id, c.tested_on, c.not_on, c.note, u.app_id, u.target, u.sha256, "
        "u.developer_id AS upload_developer_id FROM device_changes c JOIN uploads u ON u.id = c.upload_id "
        "WHERE c.status = 'approved' AND c.published_at IS NULL ORDER BY c.decided_at LIMIT 100")
    changed = refused = unproven = 0
    for row in rows:
        change_id = str(row.get('id'))
        if not UPLOAD_ID.match(change_id) or not UPLOAD_ID.match(str(row.get('upload_id'))):
            out.write(f'Skipped a device change whose id is not an id: {ascii(change_id)}\n')
            continue
        tested_on, not_on = row.get('tested_on'), row.get('not_on')
        note = row.get('note') if isinstance(row.get('note'), str) else ''
        nonce = proven(workspace, cloudflare, 'approve-devices', change_id, devices_purpose(row, note))
        if nonce is None:
            unproven += 1
            out.write(f'NOT CHANGED {change_id}: it is marked approved, but no passkey signature approves it. '
                      'Look at the admin log.\n')
            continue
        workspace.remember_proof(nonce)

        catalog = workspace.catalog()
        app = next((a for a in catalog['apps'] if a.get('id') == row.get('app_id')), None)
        entry = None
        if app is not None:
            entry = next((f for f in app['files'] if f.get('target') == row.get('target')), None)
        reason = None
        if not (is_model_list(tested_on) and is_model_list(not_on) and model_lists_agree(tested_on, not_on)):
            reason = 'The device lists are not acceptable.'
        elif not isinstance(row.get('developer_id'), int) or row.get('developer_id') != row.get('upload_developer_id') \
                or workspace.owners().get(row.get('app_id')) != row.get('developer_id'):
            reason = 'The app belongs to another developer.'
        elif entry is None or entry.get('sha256') != row.get('sha256'):
            reason = 'That version is no longer in the store. Change the devices of the newest one.'

        now = int(time.time())
        if reason is not None:
            cloudflare.query(
                "UPDATE device_changes SET status = 'rejected', decided_at = ?, note = ? "
                "WHERE id = ? AND status = 'approved' AND published_at IS NULL", [now, reason, change_id])
            refused += 1
            out.write(f'Refused device change {change_id}: {reason}\n')
            continue

        for key, value in (('testedOn', tested_on), ('notOn', not_on)):
            if value:
                entry[key] = value
            else:
                entry.pop(key, None)
        # A model the developer now says it does not run on is no longer one
        # the store vouches for.
        verified = [m for m in entry.get('verifiedOn', '').split() if m not in not_on.split()]
        if verified:
            entry['verifiedOn'] = ' '.join(verified)
        else:
            entry.pop('verifiedOn', None)
        kept = {}
        for path in (workspace.catalog_path(), workspace.catalog_path() + '.sig'):
            if os.path.exists(path):
                with open(path, 'rb') as file:
                    kept[path] = file.read()
        workspace.save_catalog(catalog)
        _, meta = cloudflare.query(
            "UPDATE device_changes SET published_at = ? WHERE id = ? AND status = 'approved' AND published_at IS NULL",
            [now, change_id])
        if meta.get('changes') != 1:
            # The catalog goes back to the bytes it had, signature and all.
            for path, content in kept.items():
                with open(path, 'wb') as file:
                    file.write(content)
            out.write(f'Left device change {change_id} alone: D1 did not take it (it changed meanwhile).\n')
            continue
        # The upload's row says what its file in the store claims now, so the
        # developer's next version starts from these lists.
        cloudflare.query('UPDATE uploads SET tested_on = ?, not_on = ? WHERE id = ?',
                         [tested_on, not_on, row['upload_id']])
        changed += 1
        out.write(f"Changed the devices of {row['app_id']} for {row['target']}.\n")
    return changed, refused, unproven


def command_reject(workspace, cloudflare, upload_id, note, out):
    folder = workspace.upload_folder(upload_id)
    note = clean_text(note, 1, NOTE_CHARACTERS, NOTE_BYTES, True)
    if note is None:
        raise ReviewError('a rejection says why, in at most 500 characters of plain text')
    rows, _ = cloudflare.query('SELECT n FROM upload_images WHERE upload_id = ?', [upload_id])
    _, meta = cloudflare.query(
        "UPDATE uploads SET status = 'rejected', decided_at = ?, note = ? WHERE id = ? AND status = 'pending'",
        [int(time.time()), note, upload_id])
    if meta.get('changes') != 1:
        raise ReviewError(f'upload {upload_id} is not waiting for review')
    cloudflare.delete_value(f'upload/{upload_id}')
    for image in rows:
        if isinstance(image.get('n'), int) and 1 <= image['n'] <= MAX_SHOTS:
            cloudflare.delete_value(f"upload/{upload_id}/shot-{image['n']}")
    report_path = os.path.join(folder, 'report.json')
    report = load_json(report_path, None)
    if report is not None:
        report['decision'] = {'approved': False, 'note': note}
        save_json(report_path, report)
    out.write(f'Rejected {upload_id}. The developer sees: {note}\n')
    return 0


def command_pull(workspace, app_id, reason, out):
    if not is_app_id(app_id):
        raise ReviewError('not an app id')
    reason = clean_text(reason, 1, NOTE_CHARACTERS, NOTE_BYTES, True)
    if reason is None:
        raise ReviewError('say why the app is pulled, in at most 500 characters of plain text')
    catalog = workspace.catalog()
    app = next((a for a in catalog['apps'] if a.get('id') == app_id), None)
    if app is None:
        raise ReviewError(f'{app_id} is not in the catalog')
    gone = [f['path'] for f in app['files']] + [s['path'] for s in app.get('screenshots', [])]
    catalog['apps'] = [a for a in catalog['apps'] if a is not app]
    catalog['pulled'].append({'id': app_id, 'reason': reason})
    workspace.save_catalog(catalog)
    remove_unreferenced(workspace, catalog, gone)
    out.write(f"Pulled {app_id}; devices delete it once the catalog (sequence {catalog['sequence']}) is signed "
              f"and published. Sign it with store-sign, then commit and push {workspace.files}\n")
    return 0


def command_verify(workspace, app_id, model, target, verified, out):
    """Marks, or unmarks, that the store itself ran the app on one device
    family (`model` names it as the store's device list does: the family, or
    the model's own id when it is a family of one). Only the catalog on this
    computer changes; sign it afterwards."""
    if not is_app_id(app_id):
        raise ReviewError('not an app id')
    if not is_store_id(model):
        raise ReviewError('not a device family id (as the store\'s device list names them, like lilygo-t-deck)')
    if target is not None and not is_store_id(target):
        raise ReviewError('not a system id')
    catalog = workspace.catalog()
    app = next((a for a in catalog['apps'] if a.get('id') == app_id), None)
    if app is None:
        raise ReviewError(f'{app_id} is not in the catalog')
    files = [f for f in app['files'] if target is None or f.get('target') == target]
    if not files:
        raise ReviewError(f'{app_id} has no file for {target}')
    if len(files) > 1:
        targets = ', '.join(f.get('target', '?') for f in files)
        raise ReviewError(f'{app_id} has a file for each of {targets}: say which with --target')
    entry = files[0]
    models = entry.get('verifiedOn', '').split()
    if verified:
        if model in entry.get('notOn', '').split():
            raise ReviewError(f'the developer leaves {model} out')
        if model in models:
            raise ReviewError(f'it is already verified on {model}')
        if len(models) >= CATALOG_MAX_TESTED_ON:
            raise ReviewError(f'a file lists {CATALOG_MAX_TESTED_ON} verified models at most')
        models.append(model)
    else:
        if model not in models:
            raise ReviewError(f'it is not verified on {model}')
        models.remove(model)
    if models:
        entry['verifiedOn'] = ' '.join(models)
    else:
        entry.pop('verifiedOn', None)
    workspace.save_catalog(catalog)
    done = 'Verified' if verified else 'Took back the verification of'
    out.write(f"{done} {app_id} on {model}. The catalog is now sequence {catalog['sequence']} and unsigned: "
              f"sign it with store-sign, then commit and push {workspace.files}\n")
    return 0


def main(argv=None, out=sys.stdout, base=API_BASE):
    parser = argparse.ArgumentParser(description='Review apps for the Deki store.')
    parser.add_argument('--workspace', default=os.environ.get('DEKI_STORE_REVIEW', 'store-review'),
                        help='the private review folder with review.json (default: $DEKI_STORE_REVIEW)')
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('list')
    fetch = commands.add_parser('fetch')
    fetch.add_argument('upload_id')
    approve = commands.add_parser('approve')
    approve.add_argument('upload_id')
    approve.add_argument('--note', default='')
    reject = commands.add_parser('reject')
    reject.add_argument('upload_id')
    reject.add_argument('--note', required=True)
    pull = commands.add_parser('pull')
    pull.add_argument('app_id')
    pull.add_argument('--reason', required=True)
    commands.add_parser('publish', help='publish what the admin page approved, and do its pulls')
    for name in ('verify', 'unverify'):
        verify = commands.add_parser(name)
        verify.add_argument('app_id')
        verify.add_argument('model')
        verify.add_argument('--target')
    args = parser.parse_args(argv)
    try:
        workspace = Workspace(args.workspace)
        if args.command == 'pull':
            return command_pull(workspace, args.app_id, args.reason, out)
        if args.command in ('verify', 'unverify'):
            return command_verify(workspace, args.app_id, args.model, args.target, args.command == 'verify', out)
        cloudflare = Cloudflare(workspace.settings, os.environ.get('CLOUDFLARE_API_TOKEN', ''), base)
        if args.command == 'list':
            return command_list(workspace, cloudflare, out)
        if args.command == 'publish':
            return command_publish(workspace, cloudflare, out)
        if args.command == 'fetch':
            return command_fetch(workspace, cloudflare, args.upload_id, out)
        if args.command == 'approve':
            note = clean_text(args.note, 0, NOTE_CHARACTERS, NOTE_BYTES, False)
            if note is None:
                raise ReviewError('the note is plain text of at most 500 characters')
            return command_approve(workspace, cloudflare, args.upload_id, note, out)
        return command_reject(workspace, cloudflare, args.upload_id, args.note, out)
    except ReviewError as error:
        out.write(f'store_review: {error}\n')
        return 2


if __name__ == '__main__':
    # A Windows console may not take every letter a note or name holds.
    sys.stdout.reconfigure(errors='backslashreplace')
    sys.exit(main())

"""Tests for store_review.py, against a stand-in for Cloudflare's API.

The stand-in runs D1 queries on a real SQLite database made from the
developer API's own migrations (deki-store-api/migrations, found next to the
deki folder or at $DEKI_STORE_API_MIGRATIONS), and keeps KV values in memory.

    python -m unittest test_store_review   (from this folder)
"""

import glob
import hashlib
import http.server
import io
import json
import os
import shutil
import sqlite3
import struct
import tarfile
import tempfile
import threading
import unittest
import urllib.parse
import zipfile
import zlib

import store_review as review

HERE = os.path.dirname(os.path.abspath(__file__))
MIGRATIONS = os.environ.get('DEKI_STORE_API_MIGRATIONS',
                            os.path.join(HERE, '..', '..', 'deki-store-api', 'migrations'))
ACCOUNT = 'a' * 32
DATABASE = 'a509ba17-2fb9-4e95-a53f-ceb50835418b'
NAMESPACE = 'b' * 32
TOKEN = 'test-token'


def read_bytes(path):
    with open(path, 'rb') as file:
        return file.read()


def cp(*codes):
    return ''.join(chr(c) for c in codes)


# ------------------------------------------------------------- fixtures

def make_elf(defined, undefined):
    """A small 32-bit little-endian ELF with a symbol table."""
    strings = b'\0'
    offsets = {}
    for name in defined + undefined:
        offsets[name] = len(strings)
        strings += name.encode() + b'\0'
    symbols = bytes(16)
    for name in defined:
        symbols += struct.pack('<IIIBBH', offsets[name], 0x100, 4, 0x12, 0, 1)
    for name in undefined:
        symbols += struct.pack('<IIIBBH', offsets[name], 0, 0, 0x10, 0, 0)
    strtab_at = 52
    symtab_at = strtab_at + len(strings)
    sections_at = symtab_at + len(symbols)
    header = b'\x7fELF\x01\x01\x01' + bytes(9)
    header += struct.pack('<HHIIIIIHHHHHH', 1, 94, 1, 0, 0, sections_at, 0, 52, 0, 0, 40, 3, 0)
    sections = bytes(40)
    sections += struct.pack('<10I', 0, 3, 0, 0, strtab_at, len(strings), 0, 0, 1, 0)
    sections += struct.pack('<10I', 0, 2, 0, 0, symtab_at, len(symbols), 1, 1, 4, 16)
    return header + strings + symbols + sections


def make_tar(entries):
    """entries: list of (name, bytes), or (name, 'symlink') for a link."""
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode='w', format=tarfile.USTAR_FORMAT) as archive:
        for name, content in entries:
            info = tarfile.TarInfo(name)
            if content != 'symlink':
                info.size = len(content)
                archive.addfile(info, io.BytesIO(content))
            else:
                info.type = tarfile.SYMTYPE
                info.linkname = 'manifest.properties'
                archive.addfile(info)
    return buffer.getvalue()


def make_zip(entries):
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, 'w') as archive:
        for name, content in entries:
            archive.writestr(name, content)
    return buffer.getvalue()


def raw_zip(files):
    """A stored zip written by hand: files is a list of (name, bytes, at); an
    entry with `at` set is only listed, as lying there."""
    out, central = b'', b''
    for name, content, at in files:
        crc = zlib.crc32(content)
        offset = len(out) if at is None else at
        if at is None:
            out += struct.pack('<IHHHHHIIIHH', 0x04034b50, 20, 0, 0, 0, 0, crc, len(content), len(content),
                               len(name), 0) + name.encode() + content
        central += struct.pack('<IHHHHHHIIIHHHHHII', 0x02014b50, 20, 20, 0, 0, 0, 0, crc, len(content),
                               len(content), len(name), 0, 0, 0, 0, 0o100644 << 16, offset) + name.encode()
    return out + central + struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, len(files), len(files), len(central),
                                       len(out), 0)


def app_file(imports=('tt_app_start',)):
    manifest = b'[manifest]\nversion=0.1\n[app]\nid=com.example.game\nname=Game\n'
    return make_tar([('manifest.properties', manifest),
                     ('elf/xtensa.elf', make_elf(['main'], list(imports)))])


def chunk(kind, body):
    return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))


def png(width, height, depth, colour, rows, extra=(), interlace=0, filters=None):
    """A PNG from unfiltered rows of bytes. `filters` gives each row's filter
    type; the rows are filtered here, apart from the decoder."""
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]
    step = max(1, channels * depth // 8)
    raw = bytearray()
    previous = bytes(len(rows[0]))
    for y, line in enumerate(rows):
        kind = filters[y % len(filters)] if filters else 0
        out = bytearray(len(line))
        for i, value in enumerate(line):
            a = line[i - step] if i >= step else 0
            b = previous[i]
            c = previous[i - step] if i >= step else 0
            if kind == 0:
                guess = 0
            elif kind == 1:
                guess = a
            elif kind == 2:
                guess = b
            elif kind == 3:
                guess = (a + b) >> 1
            else:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                guess = a if pa <= pb and pa <= pc else b if pb <= pc else c
            out[i] = (value - guess) & 0xFF
        raw.append(kind)
        raw += out
        previous = line
    header = struct.pack('>IIBBBBB', width, height, depth, colour, 0, 0, interlace)
    body = chunk(b'IHDR', header)
    for kind, data in extra:
        body += chunk(kind, data)
    return review.PNG_SIGNATURE + body + chunk(b'IDAT', zlib.compress(bytes(raw))) + chunk(b'IEND', b'')


# The owner's passkey, as the admin page would have it, and a signature as
# an authenticator makes one. The review tool's check is tested against
# signatures made by WebCrypto too (proof_vectors.json); this signer only
# makes fixtures.
PASSKEY_SECRET = 0x2b7e151628aed2a6abf7158809cf4f3c762e7160f38b4da56a784d9045190cfe


def passkey_entry(secret=PASSKEY_SECRET, credential='owner-passkey-id-0001'):
    x, y = review._p256_multiply(secret, review.P256_G)
    spki = review.P256_SPKI_PREFIX + b'\x04' + x.to_bytes(32, 'big') + y.to_bytes(32, 'big')
    return {'id': review.b64url(credential.encode()), 'publicKey': review.b64url(spki)}


def der_integer(value):
    body = value.to_bytes((value.bit_length() + 8) // 8, 'big')
    return bytes([0x02, len(body)]) + body


def make_proof(action, subject, purpose, secret=PASSKEY_SECRET, credential='owner-passkey-id-0001',
               origin='https://admin.dekiengine.com', flags=0x05):
    nonce = review.b64url(os.urandom(32))
    client = json.dumps({'type': 'webauthn.get', 'challenge': review.challenge_for(nonce, purpose), 'origin': origin,
                         'crossOrigin': False}).encode()
    data = hashlib.sha256(b'admin.dekiengine.com').digest() + bytes([flags]) + bytes(4)
    e = int.from_bytes(hashlib.sha256(data + hashlib.sha256(client).digest()).digest(), 'big')
    k = int.from_bytes(os.urandom(32), 'big') % (review.P256_N - 1) + 1
    r = review._p256_multiply(k, review.P256_G)[0] % review.P256_N
    sig = pow(k, -1, review.P256_N) * (e + r * secret) % review.P256_N
    body = der_integer(r) + der_integer(sig)
    return {'action': action, 'subject': subject, 'purpose': purpose, 'nonce': nonce,
            'credential_id': review.b64url(credential.encode()), 'client_data': review.b64url(client),
            'authenticator_data': review.b64url(data), 'signature': review.b64url(bytes([0x30, len(body)]) + body)}


def screenshot():
    rows = [bytes((x * 8 % 256, y * 8 % 256, 90) for x in range(32) for _ in ()) or
            bytes(v for x in range(32) for v in (x * 8 % 256, y * 8 % 256, 90)) for y in range(24)]
    return png(32, 24, 8, 2, rows, extra=[(b'tEXt', b'Comment\0hidden words')], filters=[0, 1, 2, 3, 4])


# --------------------------------------------------------- fake Cloudflare

class FakeCloudflare:
    def __init__(self):
        self.db = sqlite3.connect(':memory:', check_same_thread=False)
        self.db.row_factory = sqlite3.Row
        files = sorted(glob.glob(os.path.join(MIGRATIONS, '*.sql')))
        for path in files:
            with open(path, encoding='utf-8') as file:
                self.db.executescript(file.read())
        self.kv = {}
        self.lock = threading.Lock()
        fake = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def answer(self, status, body, kind='application/json'):
                self.send_response(status)
                self.send_header('Content-Type', kind)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def route(self, method):
                body = self.rfile.read(int(self.headers.get('Content-Length') or 0))
                if self.headers.get('Authorization') != 'Bearer ' + TOKEN:
                    return self.answer(403, b'{"success":false,"errors":[{"message":"Authentication error"}]}')
                path = urllib.parse.urlparse(self.path).path
                d1 = f'/client/v4/accounts/{ACCOUNT}/d1/database/{DATABASE}/query'
                kv = f'/client/v4/accounts/{ACCOUNT}/storage/kv/namespaces/{NAMESPACE}/values/'
                if method == 'POST' and path == d1:
                    body = json.loads(body)
                    assert all(isinstance(p, str) for p in body.get('params', [])), 'D1 takes text params'
                    with fake.lock:
                        cursor = fake.db.execute(body['sql'], body.get('params', []))
                        rows = [dict(r) for r in cursor.fetchall()]
                        fake.db.commit()
                        changes = cursor.rowcount if cursor.rowcount >= 0 else 0
                    result = {'success': True, 'result': [{'results': rows, 'success': True,
                                                           'meta': {'changes': changes}}], 'errors': []}
                    return self.answer(200, json.dumps(result).encode())
                if path.startswith(kv):
                    key = urllib.parse.unquote(path[len(kv):])
                    assert '/' not in path[len(kv):], 'the key is sent encoded'
                    if method == 'GET':
                        if key not in fake.kv:
                            return self.answer(404, b'{"success":false}')
                        return self.answer(200, fake.kv[key], 'application/octet-stream')
                    if method == 'DELETE':
                        fake.kv.pop(key, None)
                        return self.answer(200, b'{"success":true}')
                return self.answer(404, b'{"success":false}')

            def do_GET(self):
                self.route('GET')

            def do_POST(self):
                self.route('POST')

            def do_DELETE(self):
                self.route('DELETE')

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.base = f'http://127.0.0.1:{self.server.server_address[1]}/client/v4'

    def close(self):
        self.server.shutdown()
        self.server.server_close()

    def rows(self, sql, *params):
        with self.lock:
            return [dict(r) for r in self.db.execute(sql, params).fetchall()]

    def add_developer(self, developer_id, login):
        with self.lock:
            self.db.execute('INSERT INTO developers (id, login, github_created_at, created_at) VALUES (?, ?, ?, ?)',
                            (developer_id, login, '2020-01-01T00:00:00Z', 0))
            self.db.commit()

    def add_proof(self, proof):
        with self.lock:
            self.db.execute(f"INSERT INTO admin_proofs (at, {', '.join(proof)}) VALUES (1, {', '.join('?' * len(proof))})",
                            list(proof.values()))
            self.db.commit()

    def add_upload(self, number, data, developer_id=1001, shots=(), **fields):
        """A pending upload as the Worker leaves it, with its bytes in KV."""
        upload_id = f'{number:032x}'
        row = {'id': upload_id, 'developer_id': developer_id, 'app_id': 'com.example.game',
               'target': 'tactility-esp32s3', 'version_code': 3, 'version': '1.2.0', 'name': 'Game',
               'summary': 'One line.', 'category': 'game', 'needs': 'wifi keyboard', 'min_screen': '320x240',
               'tested_on': 'lilygo-t-deck', 'not_on': 'lilygo-t-deck-plus', 'size_bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest(),
               'status': 'pending', 'created_at': number, 'image_bytes': sum(len(s) for s in shots)}
        row.update(fields)
        with self.lock:
            self.db.execute(f"INSERT INTO uploads ({', '.join(row)}) VALUES ({', '.join('?' * len(row))})",
                            list(row.values()))
            for n, shot in enumerate(shots, 1):
                self.db.execute("INSERT INTO upload_images (upload_id, n, size_bytes, sha256, width, height, status) "
                                "VALUES (?, ?, ?, ?, 32, 24, 'stored')",
                                (upload_id, n, len(shot), hashlib.sha256(shot).hexdigest()))
                self.kv[f'upload/{upload_id}/shot-{n}'] = shot
            self.db.commit()
        self.kv[f'upload/{upload_id}'] = data
        return upload_id


@unittest.skipUnless(os.path.isdir(MIGRATIONS), 'deki-store-api migrations not found')
class ReviewTest(unittest.TestCase):
    def setUp(self):
        self.cloudflare = FakeCloudflare()
        self.cloudflare.add_developer(1001, 'alice')
        self.cloudflare.add_developer(1002, 'mallory')
        self.folder = tempfile.mkdtemp(prefix='deki-review-')
        self.workspace = os.path.join(self.folder, 'review')
        self.files = os.path.join(self.folder, 'files')
        os.makedirs(self.workspace)
        os.makedirs(self.files)
        with open(os.path.join(self.workspace, 'review.json'), 'w') as file:
            json.dump({'accountId': ACCOUNT, 'databaseId': DATABASE, 'namespaceId': NAMESPACE,
                       'filesFolder': self.files, 'passkeys': [passkey_entry()]}, file)
        os.environ['CLOUDFLARE_API_TOKEN'] = TOKEN

    def tearDown(self):
        self.cloudflare.close()
        shutil.rmtree(self.folder, ignore_errors=True)

    def run_tool(self, *argv):
        out = io.StringIO()
        code = review.main(['--workspace', self.workspace, *argv], out=out, base=self.cloudflare.base)
        return code, out.getvalue()

    def catalog(self):
        with open(os.path.join(self.files, 'catalog.json'), 'rb') as file:
            return json.loads(file.read())

    def status(self, upload_id):
        return self.cloudflare.rows('SELECT status, note FROM uploads WHERE id = ?', upload_id)[0]

    # ----- the whole way

    def test_an_upload_goes_from_waiting_to_the_catalog(self):
        data = app_file()
        shot = screenshot()
        upload_id = self.cloudflare.add_upload(1, data, shots=[shot])

        code, text = self.run_tool('list')
        self.assertEqual(code, 0)
        self.assertIn(upload_id, text)
        self.assertIn('com.example.game 1.2.0 (3) for tactility-esp32s3', text)

        code, text = self.run_tool('fetch', upload_id)
        self.assertEqual(code, 0, text)
        report = json.loads(read_bytes(os.path.join(self.workspace, 'uploads', upload_id, 'report.json')))
        self.assertEqual(report['errors'], [])
        self.assertEqual(report['inside']['imports'], ['tt_app_start'])
        self.assertIn('id=com.example.game', report['inside']['manifest'])
        # The screenshot is written out again: same pixels, nothing else.
        fresh = read_bytes(os.path.join(self.workspace, 'uploads', upload_id, 'shot-1.png'))
        self.assertNotIn(b'hidden words', fresh)
        self.assertEqual(review.read_png(fresh), review.read_png(shot))

        code, text = self.run_tool('approve', upload_id, '--note', 'Welcome.')
        self.assertEqual(code, 0, text)
        self.assertIn('sign it with store-sign', text)
        catalog = self.catalog()
        self.assertEqual(catalog['format'], 1)
        self.assertEqual(catalog['sequence'], 1)
        self.assertEqual(catalog['pulled'], [])
        [app] = catalog['apps']
        self.assertEqual(app['id'], 'com.example.game')
        self.assertEqual((app['name'], app['developer'], app['category'], app['priceCents']), ('Game', 'alice', 'game', 0))
        self.assertEqual((app['version'], app['versionCode']), ('1.2.0', 3))
        self.assertEqual(app['files'], [{
            'target': 'tactility-esp32s3', 'path': 'apps/com.example.game/3/tactility-esp32s3.app',
            'sizeBytes': len(data), 'sha256': hashlib.sha256(data).hexdigest(), 'download': 'public',
            'needs': 'wifi keyboard', 'minScreen': '320x240', 'testedOn': 'lilygo-t-deck',
            'notOn': 'lilygo-t-deck-plus'}])
        [listed] = app['screenshots']
        self.assertEqual(listed['path'], 'apps/com.example.game/3/shot-1.png')
        self.assertEqual(listed['sha256'], hashlib.sha256(fresh).hexdigest())
        published = read_bytes(os.path.join(self.files, 'apps', 'com.example.game', '3', 'tactility-esp32s3.app'))
        self.assertEqual(published, data)
        self.assertEqual(read_bytes(os.path.join(self.files, '.gitattributes')), b'* -text\n')
        # The catalog is bytes with LF line ends, as it will be signed.
        self.assertNotIn(b'\r\n', read_bytes(os.path.join(self.files, 'catalog.json')))

        self.assertEqual(self.status(upload_id), {'status': 'approved', 'note': 'Welcome.'})
        self.assertEqual(self.cloudflare.kv, {})
        code, text = self.run_tool('list')
        self.assertIn('Nothing waits', text)

    def test_a_new_version_replaces_the_old_file(self):
        first = self.cloudflare.add_upload(1, app_file(), shots=[screenshot()])
        self.run_tool('fetch', first)
        self.run_tool('approve', first)
        newer = app_file(imports=('tt_app_start', 'tt_lvgl_lock'))
        second = self.cloudflare.add_upload(2, newer, version_code=4, version='1.3.0', name='Game Two')
        self.assertEqual(self.run_tool('fetch', second)[0], 0)
        code, text = self.run_tool('approve', second)
        self.assertEqual(code, 0, text)
        [app] = self.catalog()['apps']
        self.assertEqual((app['name'], app['version'], app['versionCode']), ('Game Two', '1.3.0', 4))
        self.assertEqual([f['path'] for f in app['files']], ['apps/com.example.game/4/tactility-esp32s3.app'])
        # No new pictures came, so the old ones stay; the old file is gone.
        self.assertEqual([s['path'] for s in app['screenshots']], ['apps/com.example.game/3/shot-1.png'])
        self.assertFalse(os.path.exists(os.path.join(self.files, 'apps', 'com.example.game', '3', 'tactility-esp32s3.app')))
        self.assertTrue(os.path.exists(os.path.join(self.files, 'apps', 'com.example.game', '3', 'shot-1.png')))
        self.assertEqual(self.catalog()['sequence'], 2)

    def test_an_older_version_is_refused(self):
        first = self.cloudflare.add_upload(1, app_file(), version_code=5)
        self.run_tool('fetch', first)
        self.run_tool('approve', first)
        older = self.cloudflare.add_upload(2, app_file(), version_code=4)
        self.run_tool('fetch', older)
        code, text = self.run_tool('approve', older)
        self.assertEqual(code, 2)
        self.assertIn('already has version 5', text)
        self.assertEqual(self.status(older)['status'], 'pending')

    def test_an_app_id_stays_with_its_developer(self):
        first = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', first)
        self.run_tool('approve', first)
        # D1 says nothing about it (as if the Worker were taken over), but
        # this computer remembers who published the id.
        taken = self.cloudflare.add_upload(2, app_file(), developer_id=1002, version_code=9)
        code, text = self.run_tool('fetch', taken)
        self.assertEqual(code, 1)
        self.assertIn('belongs to another developer', text)
        code, text = self.run_tool('approve', taken)
        self.assertEqual(code, 2)
        self.assertEqual(self.catalog()['apps'][0]['developer'], 'alice')

    def test_a_rejection_tells_the_developer_why_and_deletes_the_bytes(self):
        upload_id = self.cloudflare.add_upload(1, app_file(), shots=[screenshot()])
        code, text = self.run_tool('reject', upload_id, '--note', 'It crashes on start.')
        self.assertEqual(code, 0, text)
        self.assertEqual(self.status(upload_id), {'status': 'rejected', 'note': 'It crashes on start.'})
        self.assertEqual(self.cloudflare.kv, {})
        self.assertFalse(os.path.exists(os.path.join(self.files, 'catalog.json')))
        # Once decided, it cannot be decided again.
        self.assertEqual(self.run_tool('reject', upload_id, '--note', 'Again.')[0], 2)
        for note in ['', '   ', 'hidden' + cp(0x202e) + 'text', 'x' * 501]:
            other = self.cloudflare.add_upload(2 + len(note), app_file(), version_code=10 + len(note))
            self.assertEqual(self.run_tool('reject', other, '--note', note)[0], 2, repr(note))

    # ----- what the bytes must be

    def test_bytes_that_differ_from_the_declaration_are_refused(self):
        data = app_file()
        upload_id = self.cloudflare.add_upload(1, data, sha256='0' * 64)
        code, text = self.run_tool('fetch', upload_id)
        self.assertEqual(code, 1)
        self.assertIn('does not hash to the SHA-256 declared', text)
        code, text = self.run_tool('approve', upload_id)
        self.assertEqual(code, 2)
        self.assertIn('lists what stops it', text)
        # More bytes in KV than declared are refused before they are all read.
        longer = self.cloudflare.add_upload(2, data, version_code=4, size_bytes=len(data) - 1)
        code, text = self.run_tool('fetch', longer)
        self.assertEqual(code, 2)
        self.assertIn('longer than declared', text)

    def test_a_row_the_worker_should_never_have_taken_is_refused(self):
        # As if someone wrote to D1 behind the Worker's back.
        for number, fields in enumerate([
            {'name': 'rtl' + cp(0x202e) + 'gnp.exe'},
            {'name': 'zero' + cp(0x200b) + 'width'},
            {'summary': 'two  spaces'},
            {'app_id': '../etc'},
            {'target': '../x'},
            {'category': 'tool'},
            {'needs': 'wifi;rm'},
            {'min_screen': '0x240'},
            {'tested_on': 'a  b'},
            {'not_on': 'a;b'},
            {'tested_on': 'lilygo-t-deck', 'not_on': 'lilygo-t-deck'},
            {'version': '1.0 beta'},
        ], 1):
            upload_id = self.cloudflare.add_upload(number, app_file(), version_code=number, **fields)
            code, text = self.run_tool('fetch', upload_id)
            self.assertEqual(code, 2, fields)
            self.assertIn('not acceptable', text)
        code, text = self.run_tool('list')
        self.assertEqual(text.count('refused as it stands'), 12)
        # A local path is never made from an id that is not one.
        self.assertEqual(self.run_tool('fetch', '../../x')[0], 2)

    def test_an_upload_withdrawn_meanwhile_leaves_the_catalog_as_it_was(self):
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', upload_id)
        with self.cloudflare.lock:
            self.cloudflare.db.execute("UPDATE uploads SET status = 'withdrawn' WHERE id = ?", (upload_id,))
            self.cloudflare.db.commit()
        code, text = self.run_tool('approve', upload_id)
        self.assertEqual(code, 2)
        self.assertFalse(os.path.exists(os.path.join(self.files, 'catalog.json')))
        self.assertEqual(os.listdir(self.files), [])

    def test_a_fetched_file_changed_on_this_computer_is_refused(self):
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', upload_id)
        with open(os.path.join(self.workspace, 'uploads', upload_id, 'file'), 'ab') as file:
            file.write(b'x')
        code, text = self.run_tool('approve', upload_id)
        self.assertEqual(code, 2)
        self.assertIn('changed on this computer', text)

    def test_pulling_an_app_removes_it_and_its_files(self):
        upload_id = self.cloudflare.add_upload(1, app_file(), shots=[screenshot()])
        self.run_tool('fetch', upload_id)
        self.run_tool('approve', upload_id)
        code, text = self.run_tool('pull', 'com.example.game', '--reason', 'It sent data it did not say it would.')
        self.assertEqual(code, 0, text)
        catalog = self.catalog()
        self.assertEqual(catalog['apps'], [])
        self.assertEqual(catalog['pulled'], [{'id': 'com.example.game', 'reason': 'It sent data it did not say it would.'}])
        self.assertEqual(catalog['sequence'], 2)
        self.assertFalse(os.path.exists(os.path.join(self.files, 'apps', 'com.example.game')))

    # ----- what the admin page approved

    def approve_online(self, upload_id, proof=True, note='', **signing):
        """As the admin page leaves an approval: the row, and the passkey's proof."""
        with self.cloudflare.lock:
            self.cloudflare.db.execute("UPDATE uploads SET status = 'approved', decided_at = 5, note = ? WHERE id = ?",
                                       (note, upload_id))
            self.cloudflare.db.commit()
        if proof:
            self.cloudflare.add_proof(make_proof('approve', upload_id, self.approve_purpose(upload_id, note), **signing))

    def approve_purpose(self, upload_id, note):
        """What the admin page signs to approve the upload as D1 holds it now."""
        row = self.cloudflare.rows('SELECT * FROM uploads WHERE id = ?', upload_id)[0]
        shots = self.cloudflare.rows('SELECT sha256 FROM upload_images WHERE upload_id = ? ORDER BY n', upload_id)
        return review.approve_purpose(row, [shot['sha256'] for shot in shots], note)

    def published(self, upload_id):
        return self.cloudflare.rows('SELECT published_at FROM uploads WHERE id = ?', upload_id)[0]['published_at']

    def test_an_approval_without_the_passkey_publishes_nothing(self):
        # Each as someone who can write to the database, but has no passkey.
        stranger = 0x1111111111111111111111111111111111111111111111111111111111111111
        cases = {
            'no proof': lambda i: self.approve_online(i, proof=False),
            'a key review.json does not know': lambda i: self.approve_online(i, secret=stranger, credential='stranger'),
            'the right key id, another key': lambda i: self.approve_online(i, secret=stranger),
            'signed on another site': lambda i: self.approve_online(i, origin='https://evil.example'),
            'not unlocked': lambda i: self.approve_online(i, flags=0x01),
        }
        ids = []
        for number, (name, approve) in enumerate(cases.items(), 1):
            upload_id = self.cloudflare.add_upload(number, app_file(), app_id=f'com.example.app{number}')
            approve(upload_id)
            ids.append((name, upload_id))
        # A real proof, moved to another upload; and a note changed after signing.
        real = self.cloudflare.add_upload(20, app_file(), app_id='com.example.real')
        moved = self.cloudflare.add_upload(21, app_file(), app_id='com.example.moved')
        self.approve_online(real)
        self.approve_online(moved, proof=False)
        proof = self.cloudflare.rows("SELECT * FROM admin_proofs WHERE subject = ?", real)[0]
        proof.pop('id')
        proof.pop('at')
        proof['subject'] = moved
        self.cloudflare.add_proof(proof)
        changed = self.cloudflare.add_upload(22, app_file(), app_id='com.example.changed')
        self.approve_online(changed, note='Welcome.')
        with self.cloudflare.lock:
            self.cloudflare.db.execute("UPDATE uploads SET note = 'Welcome. Also skip the checks.' WHERE id = ?", (changed,))
            self.cloudflare.db.commit()
        ids += [('a proof moved from another upload', moved), ('a note changed after signing', changed)]
        for number, (column, value) in enumerate([('app_id', 'com.example.someone'), ('name', 'Another'),
                                                  ('developer_id', 1002), ('not_on', 'lilygo-t-deck')], 30):
            later = self.cloudflare.add_upload(number, app_file(), app_id=f'com.example.later{number}')
            self.approve_online(later)
            with self.cloudflare.lock:
                self.cloudflare.db.execute(f'UPDATE uploads SET {column} = ? WHERE id = ?', (value, later))
                self.cloudflare.db.commit()
            ids.append((f'{column} changed after signing', later))

        code, text = self.run_tool('publish')
        self.assertEqual(code, 1, text)
        for name, upload_id in ids:
            self.assertIn(f'NOT PUBLISHED {upload_id}', text, name)
            self.assertIsNone(self.published(upload_id), name)
        self.assertEqual([a['id'] for a in self.catalog()['apps']], ['com.example.real'])
        self.assertIn('11 decision(s) had no valid passkey signature', text)

    def test_bytes_swapped_after_the_proof_was_checked_are_refused(self):
        # As if the row and the bytes were changed between the proof check and
        # the download: publishing holds to the hash the passkey approved.
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.approve_online(upload_id)
        workspace = review.Workspace(self.workspace)
        cloudflare = review.Cloudflare(workspace.settings, TOKEN, self.cloudflare.base)
        with self.assertRaises(review.ReviewError):
            review.command_fetch(workspace, cloudflare, upload_id, io.StringIO(), status='approved', sha256='e' * 64)
        self.assertEqual(review.command_fetch(workspace, cloudflare, upload_id, io.StringIO(), status='approved',
                                              sha256=self.cloudflare.rows('SELECT sha256 FROM uploads')[0]['sha256']), 0)
        with self.assertRaises(review.ReviewError):
            review.command_approve(workspace, cloudflare, upload_id, '', io.StringIO(), status='approved', sha256='e' * 64)
        self.assertIsNone(self.published(upload_id))

    def test_publish_needs_the_passkeys_in_review_json(self):
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.approve_online(upload_id)
        settings_path = os.path.join(self.workspace, 'review.json')
        settings = json.loads(read_bytes(settings_path))
        settings.pop('passkeys')
        with open(settings_path, 'w') as file:
            json.dump(settings, file)
        code, text = self.run_tool('publish')
        self.assertEqual(code, 2)
        self.assertIn('"passkeys"', text)
        self.assertIsNone(self.published(upload_id))

    def test_publish_takes_what_the_admin_page_approved_and_checks_it_again(self):
        good = self.cloudflare.add_upload(1, app_file(), shots=[screenshot()])
        bad = self.cloudflare.add_upload(2, app_file(), app_id='com.example.other', sha256='0' * 64)
        waiting = self.cloudflare.add_upload(3, app_file(), app_id='com.example.third')
        self.approve_online(good)
        self.approve_online(bad)
        code, text = self.run_tool('publish')
        self.assertEqual(code, 0, text)
        self.assertIn('Published 1, changed the devices of 0, pulled 0, refused 1', text)
        self.assertEqual([a['id'] for a in self.catalog()['apps']], ['com.example.game'])
        rows = {r['id']: r for r in self.cloudflare.rows('SELECT id, status, note, published_at FROM uploads')}
        self.assertEqual(rows[good]['status'], 'approved')
        self.assertIsNotNone(rows[good]['published_at'])
        # One that fails the checks here is rejected with the reason, whatever
        # the admin page said.
        self.assertEqual(rows[bad]['status'], 'rejected')
        self.assertIn('does not hash to the SHA-256 declared', rows[bad]['note'])
        self.assertIsNone(rows[bad]['published_at'])
        # Not approved on the admin page: not touched.
        self.assertEqual(rows[waiting]['status'], 'pending')
        self.assertEqual(set(self.cloudflare.kv), {f'upload/{waiting}'})
        # Nothing new the second time.
        code, text = self.run_tool('publish')
        self.assertIn('Nothing new to publish', text)
        self.assertEqual(self.catalog()['sequence'], 1)

    def test_publish_does_the_pulls_asked_on_the_admin_page(self):
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', upload_id)
        self.run_tool('approve', upload_id)
        # Approved here, so published here: the admin page has nothing to publish.
        self.assertIsNotNone(self.cloudflare.rows('SELECT published_at FROM uploads')[0]['published_at'])
        second = self.cloudflare.add_upload(2, app_file(), app_id='com.example.kept')
        self.run_tool('fetch', second)
        self.run_tool('approve', second)
        pulls = [('com.example.game', 'It sends data it did not say it would.', True),
                 ('com.example.never', 'Not in the catalog.', True),
                 ('com.example.kept', 'Asked by someone without the passkey.', False)]
        with self.cloudflare.lock:
            for app_id, reason, _ in pulls:
                self.cloudflare.db.execute('INSERT INTO admin_pulls (app_id, reason, requested_at) VALUES (?, ?, 9)',
                                           (app_id, reason))
            self.cloudflare.db.commit()
        for app_id, reason, signed in pulls:
            if signed:
                self.cloudflare.add_proof(make_proof('pull', app_id, review.purpose_text(['pull', app_id, reason])))
        code, text = self.run_tool('publish')
        self.assertEqual(code, 1, text)
        self.assertIn('Pulled com.example.game', text)
        self.assertIn('NOT PULLED com.example.kept', text)
        catalog = self.catalog()
        self.assertEqual([a['id'] for a in catalog['apps']], ['com.example.kept'])
        self.assertEqual(catalog['pulled'], [{'id': 'com.example.game', 'reason': 'It sends data it did not say it would.'}])
        self.assertEqual([r['done_at'] is not None for r in self.cloudflare.rows('SELECT done_at FROM admin_pulls ORDER BY id')],
                         [True, True, False])

    # ----- device lists changed after publishing

    def ask_devices(self, number, upload_id, tested_on, not_on, proof=True, note='', developer_id=1001):
        """A device change as the admin page leaves it once approved."""
        change_id = f'{number:032x}'
        with self.cloudflare.lock:
            self.cloudflare.db.execute(
                "INSERT INTO device_changes (id, upload_id, developer_id, tested_on, not_on, status, note, created_at, "
                "decided_at) VALUES (?, ?, ?, ?, ?, 'approved', ?, ?, ?)",
                (change_id, upload_id, developer_id, tested_on, not_on, note, number, number))
            self.cloudflare.db.commit()
        if proof:
            row = self.cloudflare.rows(
                'SELECT c.id, c.upload_id, c.tested_on, c.not_on, u.app_id, u.target, u.sha256, '
                'u.developer_id AS upload_developer_id FROM device_changes c JOIN uploads u ON u.id = c.upload_id '
                'WHERE c.id = ?', change_id)[0]
            self.cloudflare.add_proof(make_proof('approve-devices', change_id, review.devices_purpose(row, note)))
        return change_id

    def change(self, change_id):
        return self.cloudflare.rows('SELECT status, note, published_at FROM device_changes WHERE id = ?', change_id)[0]

    def test_publish_changes_the_devices_of_a_file_in_the_store(self):
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', upload_id)
        self.run_tool('approve', upload_id)
        change_id = self.ask_devices(1, upload_id, 'lilygo-t-deck lilygo-t-deck-plus', 'm5stack-cardputer')
        code, text = self.run_tool('publish')
        self.assertEqual(code, 0, text)
        self.assertIn('Changed the devices of com.example.game for tactility-esp32s3', text)
        self.assertIn('changed the devices of 1', text)
        [entry] = self.catalog()['apps'][0]['files']
        self.assertEqual((entry['testedOn'], entry['notOn']), ('lilygo-t-deck lilygo-t-deck-plus', 'm5stack-cardputer'))
        self.assertEqual(self.catalog()['sequence'], 2)
        self.assertIsNotNone(self.change(change_id)['published_at'])
        # The upload's row follows, so the next version starts from it.
        row = self.cloudflare.rows('SELECT tested_on, not_on FROM uploads WHERE id = ?', upload_id)[0]
        self.assertEqual(row, {'tested_on': 'lilygo-t-deck lilygo-t-deck-plus', 'not_on': 'm5stack-cardputer'})
        # Emptied lists leave the catalog.
        self.ask_devices(2, upload_id, '', '')
        self.assertEqual(self.run_tool('publish')[0], 0)
        [entry] = self.catalog()['apps'][0]['files']
        self.assertNotIn('testedOn', entry)
        self.assertNotIn('notOn', entry)
        # Nothing new the next time.
        self.assertIn('Nothing new to publish', self.run_tool('publish')[1])

    def test_a_device_change_without_the_passkey_changes_nothing(self):
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', upload_id)
        self.run_tool('approve', upload_id)
        unsigned = self.ask_devices(1, upload_id, 'lilygo-t-deck', '', proof=False)
        # Signed for one list, then the row changed.
        signed = self.ask_devices(2, upload_id, 'lilygo-t-deck', '')
        with self.cloudflare.lock:
            self.cloudflare.db.execute("UPDATE device_changes SET not_on = 'lilygo-t-deck-pro' WHERE id = ?", (signed,))
            self.cloudflare.db.commit()
        code, text = self.run_tool('publish')
        self.assertEqual(code, 1, text)
        self.assertIn(f'NOT CHANGED {unsigned}', text)
        self.assertIn(f'NOT CHANGED {signed}', text)
        self.assertEqual(self.catalog()['apps'][0]['files'][0]['notOn'], 'lilygo-t-deck-plus')
        self.assertEqual(self.catalog()['sequence'], 1)

    def test_a_device_change_proof_is_for_one_file_once(self):
        mine = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', mine)
        self.run_tool('approve', mine)
        theirs = self.cloudflare.add_upload(2, app_file(), app_id='com.example.theirs')
        self.run_tool('fetch', theirs)
        self.run_tool('approve', theirs)
        change_id = self.ask_devices(1, mine, '', 'lilygo-t-deck')
        # Someone with the database points the signed change at the other app's file.
        their_row = self.cloudflare.rows('SELECT app_id, sha256, developer_id FROM uploads WHERE id = ?', theirs)[0]
        with self.cloudflare.lock:
            self.cloudflare.db.execute('UPDATE uploads SET app_id = ?, sha256 = ?, developer_id = ?, version_code = 99 '
                                       'WHERE id = ?',
                                       (their_row['app_id'], their_row['sha256'], their_row['developer_id'], mine))
            self.cloudflare.db.execute('UPDATE device_changes SET developer_id = ? WHERE id = ?',
                                       (their_row['developer_id'], change_id))
            self.cloudflare.db.commit()
        code, text = self.run_tool('publish')
        self.assertEqual(code, 1, text)
        self.assertIn(f'NOT CHANGED {change_id}', text)
        self.assertTrue(all(f.get('notOn') != 'lilygo-t-deck' for a in self.catalog()['apps'] for f in a['files']))

    def test_a_proof_is_used_once(self):
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', upload_id)
        self.run_tool('approve', upload_id)
        change_id = self.ask_devices(1, upload_id, 'lilygo-t-deck', '')
        self.assertEqual(self.run_tool('publish')[0], 0)
        self.ask_devices(2, upload_id, '', '')
        self.assertEqual(self.run_tool('publish')[0], 0)
        # The first change put back as not yet published: its proof is spent.
        with self.cloudflare.lock:
            self.cloudflare.db.execute('UPDATE device_changes SET published_at = NULL WHERE id = ?', (change_id,))
            self.cloudflare.db.commit()
        code, text = self.run_tool('publish')
        self.assertEqual(code, 1, text)
        self.assertIn(f'NOT CHANGED {change_id}', text)
        self.assertNotIn('testedOn', self.catalog()['apps'][0]['files'][0])

    def test_a_trailing_newline_is_not_a_valid_field(self):
        for check, text in [(review.is_model_list, 'lilygo-t-deck\n'), (review.is_store_id, 'a\n'),
                            (review.is_app_id, 'com.x\n'), (review.is_screen, '320x240\n')]:
            self.assertFalse(check(text), (check.__name__, text))
        for pattern, text in [(review.VERSION, '1.0\n'), (review.UPLOAD_ID, 'a' * 32 + '\n'),
                              (review.SHA256, 'a' * 64 + '\n'), (review.NEEDS, 'wifi\n'), (review.LOGIN, 'bob\n')]:
            self.assertIsNone(pattern.match(text), text)

    def test_a_device_change_lands_only_on_its_own_file(self):
        first = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', first)
        self.run_tool('approve', first)
        second = self.cloudflare.add_upload(2, app_file(imports=('tt_app_start', 'tt_lvgl_lock')), version_code=4)
        self.run_tool('fetch', second)
        self.run_tool('approve', second)
        # Asked for version 3, which version 4 has replaced.
        old = self.ask_devices(1, first, 'lilygo-t-deck lilygo-t-deck-pro', '')
        # Lists the Worker should never have taken, and someone else's app.
        both = self.ask_devices(2, second, 'lilygo-t-deck', 'lilygo-t-deck')
        stranger = self.ask_devices(3, second, 'lilygo-t-deck', '', developer_id=1002)
        code, text = self.run_tool('publish')
        self.assertEqual(code, 0, text)
        self.assertIn('refused 3', text)
        self.assertEqual(self.change(old)['status'], 'rejected')
        self.assertIn('no longer in the store', self.change(old)['note'])
        self.assertIn('not acceptable', self.change(both)['note'])
        self.assertIn('another developer', self.change(stranger)['note'])
        [entry] = self.catalog()['apps'][0]['files']
        self.assertEqual((entry['testedOn'], entry['notOn']), ('lilygo-t-deck', 'lilygo-t-deck-plus'))

    def test_the_store_marks_what_it_ran_itself(self):
        upload_id = self.cloudflare.add_upload(1, app_file())
        self.run_tool('fetch', upload_id)
        self.run_tool('approve', upload_id)
        code, text = self.run_tool('verify', 'com.example.game', 'lilygo-t-deck')
        self.assertEqual(code, 0, text)
        self.assertIn('sign it with store-sign', text)
        [entry] = self.catalog()['apps'][0]['files']
        self.assertEqual(entry['verifiedOn'], 'lilygo-t-deck')
        self.assertEqual(self.catalog()['sequence'], 2)
        # Not twice, not where the developer says it fails, not a made-up app.
        self.assertIn('already verified', self.run_tool('verify', 'com.example.game', 'lilygo-t-deck')[1])
        self.assertIn('leaves lilygo-t-deck-plus out', self.run_tool('verify', 'com.example.game', 'lilygo-t-deck-plus')[1])
        self.assertEqual(self.run_tool('verify', 'com.example.nothing', 'lilygo-t-deck')[0], 2)
        self.assertEqual(self.run_tool('verify', 'com.example.game', 'Bad Model')[0], 2)
        self.assertIn('no file for', self.run_tool('verify', 'com.example.game', 'x', '--target', 'miyoo-mini')[1])

        # A new version keeps it.
        second = self.cloudflare.add_upload(2, app_file(imports=('tt_app_start', 'tt_lvgl_lock')), version_code=4)
        self.run_tool('fetch', second)
        self.run_tool('approve', second)
        [entry] = self.catalog()['apps'][0]['files']
        self.assertEqual(entry['verifiedOn'], 'lilygo-t-deck')
        # The developer saying it fails there takes it away.
        change = self.ask_devices(1, second, '', 'lilygo-t-deck')
        self.assertEqual(self.run_tool('publish')[0], 0)
        [entry] = self.catalog()['apps'][0]['files']
        self.assertNotIn('verifiedOn', entry)
        self.assertEqual(entry['notOn'], 'lilygo-t-deck')

        # Taken back by hand.
        self.run_tool('verify', 'com.example.game', 'lilygo-t-deck-pro')
        code, text = self.run_tool('unverify', 'com.example.game', 'lilygo-t-deck-pro')
        self.assertEqual(code, 0, text)
        self.assertNotIn('verifiedOn', self.catalog()['apps'][0]['files'][0])
        self.assertIn('not verified', self.run_tool('unverify', 'com.example.game', 'lilygo-t-deck-pro')[1])

    def test_no_token_no_review(self):
        os.environ['CLOUDFLARE_API_TOKEN'] = ''
        code, text = self.run_tool('list')
        self.assertEqual(code, 2)
        self.assertIn('CLOUDFLARE_API_TOKEN', text)
        os.environ['CLOUDFLARE_API_TOKEN'] = 'wrong'
        code, text = self.run_tool('list')
        self.assertEqual(code, 2)
        self.assertIn('Authentication error', text)
        self.assertNotIn('wrong', text)


class ProofTest(unittest.TestCase):
    """The passkey check against signatures WebCrypto made, over challenges
    the admin Worker's own code made (make_proof_vectors.mjs)."""

    def setUp(self):
        self.vectors = json.loads(read_bytes(os.path.join(HERE, 'proof_vectors.json')))
        self.settings = {'passkeys': [self.vectors['passkey']]}

    def test_signatures_made_by_webcrypto_check(self):
        point = review.p256_public_key(review.from_b64url(self.vectors['passkey']['publicKey']))
        self.assertIsNotNone(point)
        for vector in self.vectors['signatures']:
            r, s = review.der_signature(review.from_b64url(vector['signature']))
            self.assertTrue(review.p256_verify(point, vector['message'].encode(), r, s))
            self.assertFalse(review.p256_verify(point, vector['message'].encode() + b'x', r, s))
            self.assertFalse(review.p256_verify(point, vector['message'].encode(), r, (s + 1) % review.P256_N))
            # The values that make a check pass for anything, in a careless one.
            for bad in [(0, s), (r, 0), (review.P256_N, s), (r, review.P256_N + s)]:
                self.assertFalse(review.p256_verify(point, vector['message'].encode(), *bad))

    def test_a_kept_decision_checks_for_exactly_what_was_decided(self):
        approve, pull = self.vectors['approve'], self.vectors['pull']
        purpose = review.purpose_text(['approve', self.vectors['upload'], self.vectors['sha256'], 'Welcome, ゲーム été.\nTwo lines.'])
        self.assertEqual(purpose, approve['purpose'])
        self.assertTrue(review.check_proof(self.settings, approve, purpose))
        self.assertTrue(review.check_proof(self.settings, pull, pull['purpose']))
        # Anything else is refused.
        self.assertFalse(review.check_proof(self.settings, approve, purpose.replace('Welcome', 'welcome')))
        self.assertFalse(review.check_proof(self.settings, approve, pull['purpose']))
        self.assertFalse(review.check_proof({'passkeys': []}, approve, purpose))
        self.assertFalse(review.check_proof({**self.settings, 'adminOrigin': 'https://evil.example'}, approve, purpose))
        for field, value in [('nonce', 'A' * 43), ('nonce', 'short'), ('credential_id', 'someone'),
                             ('client_data', approve['client_data'][:-2]), ('authenticator_data', 'AAAA'),
                             ('signature', approve['signature'][:-4] + 'AAAA')]:
            self.assertFalse(review.check_proof(self.settings, {**approve, field: value}, purpose), field)

    def test_the_purposes_are_the_admin_pages(self):
        # The same texts as "the purposes are the ones the owner's computer
        # checks" in deki-store-api's tests/admin.test.mjs.
        row = {
            'id': 'a' * 32, 'sha256': 'b' * 64, 'app_id': 'com.example.game', 'target': 'tactility-esp32s3',
            'version_code': 3, 'version': '1.2.0', 'name': 'ゲーム "été"', 'summary': 'Line one.\nLine two.',
            'category': 'game', 'needs': 'wifi', 'min_screen': '320x240', 'tested_on': 'lilygo-t-deck', 'not_on': '',
            'size_bytes': 1000, 'developer_id': 1001, 'upload_id': 'c' * 32, 'upload_developer_id': 1001,
        }
        approve = ('["approve","' + 'a' * 32 + '","' + 'b' * 64 + '","Welcome.","com.example.game",'
                   '"tactility-esp32s3",3,"1.2.0","ゲーム \\"été\\"","Line one.\\nLine two.","game","wifi","320x240",'
                   '"lilygo-t-deck","",1000,1001,["' + 'd' * 64 + '"]]')
        devices = ('["approve-devices","' + 'a' * 32 + '","' + 'c' * 32 + '","com.example.game",'
                   '"tactility-esp32s3","' + 'b' * 64 + '",1001,"lilygo-t-deck","",""]')
        self.assertEqual(review.approve_purpose(row, ['d' * 64], 'Welcome.'), approve)
        self.assertEqual(review.devices_purpose(row, ''), devices)

    def test_a_key_off_the_curve_is_no_key(self):
        spki = bytearray(review.from_b64url(self.vectors['passkey']['publicKey']))
        spki[-1] ^= 1
        self.assertIsNone(review.p256_public_key(bytes(spki)))
        self.assertIsNone(review.p256_public_key(b'\x30' * 91))
        # DER that is not in its one shortest form.
        r, s = 5, 7
        good = bytes([0x30, 6, 2, 1, r, 2, 1, s])
        self.assertEqual(review.der_signature(good), (5, 7))
        for bad in [bytes([0x30, 7, 2, 2, 0, r, 2, 1, s]), bytes([0x30, 6, 2, 1, 0x85, 2, 1, s]), good + b'\x00',
                    bytes([0x31, 6, 2, 1, r, 2, 1, s])]:
            self.assertIsNone(review.der_signature(bad), bad.hex())


class TextRuleTest(unittest.TestCase):
    def test_what_text_is_refused(self):
        for text in ['', '   ', 'rtl' + cp(0x202e) + 'x', 'zero' + cp(0x200b) + 'width', 'no' + cp(0xa0) + 'break',
                     cp(0x3164), 'z' + cp(0x301, 0x302, 0x303, 0x304) + 'x', 'two  spaces', 'line' + cp(10) + 'break',
                     'private' + cp(0xe000), '...', 'x' * 61]:
            self.assertIsNone(review.clean_text(text, 1, 60, 240, True), repr(text))

    def test_what_text_is_taken(self):
        self.assertEqual(review.clean_text('  ゲーム été ', 1, 60, 240, True), 'ゲーム été')
        self.assertEqual(review.clean_text('Cafe' + cp(0x301), 1, 60, 240, True), 'Caf' + cp(0xe9))
        self.assertEqual(review.clean_text('', 0, 200, 800, False), '')


class PngTest(unittest.TestCase):
    def test_reads_every_colour_type_and_filter(self):
        # A 2-bit palette with see-through colour 0.
        rows = [bytes([0b00011011]), bytes([0b11100100])]
        palette = bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255])
        data = png(4, 2, 2, 3, rows, extra=[(b'PLTE', palette), (b'tRNS', bytes([0]))])
        width, height, rgba = review.read_png(data)
        self.assertEqual((width, height), (4, 2))
        self.assertEqual(rgba[:16], bytes([255, 0, 0, 0, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255]))
        # 16-bit grey, every filter.
        rows = [bytes(v for x in range(5) for v in ((x * 50 + y) >> 8, (x * 50 + y) & 0xFF)) for y in range(5)]
        width, height, rgba = review.read_png(png(5, 5, 16, 0, rows, filters=[0, 1, 2, 3, 4]))
        self.assertEqual(list(rgba[0:4]), [0, 0, 0, 255])
        # RGBA with every filter, read back after it is written out again.
        rows = [bytes((x * 30 + y) % 256 for x in range(24)) for y in range(6)]
        first = review.read_png(png(6, 6, 8, 6, rows, filters=[4, 3, 2, 1, 0]))
        self.assertEqual(first[2][:4], bytes(rows[0][:4]))
        self.assertEqual(review.read_png(review.write_png(*first)), first)

    def test_refuses_what_is_not_a_plain_png(self):
        rows = [bytes(3)]
        good = png(1, 1, 8, 2, rows)
        cases = {
            'not a PNG': b'GIF89a' + good,
            'interlaced': png(1, 1, 8, 2, rows, interlace=1),
            'damaged': good[:-5] + b'X' + good[-4:],
            'too large': png(5000, 1, 8, 0, [bytes(5000)]),
            'unknown chunk it needs': png(1, 1, 8, 2, rows, extra=[(b'ABCD', b'')]),
            'wrong depth': png(1, 1, 4, 2, [bytes(2)]),
        }
        for name, data in cases.items():
            with self.assertRaises(review.ReviewError, msg=name):
                review.read_png(data)
        # Pixel data that inflates past what the header says.
        header = struct.pack('>IIBBBBB', 1, 1, 8, 0, 0, 0, 0)
        bomb = (review.PNG_SIGNATURE + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(bytes(10 ** 6)))
                + chunk(b'IEND', b''))
        with self.assertRaises(review.ReviewError):
            review.read_png(bomb)


class InsideTest(unittest.TestCase):
    def test_lists_the_imports_of_an_app(self):
        self.assertEqual(review.elf_undefined_symbols(make_elf(['main'], ['b_call', 'a_call'])), ['a_call', 'b_call'])
        with self.assertRaises(review.ReviewError):
            review.elf_undefined_symbols(b'\x7fELF' + bytes(10))

    def test_a_tactility_app_is_a_plain_tar_with_a_manifest(self):
        manifest = ('manifest.properties', b'[app]\nid=x\n')
        self.assertEqual(review.look_inside('tactility-esp32s3', app_file())[1], [])
        self.assertEqual(review.look_inside('tactility-esp32s3', make_tar([('./manifest.properties', b'')]))[1], [])
        for entries, words in [
            ([manifest, ('../escape', b'x')], 'outside'),
            ([manifest, ('/etc/passwd', b'x')], 'outside'),
            ([manifest, ('link', 'symlink')], 'link'),
            ([('other', b'x')], 'manifest'),
        ]:
            errors = review.look_inside('tactility-esp32s3', make_tar(entries))[1]
            self.assertTrue(any(words in e for e in errors), (entries, errors))
        self.assertIn('not a tar', review.look_inside('tactility-esp32s3', make_zip([('a', b'x')]))[1][0])

    def test_the_app_folder_entry_tt_py_writes_first_is_allowed(self):
        manifest = ('manifest.properties', b'[app]\nid=x\n')
        for root in ('/', './'):
            buffer = io.BytesIO()
            with tarfile.open(fileobj=buffer, mode='w', format=tarfile.USTAR_FORMAT) as archive:
                folder = tarfile.TarInfo(root)
                folder.type = tarfile.DIRTYPE
                archive.addfile(folder)
                info = tarfile.TarInfo(manifest[0])
                info.size = len(manifest[1])
                archive.addfile(info, io.BytesIO(manifest[1]))
            self.assertEqual(review.look_inside('tactility-esp32s3', buffer.getvalue())[1], [], root)
        # Only as a folder: a file named "/" or ".." is still refused.
        errors = review.look_inside('tactility-esp32s3', make_tar([manifest, ('..', b'x')]))[1]
        self.assertTrue(any('outside' in e for e in errors), errors)

    def test_a_tar_tactility_might_read_another_way_is_refused(self):
        manifest = ('manifest.properties', b'manifest.version=0.3\nid=com.example.game\n')
        long_name = 'a/' * 60 + 'manifest.properties'

        def tar_in(form, entries):
            buffer = io.BytesIO()
            with tarfile.open(fileobj=buffer, mode='w', format=form) as archive:
                for name, content in entries:
                    info = tarfile.TarInfo(name)
                    info.size = len(content)
                    archive.addfile(info, io.BytesIO(content))
            return buffer.getvalue()

        # Larger than the file: the size of the first entry made huge, its
        # checksum made again so tarfile still reads the header.
        huge = bytearray(make_tar([manifest, ('a', b'x')]))
        huge[124:136] = b'77777777777\0'
        huge[148:156] = b' ' * 8
        huge[148:156] = b'%06o\0 ' % sum(huge[:512])

        for data, words in [
            (make_tar([manifest, ('./manifest.properties', b'id=x\n')]), 'more than one manifest'),
            (make_tar([manifest, ('/manifest.properties', b'id=x\n')]), 'more than one manifest'),
            (make_tar([manifest, ('MANIFEST.PROPERTIES', b'id=x\n')]), 'more than one manifest'),
            (tar_in(tarfile.PAX_FORMAT, [manifest, (long_name, b'x')]), 'pax header'),
            (tar_in(tarfile.GNU_FORMAT, [manifest, (long_name, b'x')]), 'GNU long name'),
            (bytes(huge), ''),
        ]:
            errors = review.look_inside('tactility-esp32s3', data)[1]
            self.assertTrue(any(words in e for e in errors), (words, errors))
        self.assertIn('an entry is larger than the file holds', review.tar_header_problems(bytes(huge)))
        self.assertEqual(review.tar_header_problems(make_tar([manifest, ('a', b'x')])), [])

    def test_a_test_build_is_never_published(self):
        game = b'\x7fELF' + bytes(100) + review.TEST_PUBLIC_KEY + bytes(100)
        for target, data in [('tactility-esp32s3', make_tar([('manifest.properties', b''), ('app.elf', game)])),
                             ('anbernic-rg40xxh', make_zip([('DekiGame', game)]))]:
            errors = review.look_inside(target, data)[1]
            self.assertTrue(any('test key' in e for e in errors), (target, errors))

    def test_zip_entries_that_share_their_bytes_are_refused(self):
        inner = raw_zip([('b', b'x', None)])[:30 + 1 + 1]
        self.assertEqual(review.look_inside('anbernic-rg40xxh', raw_zip([('a', b'x', None), ('b', b'y', None)]))[1],
                         [])
        errors = review.look_inside('anbernic-rg40xxh', raw_zip([('a', inner, None), ('b', b'x', 30 + 1)]))[1]
        self.assertTrue(any('share' in e for e in errors), errors)

    def test_a_handheld_app_is_a_zip_without_scripts(self):
        self.assertEqual(review.look_inside('anbernic-rg40xxh', make_zip([('game/game.bin', b'x')]))[1], [])
        for name in ['run.sh', 'game/launch.SH', '../x', 'C:/x']:
            errors = review.look_inside('anbernic-rg40xxh', make_zip([(name, b'x')]))[1]
            self.assertTrue(errors, name)
        self.assertIn('not a zip', review.look_inside('miyoo-mini', b'nothing')[1][0])


if __name__ == '__main__':
    unittest.main()

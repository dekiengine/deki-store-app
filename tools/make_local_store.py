"""Makes a store on this computer to try the store app against: a signed
catalog, app zips and pictures in a folder, laid out as store.dekiengine.com
is. It is signed with the throwaway test key (its seed is 7 and then zeros,
known to anyone), so only a store app built with DEKI_STORE_TEST_KEYS takes
it; a release never does.

    python make_local_store.py <folder> [--sequence N] [--farm-zip <file>] [--farm-version 2]
                               [--placeholders] [--pull] [--long-names]
    python -m http.server 8000 --directory <folder>/files

Each run makes the catalog again with the next sequence (or --sequence).
The apps, for an Anbernic RG40XX H:

- Tiny Farm, a game, version 1 (or 2 with --farm-version 2, an update)
- Left Out, which its developer leaves out for the RG40XX H: not shown there
- Radio Chat, which needs LoRa, which the RG40XX H does not have: not shown

`--farm-zip <file>` puts a real Tiny Farm zip (from an Anbernic build) in
place of the made-up one, to install a game that runs.

`--placeholders` adds apps that install but do not run (their game is a
made-up file), to try installing, updating and removing several apps: Meadow
Run, Home Panel, Widgets, Notes, and Old Game, pulled from the store with
--pull and so removed from devices.

`--pictures <folder>` takes each app's picture from <folder>/<app id>.png
when there is one; the others get a plain gradient.

`--tactility-app <file>` adds a Tactility app (a .app from a Tactility
build) for the T-Deck, under the id and name in its manifest. When that id is
one of the apps above (com.example.tinyfarm for Tiny Farm), its file joins
that app's, so the same app installs on both.

`--long-names` adds three apps whose names are long, to try the layout: one
that takes two lines, one too long for two, and one word wider than a line.
They do not run either, and say so.
"""
import argparse
import hashlib
import json
import os
import struct
import tarfile
import subprocess
import sys
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TARGET = 'anbernic-rg40xxh'
TACTILITY_TARGET = 'tactility-esp32s3'
TEST_SEED_HEX = '07' + '00' * 31


def png(width, height, top, bottom):
    """A PNG of a vertical gradient from `top` to `bottom` (RGB tuples)."""
    rows = bytearray()
    for y in range(height):
        t = y / max(1, height - 1)
        colour = bytes(int(a + (b - a) * t) for a, b in zip(top, bottom))
        rows.append(0)
        rows += colour * width

    def chunk(kind, data):
        body = kind + data
        return struct.pack('>I', len(data)) + body + struct.pack('>I', zlib.crc32(body) & 0xFFFFFFFF)

    header = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', zlib.compress(bytes(rows), 9)) +
            chunk(b'IEND', b''))


def app_zip(path, app_id, name, version, version_code, needs=()):
    """A stored zip as the Anbernic builder makes it, with a made-up game."""
    description = {'format': 1, 'id': app_id, 'name': name, 'version': version, 'versionCode': version_code,
                   'target': TARGET, 'system': {'name': 'anbernic'}, 'needs': list(needs), 'minScreen': '640x480'}
    files = [
        ('deki-app.json', json.dumps(description, indent=2).encode() + b'\n', 0o100644),
        ('DekiGame', b'\x7fELF made up for trying the store; it does not run\n', 0o100755),
        ('icon.png', png(240, 180, (40, 120, 200), (10, 30, 60)), 0o100644),
        ('flash/project_data.bin', f'{app_id} {version}'.encode(), 0o100644),
    ]
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_STORED) as z:
        for entry_name, data, mode in files:
            info = zipfile.ZipInfo(entry_name, date_time=(1980, 1, 1, 0, 0, 0))
            info.create_system = 3
            info.external_attr = mode << 16
            z.writestr(info, data)


def tactility_manifest(path):
    """The manifest.properties at the root of a Tactility .app (a tar)."""
    with tarfile.open(path) as tar:
        for member in tar.getmembers():
            if member.name.lstrip('./') == 'manifest.properties' and member.isfile():
                text = tar.extractfile(member).read().decode('utf-8')
                return dict(line.split('=', 1) for line in text.splitlines() if '=' in line)
    raise SystemExit(f'{path}: no manifest.properties at its root')


def tactility_app(files_root, source, colour, known_ids):
    """A catalog entry for a Tactility app, its file copied into the store.
    An app already in `known_ids` keeps its picture."""
    manifest = tactility_manifest(source)
    app_id = manifest['id']
    code = int(manifest.get('version.code', '1'))
    folder = os.path.join(files_root, 'apps', app_id, str(code))
    os.makedirs(folder, exist_ok=True)
    rel = f'apps/{app_id}/{code}/{TACTILITY_TARGET}.app'
    with open(source, 'rb') as src, open(os.path.join(files_root, rel), 'wb') as dst:
        dst.write(src.read())
    if app_id not in known_ids:
        with open(os.path.join(folder, 'shot-1.png'), 'wb') as f:
            f.write(png(320, 240, colour[0], colour[1]))
    size, sha = describe(files_root, rel)
    shot = f'apps/{app_id}/{code}/shot-1.png'
    shot_size, shot_sha = describe(files_root, shot)
    return {
        'id': app_id, 'name': manifest.get('app.0.name', app_id), 'developer': 'Deki test',
        'summary': 'A Tactility app built with Deki.', 'version': manifest.get('version.name', '1.0.0'),
        'versionCode': code, 'category': 'app',
        'screenshots': [{'path': shot, 'width': 320, 'height': 240, 'sizeBytes': shot_size, 'sha256': shot_sha}],
        'files': [{'target': TACTILITY_TARGET, 'path': rel, 'sizeBytes': size, 'sha256': sha, 'minScreen': '320x240'}],
    }


def describe(files_root, path):
    with open(os.path.join(files_root, path), 'rb') as f:
        data = f.read()
    return len(data), hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder')
    parser.add_argument('--sequence', type=int)
    parser.add_argument('--farm-version', type=int, default=1, choices=(1, 2))
    parser.add_argument('--farm-zip')
    parser.add_argument('--pull', action='store_true')
    parser.add_argument('--signer', default=os.path.join(HERE, 'build', 'store-sign'))
    parser.add_argument('--pictures', help='a folder of <app id>.png pictures to use instead of plain gradients')
    parser.add_argument('--long-names', action='store_true', help='add apps with long names, to see them cut')
    parser.add_argument('--placeholders', action='store_true', help='add apps that install but do not run')
    parser.add_argument('--tactility-app', help='a .app from a Tactility build, for the T-Deck')
    args = parser.parse_args()

    root = os.path.abspath(args.folder)
    files_root = os.path.join(root, 'files')
    os.makedirs(files_root, exist_ok=True)

    apps = [
        ('com.example.tinyfarm', 'Tiny Farm', 'game', 'Grow a farm, sell at the barn.', args.farm_version, (), ''),
        ('com.example.leftout', 'Left Out', 'game', 'Its developer leaves the RG40XX H out.', 1, (), TARGET),
        ('com.example.radiochat', 'Radio Chat', 'app', 'Talks over LoRa.', 1, ('lora',), ''),
    ]
    if args.placeholders:
        apps += [
            ('com.example.meadowrun', 'Meadow Run', 'game', 'A placeholder: installs, does not run.', 1, (), ''),
            ('com.example.homepanel', 'Home Panel', 'app', 'A placeholder: installs, does not run.', 1, (), ''),
            ('com.example.widgets', 'Widgets', 'app', 'A placeholder: installs, does not run.', 1, (), ''),
            ('com.example.notes', 'Notes', 'app', 'A placeholder: installs, does not run.', 1, (), ''),
        ]
        if not args.pull:
            apps.append(('com.example.oldgame', 'Old Game', 'game', 'Pulled with --pull.', 1, (), ''))
    if args.long_names:
        apps += [
            ('com.example.longwords', 'The Long Road to the Little Farm Over the Hills', 'game',
             'A name too long for two lines. A layout test; it does not run.', 1, (), ''),
            ('com.example.twolines', 'Pixel Kingdom Builder', 'game',
             'A name that takes two lines. A layout test; it does not run.', 1, (), ''),
            ('com.example.oneword', 'Supercalifragilisticexpialidocious', 'app',
             'One word wider than the line. A layout test; it does not run.', 1, (), ''),
        ]

    colours = [((200, 140, 40), (60, 30, 10)), ((60, 160, 90), (10, 40, 20)), ((150, 60, 160), (30, 10, 40)),
               ((60, 60, 160), (10, 10, 40)), ((160, 60, 60), (40, 10, 10))]
    catalog_apps = []
    for i, (app_id, name, category, summary, code, needs, not_on) in enumerate(apps):
        folder = os.path.join(files_root, 'apps', app_id, str(code))
        os.makedirs(folder, exist_ok=True)
        zip_path = os.path.join(folder, f'{TARGET}.zip')
        if app_id == 'com.example.tinyfarm' and args.farm_zip:
            with open(args.farm_zip, 'rb') as src, open(zip_path, 'wb') as dst:
                dst.write(src.read())
        else:
            app_zip(zip_path, app_id, name, f'1.{code}', code, needs)
        picture = os.path.join(args.pictures, f'{app_id}.png') if args.pictures else ''
        if os.path.exists(picture):
            with open(picture, 'rb') as f:
                data = f.read()
            # The size from the PNG's header: width and height after the signature and IHDR.
            width, height = struct.unpack('>II', data[16:24])
        else:
            top, bottom = colours[i % len(colours)]
            data = png(640, 480, top, bottom)
            width, height = 640, 480
        with open(os.path.join(folder, 'shot-1.png'), 'wb') as f:
            f.write(data)
        rel = f'apps/{app_id}/{code}/{TARGET}.zip'
        size, sha = describe(files_root, rel)
        shot = f'apps/{app_id}/{code}/shot-1.png'
        shot_size, shot_sha = describe(files_root, shot)
        entry = {'target': TARGET, 'path': rel, 'sizeBytes': size, 'sha256': sha, 'minScreen': '640x480'}
        if needs:
            entry['needs'] = ' '.join(needs)
        if not_on:
            entry['notOn'] = not_on
        catalog_apps.append({
            'id': app_id, 'name': name, 'developer': 'Deki test', 'summary': summary, 'version': f'1.{code}',
            'versionCode': code, 'category': category,
            'screenshots': [{'path': shot, 'width': width, 'height': height,'sizeBytes': shot_size, 'sha256': shot_sha}],
            'files': [entry],
        })

    if args.tactility_app:
        app = tactility_app(files_root, args.tactility_app, colours[len(catalog_apps) % len(colours)],
                            {a['id'] for a in catalog_apps})
        # The same app built for Tactility: its file joins the app's other one.
        same = next((a for a in catalog_apps if a['id'] == app['id']), None)
        if same:
            if same['versionCode'] != app['versionCode']:
                raise SystemExit(f"{args.tactility_app}: version {app['versionCode']}, the store has "
                                 f"{same['versionCode']} for {app['id']}")
            same['files'].append(app['files'][0])
        else:
            catalog_apps.append(app)

    catalog_path = os.path.join(files_root, 'catalog.json')
    previous = 0
    if os.path.exists(catalog_path):
        with open(catalog_path, encoding='utf-8') as f:
            previous = json.load(f).get('sequence', 0)
    catalog = {'format': 1, 'sequence': args.sequence or previous + 1, 'apps': catalog_apps}
    if args.pull:
        catalog['pulled'] = [{'id': 'com.example.oldgame', 'reason': 'It was only there to try pulling.'}]
    with open(catalog_path, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(catalog, f, indent=2)
        f.write('\n')

    # The test key as a plain key file, which store-sign reads.
    key_path = os.path.join(root, 'test.key')
    with open(key_path, 'w', encoding='ascii', newline='\n') as f:
        f.write(f'deki-store-key 1\nplain\n{TEST_SEED_HEX}\n')
    # The key the folder is checked against (deki-store-files' check.mjs).
    with open(os.path.join(root, 'keys.json'), 'w', encoding='ascii', newline='\n') as f:
        f.write('{"keys":["a2fa2f4a355ba2e907a53009e9e37caddf7ac7e66a08ba07631f553072b3f24c"]}\n')
    # A local store has no published copy to go up from: each run signs as a
    # first catalog.
    result = subprocess.run([os.path.abspath(args.signer), 'sign', '--catalog', catalog_path, '--key', key_path, '--first'],
                            capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f'signing failed: {result.stderr.strip()}')
    print(f"{catalog_path}: sequence {catalog['sequence']}, {len(catalog_apps)} apps, signed with the test key")
    print(f'Serve it: python -m http.server 8000 --directory "{files_root}"')


if __name__ == '__main__':
    main()

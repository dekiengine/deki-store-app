"""Tests of publish_store.py: the whole publish, against git repositories in a
temporary folder (each with a bare one standing in for GitHub), a stand-in
for store-sign, and the real store-sign when it is built (tools/build).

    python -m unittest test_publish_store
"""

import io
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import textwrap
import unittest
from unittest import mock

import publish_store as publish
import store_review as review

FAKE_KEY = 'ab' * 32
SECRET_MARKER = 'THIS-IS-THE-SECRET-SEED'

# A stand-in for store-sign: it signs by writing a marker, says yes to
# verify unless FAKE_STORE_SIGN_REFUSE is set, and logs each call.
FAKE_STORE_SIGN = textwrap.dedent('''
    import json, os, sys
    args = sys.argv[1:]
    with open(os.environ['FAKE_STORE_SIGN_LOG'], 'a') as log:
        log.write(' '.join(a for a in args if not a.endswith('.key')) + '\\n')
    def value(name):
        return args[args.index(name) + 1]
    if args[0] == 'public-key':
        print(json.dumps({'public_key': os.environ['FAKE_STORE_SIGN_KEY']}))
    elif args[0] == 'sign':
        with open(value('--catalog') + '.sig', 'w') as out:
            out.write('signed')
        print(json.dumps({'sequence': 1}))
    elif args[0] == 'verify':
        refuse = os.environ.get('FAKE_STORE_SIGN_REFUSE')
        print(json.dumps({'accepted': not refuse, 'result': 'bad-signature' if refuse else 'ok'}))
''')


def remove_folder(folder):
    """Deletes a test's folder; git leaves read-only files in it."""
    def writable(function, path, *_):
        os.chmod(path, stat.S_IWRITE)
        function(path)
    if sys.version_info >= (3, 12):
        shutil.rmtree(folder, onexc=writable)
    else:
        shutil.rmtree(folder, onerror=writable)


def run_git(repo, *args):
    return subprocess.run(['git', '-C', repo, *args], check=True, capture_output=True).stdout.decode().strip()


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as file:
        file.write(data if isinstance(data, bytes) else data.encode('utf-8'))


def make_repo(folder, name, files):
    """A clone of a new bare repository, with `files` committed and pushed."""
    bare = os.path.join(folder, name + '.git')
    clone = os.path.join(folder, name)
    subprocess.run(['git', 'init', '--quiet', '--bare', bare], check=True)
    subprocess.run(['git', 'clone', '--quiet', bare, clone], check=True, capture_output=True)
    for relative, data in files.items():
        write(os.path.join(clone, *relative.split('/')), data)
    run_git(clone, 'add', '-A')
    run_git(clone, 'commit', '--quiet', '-m', 'Start')
    run_git(clone, 'push', '--quiet', '-u', 'origin', 'HEAD')
    return clone, bare


class PublishStoreTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        for key, value in (('GIT_AUTHOR_NAME', 'Test'), ('GIT_AUTHOR_EMAIL', 'test@example.com'),
                           ('GIT_COMMITTER_NAME', 'Test'), ('GIT_COMMITTER_EMAIL', 'test@example.com')):
            os.environ[key] = value

    def setUp(self):
        self.folder = tempfile.mkdtemp(prefix='deki-publish-')
        self.addCleanup(remove_folder, self.folder)
        self.trusted = [FAKE_KEY]
        self.store, self.store_bare = make_repo(self.folder, 'deki-store-files', {
            'keys.json': json.dumps({'keys': self.trusted}),
            'files/_headers': '/*\n',
        })
        self.workspace_folder = os.path.join(self.folder, 'review')
        write(os.path.join(self.workspace_folder, 'review.json'),
              json.dumps({'filesFolder': os.path.join(self.store, 'files')}))
        self.workspace = review.Workspace(self.workspace_folder)
        self.key = os.path.join(self.folder, 'daily.key')
        write(self.key, SECRET_MARKER)
        fake = os.path.join(self.folder, 'fake_store_sign.py')
        write(fake, FAKE_STORE_SIGN)
        self.sign_command = [sys.executable, fake]
        self.log = os.path.join(self.folder, 'store-sign.log')
        os.environ['FAKE_STORE_SIGN_LOG'] = self.log
        os.environ['FAKE_STORE_SIGN_KEY'] = FAKE_KEY
        os.environ.pop('FAKE_STORE_SIGN_REFUSE', None)
        self.publish_calls = 0
        self.version = 0
        self.builds = []
        self.hook_set = True

    def approve_app(self, out):
        """What store_review's publish does for one approved app: the file in
        the files folder, the app in the catalog."""
        self.publish_calls += 1
        self.version += 1
        data = b'app bytes %d' % self.version
        path = f'apps/com.example.game/{self.version}/tactility-esp32s3.app'
        write(os.path.join(self.workspace.files, *path.split('/')), data)
        catalog = self.workspace.catalog()
        catalog['apps'] = [{'id': 'com.example.game', 'name': 'Game', 'developer': 'someone',
                            'summary': 'A game.', 'version': f'1.{self.version}', 'versionCode': self.version,
                            'category': 'game', 'priceCents': 0, 'files': [{
                                'target': 'tactility-esp32s3', 'path': path, 'sizeBytes': len(data),
                                'sha256': review.hashlib.sha256(data).hexdigest(), 'download': 'public'}],
                            'screenshots': []}]
        old = f'apps/com.example.game/{self.version - 1}'
        shutil.rmtree(os.path.join(self.workspace.files, *old.split('/')), ignore_errors=True)
        self.workspace.save_catalog(catalog)
        out.write('Published 1.\n')
        return 0

    def run_publish(self, answers=('y',), run_publish=None, sign_command=None, trusted=None, live=None):
        answers = list(answers)
        asked = []

        def ask(question):
            asked.append(question.strip())
            return answers.pop(0) == 'y'

        def served():
            # The store "serves" what was pushed to its bare repository.
            result = subprocess.run(['git', '-C', self.store_bare, 'show', 'HEAD:files/catalog.json'],
                                    capture_output=True)
            return json.loads(result.stdout).get('sequence') if result.returncode == 0 else None

        def start_build():
            # The website build reads the catalog the store serves then.
            if self.hook_set:
                self.builds.append(served())
            return self.hook_set

        out = io.StringIO()
        try:
            code = publish.publish_store(
                self.workspace, run_publish=run_publish or self.approve_app,
                sign_command=sign_command or self.sign_command, key_path=self.key,
                trusted=trusted or self.trusted, ask=ask, out=out, live_sequence=live or served,
                start_build=start_build, wait_seconds=0)
        except publish.Stop as error:
            out.write(f'Stopped: {error}\n')
            code = 2
        return code, out.getvalue(), asked

    def online(self, bare, path):
        result = subprocess.run(['git', '-C', bare, 'show', f'HEAD:{path}'], capture_output=True)
        return result.stdout if result.returncode == 0 else None

    def sign_log(self):
        if not os.path.exists(self.log):
            return []
        with open(self.log) as file:
            return file.read().splitlines()

    def test_publishes_the_store_files_then_builds_the_website(self):
        code, out, asked = self.run_publish()
        self.assertEqual(code, 0, out)
        self.assertEqual(asked, ['Publish? (y/n)'])
        self.assertEqual(self.builds, [1])
        self.assertIn('Started the website build', out)
        self.assertIn('Added: 1', out)
        self.assertIn('Game (com.example.game) 1.1', out)
        self.assertIn('Catalog number: 1 (online now: none)', out)
        self.assertIn('first catalog', out)
        with open(self.workspace.catalog_path(), 'rb') as file:
            catalog = file.read()
        self.assertEqual(self.online(self.store_bare, 'files/catalog.json'), catalog)
        self.assertEqual(self.online(self.store_bare, 'files/catalog.json.sig'), b'signed')
        self.assertIsNotNone(self.online(self.store_bare, 'files/apps/com.example.game/1/tactility-esp32s3.app'))
        self.assertIn('--first', [line for line in self.sign_log() if line.startswith('sign')][0])

    def test_a_second_publish_signs_against_the_one_before(self):
        self.assertEqual(self.run_publish()[0], 0)
        code, out, _ = self.run_publish()
        self.assertEqual(code, 0, out)
        self.assertIn('Updated: 1', out)
        self.assertIn('was 1.1', out)
        self.assertIn('Catalog number: 2 (online now: 1)', out)
        self.assertNotIn('first catalog', out)
        second = [line for line in self.sign_log() if line.startswith('sign')][1]
        self.assertIn('--previous', second)
        self.assertNotIn('--first', second)
        self.assertIsNone(self.online(self.store_bare, 'files/apps/com.example.game/1/tactility-esp32s3.app'))

    def test_no_pushes_nothing_and_running_again_publishes_without_signing_again(self):
        store_before = run_git(self.store_bare, 'rev-parse', 'HEAD')
        code, out, asked = self.run_publish(answers=('n',))
        self.assertEqual(code, 1)
        self.assertEqual(asked, ['Publish? (y/n)'])
        self.assertIn('Nothing was pushed', out)
        self.assertEqual(run_git(self.store_bare, 'rev-parse', 'HEAD'), store_before)
        self.assertTrue(os.path.exists(self.workspace.catalog_path() + '.sig'))

        code, out, _ = self.run_publish(run_publish=lambda text: 0)
        self.assertEqual(code, 0, out)
        self.assertEqual(len([line for line in self.sign_log() if line.startswith('sign')]), 1)
        self.assertIsNotNone(self.online(self.store_bare, 'files/catalog.json'))

    def test_without_a_deploy_hook_the_website_shows_it_at_its_next_build(self):
        self.hook_set = False
        code, out, _ = self.run_publish()
        self.assertEqual(code, 0, out)
        self.assertIn('at its next build', out)
        self.assertIn(publish.DEPLOY_HOOK_ENV, out)

    def test_the_website_build_waits_for_the_store_to_be_live(self):
        code, out, _ = self.run_publish(live=lambda: None)
        self.assertEqual(code, 2)
        self.assertIn('does not serve the new catalog yet', out)
        self.assertEqual(self.builds, [])
        self.assertIsNotNone(self.online(self.store_bare, 'files/catalog.json'))

    def test_a_catalog_a_device_refuses_stops_before_pushing(self):
        os.environ['FAKE_STORE_SIGN_REFUSE'] = '1'
        store_before = run_git(self.store_bare, 'rev-parse', 'HEAD')
        code, out, asked = self.run_publish()
        self.assertEqual(code, 2)
        self.assertIn('a device would refuse the signed catalog (bad-signature)', out)
        self.assertEqual(asked, [])
        self.assertEqual(run_git(self.store_bare, 'rev-parse', 'HEAD'), store_before)

    def test_a_failed_publish_step_stops_before_signing(self):
        code, out, asked = self.run_publish(run_publish=lambda text: 1)
        self.assertEqual(code, 2)
        self.assertIn('publishing stopped', out)
        self.assertEqual(asked, [])
        self.assertFalse([line for line in self.sign_log() if line.startswith('sign')])

    def test_a_file_that_does_not_match_the_catalog_stops_it(self):
        def approve_and_spoil(out):
            self.approve_app(out)
            write(os.path.join(self.workspace.files, 'apps', 'com.example.game', '1', 'tactility-esp32s3.app'), b'x')
            write(os.path.join(self.workspace.files, 'stray.txt'), b'?')
            return 0

        code, out, asked = self.run_publish(run_publish=approve_and_spoil)
        self.assertEqual(code, 2)
        self.assertIn('not the file the catalog lists: apps/com.example.game/1/tactility-esp32s3.app', out)
        self.assertIn('not in the catalog: stray.txt', out)
        self.assertEqual(asked, [])

    def test_changes_online_not_here_stop_it_before_anything(self):
        other = os.path.join(self.folder, 'other')
        subprocess.run(['git', 'clone', '--quiet', self.store_bare, other], check=True, capture_output=True)
        write(os.path.join(other, 'README.md'), 'more')
        run_git(other, 'add', 'README.md')
        run_git(other, 'commit', '--quiet', '-m', 'More')
        run_git(other, 'push', '--quiet')
        code, out, _ = self.run_publish()
        self.assertEqual(code, 2)
        self.assertIn('git -C', out)
        self.assertIn('pull', out)
        self.assertEqual(self.publish_calls, 0)

    def test_keys_that_differ_from_the_app_stop_it(self):
        code, out, _ = self.run_publish(trusted=['cd' * 32])
        self.assertEqual(code, 2)
        self.assertIn('keys.json are not the ones the store app is built with', out)
        self.assertEqual(self.publish_calls, 0)

    def test_a_key_that_is_not_the_store_s_stops_it(self):
        os.environ['FAKE_STORE_SIGN_KEY'] = 'ef' * 32
        code, out, _ = self.run_publish()
        self.assertEqual(code, 2)
        self.assertIn('not one of the store\'s keys', out)
        self.assertEqual(self.publish_calls, 0)

    def test_the_deploy_hook_is_checked_and_never_printed(self):
        hook = publish.DEPLOY_HOOK_START + 'Secret-Hook-Id_123'
        self.assertFalse(publish.start_site_build(''))
        with self.assertRaises(publish.Stop) as stopped:
            publish.start_site_build('https://example.com/Secret-Hook-Id_123')
        self.assertNotIn('Secret-Hook-Id_123', str(stopped.exception))

        class Answer(io.BytesIO):
            def __enter__(self):
                return self

            def __exit__(self, *_):
                return False

        sent = []

        def started(request, timeout):
            sent.append((request.full_url, request.get_method()))
            return Answer(b'{"success": true, "errors": [], "result": {"branch": "main"}}')

        with mock.patch.object(publish.urllib.request, 'urlopen', started):
            self.assertTrue(publish.start_site_build(hook))
        self.assertEqual(sent, [(hook, 'POST')])

        def refused(request, timeout):
            raise publish.urllib.error.HTTPError(request.full_url, 404, 'Not Found', {}, None)

        with mock.patch.object(publish.urllib.request, 'urlopen', refused):
            with self.assertRaises(publish.Stop) as stopped:
                publish.start_site_build(hook)
        self.assertIn('404', str(stopped.exception))
        self.assertNotIn('Secret-Hook-Id_123', str(stopped.exception))

        with mock.patch.object(publish.urllib.request, 'urlopen', lambda request, timeout: Answer(b'{"success": false}')):
            with self.assertRaises(publish.Stop):
                publish.start_site_build(hook)

    def test_the_secret_key_is_never_printed(self):
        _, out, _ = self.run_publish()
        self.assertNotIn(SECRET_MARKER, out)

    @unittest.skipUnless(os.path.exists(publish.default_store_sign()[0]), 'store-sign is not built')
    def test_with_the_real_store_sign(self):
        key = os.path.join(self.folder, 'real.key')
        made = subprocess.run([*publish.default_store_sign(), 'keygen', '--key', key, '--portable'],
                              check=True, capture_output=True)
        public = json.loads(made.stdout)['public_key']
        write(os.path.join(self.store, 'keys.json'), json.dumps({'keys': [public]}))
        run_git(self.store, 'commit', '--quiet', '-am', 'Keys')
        run_git(self.store, 'push', '--quiet')
        self.key = key
        for _ in range(2):
            code, out, _ = self.run_publish(sign_command=publish.default_store_sign(), trusted=[public])
            self.assertEqual(code, 0, out)
        with open(key, 'rb') as file:
            secret = file.read()
        for part in secret.split():
            if len(part) >= 16:
                self.assertNotIn(part.decode('latin1'), out)
        self.assertIn('Catalog number: 2 (online now: 1)', out)


class PieceTest(unittest.TestCase):
    def test_the_app_keys_are_the_release_keys(self):
        keys = publish.app_keys()
        self.assertEqual(keys, ['61252a96ba7953dcc2f34d142fd56b936a98416f4713635f7f3a6ac9c0d93de1',
                                '04644a78e72b5e92e64f9f47152cd1cd6805ca8e921a70332df79ded84b18940'])
        self.assertNotIn(review.TEST_PUBLIC_KEY.hex(), keys)

    def test_changes_in_words(self):
        before = {'apps': [{'id': 'a.one', 'name': 'One', 'version': '1.0', 'versionCode': 1},
                           {'id': 'a.two', 'name': 'Two', 'version': '1.0', 'versionCode': 1},
                           {'id': 'a.three', 'name': 'Three', 'version': '1.0', 'versionCode': 1}]}
        after = {'apps': [{'id': 'a.one', 'name': 'One', 'version': '1.1', 'versionCode': 2},
                          {'id': 'a.two', 'name': 'Two', 'version': '1.0', 'versionCode': 1, 'files': [{}]},
                          {'id': 'a.four', 'name': 'Four', 'version': '0.1', 'versionCode': 1}]}
        added, updated, removed = publish.changes(before, after)
        self.assertEqual(added, ['Four (a.four) 0.1'])
        self.assertEqual(updated, ['One (a.one) 1.1, was 1.0', 'Two (a.two) 1.0: its details or files changed'])
        self.assertEqual(removed, ['Three (a.three) 1.0'])


if __name__ == '__main__':
    unittest.main()

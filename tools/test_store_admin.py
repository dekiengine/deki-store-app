"""Tests of store_admin.py, the Store Admin app's helper: each request's JSON
answer, against the stand-in for Cloudflare from test_store_review and git
repositories in a temporary folder from test_publish_store.

    python -m unittest test_store_admin
"""

import io
import json
import os
import subprocess
import sys
import tempfile
import unittest

import publish_store as publish
import store_admin as admin
import store_review as review
import test_publish_store as repos
import test_store_review as fakes


@unittest.skipUnless(os.path.isdir(fakes.MIGRATIONS), 'deki-store-api migrations not found')
class StoreAdminTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        repos.PublishStoreTest.setUpClass()

    def setUp(self):
        self.folder = tempfile.mkdtemp(prefix='deki-admin-')
        self.addCleanup(repos.remove_folder, self.folder)
        self.cloudflare = fakes.FakeCloudflare()
        self.addCleanup(self.cloudflare.close)
        self.cloudflare.add_developer(1001, 'alice')
        self.store, self.store_bare = repos.make_repo(self.folder, 'deki-store-files', {
            'keys.json': json.dumps({'keys': [repos.FAKE_KEY]}), 'files/_headers': '/*\n'})
        self.workspace = os.path.join(self.folder, 'review')
        key = os.path.join(self.folder, 'daily.key')
        repos.write(key, repos.SECRET_MARKER)
        fake = os.path.join(self.folder, 'fake_store_sign.py')
        repos.write(fake, repos.FAKE_STORE_SIGN)
        repos.write(os.path.join(self.workspace, 'review.json'), json.dumps({
            'accountId': fakes.ACCOUNT, 'databaseId': fakes.DATABASE, 'namespaceId': fakes.NAMESPACE,
            'filesFolder': os.path.join(self.store, 'files'), 'passkeys': [fakes.passkey_entry()],
            'signingKey': key}))
        self.store_sign = os.path.join(self.folder, 'store-sign.cmd' if os.name == 'nt' else 'store-sign')
        if os.name == 'nt':
            repos.write(self.store_sign, f'@"{sys.executable}" "{fake}" %*\r\n')
        else:
            repos.write(self.store_sign, f'#!/bin/sh\nexec "{sys.executable}" "{fake}" "$@"\n')
            os.chmod(self.store_sign, 0o755)
        os.environ['FAKE_STORE_SIGN_LOG'] = os.path.join(self.folder, 'store-sign.log')
        os.environ['FAKE_STORE_SIGN_KEY'] = repos.FAKE_KEY
        os.environ.pop('FAKE_STORE_SIGN_REFUSE', None)
        os.environ['CLOUDFLARE_API_TOKEN'] = fakes.TOKEN
        self.builds = []

    def start_build(self):
        # The website build reads the catalog the store serves then.
        self.builds.append(self.live())
        return True

    def live(self):
        result = subprocess.run(['git', '-C', self.store_bare, 'show', 'HEAD:files/catalog.json'],
                                capture_output=True)
        return json.loads(result.stdout).get('sequence') if result.returncode == 0 else None

    def ask(self, *argv):
        out = io.StringIO()
        code = admin.main(['--workspace', self.workspace, '--store-sign', self.store_sign, *argv], out=out,
                          base=self.cloudflare.base, live_sequence=self.live, trusted=[repos.FAKE_KEY],
                          start_build=self.start_build)
        answer = json.loads(out.getvalue())
        self.assertEqual(code, 0 if answer['ok'] else 1)
        return answer

    def approve_online(self, upload_id):
        with self.cloudflare.lock:
            self.cloudflare.db.execute("UPDATE uploads SET status = 'approved', decided_at = 5, note = '' WHERE id = ?",
                                       (upload_id,))
            self.cloudflare.db.commit()
        row = self.cloudflare.rows('SELECT * FROM uploads WHERE id = ?', upload_id)[0]
        self.cloudflare.add_proof(fakes.make_proof('approve', upload_id, review.approve_purpose(row, [], '')))

    def test_waiting_lists_each_upload_with_what_the_checks_found(self):
        good = self.cloudflare.add_upload(1, fakes.app_file())
        bad = self.cloudflare.add_upload(2, b'not a tar at all', app_id='com.example.other')
        answer = self.ask('waiting')
        self.assertTrue(answer['ok'], answer)
        uploads = {u['id']: u for u in answer['uploads']}
        self.assertEqual(uploads[good]['errors'], [])
        self.assertEqual(uploads[good]['developer'], 'alice')
        self.assertEqual(uploads[good]['name'], 'Game')
        self.assertTrue(uploads[bad]['errors'])
        self.assertTrue(all('text' in e for e in uploads[bad]['errors']))
        self.assertEqual(answer['approved'], [])

        self.approve_online(good)
        answer = self.ask('waiting')
        self.assertEqual([u['id'] for u in answer['uploads']], [bad])
        self.assertEqual([u['id'] for u in answer['approved']], [good])

    def test_reject_needs_a_reason_and_tells_the_developer(self):
        upload = self.cloudflare.add_upload(1, fakes.app_file())
        self.assertFalse(self.ask('reject', upload)['ok'])
        answer = self.ask('reject', upload, '--reason', 'It crashes at start.')
        self.assertTrue(answer['ok'], answer)
        row = self.cloudflare.rows('SELECT status, note FROM uploads WHERE id = ?', upload)[0]
        self.assertEqual((row['status'], row['note']), ('rejected', 'It crashes at start.'))

    def test_publish_step_by_step(self):
        upload = self.cloudflare.add_upload(1, fakes.app_file())
        self.approve_online(upload)
        answer = self.ask('prepare')
        self.assertTrue(answer['ok'], answer)
        plan = answer['plan']
        self.assertEqual(plan['added'], [{'text': 'Game (com.example.game) 1.2.0'}])
        self.assertEqual((plan['sequence'], plan['first'], plan['storeDone']), (1, True, False))
        self.assertIn('Taking in what you approved', answer['log'])

        wrong = self.ask('push-store', '--expect', '0' * 64)
        self.assertFalse(wrong['ok'])
        self.assertIn('changed since it was shown to you', wrong['error'])
        self.assertIsNone(self.live())

        early = self.ask('build-website', '--expect', plan['catalogSha256'])
        self.assertFalse(early['ok'])
        self.assertIn('does not serve the new catalog yet', early['error'])
        self.assertEqual(self.builds, [])
        self.assertTrue(self.ask('push-store', '--expect', plan['catalogSha256'])['ok'])
        self.assertEqual(self.ask('live')['live'], 1)

        built = self.ask('build-website', '--expect', plan['catalogSha256'])
        self.assertTrue(built['ok'], built)
        self.assertTrue(built['started'])
        self.assertEqual(self.builds, [1])

        status = self.ask('status')
        self.assertEqual((status['live'], status['sequence'], status['signed']), (1, 1, True))
        self.assertEqual([a['id'] for a in status['apps']], ['com.example.game'])

        # Removing leads to a publish that removes it.
        self.assertTrue(self.ask('remove', 'com.example.game', '--reason', 'Gone.')['ok'])
        plan = self.ask('prepare')['plan']
        self.assertEqual(plan['removed'], [{'text': 'Game (com.example.game) 1.2.0'}])
        self.assertEqual((plan['sequence'], plan['liveSequence']), (2, 1))

    def test_an_approval_without_the_passkey_is_not_published(self):
        upload = self.cloudflare.add_upload(1, fakes.app_file())
        with self.cloudflare.lock:
            self.cloudflare.db.execute("UPDATE uploads SET status = 'approved', decided_at = 5 WHERE id = ?",
                                       (upload,))
            self.cloudflare.db.commit()
        answer = self.ask('prepare')
        self.assertFalse(answer['ok'])
        self.assertIn('publishing stopped', answer['error'])
        self.assertIn('no passkey signature', answer['log'])
        self.assertIsNone(self.live())

    def test_the_secret_key_never_shows(self):
        upload = self.cloudflare.add_upload(1, fakes.app_file())
        self.approve_online(upload)
        for request in (['status'], ['waiting'], ['prepare']):
            out = io.StringIO()
            admin.main(['--workspace', self.workspace, '--store-sign', self.store_sign, *request], out=out,
                       base=self.cloudflare.base, live_sequence=self.live, trusted=[repos.FAKE_KEY])
            self.assertNotIn(repos.SECRET_MARKER, out.getvalue())

    def test_the_api_stand_in_must_be_on_this_computer(self):
        out = io.StringIO()
        admin.main(['--workspace', self.workspace, '--api-base', 'https://example.com/client/v4', 'waiting'],
                   out=out)
        self.assertIn('only for a stand-in on this computer', json.loads(out.getvalue())['error'])


if __name__ == '__main__':
    unittest.main()

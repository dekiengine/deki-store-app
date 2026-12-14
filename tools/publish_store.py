#!/usr/bin/env python3
"""Publishes the Deki store in one go, on the store owner's computer, after
approving apps on the admin page (admin.dekiengine.com).

    python publish_store.py --workspace C:/store-review

It does, in order, and stops at the first step that fails:

 1. what `store_review.py publish` does: fetch and check each approved app,
    add it to the catalog, do the pulls and device changes;
 2. sign the new catalog with store-sign (the previous one passed with
    --previous, so it says which apps it removes);
 3. read it back with `store-sign verify`, with the public keys the store app
    is built with, as a device would;
 4. check every file the catalog lists is in the files folder, with its size
    and SHA-256;
 5. show what changes (apps added, updated, removed, the new sequence number)
    and ask "Publish? (y/n)". Nothing has left this computer before this,
    except what step 1 has always done: mark the approved apps as published
    in the store's database;
 6. commit and push deki-store-files, then wait until store.dekiengine.com
    serves the new catalog;
 7. start a build of the website (dekiengine.com), which makes the store
    pages from the catalog store.dekiengine.com now serves, once it has
    checked its signature. The build is started through the website's
    deploy hook, an address kept in the DEKI_WEB_DEPLOY_HOOK environment
    variable; without it the website shows the catalog at its next build.

The secret key never leaves this computer: only store-sign reads it, and it
is never printed. Nor is the deploy hook's address. Running it again is
safe: a catalog already signed is not signed again, and the store files are
not pushed twice.

Settings come from <workspace>/review.json, as for store_review.py, with
one more, optional on the command line too:

    "signingKey":    the key file store-sign signs with (--key)

Python 3.10 or later, standard library only, and git.
"""

import argparse
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request

import store_review as review

HERE = os.path.dirname(os.path.abspath(__file__))
STORE_KEYS_SOURCE = os.path.join(HERE, '..', 'src', 'store', 'StoreKeys.cpp')
LIVE_CATALOG = 'https://store.dekiengine.com/catalog.json'
# What the files folder may hold besides the catalog and the files it lists
# (as deki-store-files/check.mjs allows).
HOST_FILES = {'_headers', 'robots.txt', '.assetsignore', '.gitattributes', 'catalog.json', 'catalog.json.sig'}


class Stop(Exception):
    """A step failed: the message says what to do, and nothing more is done."""


# ------------------------------------------------------------------ keys

def app_keys(source=STORE_KEYS_SOURCE):
    """The public keys the store app is built with, as hex, read from its own
    source (StoreKeys.cpp). The test key, built in only for test builds, is
    left out."""
    try:
        with open(source, 'r', encoding='utf-8') as file:
            text = file.read()
    except OSError:
        raise Stop(f'could not read the store app\'s keys ({source})') from None
    text = text.split('#if', 1)[0]
    keys = []
    for block in re.findall(r'\{\s*\{([^{}]*)\}\s*\}', text):
        values = re.findall(r'0x([0-9a-fA-F]{2})', block)
        if len(values) == 32:
            keys.append(''.join(values).lower())
    if not keys:
        raise Stop(f'found no public keys in {source}')
    if review.TEST_PUBLIC_KEY.hex() in keys:
        raise Stop('the store app\'s release keys include the test key: fix StoreKeys.cpp first')
    return keys


def files_repo_keys(repo):
    """The keys deki-store-files checks the catalog with (keys.json)."""
    try:
        keys = review.load_json(os.path.join(repo, 'keys.json'), None)
    except (OSError, ValueError):
        keys = None
    if not isinstance(keys, dict) or not isinstance(keys.get('keys'), list):
        raise Stop(f'could not read the store\'s public keys from {os.path.join(repo, "keys.json")}')
    return [str(k).lower() for k in keys['keys']]


# ------------------------------------------------------------------- git

def git(repo, *args, data=False, check=True):
    """Runs git in `repo`; its output, as bytes when `data`."""
    result = subprocess.run(['git', '-C', repo, *args], capture_output=True)
    if check and result.returncode != 0:
        message = result.stderr.decode('utf-8', 'replace').strip() or result.stdout.decode('utf-8', 'replace').strip()
        raise Stop(f'git {" ".join(args)} failed in {repo}:\n{message}')
    if not check:
        return result
    return result.stdout if data else result.stdout.decode('utf-8', 'replace').strip()


def ready_repo(repo, own_paths, name):
    """Fetches `repo` and checks it can be pushed without taking anything
    else along: it follows a branch online, has nothing newer online, and its
    own commits not yet pushed only touch `own_paths` (an earlier run that
    could not push). Returns its top folder."""
    if not os.path.isdir(repo):
        raise Stop(f'{name} is not at {repo}')
    top = git(repo, 'rev-parse', '--show-toplevel')
    if git(top, 'rev-parse', '--abbrev-ref', '--symbolic-full-name', '@{u}', check=False).returncode != 0:
        raise Stop(f'{name} ({top}) is not on a branch that follows one online')
    git(top, 'fetch', '--quiet')
    ahead, behind = (int(n) for n in git(top, 'rev-list', '--left-right', '--count', 'HEAD...@{u}').split())
    if behind:
        raise Stop(f'{name} has changes online that this computer does not have yet. Get them first:\n'
                   f'  git -C "{top}" pull')
    if ahead:
        touched = [p for p in git(top, 'diff', '--name-only', '@{u}', 'HEAD').splitlines() if p]
        others = [p for p in touched if not any(p == own or p.startswith(own + '/') for own in own_paths)]
        if others:
            raise Stop(f'{name} has commits that are not pushed yet and are not the store\'s '
                       f'({", ".join(others[:5])}). Push or undo them first, so they do not go out with the store.')
    return top


def online(top, path):
    """The bytes of `path` on the branch online, or None when it has none."""
    result = git(top, 'show', f'@{{u}}:{path}', check=False)
    return result.stdout if result.returncode == 0 else None


# --------------------------------------------------------------- catalog

def read_catalog(data):
    if data is None:
        return {'sequence': 0, 'apps': [], 'pulled': []}
    try:
        catalog = json.loads(data.decode('utf-8'))
    except ValueError:
        raise Stop('a catalog is not JSON') from None
    if not isinstance(catalog, dict) or not isinstance(catalog.get('apps'), list):
        raise Stop('a catalog is not a catalog this tool knows')
    return catalog


def changes(before, after):
    """What a device sees change between two catalogs, in words: the apps
    added, updated and removed."""
    old = {a.get('id'): a for a in before.get('apps', []) if isinstance(a, dict)}
    new = {a.get('id'): a for a in after.get('apps', []) if isinstance(a, dict)}

    def named(app):
        return f"{app.get('name') or app.get('id')} ({app.get('id')}) {app.get('version', '')}".rstrip()

    added = [named(new[i]) for i in new if i not in old]
    removed = [named(old[i]) for i in old if i not in new]
    updated = []
    for i in new:
        if i in old and new[i] != old[i]:
            if new[i].get('versionCode') != old[i].get('versionCode'):
                updated.append(f"{named(new[i])}, was {old[i].get('version', '?')}")
            else:
                updated.append(f'{named(new[i])}: its details or files changed')
    return added, updated, removed


def check_files(folder, catalog):
    """Every file the catalog lists is in `folder` with its size and SHA-256,
    and nothing else is there. Returns what is wrong."""
    wrong = []
    listed = set()
    for app in catalog.get('apps', []):
        for item in list(app.get('files', [])) + list(app.get('screenshots', [])):
            path = item.get('path')
            listed.add(path)
            try:
                full = review.inside(folder, path)
                with open(full, 'rb') as file:
                    data = file.read()
            except (OSError, review.ReviewError, AttributeError):
                wrong.append(f'missing: {path}')
                continue
            if len(data) != item.get('sizeBytes') or hashlib.sha256(data).hexdigest() != item.get('sha256'):
                wrong.append(f'not the file the catalog lists: {path}')
    for root, _, names in os.walk(folder):
        for name in names:
            relative = os.path.relpath(os.path.join(root, name), folder).replace(os.sep, '/')
            if relative not in listed and relative not in HOST_FILES:
                wrong.append(f'not in the catalog: {relative}')
    return wrong


# ------------------------------------------------------------- store-sign

def default_store_sign():
    name = 'store-sign.exe' if os.name == 'nt' else 'store-sign'
    return [os.path.join(HERE, 'build', name)]


def store_sign(command, *args):
    """Runs store-sign and returns the JSON it prints. Only paths and public
    keys are passed to it; it reads the secret key from its file itself."""
    try:
        result = subprocess.run([*command, *args], capture_output=True)
    except OSError:
        raise Stop(f'could not run store-sign ({command[-1]}). Build it first (README: Building the tools and tests).') \
            from None
    if result.returncode != 0:
        message = result.stderr.decode('utf-8', 'replace').strip()
        raise Stop(f'store-sign {args[0]} refused: {message}')
    try:
        return json.loads(result.stdout.decode('utf-8'))
    except ValueError:
        raise Stop(f'store-sign {args[0]} printed something that is not its answer') from None


# --------------------------------------------------------------- website

def fetch_live_sequence(url=LIVE_CATALOG):
    """The sequence of the catalog store.dekiengine.com serves, or None."""
    try:
        with urllib.request.urlopen(url, timeout=30) as answer:
            return json.loads(answer.read(review.CATALOG_MAX_BYTES + 1).decode('utf-8')).get('sequence')
    except (urllib.error.URLError, OSError, ValueError, AttributeError):
        return None


DEPLOY_HOOK_ENV = 'DEKI_WEB_DEPLOY_HOOK'
DEPLOY_HOOK_START = 'https://api.cloudflare.com/client/v4/workers/builds/deploy_hooks/'


def start_site_build(hook=None):
    """Asks Cloudflare to build the website, through its deploy hook. Returns
    False when no hook is set. The hook's address is a secret: it is never
    printed, not even when the request fails."""
    hook = (hook if hook is not None else os.environ.get(DEPLOY_HOOK_ENV, '')).strip()
    if not hook:
        return False
    if not hook.startswith(DEPLOY_HOOK_START) or not re.fullmatch(r'[0-9A-Za-z_-]+', hook[len(DEPLOY_HOOK_START):]):
        raise Stop(f'{DEPLOY_HOOK_ENV} is not a Workers Builds deploy hook address '
                   f'({DEPLOY_HOOK_START}...). Copy it again from deki-web in Cloudflare.')
    request = urllib.request.Request(hook, data=b'', method='POST')
    try:
        with urllib.request.urlopen(request, timeout=30) as answer:
            said = json.loads(answer.read(65536).decode('utf-8'))
    except urllib.error.HTTPError as error:
        raise Stop(f'Cloudflare refused to start the website build ({error.code}). The store is live; the website '
                   f'shows it at its next build. Check the deploy hook of deki-web in Cloudflare.') from None
    except (urllib.error.URLError, OSError):
        raise Stop('Cloudflare could not be reached to start the website build. The store is live; run this '
                   'again to start the build.') from None
    except ValueError:
        said = None
    if not isinstance(said, dict) or said.get('success') is not True:
        raise Stop('Cloudflare did not start the website build. The store is live; the website shows it at its '
                   'next build. Check the deploy hook of deki-web in Cloudflare.')
    return True


def ask_user(question):
    try:
        return input(question).strip().lower() in ('y', 'yes')
    except EOFError:
        return False


# ------------------------------------------------------------ publishing

class Publisher:
    """The publish, one step at a time. publish_store() below runs every step
    and asks between them; the Store Admin app runs one step per press, each
    in a new process, so each step checks again what it relies on."""

    def __init__(self, workspace, *, sign_command, key_path, trusted, out,
                 live_sequence=fetch_live_sequence, start_build=start_site_build):
        self.workspace = workspace
        self.files = workspace.files
        self.sign_command = sign_command
        self.key_path = key_path
        self.trusted = trusted
        self.out = out
        self.live_sequence = live_sequence
        self.start_build = start_build

    def ready(self):
        """Before anything changes: deki-store-files can be pushed, and the
        keys agree everywhere."""
        if not self.key_path or not os.path.isfile(self.key_path):
            raise Stop('the key file to sign with was not found: give it with --key, or as "signingKey" in '
                       'review.json')
        top = git(self.files, 'rev-parse', '--show-toplevel')
        self.in_repo = os.path.relpath(self.files, top).replace(os.sep, '/')
        self.store_top = ready_repo(top, [self.in_repo], 'deki-store-files')
        if sorted(files_repo_keys(self.store_top)) != sorted(self.trusted):
            raise Stop('the public keys in deki-store-files/keys.json are not the ones the store app is built with '
                       '(src/store/StoreKeys.cpp). Make them the same first.')
        self.signer = store_sign(self.sign_command, 'public-key', '--key', self.key_path)['public_key']
        if self.signer not in self.trusted:
            raise Stop('that key file is not one of the store\'s keys: the store app would refuse what it signs')

    def catalog_bytes(self):
        path = self.workspace.catalog_path()
        if not os.path.exists(path):
            return None
        with open(path, 'rb') as file:
            return file.read()

    def sign(self):
        """Signs the catalog, unless it is signed already (an earlier run)."""
        catalog_path = self.workspace.catalog_path()
        if os.path.exists(catalog_path + '.sig'):
            return
        self.out.write('Signing the catalog...\n')
        previous = self.workspace.published_path()
        args = ['sign', '--catalog', catalog_path, '--key', self.key_path]
        if os.path.exists(previous):
            args += ['--previous', previous]
        elif online(self.store_top, f'{self.in_repo}/catalog.json') is None:
            args += ['--first']
        else:
            raise Stop(f'your copy of the catalog published last is missing ({previous}). '
                       'Without it the new one cannot be checked against it, so nothing was signed.')
        for key in self.trusted:
            if key != self.signer:
                args += ['--other-key', key]
        store_sign(self.sign_command, *args)

    def check(self):
        """Reads the signed catalog back as a device would and checks its
        files. Returns what publishing it changes, or None with no catalog."""
        local = self.catalog_bytes()
        if local is None:
            return None
        live_bytes = online(self.store_top, f'{self.in_repo}/catalog.json')
        live = read_catalog(live_bytes)
        live_number = int(live.get('sequence', 0))
        self.out.write('Checking the signed catalog as a device would...\n')
        if not os.path.exists(self.workspace.catalog_path() + '.sig'):
            raise Stop('the catalog is not signed yet. Nothing was pushed.')
        trust = []
        for key in self.trusted:
            trust += ['--trust', key]
        answer = store_sign(self.sign_command, 'verify', '--catalog', self.workspace.catalog_path(), *trust,
                            '--last-sequence', str(live_number))
        if not answer.get('accepted'):
            raise Stop(f'a device would refuse the signed catalog ({answer.get("result")}). Nothing was pushed.')
        catalog = read_catalog(local)
        sequence = int(catalog.get('sequence', 0))
        with open(self.workspace.catalog_path() + '.sig', 'rb') as file:
            signature = file.read()
        store_done = live_bytes == local and online(self.store_top, f'{self.in_repo}/catalog.json.sig') == signature
        if not store_done and sequence <= live_number:
            raise Stop(f'the new catalog is number {sequence}, but number {live_number} is already online. '
                       'Devices would refuse it. Nothing was pushed.')
        self.out.write('Checking the files...\n')
        wrong = check_files(self.files, catalog)
        if wrong:
            raise Stop('the files folder does not match the catalog. Nothing was pushed.\n  ' + '\n  '.join(wrong[:20]))
        added, updated, removed = changes(live, catalog)
        return {'catalogSha256': hashlib.sha256(local).hexdigest(), 'sequence': sequence,
                'liveSequence': None if live_bytes is None else live_number, 'first': live_bytes is None,
                'storeDone': store_done, 'added': added, 'updated': updated, 'removed': removed,
                'apps': len(catalog.get('apps', []))}

    def prepare(self, run_publish):
        """Takes in what was approved, signs and checks: everything before
        the first question. Returns check()'s answer."""
        self.out.write('Taking in what you approved on the admin page...\n')
        if run_publish(self.out) != 0:
            raise Stop('publishing stopped (see above). Nothing was signed or pushed.')
        if self.catalog_bytes() is None:
            return None
        self.sign()
        return self.check()

    def same_catalog(self, plan):
        local = self.catalog_bytes()
        if local is None or hashlib.sha256(local).hexdigest() != plan['catalogSha256']:
            raise Stop('the catalog changed since it was shown to you. Nothing was pushed: look at it again.')
        return local

    def push_store(self, plan):
        """Commits and pushes the store files."""
        self.same_catalog(plan)
        if plan['storeDone']:
            return
        git(self.store_top, 'add', '-A', '--', self.in_repo)
        if git(self.store_top, 'diff', '--cached', '--quiet', '--', self.in_repo, check=False).returncode != 0:
            words = [f"{len(plan['added'])} added", f"{len(plan['updated'])} updated",
                     f"{len(plan['removed'])} removed"]
            git(self.store_top, 'commit', '--quiet', '-m', f"Catalog {plan['sequence']}: {', '.join(words)}",
                '--', self.in_repo)
        git(self.store_top, 'push', '--quiet')
        self.out.write('Pushed the store files. Cloudflare checks and deploys them now.\n')

    def is_live(self, plan):
        return self.live_sequence() == plan['sequence']

    def wait_live(self, plan, wait_seconds=600, poll_seconds=15):
        """Waits until the store serves the catalog, so the website never
        shows apps that cannot be downloaded yet."""
        if not self.is_live(plan):
            self.out.write('Waiting for store.dekiengine.com to serve the new catalog...\n')
            waited = 0
            while not self.is_live(plan):
                if waited >= wait_seconds:
                    raise Stop(NOT_LIVE)
                time.sleep(poll_seconds)
                waited += poll_seconds
        self.out.write('The store is live.\n')

    def build_website(self, plan):
        """Starts the website build that shows this catalog. Only once the
        store serves it, since the build reads it from there."""
        if not self.is_live(plan):
            raise Stop(NOT_LIVE)
        if self.start_build():
            self.out.write('Started the website build: the store pages show the new catalog in a minute or two.\n')
            return True
        self.out.write(f'The website shows the new catalog at its next build. To start that build from here, set '
                       f'{DEPLOY_HOOK_ENV} (deki-web README, "The store pages").\n')
        return False


NOT_LIVE = ('store.dekiengine.com does not serve the new catalog yet. Look at the deploy in Cloudflare '
            '(Workers Builds, deki-store-files). The website build was not started: try again once the store is live.')


def write_changes(out, title, plan):
    out.write(f'\n{title}\n')
    for name, items in (('Added', plan['added']), ('Updated', plan['updated']), ('Removed', plan['removed'])):
        out.write(f'  {name}: {len(items)}\n')
        for item in items:
            out.write(f'    - {item}\n')


def publish_store(workspace, *, run_publish, sign_command, key_path, trusted, ask, out,
                  live_sequence=fetch_live_sequence, start_build=start_site_build, wait_seconds=600,
                  poll_seconds=15):
    """The whole publish, asking before the push. Returns 0 when everything
    asked for was done, 1 when the owner said no."""
    publisher = Publisher(workspace, sign_command=sign_command, key_path=key_path, trusted=trusted, out=out,
                          live_sequence=live_sequence, start_build=start_build)
    publisher.ready()
    plan = publisher.prepare(run_publish)
    if plan is None:
        out.write('Nothing to publish: the store has no catalog yet.\n')
        return 0
    if not plan['storeDone']:
        write_changes(out, 'Ready to publish the store:', plan)
        live = 'none' if plan['first'] else plan['liveSequence']
        out.write(f"  Catalog number: {plan['sequence']} (online now: {live})\n")
        if plan['first']:
            out.write('\nThis is the store\'s first catalog. Before saying yes, add the build variable\n'
                      'DEKI_STORE_SKIP_LIVE_CHECK=1 to deki-store-files in Cloudflare (Workers Builds),\n'
                      'and remove it again after this deploy.\n')
        if not ask('\nPublish? (y/n) '):
            out.write('Nothing was pushed. The signed catalog stays on this computer: run this again to publish it.\n')
            return 1
        publisher.push_store(plan)
    publisher.wait_live(plan, wait_seconds, poll_seconds)

    publisher.build_website(plan)
    out.write('All done.\n')
    return 0


def settings_for(workspace, key=None, store_sign_path=None):
    """The key file and store-sign, from the command line or review.json."""
    key = key or workspace.settings.get('signingKey')
    sign_command = [store_sign_path] if store_sign_path else default_store_sign()
    return key, sign_command


def main(argv=None, out=sys.stdout):
    parser = argparse.ArgumentParser(description='Publish the Deki store in one go: take in what was approved, '
                                                 'sign, check, push the store files and start the website build.')
    parser.add_argument('--workspace', default=os.environ.get('DEKI_STORE_REVIEW', 'store-review'),
                        help='the private review folder with review.json (default: $DEKI_STORE_REVIEW)')
    parser.add_argument('--key', help='the key file to sign with (default: "signingKey" in review.json)')
    parser.add_argument('--store-sign', help='the store-sign program (default: tools/build/store-sign)')
    args = parser.parse_args(argv)
    try:
        workspace = review.Workspace(args.workspace)
        cloudflare = review.Cloudflare(workspace.settings, os.environ.get('CLOUDFLARE_API_TOKEN', ''))
        key, sign_command = settings_for(workspace, args.key, args.store_sign)
        return publish_store(
            workspace, run_publish=lambda text: review.command_publish(workspace, cloudflare, text),
            sign_command=sign_command, key_path=key, trusted=app_keys(), ask=ask_user, out=out)
    except (Stop, review.ReviewError) as error:
        out.write(f'\nStopped: {error}\n')
        return 2


if __name__ == '__main__':
    sys.stdout.reconfigure(errors='backslashreplace')
    sys.exit(main())

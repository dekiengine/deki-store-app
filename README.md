# Deki Store

The Deki Store app (`com.dekiengine.store`), made with Deki: find, install,
update and remove apps on your device. It runs on the Anbernic RG40XX H, on
ESP32-S3 boards with Tactility, and in a window on a computer. It works with a
touch screen and with buttons.

This repository also holds the store owner's tools: signing the catalog and
reviewing what developers send.

| Folder | What is in it |
|---|---|
| `src/` | The app: its screens, downloads and installing |
| `src/catalog/` | Reading the signed catalog, shared with the owner's tools |
| `tools/` | `store-sign` and `store_review.py`, for the store owner |
| `tests/` | Tests of the catalog code and the signing tool |

## How the trust works

The store publishes one catalog: a JSON file that lists every app and, for
each file of each app, its size and SHA-256. The store owner signs the catalog
on their own computer. The app is built with the owner's public keys and does
this, in this order:

1. Checks the catalog's signature against those keys. Nothing in the catalog
   is read before that.
2. Refuses a catalog older than the newest it knows of, so a removed app
   cannot be brought back by serving an old catalog. The newest sequence is
   kept in two files written one after the other, and the kept catalog's
   own sequence counts too, so a cut while writing (on FAT a file is
   deleted before its new copy is renamed in) does not lower it.
3. Downloads a file and compares its SHA-256 with the catalog's before
   installing it.

One signature covers every byte a device installs, and the key that makes it
never leaves the owner's computer. Whoever controls the server the files sit
on can stop the store working, but cannot make a device install anything.

What the signature does not give:

- **Freshness.** A server can keep serving the catalog a device already
  has, or none, so a removed app stays until the device sees a newer one. A
  catalog carries `issued`; a device whose clock is set says how old the
  catalog is when it is offline, and warns when it is more than 30 days old.
  It does not refuse an old one: a device with a wrong clock would lose its
  store.
- **A way to retire a key.** Both built-in keys are trusted for the life of
  the store app. Replacing a stolen key means releasing a new store app.

A test build (a platform with `DEKI_STORE_TEST_KEYS`, or the editor's Play
view) also trusts the throwaway test key, whose seed anyone knows;
`store_review.py` refuses a file that holds that key. A file beside the
store, `store-host.txt`, can point it at another host to try a store served
elsewhere: a release takes it only when it names an https host, a test build
http too.

## The catalog code

```cpp
#include "catalog/StoreCatalog.h"

DekiStore::Catalog catalog;
const DekiStore::CatalogResult result =
    DekiStore::ReadCatalog(catalogText, signatureText, keys, keyCount, lastSequence, catalog);
```

- `lastSequence` is the larger of the last catalog the device accepted and a
  minimum built into the app: the sequence current when that release was
  made (`kMinimumSequence` in `src/store/StoreKeys.h`, raised with each
  release). A new or wiped device has stored nothing, and would otherwise
  take any catalog ever signed.
- Every slot of `keys` holds a real key. A slot left at zero is refused,
  because zero is a value anyone can sign for.
- Text from a catalog (name, summary, developer) is the developer's own and
  is drawn as text only.
- `FileForDevice` picks the file for the device's family in the store's
  device list. A device gets a file built for it when it has what the file
  needs and a large enough screen, unless the developer left that family out
  (`notOn`). A family in neither `testedOn` nor `notOn`, such as a board added
  to the store later, gets it, shown as not tested.

| Header | What it gives |
|---|---|
| `StoreCatalog.h` | `ReadCatalog`, the `Catalog` it fills, and the format of both files |
| `CatalogJson.h` | The strict JSON reader the catalog is read with |
| `Hash.h` | `Sha256` and `Sha512`, fed in pieces, and hex helpers |
| `Ed25519.h` | `Ed25519Verify` (and signing, used by `store-sign`) |

The hashes, the signature check and the JSON reader are our own code. The
hashes and signatures are tested against Python's `hashlib` and against a
second Ed25519 written separately from RFC 8032 (`tests/make_vectors.py`).
The JSON reader refuses what other readers disagree about (a name used twice,
text after the catalog, text that is not UTF-8), so what was reviewed and
signed is what a device acts on.

## Building the tools and tests

With CMake, Ninja and a C++20 compiler (MSYS2 on Windows):

```
cmake -S tools -B tools/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build tools/build
tools/build/store-tests
tools/build/store-app-tests
tools/build/store-picture-tests
```

`store-picture-tests` reads pictures with deki-2d's PNG reader, so it is
built only when `packages/deki-2d` and the engine's headers are there
(`DEKI_2D_DIR`, `DEKI_ENGINE_INCLUDE`; by default the editor beside this
repository).

## Signing the catalog: store-sign

```
store-sign keygen --key C:/keys/daily.key [--portable]
store-sign public-key --key C:/keys/daily.key
store-sign sign --catalog files/catalog.json --key C:/keys/daily.key --previous published/catalog.json
store-sign verify --catalog files/catalog.json --trust <public key hex> [--trust <hex>] [--last-sequence <n>]
store-sign hash <file>
```

Each prints what it did as one JSON object. A secret key is only ever read
from or written to a file, never an argument and never printed.

| Command | What it does |
|---|---|
| `keygen` | Makes a key file and prints its public key. Never writes over a file, and reads the key back before saying it worked. |
| `public-key` | The public key of a key file. |
| `sign` | Signs a catalog and prints the apps it removes. |
| `verify` | Reads a catalog and signature the way a device does. |
| `hash` | The SHA-256 and size of a file, as a catalog lists them. |

`sign` needs the catalog published last, from your own copy, with its
signature (`--previous`, or `--first` for the store's very first catalog). It
refuses:

- a catalog a device would refuse;
- a member name the format does not have, such as a misspelt `pulled`;
- a previous catalog this key did not sign (`--other-key <hex>` when the
  backup key signed it);
- a sequence that is not above the previous one, or more than 1000 above it.
  A sequence can never be taken back;
- a paid app (a price, or an owned download): the store does not sell apps
  yet.

A key made on Windows is locked by Windows to the user account that made it.
A copy of the file is useless on another computer and to another user. It
does not stop a program you run yourself: anything running as you can ask
Windows to unlock it. A hardware key is what stops that.

`--portable` writes the secret as it is: use it for the backup key, and keep
that file on a stick that stays unplugged. The app is built with both public
keys.

The catalog is signed byte for byte. Publish the file exactly as it was
signed: a tool that changes line ends changes the catalog.

### Publishing in one step: publish_store.py

After approving apps on the admin page, one command does the rest. On
Windows, in PowerShell:

```
cd D:\Github\deki\deki-store-app\tools
$env:CLOUDFLARE_API_TOKEN = "<your review token>"
$env:DEKI_WEB_DEPLOY_HOOK = "<the website's deploy hook address>"
python publish_store.py --workspace C:\store-review
```

It goes step by step and stops at the first one that fails, with what to
do; nothing is pushed then.

1. It takes in what you approved, as `store_review.py publish` does.
2. It signs the new catalog with `store-sign sign`, checked against your
   copy of the catalog published last (`--first` only for the very first).
3. It reads the signed catalog back with `store-sign verify` and the public
   keys the store app is built with (`src/store/StoreKeys.cpp`), as a
   device would.
4. It checks that every file the catalog lists is in the files folder, with
   its size and SHA-256, and that nothing else is there.
5. It shows what changes (apps added, updated and removed, and the new
   catalog number) and asks **Publish? (y/n)**.
6. On yes, it commits and pushes deki-store-files, and waits until
   `store.dekiengine.com` serves the new catalog.
7. It starts a build of the website. The website makes its store pages
   from the catalog `store.dekiengine.com` serves, once it has checked its
   signature (deki-web README, "The store pages"), so nothing is copied or
   pushed to deki-web.

The build is started through deki-web's deploy hook in Cloudflare (Workers
Builds, deki-web, Settings, Builds, Deploy Hooks, for `main`). Its address
works like a password, so keep it in `DEKI_WEB_DEPLOY_HOOK` and nowhere
else; it is never printed. Without it, step 7 only says that the website
shows the new catalog at its next build.

Before step 1 it checks that deki-store-files is up to date with GitHub
and has no other unpushed work that would go out with the store, and that
`keys.json` in deki-store-files holds the same keys as the store app. Step 1
marks the approved apps as published in the store's database, as `publish`
always has; nothing else leaves your computer before you say yes.

Saying no is safe: the signed catalog stays on your computer, and running
the command again picks up where it stopped without signing again. For the
store's very first catalog it reminds you to set
`DEKI_STORE_SKIP_LIVE_CHECK=1` in Workers Builds first.

One more setting in `review.json`, also given on the command line:
`"signingKey"`, the key file to sign with (`--key`). `--store-sign` names the store-sign program when it is
not `tools/build/store-sign`. Only store-sign reads the key file: the key is
never printed or written anywhere else.

The separate commands below still work as before.

### The Store Admin app: store_admin.py

The same work with buttons is the Store Admin app (`deki-store-admin`, a
Deki project). Each button runs `tools/store_admin.py`, which does one step
with the code above (`status`, `waiting`, `reject`, `remove`, `prepare`,
`push-store`, `live`, `build-website`) and answers in JSON.
Approving stays on the admin page, with the passkey: the app opens it in
the browser, and `prepare` checks each approval's passkey signature as
`publish` does. Each step after `prepare` checks the catalog again and that
it is the one the owner was shown (`--expect`, its SHA-256), so a push never
sends a catalog nobody saw.

Tests (6): `python -m unittest test_store_admin` in `tools/`.

Tests (16, with the real store-sign when it is built):
`python -m unittest test_publish_store` in `tools/`.

## Reviewing uploads: store_review.py

`tools/store_review.py` takes what developers send through the developer API
(deki-store-api) into the catalog. It runs on your computer with Python 3.10
or later and nothing else, and reads the uploads through Cloudflare's own API
with a token you make for it: D1 Write and Workers KV Storage Write on the
account, nothing more. It reads the token from `CLOUDFLARE_API_TOKEN` only.

```
python store_review.py --workspace C:/store-review list
python store_review.py --workspace C:/store-review fetch <upload id>
python store_review.py --workspace C:/store-review approve <upload id>
python store_review.py --workspace C:/store-review reject <upload id> --note "Why, for the developer."
python store_review.py --workspace C:/store-review pull <app id> --reason "Why, shown on devices."
python store_review.py --workspace C:/store-review publish
python store_review.py --workspace C:/store-review verify <app id> <family> [--target <system>]
python store_review.py --workspace C:/store-review unverify <app id> <family> [--target <system>]
```

`verify` marks that you ran an app on a device family yourself
(`lilygo-t-deck`, as `store_devices.yaml` names it: boards that are one
machine for an app share a family). The store shows it as Verified on every
model of the family, beside Tested (the developer ran it) and Unknown (it
fits, nobody said). It stays with new versions until you `unverify` it or the
developer leaves that family out. It changes only the catalog on this
computer: sign it and push as after a publish.

Day to day the decisions are made on the admin page (`admin.dekiengine.com`,
in deki-store-api), behind Cloudflare Access and a passkey. `publish` then
takes what was approved there, fetches and checks each upload here exactly as
`fetch` does, adds the ones that pass to the catalog, rejects the others with
the reason, does the pulls asked for there, and changes the device lists
developers asked to change. The admin page is online, so its approval is
never taken on trust: `publish` checks the passkey's signature of each
decision itself, against `"passkeys"` in `review.json` (the same list as the
admin page's `PASSKEYS`), with its own P-256 code (tested against signatures
made by WebCrypto, `proof_vectors.json`, made by `make_proof_vectors.mjs`).
The signature covers every field that goes into the catalog, so a row changed
after the approval publishes nothing, and each signature is used once
(`used-proofs.json` in the workspace). A decision without a valid signature
is left alone and reported.

The workspace is a private folder with `review.json` (the account, D1 and KV
ids, and `filesFolder`, the folder the store's files are published from). It
keeps each fetched upload with its report, and which developer owns each
published app id.

`fetch` downloads one upload and checks it as a stranger's: every field
again, the bytes against the SHA-256 the developer declared, each screenshot
decoded and written out again as a new PNG, and inside the file: a Tactility
app must be a plain tar with one `manifest.properties` and no entry that
leaves its folder or is a link, with no pax or GNU headers and no entry
larger than the file (the store app reads the manifest as Tactility does and
refuses the rest); a handheld app must be a zip without scripts (the store
app writes the launch script) whose entries do not share bytes. A file that
holds the store app's test key is a test build and is refused. It lists the functions a Tactility app
imports for you to read; they are not checked against an allowed list yet.

`approve` puts the file and pictures under `apps/<app id>/<version code>/`,
updates the catalog (a new version replaces the old file, which is deleted),
moves the sequence up by one and marks the upload approved. The catalog is
then unsigned: sign it with `store-sign`, then commit and push the files
folder. The tool never signs.

Tests (38), against a stand-in for Cloudflare that runs the developer API's
own migrations in SQLite (deki-store-api beside this repository):
`python -m unittest test_store_review` in `tools/`.

## Community

Questions, ideas and what you made with Deki: [the Deki Discord](https://dekiengine.com/discord/).

## Credits and licence

The code is under the Apache License 2.0 (`LICENSE`). The Inter and
JetBrains Mono fonts are under the SIL Open Font License 1.1 (`LICENSES/`).
See [CREDITS.md](CREDITS.md).

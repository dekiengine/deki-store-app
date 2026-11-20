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
   cannot be brought back by serving an old catalog.
3. Downloads a file and compares its SHA-256 with the catalog's before
   installing it.

One signature covers every byte a device installs, and the key that makes it
never leaves the owner's computer. Whoever controls the server the files sit
on can stop the store working, but cannot make a device install anything.

What the signature does not give:

- **Freshness without a clock.** A server can keep serving the catalog a
  device already has, so a removed app stays until the device sees a newer
  one. A catalog may carry `issued`, and a device with a clock can refuse a
  stale one.
- **A way to retire a key.** Both built-in keys are trusted for the life of
  the store app. Replacing a stolen key means releasing a new store app.

## The catalog code

```cpp
#include "catalog/StoreCatalog.h"

DekiStore::Catalog catalog;
const DekiStore::CatalogResult result =
    DekiStore::ReadCatalog(catalogText, signatureText, keys, keyCount, lastSequence, catalog);
```

- `lastSequence` is the larger of the last catalog the device accepted and a
  minimum built into the app: the sequence current when that release was
  made. A new or wiped device has stored nothing, and would otherwise take
  any catalog ever signed.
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
```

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
app must be a plain tar with `manifest.properties` and no entry that leaves
its folder or is a link; a handheld app must be a zip without scripts (the
store app writes the launch script). It lists the functions a Tactility app
imports for you to read; they are not checked against an allowed list yet.

`approve` puts the file and pictures under `apps/<app id>/<version code>/`,
updates the catalog (a new version replaces the old file, which is deleted),
moves the sequence up by one and marks the upload approved. The catalog is
then unsigned: sign it with `store-sign`, then commit and push the files
folder. The tool never signs.

Tests (34), against a stand-in for Cloudflare that runs the developer API's
own migrations in SQLite (deki-store-api beside this repository):
`python -m unittest test_store_review` in `tools/`.

## Community

Questions, ideas and what you made with Deki: [the Deki Discord](https://dekiengine.com/discord/).

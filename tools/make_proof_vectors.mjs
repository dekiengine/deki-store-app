// Makes proof_vectors.json for test_store_review.py: passkey signatures made
// by WebCrypto (as a browser makes them), over challenges made by the admin
// Worker's own challengeFor, so the review tool's own P-256 check and its
// challenge are tested against the real thing, not against themselves.
//
//   node --experimental-global-webcrypto make_proof_vectors.mjs <path to deki-store-api>
import { writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

const api = process.argv[2];
const { challengeFor } = await import(pathToFileURL(join(api, 'admin', 'src', 'admin.js')).href);
const b64 = (bytes) => Buffer.from(bytes).toString('base64url');
const sha = (data) => createHash('sha256').update(data).digest();

function toDer(raw) {
  const integer = (bytes) => {
    let start = 0;
    while (start < bytes.length - 1 && bytes[start] === 0) start++;
    let value = bytes.slice(start);
    if (value[0] & 0x80) value = Buffer.concat([Buffer.from([0]), value]);
    return Buffer.concat([Buffer.from([0x02, value.length]), value]);
  };
  const body = Buffer.concat([integer(Buffer.from(raw.slice(0, 32))), integer(Buffer.from(raw.slice(32)))]);
  return Buffer.concat([Buffer.from([0x30, body.length]), body]);
}

const pair = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, ['sign', 'verify']);
const passkey = { id: b64(crypto.getRandomValues(new Uint8Array(16))), publicKey: b64(new Uint8Array(await crypto.subtle.exportKey('spki', pair.publicKey))) };

async function proof(action, subject, purpose) {
  const nonce = b64(crypto.getRandomValues(new Uint8Array(32)));
  const challenge = await challengeFor(nonce, purpose);
  const client = Buffer.from(JSON.stringify({ type: 'webauthn.get', challenge, origin: 'https://admin.dekiengine.com', crossOrigin: false }));
  const authData = Buffer.concat([sha('admin.dekiengine.com'), Buffer.from([0x05]), Buffer.alloc(4)]);
  const raw = new Uint8Array(await crypto.subtle.sign({ name: 'ECDSA', hash: 'SHA-256' }, pair.privateKey, Buffer.concat([authData, sha(client)])));
  return { action, subject, purpose, nonce, credential_id: passkey.id, client_data: b64(client), authenticator_data: b64(authData), signature: b64(toDer(raw)) };
}

const upload = '00000000000000000000000000000001';
const sha256 = 'c'.repeat(64);
const vectors = {
  passkey,
  upload,
  sha256,
  approve: await proof('approve', upload, JSON.stringify(['approve', upload, sha256, 'Welcome, ゲーム été.\nTwo lines.'])),
  pull: await proof('pull', 'com.example.game', JSON.stringify(['pull', 'com.example.game', 'It sends data it did not say it would.'])),
  // Plain signatures of fixed messages, for the curve arithmetic alone.
  signatures: [],
};
for (const message of ['', 'deki', 'x'.repeat(1000)]) {
  const raw = new Uint8Array(await crypto.subtle.sign({ name: 'ECDSA', hash: 'SHA-256' }, pair.privateKey, Buffer.from(message)));
  vectors.signatures.push({ message, signature: b64(toDer(raw)) });
}
writeFileSync(new URL('./proof_vectors.json', import.meta.url), JSON.stringify(vectors, null, 2) + '\n');
console.log('wrote proof_vectors.json');

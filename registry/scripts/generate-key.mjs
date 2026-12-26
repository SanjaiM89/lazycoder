#!/usr/bin/env node
// Generates an Ed25519 signing keypair for the LazyCode MCP registry.
// The private key is written with 0600 permissions OUTSIDE the repository and
// must be provided to publish.mjs through MCP_REGISTRY_SIGNING_KEY (a path) or
// --key <path>. Only the public key (32 bytes, hex) is committed in
// src/agent/mcpregistry.cpp. Never commit or print the private key.
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';

const args = process.argv.slice(2);
const outIndex = args.indexOf('--out');
const outPath = outIndex >= 0 ? args[outIndex + 1] : '';
if (!outPath) {
  console.error('usage: node registry/scripts/generate-key.mjs --out <private-key.pem> [--key-id <id>]');
  process.exit(2);
}
const keyIdIndex = args.indexOf('--key-id');
const keyId = keyIdIndex >= 0 ? args[keyIdIndex + 1] : 'lazycoder-registry-2026-01';
if (fs.existsSync(outPath)) {
  console.error('Refusing to overwrite existing key:', outPath);
  process.exit(1);
}
const { publicKey, privateKey } = crypto.generateKeyPairSync('ed25519');
const spki = publicKey.export({ type: 'spki', format: 'der' });
const rawPublic = spki.subarray(spki.length - 32);
const pem = privateKey.export({ type: 'pkcs8', format: 'pem' });
fs.mkdirSync(path.dirname(outPath), { recursive: true, mode: 0o700 });
fs.writeFileSync(outPath, pem, { mode: 0o600 });
fs.chmodSync(outPath, 0o600);
console.log('Private key saved outside the repository:', outPath);
console.log('Key ID:    ', keyId);
console.log('Public key:', rawPublic.toString('hex'));
console.log('Public key (base64):', rawPublic.toString('base64'));
console.log('Next: put the public key hex into kRegistryPublicKeyHex in src/agent/mcpregistry.cpp,');
console.log('then run publish.mjs with MCP_REGISTRY_SIGNING_KEY set to the private key path.');

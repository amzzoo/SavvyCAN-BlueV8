// Issue #21: encrypts the default credentials for the EXE. BlueV8 opens them with the same password
// (BuiltInCredentials in r2client.cpp); the EXE carries neither the password nor the key.
//   node seal_credentials.mjs <output file>
// Environment: BLUEV8_CRED_PASSWORD, AFM_CHANNEL_TOKEN, R2ID, R2KEY. Nothing secret is printed.
// Output: nonce (12 bytes) | GCM tag (16) | AES-256-GCM(JSON), key = PBKDF2-HMAC-SHA256(password).
import { createCipheriv, pbkdf2Sync, randomBytes } from 'node:crypto';
import { writeFileSync } from 'node:fs';

// The same two values as in r2client.cpp. The salt is fixed so that a PC unlocked once (it keeps the
// key) also opens the next version made with the same password.
const SALT = 'BlueV8 built-in credentials v1';
const ITERATIONS = 600000;
// The ciphertext is public and can be guessed at offline without limit: a short password is a mistake.
const MIN_PASSWORD = 16;

const value = (name) => (process.env[name] ?? '').trim();
const fail = (message) => { console.error(message); process.exit(1); };

const output = process.argv[2];
if (!output) fail('usage: node seal_credentials.mjs <output file>');
const password = value('BLUEV8_CRED_PASSWORD').normalize('NFC');
if ([...password].length < MIN_PASSWORD) fail(`BLUEV8_CRED_PASSWORD: at least ${MIN_PASSWORD} characters, random`);
const credentials = {
  AFM_CHANNEL_TOKEN: value('AFM_CHANNEL_TOKEN'),
  r2_access_key_id: value('R2ID'),
  r2_secret_access_key: value('R2KEY'),
};
const missing = Object.keys(credentials).filter((name) => !credentials[name]);
if (missing.length) fail(`Missing credentials: ${missing.join(', ')}`);

const nonce = randomBytes(12);
const cipher = createCipheriv('aes-256-gcm', pbkdf2Sync(password, SALT, ITERATIONS, 32, 'sha256'), nonce);
const text = Buffer.concat([cipher.update(JSON.stringify(credentials), 'utf8'), cipher.final()]);
writeFileSync(output, Buffer.concat([nonce, cipher.getAuthTag(), text]));
console.log(`Sealed the default credentials: ${28 + text.length} bytes`);

import { createPrivateKey, randomUUID, sign } from 'node:crypto';
import { readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { setTimeout as delay } from 'node:timers/promises';

const endpoint = 'https://oauth2.googleapis.com/token';
const stateFile = '/tmp/prompt-airlock-credential-ready';
const credentialFile = '/credentials/provider.bin';

function headerValue(value) {
  if (typeof value !== 'string' || value.length === 0 || value.length > 4096 || /[^!-~]/.test(value)) {
    throw new Error('invalid credential');
  }
  return value;
}

export function credentialInput(env) {
  const { PA_PROVIDER_API_KEY: apiKey, PA_VERTEX_JSON: vertex,
    PA_VERTEX_CLIENT_EMAIL: email, PA_VERTEX_PRIVATE_KEY: privateKey } = env;
  if ([apiKey, vertex, email || privateKey].filter(Boolean).length !== 1) {
    throw new Error('set exactly one credential input');
  }
  if (apiKey) return { apiKey: headerValue(apiKey) };
  if (env.PA_PROVIDER_CREDENTIAL_MODE !== 'bearer') throw new Error('vertex requires bearer mode');
  const account = vertex ? JSON.parse(vertex) : {
    type: 'service_account', token_uri: endpoint, client_email: email,
    private_key: privateKey?.replaceAll('\\n', '\n'),
  };
  if (account?.type !== 'service_account' || account.token_uri !== endpoint ||
      typeof account.client_email !== 'string' || /\s/.test(account.client_email) ||
      !/^[^@]+@[^@]+$/.test(account.client_email)) {
    throw new Error('invalid service account');
  }
  const key = createPrivateKey(account.private_key);
  if (key.asymmetricKeyType !== 'rsa' || key.asymmetricKeyDetails.modulusLength < 2048) {
    throw new Error('invalid signing key');
  }
  return { account: { email: account.client_email, key } };
}

export async function issue({ email, key }, request = fetch, now = Date.now) {
  const started = now();
  const iat = Math.floor(started / 1000);
  const encode = (value) => Buffer.from(JSON.stringify(value)).toString('base64url');
  const claims = { iss: email, scope: 'https://www.googleapis.com/auth/cloud-platform', aud: endpoint, iat, exp: iat + 300 };
  const jwt = encode({ alg: 'RS256', typ: 'JWT' }) + '.' + encode(claims);
  const assertion = jwt + '.' + sign('RSA-SHA256', Buffer.from(jwt), key).toString('base64url');
  const response = await request(endpoint, { method: 'POST', redirect: 'error',
    body: new URLSearchParams({ grant_type: 'urn:ietf:params:oauth:grant-type:jwt-bearer', assertion }),
    signal: AbortSignal.timeout(10_000) });
  if (!response.ok) throw new Error('issuer rejected request');
  const { access_token, expires_in, token_type } = await response.json();
  if (typeof token_type !== 'string' || token_type.toLowerCase() !== 'bearer' ||
      !Number.isSafeInteger(expires_in) || expires_in <= 0 || expires_in > 3600) {
    throw new Error('invalid issuer response');
  }
  const lifetime = expires_in * 1000;
  return { token: headerValue(access_token), expires: started + lifetime,
    refresh: started + lifetime - Math.min(300_000, lifetime / 4) };
}

export function replaceCredential(path, token) {
  const temporary = path + '.' + randomUUID();
  try {
    writeFileSync(temporary, headerValue(token), { mode: 0o600, flag: 'wx' });
    renameSync(temporary, path);
  } finally {
    rmSync(temporary, { force: true });
  }
}

async function main() {
  if (process.argv[2] === 'health') {
    const expires = readFileSync(stateFile, 'utf8');
    process.exitCode = expires === 'static' || Number(expires) > Date.now() ? 0 : 1;
    return;
  }
  rmSync(stateFile, { force: true });
  const { apiKey, account } = credentialInput(process.env);
  if (apiKey) {
    replaceCredential(credentialFile, apiKey);
    writeFileSync(stateFile, 'static', { mode: 0o600 });
    await new Promise(() => setInterval(() => {}, 3_600_000));
    return;
  }
  while (true) {
    try {
      const { token, expires, refresh } = await issue(account);
      if (expires <= Date.now()) throw new Error('expired credential');
      replaceCredential(credentialFile, token);
      writeFileSync(stateFile, String(expires), { mode: 0o600 });
      await delay(Math.max(0, refresh - Date.now()));
    } catch {
      console.error('Provider token refresh failed. Retrying.');
      await delay(15_000);
    }
  }
}

if (process.argv[1] === new URL(import.meta.url).pathname) main().catch(() => {
  if (process.argv[2] !== 'health') console.error('Provider credential setup failed.');
  process.exitCode = 1;
});

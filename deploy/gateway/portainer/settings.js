// mongosh --nodb로 실행하며 상태 파일은 역할별 볼륨에 둡니다.
const fs = require('node:fs');
const crypto = require('node:crypto');
const env = process.env;
function save(path, value) {
  const temporary = path + '.' + crypto.randomUUID();
  try {
    fs.writeFileSync(temporary, value, { flag: 'wx', mode: 0o600 });
    fs.renameSync(temporary, path);
  } finally {
    fs.rmSync(temporary, { force: true });
  }
}
function provision() {
  const appFile = '/app-trust/settings.json';
  const hasApp = fs.existsSync(appFile);
  const legacy = !hasApp && fs.existsSync('/existing/.runtime-seeded');
  const saved = hasApp ? JSON.parse(fs.readFileSync(appFile, 'utf8')) : {};
  function secret(name, generate) {
    const value = env[name] || saved[name];
    if (value) return value;
    if (hasApp || legacy) throw new Error('Missing existing ' + name);
    return generate();
  }
  const settings = {};
  for (const [name, bytes] of [['CREDS_KEY', 32], ['CREDS_IV', 16], ['JWT_SECRET', 32], ['JWT_REFRESH_SECRET', 32], ['MONGO_APP_PASSWORD', 32]]) {
    const value = secret(name, () => crypto.randomBytes(bytes).toString('hex'));
    if (name.startsWith('CREDS_') && (value.length !== bytes * 2 || /[^a-f0-9]/i.test(value))) throw new Error('Invalid ' + name);
    settings[name] = value;
  }
  const token = secret('PROMPT_AIRLOCK_TOKEN', () => crypto.randomBytes(32).toString('base64url'));
  const hash = crypto.createHash('sha256').update(token).digest('hex');
  if (env.PA_ORIGIN_TOKEN_SHA256 && hash !== env.PA_ORIGIN_TOKEN_SHA256) throw new Error('Origin token hash mismatch');
  settings.PROMPT_AIRLOCK_TOKEN = token;
  settings.PA_DB_ID = saved.PA_DB_ID || crypto.randomUUID();
  const rootFile = '/db-auth/root-password';
  const root = env.MONGO_ROOT_PASSWORD || (fs.existsSync(rootFile) && fs.readFileSync(rootFile, 'utf8'));
  if (!root && (hasApp || legacy)) throw new Error('Missing existing MONGO_ROOT_PASSWORD');
  save(rootFile, root || crypto.randomBytes(32).toString('hex'));
  save('/db-auth/app-password', settings.MONGO_APP_PASSWORD);
  save('/db-auth/volume-id', settings.PA_DB_ID);
  save('/db-auth/adopt-existing', env.MONGO_APP_PASSWORD && env.MONGO_ROOT_PASSWORD ? 'yes' : 'no');
  save(appFile, JSON.stringify(settings));
  save('/seed/config.json', JSON.stringify({
    listen: { address: '127.0.0.1', port: 18743, certificate_chain: 'certs/server.pem', private_key: 'certs/server.key' },
    provider: { url: env.PA_PROVIDER_URL, model: env.PA_PROVIDER_MODEL,
      protocol: env.PA_PROVIDER_PROTOCOL || 'chat_completions', credential_mode: env.PA_PROVIDER_CREDENTIAL_MODE || 'bearer',
      credential_file: '/run/provider-credential/provider.bin', trust_file: 'certs/provider-ca.pem', rate_limit_retries: 5 },
    origins: [{ name: 'librechat', grade_policy: 'o-only', token_sha256: hash }],
    internal_terms: [], output_token_cap: 4096, compat: { chat_app: true },
  }));
}
provision();

import { createHash, randomBytes } from 'node:crypto';
import { writeFileSync } from 'node:fs';

// 새 스택의 내부 자격을 한 번에 생성합니다. 기존 키 파일 덮어쓰기는 거부합니다.
const [output, ...extra] = process.argv.slice(2);
if (!output || extra.length) {
  console.error('Usage: node new-portainer-env.mjs <new-env-file>');
  process.exit(2);
}

const hex = bytes => randomBytes(bytes).toString('hex');
const token = randomBytes(32).toString('base64url');
const settings = {
  PA_DATA_ROOT: '',
  PA_FETCH_MODELS: 'true',
  ALLOW_REGISTRATION: 'true',
  PROMPT_AIRLOCK_TOKEN: token,
  PA_ORIGIN_TOKEN_SHA256: createHash('sha256').update(token).digest('hex'),
  CREDS_KEY: hex(32),
  CREDS_IV: hex(16),
  JWT_SECRET: hex(32),
  JWT_REFRESH_SECRET: hex(32),
  MONGO_APP_PASSWORD: hex(32),
  MONGO_ROOT_PASSWORD: hex(32),
};

const lines = Object.entries(settings).map(([name, value]) => name + '=' + value);
writeFileSync(output, lines.join('\n') + '\n', { flag: 'wx', mode: 0o600 });

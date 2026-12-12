import assert from 'node:assert/strict';
import { createHash, generateKeyPairSync, verify } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { mkdtempSync, readFileSync, rmdirSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { createRequire } from 'node:module';
import { runInNewContext } from 'node:vm';
import { checkVersions, inspectLinks } from './check-repo-contracts.mjs';

const portainerStack = readFileSync(new URL('../../deploy/librechat/compose.portainer.yaml', import.meta.url), 'utf8').replaceAll('\r\n', '\n');

test('이미지 초기화는 새 키를 한 번만 만들고 기존 설치의 자격 누락은 거부한다', () => {
  const source = readFileSync(new URL('../../deploy/gateway/portainer/settings.js', import.meta.url), 'utf8');
  const files = new Map();
  const fs = {
    existsSync: path => files.has(path),
    readFileSync: path => files.get(path),
    writeFileSync: (path, value, options) => {
      assert.equal(options.mode, 0o600);
      files.set(path, value);
    },
    renameSync: (from, to) => { files.set(to, files.get(from)); files.delete(from); },
    rmSync: path => files.delete(path),
  };
  const load = createRequire(import.meta.url);
  const provision = env => runInNewContext(source, {
    require: name => name === 'node:fs' ? fs : load(name), process: { env },
  });
  files.set('/existing/.runtime-seeded', '1');
  assert.throws(() => provision({}), /Missing existing/);
  files.clear();
  provision({});
  const first = [...files.values()];
  const app = JSON.parse(files.get('/app-trust/settings.json'));
  assert.ok(/^[a-f0-9]{64}$/.test(app.CREDS_KEY) && /^[a-f0-9]{32}$/.test(app.CREDS_IV));
  assert.ok(files.get('/db-auth/app-password') === app.MONGO_APP_PASSWORD);
  assert.ok(!files.get('/app-trust/settings.json').includes(files.get('/db-auth/root-password')));
  const config = JSON.parse(files.get('/seed/config.json'));
  assert.ok(config.origins[0].token_sha256 === createHash('sha256').update(app.PROMPT_AIRLOCK_TOKEN).digest('hex'));
  provision({});
  assert.ok(first.every((value, index) => value === [...files.values()][index]));
});

test('신규 스택의 자격 길이와 토큰 쌍을 확인하고 기존 파일 덮어쓰기를 거부한다', () => {
  const dir = mkdtempSync(join(tmpdir(), 'pa-fresh-env-'));
  const file = join(dir, 'fresh.env');
  const generator = fileURLToPath(new URL('../../deploy/librechat/new-portainer-env.mjs', import.meta.url));
  const run = () => spawnSync(process.execPath, [generator, file]);
  try {
    assert.equal(run().status, 0);
    const original = readFileSync(file, 'utf8');
    const values = Object.fromEntries(original.trimEnd().split('\n').map(line => line.split('=')));
    assert.ok(/^[0-9a-f]{32}$/.test(values.CREDS_IV));
    const secrets = ['CREDS_KEY', 'JWT_SECRET', 'JWT_REFRESH_SECRET', 'MONGO_APP_PASSWORD', 'MONGO_ROOT_PASSWORD'].map(name => values[name]);
    assert.ok(secrets.every(value => /^[0-9a-f]{64}$/.test(value)));
    assert.equal(new Set(secrets).size, secrets.length);
    assert.ok(/^[\w-]{43}$/.test(values.PROMPT_AIRLOCK_TOKEN));
    assert.ok(createHash('sha256').update(values.PROMPT_AIRLOCK_TOKEN).digest('hex') === values.PA_ORIGIN_TOKEN_SHA256);
    assert.notEqual(run().status, 0);
    assert.ok(readFileSync(file, 'utf8') === original);
  } finally {
    rmSync(file, { force: true });
    rmdirSync(dir);
  }
});

test('깨진 경로와 앵커를 잡고 정상 경로와 앵커를 허용한다', () => {
  const files = new Map([
    ['README.md', '[정상](docs/guide.md#설치-방법-1)\n[누락](docs/empty.md)\n[오타](docs/guide.md#설치-절차)\n'],
    ['docs/guide.md', '# 설치 방법\n# 설치 방법\n\n```md\n[예제](여기에-있는-링크는-제외.md)\n```\n'],
  ]);
  assert.deepEqual(inspectLinks([...files.keys()], (name) => files.get(name)), {
    examined: 3,
    problems: ['README.md → docs/empty.md', 'README.md → docs/guide.md#설치-절차'],
  });
});

test('CMake·vcpkg·Cargo 표기와 잠금 파일 버전을 대조한다', () => {
  const data = {
    'CMakeLists.txt': 'project(prompt_airlock VERSION 0.1.0 LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nset(CMAKE_CXX_STANDARD_REQUIRED ON)',
    'vcpkg.json': JSON.stringify({ version: '0.1.0', 'builtin-baseline': 'a'.repeat(40) }),
    'vault/Cargo.toml': '[workspace.package]\nversion = "0.1.0"\n',
    'vault/Cargo.lock': '[[package]]\nname = "prompt-airlock-vault"\nversion = "0.1.0"\n',
    'vault/rust-toolchain.toml': '[toolchain]\nchannel = "1.99.0"\n',
  };
  assert.equal(checkVersions((name) => data[name]), '0.1.0');
  data['vault/Cargo.lock'] = data['vault/Cargo.lock'].replace('0.1.0', '0.2.0');
  assert.throws(() => checkVersions((name) => data[name]), /manifest_version/);
});

test('Portainer 스택은 NAS 경로를 생략하면 선언된 Docker 볼륨을 연결한다', () => {
  const stack = portainerStack;
  assert.doesNotMatch(stack, /^include:/m);
  assert.doesNotMatch(stack, /^\s*(?:-\s+)?<<:/m);
  const volumeBlocks = stack.matchAll(/^    volumes:\r?\n((?:^ {6,}[^\r\n]+\r?\n)+)/gm);
  const entries = [...volumeBlocks].flatMap(([, block]) => [...block.matchAll(/^      - (.+)$/gm)]);
  const mounts = entries.map(([, entry]) => entry);
  const switches = mounts.filter((entry) => entry.startsWith('"${PA_DATA_ROOT:'));
  const sources = switches.map((entry) => {
    const [, volume, folder] = entry.match(/^"\$\{PA_DATA_ROOT:-([a-z_]+)\}\$\{PA_DATA_ROOT:\+\/([a-z-]+)\}:\/[^\s]+"$/);
    assert.match(stack, new RegExp(`^  ${volume}:$`, 'm'));
    return `${volume}/${folder}`;
  });
  assert.equal(switches.length, 19);
  assert.deepEqual([...new Set(sources)].sort(), [
    'app_trust/app-trust', 'gateway_audit/gateway-audit', 'gateway_input/gateway-input',
    'gateway_models/models', 'gateway_runtime/gateway-runtime', 'librechat_uploads/uploads', 'mongodb_data/mongo',
  ]);
  assert.doesNotMatch(stack, /\$\{PA_DATA_ROOT:\?/);
  assert.equal(mounts.filter((entry) => entry === 'type: volume').length, 2);
});

test('Portainer 모델 가져오기는 빌드와 동일한 커밋과 해시를 사용한다', () => {
  const stack = readFileSync(new URL('../../deploy/gateway/portainer/models.sh', import.meta.url), 'utf8');
  const cmake = readFileSync(new URL('../../cmake/NerModel.cmake', import.meta.url), 'utf8');
  const commit = cmake.match(/set\(PA_NER_COMMIT ([a-f0-9]{40})\)/)?.[1];
  const files = [...cmake.matchAll(/^\s*"([^|]+)\|[^|]+\|([a-f0-9]{64})"/gm)];
  assert.ok(commit);
  assert.ok(stack.includes('/resolve/' + commit));
  assert.equal(files.length, 3);
  for (const [, name, digest] of files) assert.ok(stack.includes(digest + '  ' + name));
});

test('Portainer 서비스는 브리지 하나를 공유하고 웹 포트만 게시한다', () => {
  const env = readFileSync(new URL('../../deploy/librechat/portainer.env.example', import.meta.url), 'utf8');
  const app = portainerStack.split(/^  mongodb:/m)[0];
  const webPort = '${PA_WEB_PORT:-3080}';
  const webUrl = '${PA_WEB_URL:-http://${PA_WEB_BIND_IP:-127.0.0.1}:' + webPort + '}';
  assert.ok(app.includes(`PORT: "${webPort}"`));
  assert.ok(app.includes(`DOMAIN_CLIENT: "${webUrl}"`));
  assert.ok(app.includes('"${PA_WEB_BIND_IP:-127.0.0.1}:' + webPort + ':' + webPort + '"'));
  assert.equal([...portainerStack.matchAll(/^    ports:/gm)].length, 1);
  assert.doesNotMatch(portainerStack, /^    network_mode:/m);
  assert.match(portainerStack, /^networks:\s+default: \{\}/m);
  assert.ok(portainerStack.includes('https://gateway:18743/v1'));
  assert.ok(portainerStack.includes('-verify_hostname gateway'));
  assert.ok(portainerStack.includes("SESSION_COOKIE_SECURE: /^http:/i.test(process.env.DOMAIN_CLIENT) ? 'false' : 'true'"));
  assert.match(app, /^      gateway-config: \{condition: service_completed_successfully\}$/m);
  assert.doesNotMatch(app, /^      gateway:/m);
  assert.match(env, /^PA_WEB_PORT=3080$/m);
  assert.ok(app.includes('${PA_WEB_BIND_IP_2:-${PA_WEB_BIND_IP:-127.0.0.1}}:${PA_WEB_PORT:-3080}:${PA_WEB_PORT:-3080}'));
  assert.match(env, /^PA_WEB_BIND_IP_2=$/m);
  assert.match(env, /^PA_PROVIDER_PROTOCOL=generate_content$/m);
});

test('Portainer 스택은 세 가지 이미지 태그를 직접 사용한다', () => {
  const images = [...portainerStack.matchAll(/^    image: (\S+)$/gm)].map(([, image]) => image);
  assert.equal(images.length, 8);
  const gatewayImage = 'pjjpjj111/prompt-airlock:latest';
  assert.deepEqual([...new Set(images)].sort(), ['${PA_MONGO_IMAGE:-mongo:8.0.40}', 'librechat/librechat:v0.8.9', gatewayImage]);
  assert.equal(images.filter((image) => image === gatewayImage).length, 2);
  assert.equal(images.filter(image => image === '${PA_MONGO_IMAGE:-mongo:8.0.40}').length, 2);
  for (const service of ['gateway', 'gateway-volumes']) {
    assert.ok(portainerStack.includes(`  ${service}:\n    image: ${gatewayImage}\n    pull_policy: always\n`));
  }
  assert.doesNotMatch(portainerStack, /PA_GATEWAY_VERSION/);
});

test('Portainer 자격 발급, 만료와 입력 오류를 합성 자격으로 확인한다', async () => {
  const { credentialInput, issue, replaceCredential } = await import('../../deploy/gateway/portainer/credential.mjs');
  const { privateKey, publicKey } = generateKeyPairSync('rsa', { modulusLength: 2048 });
  const pem = privateKey.export({ type: 'pkcs8', format: 'pem' });
  const email = 'service@example.test';
  const endpoint = 'https://oauth2.googleapis.com/token';
  const vertex = { type: 'service_account', client_email: email, private_key: pem, token_uri: endpoint };
  const mode = { PA_PROVIDER_CREDENTIAL_MODE: 'bearer' };
  const { account } = credentialInput({ ...mode, PA_VERTEX_JSON: JSON.stringify(vertex) });
  assert.equal(credentialInput({ ...mode, PA_VERTEX_CLIENT_EMAIL: email,
    PA_VERTEX_PRIVATE_KEY: pem.replaceAll('\n', '\\n') }).account.key.export({ type: 'pkcs8', format: 'pem' }), pem);
  assert.deepEqual(credentialInput({ PA_PROVIDER_API_KEY: 'synthetic-key' }), { apiKey: 'synthetic-key' });
  assert.throws(() => credentialInput({}));
  assert.throws(() => credentialInput({ PA_PROVIDER_API_KEY: 'synthetic\n' }));
  assert.throws(() => credentialInput({ ...mode, PA_VERTEX_JSON: JSON.stringify(vertex), PA_PROVIDER_API_KEY: 'other' }));
  assert.throws(() => credentialInput({ ...mode, PA_VERTEX_CLIENT_EMAIL: email }));
  assert.throws(() => credentialInput({ ...mode, PA_VERTEX_JSON: JSON.stringify({ ...vertex, token_uri: 'https://bad.example.test' }) }));
  assert.throws(() => credentialInput({ PA_PROVIDER_CREDENTIAL_MODE: 'api_key_header', PA_VERTEX_JSON: JSON.stringify(vertex) }));

  const now = 1_800_000_000_000;
  const result = await issue(account, async (url, options) => {
    assert.equal(url, endpoint);
    assert.equal(options.method, 'POST');
    assert.equal(options.redirect, 'error');
    assert.equal(options.body.get('grant_type'), 'urn:ietf:params:oauth:grant-type:jwt-bearer');
    const [header, claims, signature] = options.body.get('assertion').split('.');
    assert.ok(verify('RSA-SHA256', Buffer.from(header + '.' + claims), publicKey, Buffer.from(signature, 'base64url')));
    assert.deepEqual(JSON.parse(Buffer.from(claims, 'base64url')), { iss: email, aud: endpoint,
      scope: 'https://www.googleapis.com/auth/cloud-platform', iat: now / 1000, exp: now / 1000 + 300 });
    return Response.json({ access_token: 'synthetic-token', token_type: 'Bearer', expires_in: 3600 });
  }, () => now);
  assert.deepEqual(result, { token: 'synthetic-token', expires: now + 3_600_000, refresh: now + 3_300_000 });
  await assert.rejects(issue(account, async () => new Response(null, { status: 400 })));
  await assert.rejects(issue(account, async () => Response.json({ access_token: 'x', token_type: 'Bearer', expires_in: 0 })));

  const directory = mkdtempSync(join(tmpdir(), 'pa-portainer-credential-'));
  try {
    const file = join(directory, 'provider.bin');
    replaceCredential(file, result.token);
    assert.throws(() => replaceCredential(file, 'bad\ninput'));
    assert.equal(readFileSync(file, 'utf8'), result.token);
    replaceCredential(file, 'synthetic-replacement');
    assert.equal(readFileSync(file, 'utf8'), 'synthetic-replacement');
  } finally {
    rmSync(join(directory, 'provider.bin'), { force: true });
    rmdirSync(directory);
  }
});

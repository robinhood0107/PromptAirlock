import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { checkVersions, inspectLinks } from './check-repo-contracts.mjs';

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

test('Portainer 스택은 각 볼륨에 바인드 유형을 명시한다', () => {
  const file = new URL('../../deploy/librechat/compose.portainer.yaml', import.meta.url);
  const stack = readFileSync(file, 'utf8');
  assert.doesNotMatch(stack, /^\s*(?:-\s+)?<<:/m);
  const volumeBlocks = stack.matchAll(/^    volumes:\r?\n((?:^ {6,}[^\r\n]+\r?\n)+)/gm);
  const entries = [...volumeBlocks].flatMap(([, block]) => [...block.matchAll(/^      - (.+)$/gm)]);
  assert.equal(entries.length, 11);
  for (const [, entry] of entries) assert.equal(entry, 'type: bind');
});

test('Portainer 모델 가져오기는 빌드와 동일한 커밋과 해시를 사용한다', () => {
  const stack = readFileSync(new URL('../../deploy/librechat/compose.portainer.yaml', import.meta.url), 'utf8');
  const cmake = readFileSync(new URL('../../cmake/NerModel.cmake', import.meta.url), 'utf8');
  const commit = cmake.match(/set\(PA_NER_COMMIT ([a-f0-9]{40})\)/)?.[1];
  const files = [...cmake.matchAll(/^\s*"([^|]+)\|[^|]+\|([a-f0-9]{64})"/gm)];
  assert.ok(commit);
  assert.ok(stack.includes('/resolve/' + commit));
  assert.equal(files.length, 3);
  for (const [, name, digest] of files) assert.ok(stack.includes(digest + '  ' + name));
});

test('Portainer 앱 주소와 포트의 기본값이 일치하고 수신 주소는 루프백이다', () => {
  const stack = readFileSync(new URL('../../deploy/librechat/compose.portainer.yaml', import.meta.url), 'utf8');
  const env = readFileSync(new URL('../../deploy/librechat/portainer.env.example', import.meta.url), 'utf8');
  const app = stack.split(/^  mongodb:/m)[0];
  const webPort = '${PA_WEB_PORT:-3080}';
  const webUrl = '${PA_WEB_URL:-http://127.0.0.1:' + webPort + '}';
  assert.ok(app.includes(`PORT: "${webPort}"`));
  assert.ok(app.includes(`DOMAIN_CLIENT: "${webUrl}"`));
  assert.ok(app.includes(`DOMAIN_SERVER: "${webUrl}"`));
  assert.match(app, /^      HOST: 127\.0\.0\.1$/m);
  assert.match(env, /^PA_WEB_PORT=3080$/m);
});

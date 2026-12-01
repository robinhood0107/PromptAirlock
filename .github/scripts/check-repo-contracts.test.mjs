import assert from 'node:assert/strict';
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

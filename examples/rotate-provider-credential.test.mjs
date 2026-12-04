import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync, rmdirSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { rotateCredential, rotationStatus } from './rotate-provider-credential.mjs';

function fixture(t) {
  const root = mkdtempSync(join(tmpdir(), 'pa-rotation-'));
  const credential = join(root, 'credential.bin');
  const metadata = credential + '.rotation.json';
  t.after(() => {
    rmSync(credential, { force: true });
    rmSync(metadata, { force: true });
    rmSync(credential + '.config.json', { force: true });
    rmdirSync(root);
  });
  return { credential, metadata };
}

test('갱신 필요와 만료는 발급 기한에서 계산하고 자격 변경은 감지한다', async (t) => {
  const { credential, metadata } = fixture(t);
  const start = 1_800_000_000_000;
  const expiresAt = start + 3_600_000;
  const secret = 'synthetic-a';
  assert.equal(rotationStatus(credential, start).state, 'unknown');
  await rotateCredential({ gateway: 'fixture', credential, now: () => start,
    issue: async () => ({ accessToken: secret, expiresAt }),
    run: (exe, args, options) => {
      assert.equal(exe, 'fixture');
      assert.deepEqual(args, ['protect-credential', '-', credential]);
      assert.equal(options.input, secret);
      assert.deepEqual(options.stdio, ['pipe', 'ignore', 'ignore']);
      writeFileSync(credential, 'protected-fixture');
      return { status: 0 };
    } });
  assert.equal(readFileSync(metadata, 'utf8').includes(secret), false);
  assert.deepEqual(rotationStatus(credential, expiresAt - 300_001), { state: 'healthy', expiresAt });
  assert.deepEqual(rotationStatus(credential, expiresAt - 300_000), { state: 'due', expiresAt });
  assert.deepEqual(rotationStatus(credential, expiresAt), { state: 'expired', expiresAt });
  assert.equal(rotationStatus(credential, start - 1).state, 'unknown');
  writeFileSync(credential, 'different-protected-fixture');
  assert.equal(rotationStatus(credential, start).state, 'unknown');
});

test('발급 거절이나 임박한 만료는 저장을 부르지 않고 저장 실패는 상태를 보존한다', async (t) => {
  const { credential, metadata } = fixture(t);
  const now = 1_800_000_000_000;
  const valid = { accessToken: 'synthetic-a', expiresAt: now + 3_600_000 };
  const options = { gateway: 'fixture', credential, now: () => now };
  await rotateCredential({ ...options, issue: () => valid, run: () => {
    writeFileSync(credential, 'protected-fixture');
    return { status: 0 };
  } });
  const before = readFileSync(metadata);
  for (const issued of [{ ...valid, expiresAt: now + 1000 }, { ...valid, accessToken: 'bad\nvalue' }]) {
    await assert.rejects(rotateCredential({ ...options, issue: () => issued,
      run: () => assert.fail('unexpected credential write') }), /invalid_issued_credential/);
  }
  await assert.rejects(rotateCredential({ ...options, issue: () => valid, run: () => ({ status: 1 }) }),
    /credential_store_failed/);
  assert.deepEqual(readFileSync(metadata), before);
  assert.equal(readFileSync(credential, 'utf8'), 'protected-fixture');
});

test('네이티브 보호 파일을 합성 토큰으로 교체한다', async (t) => {
  const gateway = process.env.PA_ROTATION_TEST_GATEWAY;
  if (!gateway) return t.skip('gateway executable not supplied');
  const { credential, metadata } = fixture(t);
  const issue = (accessToken) => ({ accessToken, expiresAt: Date.now() + 3_600_000 });
  await rotateCredential({ gateway, credential, issue: () => issue('synthetic-a') });
  const previous = readFileSync(credential);
  assert.equal(rotationStatus(credential).state, 'healthy');
  await rotateCredential({ gateway, credential, issue: () => issue('synthetic-token-b') });
  assert.notDeepEqual(readFileSync(credential), previous);
  assert.equal(rotationStatus(credential).state, 'healthy');
  if (process.platform !== 'win32') {
    assert.equal(statSync(credential).mode & 0o777, 0o600);
    assert.equal(statSync(metadata).mode & 0o777, 0o600);
  }
});

test('명령줄은 기한에 맞춰 갱신하고 비밀값을 출력하지 않는다', async (t) => {
  const gateway = process.env.PA_ROTATION_TEST_GATEWAY;
  if (!gateway) return t.skip('gateway executable not supplied');
  const { credential, metadata } = fixture(t);
  const config = credential + '.config.json';
  const secret = 'synthetic-issuer-token';
  writeFileSync(config, JSON.stringify({ gateway, credential, issuer: { executable: process.execPath,
    args: ['-e', `console.log(JSON.stringify({accessToken:${JSON.stringify(secret)},expiresAt:Date.now()+3600000}))`] } }));
  const script = fileURLToPath(new URL('./rotate-provider-credential.mjs', import.meta.url));
  const call = (mode) => spawnSync(process.execPath, [script, mode, config], { encoding: 'utf8', timeout: 20_000 });
  assert.equal(call('status').status, 2);
  const refreshed = call('refresh');
  assert.equal(refreshed.status, 0);
  assert.equal(JSON.parse(refreshed.stdout).state, 'healthy');
  assert.equal((refreshed.stdout + refreshed.stderr).includes(secret), false);
  const firstMetadata = readFileSync(metadata, 'utf8');
  assert.equal(call('refresh').status, 0);
  assert.equal(readFileSync(metadata, 'utf8'), firstMetadata);
  writeFileSync(metadata, JSON.stringify({ ...JSON.parse(firstMetadata),
    writtenAt: Date.now() - 3_600_000, expiresAt: Date.now() - 1 }));
  assert.equal(JSON.parse(call('status').stdout).state, 'expired');
  assert.equal(call('refresh').status, 0);
  assert.equal(JSON.parse(call('status').stdout).state, 'healthy');
});

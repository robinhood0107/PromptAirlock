import { spawnSync } from 'node:child_process';
import { randomUUID } from 'node:crypto';
import { lstatSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { isAbsolute, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const readJson = (file) => JSON.parse(readFileSync(file, 'utf8'));
const stateFile = (credential) => credential + '.rotation.json';

function credentialVersion(credential) {
  const stat = lstatSync(credential, { bigint: true });
  if (!stat.isFile()) throw new Error('invalid_credential_file');
  return [stat.dev, stat.ino, stat.size, stat.mtimeNs].join(':');
}

export function rotationStatus(credential, now = Date.now()) {
  try {
    const state = readJson(stateFile(credential));
    const { writtenAt, expiresAt, credentialVersion: version } = state;
    if (!Number.isSafeInteger(writtenAt) || !Number.isSafeInteger(expiresAt) ||
        writtenAt > now || expiresAt <= writtenAt || version !== credentialVersion(credential)) {
      return { state: 'unknown' };
    }
    const remainingMs = expiresAt - now;
    if (remainingMs <= 0) return { state: 'expired', expiresAt };
    const margin = Math.min(300_000, Math.floor((expiresAt - writtenAt) / 4));
    return { state: remainingMs <= margin ? 'due' : 'healthy', expiresAt };
  } catch {
    return { state: 'unknown' };
  }
}

export async function rotateCredential({ issue, gateway, credential, run = spawnSync, now = Date.now }) {
  const { accessToken, expiresAt } = await issue();
  if (typeof accessToken !== 'string' || accessToken.length > 4096 ||
      !/^[A-Za-z0-9._~+/=-]+(?![\s\S])/.test(accessToken) ||
      !Number.isSafeInteger(expiresAt) || expiresAt - now() < 60_000) {
    throw new Error('invalid_issued_credential');
  }

  const result = run(gateway, ['protect-credential', '-', credential], {
    input: accessToken, stdio: ['pipe', 'ignore', 'ignore'], timeout: 5000, windowsHide: true,
  });
  if (result.status !== 0) throw new Error('credential_store_failed');

  // 자격이 바뀐 뒤에만 그 파일에 해당하는 만료 정보를 게시한다.
  const target = stateFile(credential);
  const temp = target + '.' + randomUUID();
  const state = { writtenAt: now(), expiresAt, credentialVersion: credentialVersion(credential) };
  writeFileSync(temp, JSON.stringify(state) + '\n', { flag: 'wx', mode: 0o600 });
  try {
    renameSync(temp, target);
  } finally {
    rmSync(temp, { force: true });
  }
}

function issueFromCommand(command, args) {
  const result = spawnSync(command, args, {
    stdio: ['ignore', 'pipe', 'ignore'], encoding: 'utf8', timeout: 20_000, maxBuffer: 16_384, windowsHide: true,
  });
  if (result.status !== 0) throw new Error('credential_issuer_failed');
  return JSON.parse(result.stdout);
}

async function main() {
  const [mode, file] = process.argv.slice(2);
  if ((mode !== 'status' && mode !== 'refresh') || !file) throw new Error('invalid_rotation_command');
  const { gateway, credential, issuer } = readJson(file);
  if (![gateway, credential, issuer?.executable].every((value) => typeof value === 'string' && isAbsolute(value)) ||
      !Array.isArray(issuer.args) || issuer.args.some((value) => typeof value !== 'string')) {
    throw new Error('invalid_rotation_config');
  }

  const previous = rotationStatus(credential);
  if (mode === 'refresh' && previous.state !== 'healthy') {
    await rotateCredential({ issue: () => issueFromCommand(issuer.executable, issuer.args), gateway, credential });
  }
  const status = rotationStatus(credential);
  console.log(JSON.stringify(status));
  if (status.state !== 'healthy') process.exitCode = 2;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  try {
    await main();
  } catch {
    console.error('credential_rotation_failed');
    process.exitCode = 1;
  }
}

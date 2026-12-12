import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, rmSync, copyFileSync, mkdirSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';
import { inspectCommandEvent } from '../../.githooks/command-guard.mjs';
import { checkFiles } from './check-publication-text.mjs';
import { createPolicy, paginate } from './publication-policy.mjs';
import { auditEvent, auditPull, auditPush, auditWorkflowPulls, makeApi, runAudit } from './run-publication-policy.mjs';

const pattern = 'sampletool|co[- ]?authored[- ]?by\\s*:|generated\\s+by';
const policy = createPolicy(pattern);
const sha = 'a'.repeat(40);
const treeSha = 'b'.repeat(40);
const blobSha = 'c'.repeat(40);

test('command guard allows ordinary commands and hook configuration reads', () => {
  for (const command of ['git status --short', 'git commit -m "fix: validate input"', 'git push origin main',
    'git config --get core.hooksPath', 'git config --show-origin --get core.hooksPath',
    'git config --get-all core.hooksPath', 'git config --list']) {
    inspectCommandEvent({ tool_name: 'Bash', tool_input: { command } });
  }
});

test('command guard rejects bypasses and chained hook configuration changes', () => {
  for (const command of ['git commit --no-verify', 'git push --no-verify', 'git commit -n', 'git commit -an',
    'git.exe commit -n', 'git -c core.hooksPath=/tmp/hooks status',
    'git config core.hooksPath /tmp/hooks', 'git config --unset core.hooksPath',
    'git config --get core.hooksPath && git config core.hooksPath /tmp/hooks',
    'git config --get core.hooksPath\ngit -c core.hooksPath=/tmp/hooks status']) {
    assert.throws(() => inspectCommandEvent({ tool_name: 'Bash', tool_input: { command } }));
  }
});

test('command guard rejects missing or malformed shell input', () => {
  for (const input of [null, {}, { tool_input: {} }, { tool_input: { command: 7 } },
    { tool_input: { command: '' } }]) assert.throws(() => inspectCommandEvent(input));
});

test('command guard CLI works from a path containing spaces and non-ASCII characters', () => {
  const root = mkdtempSync(path.join(tmpdir(), '명령 검사 '));
  try {
    const script = path.join(root, '명령 검사.mjs');
    copyFileSync(fileURLToPath(new URL('../../.githooks/command-guard.mjs', import.meta.url)), script);
    for (const [input, expected] of [
      [JSON.stringify({ tool_name: 'Bash', tool_input: { command: 'git status' } }), 0],
      [JSON.stringify({ tool_name: 'Bash', tool_input: { command: 'git commit -n' } }), 2],
      ['{', 2], ['', 2],
    ]) {
      const result = spawnSync(process.execPath, [script], { input, encoding: 'utf8' });
      assert.equal(result.status, expected);
      assert.doesNotMatch(result.stderr, /git commit/);
    }
  } finally { rmSync(root, { recursive: true, force: true }); }
});

test('text checker handles spaces and non-ASCII paths with the local policy', () => {
  const root = mkdtempSync(path.join(tmpdir(), '공개 검사 '));
  try {
    writeFileSync(path.join(root, '.publication-policy.local.json'), JSON.stringify({ pattern }));
    const file = path.join(root, '검사 글.md');
    writeFileSync(file, '중립적인 변경 설명');
    checkFiles([file], root, {});
    writeFileSync(file, 'SampleTool');
    assert.throws(() => checkFiles([file], root, {}));
  } finally { rmSync(root, { recursive: true, force: true }); }
});

test('text checker fails closed for missing policy, invalid configuration and missing files', () => {
  const root = mkdtempSync(path.join(tmpdir(), 'publication-check-'));
  try {
    const file = path.join(root, 'text.md');
    writeFileSync(file, 'neutral');
    assert.throws(() => checkFiles([], root, {}));
    assert.throws(() => checkFiles([file], root, {}));
    checkFiles([file], root, { PUBLICATION_DENY_PATTERN: pattern });
    assert.throws(() => checkFiles([path.join(root, 'missing.md')], root, { PUBLICATION_DENY_PATTERN: pattern }));
    writeFileSync(path.join(root, '.publication-policy.local.json'), '{');
    assert.throws(() => checkFiles([file], root, { PUBLICATION_DENY_PATTERN: pattern }));
  } finally { rmSync(root, { recursive: true, force: true }); }
});

test('neutral changes and approved branches pass', () => {
  policy.inspectText('fix: repair request validation');
  for (const branch of ['main', 'feature/domain-core', 'fix/parser', 'docs/license', 'chore/checks', 'spike/runtime', 'release/demo-1']) {
    policy.inspectBranch(branch);
  }
  policy.inspectTag('v1.2.3');
});

test('all text-bearing metadata fields reject attribution', () => {
  for (const key of ['message', 'name', 'email', 'title', 'body', 'description', 'login', 'ref', 'tag_name', 'path']) {
    assert.throws(() => policy.inspectMetadata({ outer: [{ [key]: 'SampleTool' }] }), /violation/);
  }
  assert.throws(() => policy.inspectText(`${['Co', 'Authored', 'By'].join('-')}: Example`), /violation/);
  assert.throws(() => policy.inspectText(['Generated', 'by', 'Example'].join(' ')), /violation/);
  assert.throws(() => policy.inspectMetadata({ topics: ['SampleTool'] }), /violation/);
});

test('case, fullwidth characters and invisible formatting cannot bypass the policy', () => {
  for (const value of ['SAMPLETOOL', 'ＳａｍｐｌｅＴｏｏｌ', 'Sample\u200bTool']) {
    assert.throws(() => policy.inspectText(value), /violation/);
  }
});

test('configuration errors fail closed without echoing the pattern', () => {
  for (const value of ['', undefined, '[', '.*']) assert.throws(() => createPolicy(value));
  try { policy.inspectText('SampleTool private text'); }
  catch (error) { assert.doesNotMatch(error.message, /SampleTool|private text/); }
});

test('unapproved ref names fail', () => {
  for (const ref of ['develop', 'feature/SampleTool', 'feature/UPPER', 'feature/a/b', 'feat/test']) {
    assert.throws(() => policy.inspectBranch(ref));
  }
  assert.throws(() => policy.inspectTag('v1.2.3-sampletool'));
});

test('only the standard Cargo lockfile header is exempt', () => {
  const header = ['# This file is automatically @', 'generated', ' by Cargo.'].join('');
  const lock = `${header}\n# It is not intended for manual editing.\nversion = 4\n`;
  policy.inspectFile('vault/Cargo.lock', lock);
  policy.inspectFile('Cargo.lock', lock.replace(/\n/g, '\r\n'));
  assert.throws(() => policy.inspectFile('vault/notes.md', lock), /violation/);
  assert.throws(() => policy.inspectFile('vault/Cargo.lock', `${lock}# SampleTool\n`), /violation/);
  assert.throws(() => policy.inspectFile('vault/Cargo.lock', `version = 4\n${header}\n`), /violation/);
});

test('the deployment image path does not bypass altered text or path aliases', () => {
  const guarded = createPolicy('blocked');
  const text = 'services:\n  api:\n    image: blocked\n';
  for (const file of ['deploy/librechat/compose.yaml', 'deploy\\librechat\\compose.yaml',
    './deploy/librechat/compose.yaml', 'deploy/../deploy/librechat/compose.yaml',
    'deploy/librechat/copy.yaml', 'C:\\repo\\deploy\\librechat\\compose.yaml']) {
    assert.throws(() => guarded.inspectFile(file, text), /violation/);
  }
  assert.throws(() => guarded.inspectMetadata({ body: text }), /violation/);
});

test('local checker keeps aliased and nondeployment files under ordinary text inspection', () => {
  const root = mkdtempSync(path.join(tmpdir(), 'approved-image-policy-'));
  const previousDirectory = process.cwd();
  try {
    writeFileSync(path.join(root, '.publication-policy.local.json'), JSON.stringify({ pattern: 'blocked' }));
    const directory = path.join(root, 'deploy', 'librechat');
    mkdirSync(directory, { recursive: true });
    writeFileSync(path.join(directory, 'compose.yaml'), 'services:\n  api:\n    image: blocked\n');
    writeFileSync(path.join(directory, 'copy.yaml'), 'services:\n  api:\n    image: blocked\n');
    process.chdir(root);
    for (const file of ['deploy/librechat/compose.yaml', './deploy/librechat/compose.yaml',
      'deploy/librechat/copy.yaml', path.join(root, 'deploy', 'librechat', 'compose.yaml')]) {
      assert.throws(() => checkFiles([file], root, {}), /violation/);
    }
  } finally {
    process.chdir(previousDirectory);
    rmSync(root, { recursive: true, force: true });
  }
});

test('local checker does not authorize the same relative name from another working directory', () => {
  const root = mkdtempSync(path.join(tmpdir(), 'approved-image-root-'));
  const otherDirectory = mkdtempSync(path.join(tmpdir(), 'approved-image-cwd-'));
  const previousDirectory = process.cwd();
  try {
    writeFileSync(path.join(root, '.publication-policy.local.json'), JSON.stringify({ pattern: 'blocked' }));
    const relative = path.join('deploy', 'librechat', 'compose.yaml');
    const rootFile = path.join(root, relative);
    const otherFile = path.join(otherDirectory, relative);
    mkdirSync(path.dirname(rootFile), { recursive: true });
    mkdirSync(path.dirname(otherFile), { recursive: true });
    writeFileSync(rootFile, 'neutral');
    writeFileSync(otherFile, 'blocked');
    process.chdir(otherDirectory);
    assert.throws(() => checkFiles([relative], root, {}), /violation/);
  } finally {
    process.chdir(previousDirectory);
    rmSync(root, { recursive: true, force: true });
    rmSync(otherDirectory, { recursive: true, force: true });
  }
});

test('metadata is data and shell-like text never executes', () => {
  policy.inspectMetadata({ body: '$(touch /tmp/unwanted) `exit 1`\n::error::test' });
});

test('pagination includes later pages and fails on incomplete responses', async () => {
  let calls = 0;
  const values = await paginate(async () => ++calls === 1 ? Array(100).fill({}) : [{ name: 'SampleTool' }], 'repos/o/r/tags');
  assert.equal(values.length, 101);
  assert.throws(() => policy.inspectMetadata(values), /violation/);
  await assert.rejects(paginate(async () => ({}), 'repos/o/r/tags'));
  await assert.rejects(paginate(async () => Array(100).fill({}), 'repos/o/r/tags'), /limit/);
});

test('API errors do not expose server response or credentials', async () => {
  const api = makeApi('private-token', async () => ({ ok: false, status: 403 }));
  await assert.rejects(api('repos/o/r'), { message: 'Repository API failed (403).' });
  await assert.rejects(api('https://example.com'));
});

test('API paths allow compare ranges but not parent segments', async () => {
  const seen = [];
  const api = makeApi('private-token', async (url) => { seen.push(url); return { ok: true, json: async () => ({}) }; });
  await api(`repos/o/r/compare/main...${'a'.repeat(40)}`);
  assert.equal(seen.length, 1);
  for (const path of ['repos/o/r/../x', 'repos/o/r/%2e%2e/x', 'repos/o/r/%2E./x', 'repos/o/..', 'repos/o/r/./x']) {
    await assert.rejects(api(path), { message: 'Invalid repository API path.' });
  }
  assert.equal(seen.length, 1);
});

function fixtureApi({ text = 'Neutral source', truncated = false, changed = false, failCommits = false, failPullList = false,
  tooManyFiles = false, modeOnly = false, treePath = 'src/core.cpp' } = {}) {
  const writes = [];
  let pullReads = 0;
  const pull = { number: 1, title: 'chore: add checks', body: '', state: 'open', user: { login: 'owner' },
    head: { sha, ref: 'chore/checks' }, base: { ref: 'main' } };
  const files = tooManyFiles
    ? Array.from({ length: 300 }, (_, i) => ({ filename: `f${i}.txt`, status: 'added', sha: blobSha }))
    : [{ filename: 'src/core.cpp', status: 'modified', sha: modeOnly ? null : blobSha }];
  const api = async (path, method, body) => {
    if (method === 'POST') { writes.push({ path, ...body }); return {}; }
    const tail = path.replace('repos/owner/repository', '');
    if (tail === '') return { name: 'Repository', description: 'Security project' };
    if (tail.startsWith('/pulls?')) {
      if (failPullList) throw new Error('Unavailable');
      return [pull];
    }
    if (tail.startsWith('/pulls/1/commits')) {
      if (failCommits) throw new Error('Unavailable');
      return [{ sha }];
    }
    if (tail === '/pulls/1') {
      pullReads += 1;
      return changed && pullReads > 1 ? { ...pull, body: 'Changed during audit' } : pull;
    }
    if (tail.startsWith('/compare/')) return { commits: [{ sha }] };
    if (tail === `/commits/${sha}`) {
      if (failCommits) throw new Error('Unavailable');
      return { commit: { message: 'chore: initial work', author: { name: 'Owner' }, tree: { sha: treeSha } }, files };
    }
    if (tail.startsWith('/branches?')) return [{ name: 'main', commit: { sha } }];
    if (tail.startsWith('/commits?')) {
      if (failCommits) throw new Error('Unavailable');
      return [{ sha, commit: { message: 'chore: initial work', author: { name: 'Owner' }, tree: { sha: treeSha } } }];
    }
    if (tail === `/git/trees/${treeSha}?recursive=1`) {
      return { truncated, tree: [{ type: 'blob', path: treePath, sha: blobSha, size: Buffer.byteLength(text) }] };
    }
    if (tail.startsWith('/git/blobs/')) {
      return { encoding: 'base64', content: Buffer.from(text).toString('base64'), size: Buffer.byteLength(text) };
    }
    if (tail === '/actions/workflows?per_page=100') return { total_count: 0, workflows: [] };
    return [];
  };
  return { api, writes };
}

const repository = 'owner/repository';

test('PR audit binds the required status to the exact PR head', async () => {
  const fixture = fixtureApi();
  const result = await auditPull({ ...fixture, repository, pattern, number: 1, writeStatuses: true });
  assert.deepEqual(result, { commits: 1, files: 1 });
  assert.equal(fixture.writes[0].state, 'pending');
  assert.equal(fixture.writes.at(-1).state, 'success');
  assert.ok(fixture.writes.every((entry) => entry.path.endsWith(`/statuses/${sha}`)));
  assert.ok(fixture.writes.every((entry) => entry.context === 'publication-policy'));
});

test('workflow completion audits only open PRs matching its head', async () => {
  const fixture = fixtureApi();
  const options = { ...fixture, repository, pattern, writeStatuses: true };
  assert.equal(await auditWorkflowPulls({ ...options, head: treeSha }), 0);
  assert.deepEqual(fixture.writes, []);
  assert.equal(await auditWorkflowPulls({ ...options, head: sha }), 1);
  assert.deepEqual(fixture.writes.map((entry) => entry.state), ['pending', 'success']);
});

test('workflow completion never writes a status for a changed head or failed checker', async () => {
  const fixture = fixtureApi();
  const options = { ...fixture, repository, pattern, writeStatuses: true };
  const api = async (path, ...args) => {
    const item = await fixture.api(path, ...args);
    return path.endsWith('/pulls/1') ? { ...item, head: { ...item.head, sha: treeSha } } : item;
  };
  assert.equal(await auditWorkflowPulls({ ...options, api, head: sha }), 0);
  assert.deepEqual(fixture.writes, []);
  await assert.rejects(auditWorkflowPulls({ ...options, head: sha, validationPassed: false }));
  assert.deepEqual(fixture.writes.map((entry) => entry.state), ['pending', 'failure']);
});

test('PR audit inspects a mode-only change using the exact commit tree', async () => {
  const fixture = fixtureApi({ modeOnly: true });
  const result = await auditPull({ ...fixture, repository, pattern, number: 1, writeStatuses: true });
  assert.deepEqual(result, { commits: 1, files: 1 });
  assert.equal(fixture.writes.at(-1).state, 'success');
});

for (const [name, options] of Object.entries({
  'forbidden file content': { text: 'SampleTool' },
  'forbidden mode-only file content': { modeOnly: true, text: 'SampleTool' },
  'missing mode-only file in the commit tree': { modeOnly: true, treePath: 'src/other.cpp' },
  'truncated mode-only commit tree': { modeOnly: true, truncated: true },
  'binary content': { text: '\u0000binary' },
  'API failure': { failCommits: true },
  'too many changed files': { tooManyFiles: true },
  'concurrent PR edit': { changed: true },
})) {
  test(`PR audit fails closed for ${name}`, async () => {
    const fixture = fixtureApi(options);
    await assert.rejects(auditPull({ ...fixture, repository, pattern, number: 1, writeStatuses: true }));
    assert.equal(fixture.writes.at(-1).state, 'failure');
    assert.ok(fixture.writes.every((entry) => entry.state !== 'success'));
  });
}

test('missing configuration or failed checker never publishes a passing PR status', async () => {
  for (const options of [{ pattern: '' }, { pattern, validationPassed: false }]) {
    const fixture = fixtureApi();
    await assert.rejects(auditPull({ ...fixture, repository, number: 1, writeStatuses: true, ...options }));
    assert.equal(fixture.writes[0].state, 'pending');
    assert.equal(fixture.writes.at(-1).state, 'failure');
  }
});

test('issue and comment events check only the current text and never touch PR statuses', () => {
  const clean = { issue: { title: 'Measure', body: 'Neutral', labels: [{ name: 'phase:4', description: '' }] },
    comment: { body: 'Neutral reply' },
    // 수정 전 문구는 이미 지워졌으므로 위반이어도 실패시키지 않는다.
    changes: { body: { from: 'SampleTool' } } };
  assert.deepEqual(auditEvent({ pattern, event: clean }), { items: 2 });
  assert.throws(() => auditEvent({ pattern, event: { comment: { body: 'SampleTool' } } }), /violation/);
  assert.throws(() => auditEvent({ pattern, event: { issue: { title: 'x', body: '', labels: [{ name: 'SampleTool' }] } } }), /violation/);
});

test('push audit checks only commits that are not on main', async () => {
  const fixture = fixtureApi();
  assert.deepEqual(await auditPush({ ...fixture, repository, pattern, head: sha, branch: 'chore/checks' }), { commits: 1, files: 1 });
  await assert.rejects(auditPush({ ...fixtureApi({ text: 'SampleTool' }), repository, pattern, head: sha, branch: 'chore/checks' }));
  await assert.rejects(auditPush({ ...fixture, repository, pattern, head: sha, branch: 'unapproved' }));
  assert.deepEqual(fixture.writes, []);
});

test('release audit checks the release name as a version tag', async () => {
  const options = { ...fixtureApi(), repository, pattern, head: sha };
  assert.deepEqual(await auditPush({ ...options, tag: 'v1.0.0' }), { commits: 1, files: 1 });
  await assert.rejects(auditPush({ ...options, tag: 'latest' }), /Tag naming policy violation/);
});

test('repository audit sweeps everything and never posts statuses', async () => {
  const fixture = fixtureApi();
  assert.deepEqual(await runAudit({ ...fixture, repository, pattern }), { commits: 1, files: 1 });
  assert.deepEqual(fixture.writes, []);
  for (const options of [{ text: 'SampleTool' }, { truncated: true }, { failCommits: true }, { failPullList: true }]) {
    await assert.rejects(runAudit({ ...fixtureApi(options), repository, pattern }));
  }
  await assert.rejects(runAudit({ ...fixture, repository, pattern, validationPassed: false }));
});

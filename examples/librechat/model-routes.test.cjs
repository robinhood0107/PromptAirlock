const assert = require('node:assert/strict');
const { mkdtempSync, readFileSync, rmdirSync, unlinkSync, writeFileSync } = require('node:fs');
const { tmpdir } = require('node:os');
const { join } = require('node:path');
const test = require('node:test');

const patch = readFileSync(join(__dirname, 'approval.patch'), 'utf8').replaceAll('\r\n', '\n');
const filename = 'api/server/services/Endpoints/agents/promptAirlockApproval.js';
const section = patch.split(/(?=^diff --git )/m).find((part) => part.startsWith('diff --git a/' + filename));
const source = section.split('\n').filter((line) => line.startsWith('+') && !line.startsWith('+++'))
  .map((line) => line.slice(1)).join('\n');
const moduleUnderTest = { exports: {} };
new Function('module', 'require', source)(moduleUnderTest, (id) => id === '@librechat/api'
  ? { buildNonStreamingResponse: (_meta, content) => ({ choices: [{ message: { content } }] }) }
  : require(id));
const { createApproval, readModelRoutes } = moduleUnderTest.exports;

const origin = 'https://127.0.0.1:18743';
const selected = 'https://127.0.0.1:18744';
const web = 'http://127.0.0.1:3080';
const picker = 'https://prompt-airlock-approval.invalid/v1/chat/completions';
const raw = '{ "model": "prompt-airlock", "messages": [{"role":"user","content":"합성 내용"}] }';
const token = 'a'.repeat(32);

function turn(t, replay) {
  const calls = [];
  const routes = new Map([['local', origin], ['cloud', selected]]);
  const abortController = new AbortController();
  t.after(() => abortController.abort());
  const job = { status: 'running', createdAt: 2, abortController,
    metadata: { userId: 'owner', conversationId: 'chat', userMessage: { messageId: 'message' } },
    emitter: { on: () => {}, listenerCount: () => 1 } };
  const complete = { choices: [{ message: { content: '합성 응답' } }] };
  const responses = [
    { status: 200, data: { prompt_airlock: {
      decision: 'confirmation_required', approval_url: selected + '/console/confirm?token=' + token,
    } } },
    { status: 200, data: { approved: true } },
    replay ?? { status: 200, data: complete, raw: JSON.stringify(complete) },
  ];
  const req = { method: 'POST', authStrategy: 'jwt', user: { id: 'owner', provider: 'local' },
    cookies: { refreshToken: 'session' }, get: (name) => name === 'origin' ? web : 'same-origin',
    body: { clientRequestId: 'turn' }, acceptsLanguages: () => 'en' };
  const adapter = createApproval({ webOrigin: web, user: 'owner', routes: () => routes,
    connect: (target) => async (operation, payload) => {
      calls.push([target, operation, payload.toString()]);
      const reply = responses.shift();
      if (reply instanceof Error) throw reply;
      return reply ?? { status: 200, data: complete, raw: JSON.stringify(complete) };
    },
    findSession: async () => ({ _id: 'session' }), getJob: async () => job, now: () => 310_000 });
  const begin = (model) => adapter.transport({ req, owner: 'session', conversationId: 'chat', streamId: 'stream',
    createdAt: 2, model, signal: abortController.signal })(picker, { method: 'POST', body: raw });
  const response = begin('cloud');
  const act = async (method, id) => {
    const input = { conversationId: 'chat', turnId: 'turn', id, action: 'approve' };
    const result = { status: 200 };
    const res = { set: () => {}, status: (value) => { result.status = value; return res; },
      end: () => {}, json: (value) => { result.value = value; } };
    await adapter.action({ ...req, method, body: input, query: input }, res);
    return result;
  };
  return { calls, routes, response, act, begin, complete };
}

test('승인과 원본 재전송은 선택한 게이트웨이에서만 실행된다', async (t) => {
  const run = turn(t);
  await new Promise(setImmediate);
  const { value } = await run.act('GET');
  assert.deepEqual(run.calls, [[selected, '/v1/chat/completions', raw]]);
  assert.equal((await run.act('POST', value.id)).status, 204);
  assert.deepEqual(await (await run.response).json(), run.complete);
  assert.deepEqual(run.calls, [[selected, '/v1/chat/completions', raw],
    [selected, '/v1/confirmations/approve', JSON.stringify({ token })], [selected, '/v1/chat/completions', raw]]);
});

test('승인 대기 중 모델 주소가 바뀌면 요청을 새 주소로 보내지 않는다', async (t) => {
  const run = turn(t);
  await new Promise(setImmediate);
  const { value } = await run.act('GET');
  run.routes.set('cloud', 'https://127.0.0.1:18745');
  await run.act('POST', value.id);
  assert.match((await (await run.response).json()).choices[0].message.content, /verified/);
  assert.equal(run.calls.length, 1);
});

for (const [code, message] of [['provider_rate_limited', /limiting requests/], ['provider_auth_error', /credential or permissions/]]) {
  test(`${code}이면 명시적 거절을 알리고 별도 요청을 받을 수 있다`, async (t) => {
    const run = turn(t, { status: 502, data: { error: { code, message: '공급자 임의 본문' } } });
    await new Promise(setImmediate);
    await run.act('POST', (await run.act('GET')).value.id);
    const text = (await (await run.response).json()).choices[0].message.content;
    assert.match(text, message);
    assert.doesNotMatch(text, /공급자 임의 본문/);
    assert.equal(run.calls.length, 3);
    assert.deepEqual(await (await run.begin('cloud')).json(), run.complete);
    assert.equal(run.calls.length, 4);
  });
}

test('재전송 결과가 불분명하면 그 게이트웨이만 보류한다', async (t) => {
  const run = turn(t, new Error('response lost'));
  await new Promise(setImmediate);
  await run.act('POST', (await run.act('GET')).value.id);
  assert.match((await (await run.response).json()).choices[0].message.content, /verified/);
  assert.match((await (await run.begin('cloud')).json()).choices[0].message.content, /unavailable/);
  assert.equal(run.calls.length, 3);
  assert.deepEqual(await (await run.begin('local')).json(), run.complete);
  assert.deepEqual(run.calls.at(-1), [origin, '/v1/chat/completions', raw]);
});

test('중복 주소와 로컬 범위 밖 주소는 구성을 거부한다', (t) => {
  const dir = mkdtempSync(join(tmpdir(), 'pa-model-routes-'));
  t.after(() => { unlinkSync(join(dir, 'routes.json')); rmdirSync(dir); });
  const file = join(dir, 'routes.json');
  const route = { id: 'cli', label: '로컬', origin };
  writeFileSync(file, JSON.stringify({ models: [route] }));
  assert.equal(readModelRoutes(file).get('cli'), origin);
  for (const models of [[route, { ...route, id: 'cloud' }], [{ ...route, origin: 'https://127.0.0.1:70000' }],
    [{ ...route, origin: origin + '/foo' }], [{ ...route, origin: origin + '\n' }],
    [{ ...route, id: 'trail\n' }], [{ ...route, origin: 'https://example.test:18743' }]]) {
    writeFileSync(file, JSON.stringify({ models }));
    assert.throws(() => readModelRoutes(file), /Invalid/);
  }
});

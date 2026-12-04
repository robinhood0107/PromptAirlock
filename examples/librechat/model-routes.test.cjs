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

function turn(t, replay, first) {
  const calls = [];
  const routes = new Map([['local', origin], ['cloud', selected]]);
  const abortController = new AbortController();
  t.after(() => abortController.abort());
  const job = { status: 'running', createdAt: 2, abortController,
    metadata: { userId: 'owner', conversationId: 'chat', userMessage: { messageId: 'message' } },
    emitter: { on: () => {}, listenerCount: () => 1 } };
  const complete = { choices: [{ message: { content: '합성 응답' } }] };
  const responses = [
    first ?? { status: 200, data: { prompt_airlock: {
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
  const begin = (model, body = raw, turnId = 'turn') => adapter.transport({
    req: { ...req, body: { clientRequestId: turnId } }, owner: 'session', conversationId: 'chat', streamId: 'stream',
    createdAt: 2, model, signal: abortController.signal })(picker, { method: 'POST', body });
  const response = begin('cloud');
  const act = async (method, id, turnId = 'turn') => {
    const input = { conversationId: 'chat', turnId, id, action: 'approve' };
    const result = { status: 200 };
    const res = { set: () => {}, status: (value) => { result.status = value; return res; },
      end: () => {}, json: (value) => { result.value = value; } };
    await adapter.action({ ...req, method, body: input, query: input }, res);
    return result;
  };
  return { calls, routes, response, act, begin, complete, appendReplies: (...next) => responses.push(...next) };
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

test('같은 대화의 다음 수정 요청에는 새 확인만 사용할 수 있다', async (t) => {
  const run = turn(t);
  await new Promise(setImmediate);
  const first = (await run.act('GET')).value.id;
  assert.equal((await run.act('POST', first)).status, 204);
  await run.response;

  const edited = raw.replace('합성 내용', '이전 문맥과 수정 내용');
  run.appendReplies({ status: 409, data: { error: { code: 'confirmation_required', confirm_token: token } } },
    { status: 200, data: { approved: true } });
  const reply = run.begin('cloud', edited, 'edited');
  await new Promise(setImmediate);
  const next = (await run.act('GET', undefined, 'edited')).value.id;
  assert.notEqual(next, first);
  assert.equal((await run.act('POST', first, 'edited')).status, 404);
  assert.equal((await run.act('POST', next, 'edited')).status, 204);
  assert.deepEqual(await (await reply).json(), run.complete);
  assert.deepEqual(run.calls.slice(3), [[selected, '/v1/chat/completions', edited],
    [selected, '/v1/confirmations/approve', JSON.stringify({ token })], [selected, '/v1/chat/completions', edited]]);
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
  assert.match((await (await run.begin('cloud')).json()).choices[0].message.content, /5 minutes/);
  assert.equal(run.calls.length, 3);
  assert.deepEqual(await (await run.begin('local')).json(), run.complete);
  assert.deepEqual(run.calls.at(-1), [origin, '/v1/chat/completions', raw]);
});

for (const [status, code, notice] of [[502, 'provider_timeout', /did not respond in time/],
  [499, 'cancelled', /connection ended/]]) {
  test(code + '은 일반 미확인 안내 대신 현재 상태를 설명한다', async (t) => {
    const run = turn(t, { status, data: { error: { code, message: '내부 진단' } } });
    await new Promise(setImmediate);
    assert.equal((await run.act('POST', (await run.act('GET')).value.id)).status, 204);
    const text = (await (await run.response).json()).choices[0].message.content;
    assert.match(text, notice);
    assert.doesNotMatch(text, /내부 진단/);
    assert.equal(run.calls.length, 3);
    assert.match((await (await run.begin('cloud')).json()).choices[0].message.content, /5 minutes/);
    assert.equal(run.calls.length, 3);
  });
}

test('지원하지 않는 대화 형식은 승인 없이 안내하고 다음 요청을 받는다', async (t) => {
  const run = turn(t, undefined, { status: 400, data: {
    error: { code: 'provider_input_unsupported', message: '내부 진단' },
  } });
  const text = (await (await run.response).json()).choices[0].message.content;
  assert.match(text, /does not support this input format/);
  assert.doesNotMatch(text, /내부 진단/);
  assert.equal((await run.act('GET')).status, 404);
  assert.equal(run.calls.length, 1);
  await run.begin('cloud');
  assert.equal(run.calls.length, 2);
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

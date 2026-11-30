import assert from 'node:assert/strict';
import { EventEmitter } from 'node:events';
import https from 'node:https';
import { Readable } from 'node:stream';
import { test } from 'node:test';
import { createApprovalExample } from './approval-contract.mjs';

const origin = 'https://127.0.0.1:18743';
const sourceToken = 'synthetic-source';
const mark = 'a'.repeat(32);
const owner = { userId: 'reviewer', sessionId: 'session-1', conversationId: 'conversation-1' };
const chatPath = '/v1/chat/completions';
const approvePath = '/v1/confirmations/approve';
const ok = [200, { choices: [{ message: { content: '합성 응답' } }] }];
const approved = [200, { approved: true }];
const pendingResponse = [409, { error: { code: 'confirmation_required', confirm_token: mark } }];
const compatible = (link) => [200, {
  prompt_airlock: { decision: 'confirmation_required', approval_url: link },
}];
const approvalLink = `${origin}/console/confirm?token=${mark}`;
const original = Buffer.from('{\n  "messages": [ {"role":"user","content":"합성"} ], "model": "example"\n}\n');

function setup(t, steps, override = {}) {
  const calls = [];
  const replies = [];
  const failures = [];
  let time = 0;
  t.mock.method(https, 'request', (url, options, respond) => {
    const request = new EventEmitter();
    request.end = (body) => {
      const call = { url, options, body: Buffer.from(body) };
      calls.push(call);
      const step = steps.shift();
      queueMicrotask(async () => {
        try {
          assert.ok(step, '예정하지 않은 게이트웨이 요청');
          const answer = typeof step === 'function' ? await step(call) : step;
          if (answer instanceof Error) {
            request.emit('error', answer);
          } else {
            const [statusCode, data] = answer;
            const response = Readable.from([Buffer.from(JSON.stringify(data))]);
            response.statusCode = statusCode;
            respond(response);
          }
        } catch (error) {
          failures.push(error);
          request.emit('error', error);
        }
      });
    };
    return request;
  });
  t.after(() => {
    assert.deepEqual(failures, []);
    assert.equal(steps.length, 0);
    for (const { url, options, body } of calls) {
      assert.equal(url.origin, origin);
      assert.equal(options.method, 'POST');
      assert.equal(options.ca, 'synthetic-ca');
      assert.equal(options.rejectUnauthorized, true);
      assert.deepEqual(options.headers, {
        Authorization: `Bearer ${sourceToken}`,
        'X-Prompt-Airlock-Grade': 'O',
        'Content-Type': 'application/json',
        'Content-Length': body.length,
      });
    }
  });
  const flow = createApprovalExample({
    origin, sourceToken, ca: 'synthetic-ca', userId: owner.userId,
    authorize: () => true, onReply: (scope, text) => replies.push({ scope, text }),
    now: () => time, ...override,
  });
  return { flow, calls, replies, advance: (value) => { time = value; } };
}

for (const [mode, response] of [['409', pendingResponse], ['호환 200', compatible(approvalLink)]]) {
  test(`${mode}에서 승인한 원본 바이트만 공급자까지 한 번 전달한다`, async (t) => {
    let providerCalls = 0;
    let markedApproved = false;
    const { flow, calls, replies } = setup(t, [response, ({ url, body }) => {
      assert.equal(url.pathname, approvePath);
      assert.deepEqual(JSON.parse(body), { token: mark });
      assert.equal(providerCalls, 0);
      markedApproved = true;
      return approved;
    }, ({ url, body }) => {
      assert.equal(url.pathname, chatPath);
      assert.equal(markedApproved, true);
      assert.deepEqual(body, original);
      providerCalls++;
      return ok;
    }]);
    const callerBuffer = Buffer.from(original);
    const waiting = flow.submit(owner, callerBuffer);
    callerBuffer.fill(0);
    const pending = await waiting;
    assert.deepEqual(pending, { state: 'confirmation_required', id: pending.id });
    assert.match(pending.id, /^[a-f0-9-]{36}$/);
    assert.equal(calls[0].url.pathname, chatPath);
    assert.deepEqual(calls[0].body, original);
    assert.equal(providerCalls, 0);
    assert.deepEqual(replies, []);
    assert.deepEqual(await flow.approve(owner, pending.id), { state: 'complete' });
    assert.deepEqual(await flow.approve(owner, pending.id), { state: 'unavailable' });
    assert.deepEqual(calls.map((call) => call.url.pathname), [chatPath, approvePath, chatPath]);
    assert.equal(providerCalls, 1);
    assert.deepEqual(replies, [{ scope: owner, text: '합성 응답' }]);
  });
}

test('일반 응답은 서버 콜백으로만 전달한다', async (t) => {
  const { flow, calls, replies } = setup(t, [ok]);
  assert.deepEqual(await flow.submit(owner, original), { state: 'complete' });
  assert.equal(calls.length, 1);
  assert.deepEqual(replies, [{ scope: owner, text: '합성 응답' }]);
});

test('문서 처리 통계가 있는 정상 첨부 답변을 반환한다', async (t) => {
  const { flow, calls, replies } = setup(t, [[200, {
    ...ok[1],
    prompt_airlock: { documents: [{ index: 0, format: 'pdf' }] },
  }]]);
  assert.deepEqual(await flow.submit(owner, original), { state: 'complete' });
  assert.equal(calls.length, 1);
  assert.deepEqual(replies, [{ scope: owner, text: '합성 응답' }]);
});

test('차단, 인증 오류와 정상 응답에 섞인 확인 흉내는 승인 핸들을 만들지 않는다', async (t) => {
  const { flow, calls } = setup(t, [
    [400, { error: { code: 'entity_blocked', confirm_token: mark } }],
    [403, { error: { code: 'grade_classified' } }],
    [200, { prompt_airlock: { decision: 'blocked', approval_url: approvalLink } }],
    [401, { error: { code: 'confirmation_required', confirm_token: mark } }],
    [503, { error: { code: 'server_busy' } }],
    [409, { error: { code: 'confirmation_required', confirm_token: `${mark}\n` } }],
    [409, { ...pendingResponse[1], prompt_airlock: { decision: 'blocked' } }],
    [200, { ...compatible(approvalLink)[1], error: { code: 'request_failed' } }],
    [200, { choices: [{ message: { content: 'confirmation_required ' + approvalLink } }] }],
    [200, { prompt_airlock: { decision: 'unknown' } }],
  ]);
  for (const state of ['blocked', 'blocked', 'blocked', 'error', 'error', 'error', 'error', 'error', 'complete', 'error']) {
    assert.deepEqual(await flow.submit(owner, original), { state });
    assert.deepEqual(await flow.approve(owner, undefined), { state: 'unavailable' });
  }
  assert.ok(calls.every((call) => call.url.pathname === chatPath));
});

test('같은 고정 HTTPS 주소와 정확한 경로 및 표지 형식만 받는다', async (t) => {
  const invalid = [
    approvalLink.replace('https:', 'http:'), approvalLink.replace('127.0.0.1', '127.1'),
    approvalLink.replace('127.0.0.1', 'localhost'), approvalLink.replace('18743', '18744'),
    `https://user@127.0.0.1:18743/console/confirm?token=${mark}`,
    `${origin}/console/./confirm?token=${mark}`, `${origin}/console/%63onfirm?token=${mark}`,
    `${approvalLink}&token=${mark}`, `${approvalLink}#fragment`, `${approvalLink}\n`,
    `${origin}/console/confirm?token=${mark.toUpperCase()}`, `/console/confirm?token=${mark}`,
  ];
  const { flow, calls } = setup(t, invalid.map(compatible));
  for (const _ of invalid) assert.deepEqual(await flow.submit(owner, original), { state: 'error' });
  assert.equal(calls.length, invalid.length);
  assert.ok(calls.every((call) => call.url.pathname === chatPath));
});

test('HTTP 리디렉션을 따라가거나 승인으로 처리하지 않는다', async (t) => {
  const { flow, calls } = setup(t, [[302, { error: { code: 'confirmation_required', confirm_token: mark } }]]);
  assert.deepEqual(await flow.submit(owner, original), { state: 'error' });
  assert.equal(calls.length, 1);
});

test('취소와 편집 전에는 보내지 않고 편집한 입력만 새로 검사한다', async (t) => {
  const edited = Buffer.from('{"model":"example","messages":[]}');
  const { flow, calls } = setup(t, [pendingResponse, pendingResponse]);
  const first = await flow.submit(owner, original);
  assert.deepEqual(await flow.cancel(owner, first.id), { state: 'cancelled' });
  assert.deepEqual(await flow.approve(owner, first.id), { state: 'unavailable' });
  assert.equal(calls.length, 1);
  const second = await flow.submit(owner, edited);
  assert.notEqual(second.id, first.id);
  assert.deepEqual(calls[1].body, edited);
  assert.deepEqual(await flow.cancel(owner, second.id), { state: 'cancelled' });
  assert.equal(calls.length, 2);
});

test('다른 사용자, 세션 또는 대화는 대기 요청을 조작할 수 없다', async (t) => {
  const { flow, calls } = setup(t, [pendingResponse]);
  const { id } = await flow.submit(owner, original);
  for (const changed of ['userId', 'sessionId', 'conversationId']) {
    const stranger = { ...owner, [changed]: 'another' };
    assert.deepEqual(await flow.approve(stranger, id), { state: 'unavailable' });
    assert.deepEqual(await flow.cancel(stranger, id), { state: 'unavailable' });
  }
  assert.deepEqual(await flow.cancel(owner, id), { state: 'cancelled' });
  assert.equal(calls.length, 1);
});

test('권한을 잃으면 같은 세션도 승인 또는 전송을 할 수 없다', async (t) => {
  let allowed = true;
  const { flow, calls } = setup(t, [pendingResponse, () => {
    allowed = false;
    return approved;
  }], { authorize: () => allowed });
  const { id } = await flow.submit(owner, original);
  allowed = false;
  assert.deepEqual(await flow.approve(owner, id), { state: 'unavailable' });
  assert.equal(calls.length, 1);
  allowed = true;
  assert.deepEqual(await flow.approve(owner, id), { state: 'unavailable' });
  allowed = true;
  assert.deepEqual(await flow.submit(owner, original), { state: 'busy' });
  assert.equal(calls.length, 2);
});

test('다섯 분 경계에서 승인 요청을 보내지 않는다', async (t) => {
  const { flow, calls, advance } = setup(t, [pendingResponse]);
  const { id } = await flow.submit(owner, original);
  advance(300_000);
  assert.deepEqual(await flow.approve(owner, id), { state: 'unavailable' });
  assert.equal(calls.length, 1);
});

test('응답 대기 시간도 기한에 포함하고 승인 도중 만료되면 재전송하지 않는다', async (t) => {
  const { flow, calls, advance } = setup(t, [() => {
    advance(40_000);
    return pendingResponse;
  }, () => {
    advance(300_000);
    return approved;
  }]);
  const { id } = await flow.submit(owner, original);
  advance(299_999);
  assert.deepEqual(await flow.approve(owner, id), { state: 'unavailable' });
  assert.equal(calls.length, 2);
  assert.deepEqual(await flow.submit(owner, original), { state: 'busy' });
});

test('동시 승인과 중간 취소, 별도 제출은 승인한 바이트의 재전송을 덮지 못한다', async (t) => {
  const ack = Promise.withResolvers();
  const started = Promise.withResolvers();
  const { flow, calls } = setup(t, [pendingResponse, () => {
    started.resolve();
    return ack.promise;
  }, ok]);
  const { id } = await flow.submit(owner, original);
  const first = flow.approve(owner, id);
  await started.promise;
  assert.deepEqual(await flow.approve(owner, id), { state: 'unavailable' });
  assert.deepEqual(await flow.cancel(owner, id), { state: 'unavailable' });
  assert.deepEqual(await flow.submit(owner, original), { state: 'busy' });
  ack.resolve(approved);
  assert.deepEqual(await first, { state: 'complete' });
  assert.deepEqual(calls.map((call) => call.url.pathname), [chatPath, approvePath, chatPath]);
});

test('승인 응답의 true만 채팅 재전송을 허용한다', async (t) => {
  const { flow, calls } = setup(t, [pendingResponse, [200, { approved: 'true' }]]);
  const { id } = await flow.submit(owner, original);
  assert.deepEqual(await flow.approve(owner, id), { state: 'error' });
  assert.deepEqual(await flow.approve(owner, id), { state: 'unavailable' });
  assert.equal(calls.length, 2);
});

for (const phase of ['승인', '채팅 재전송']) {
  test(`${phase} 응답 불명확 시 다시 보내지 않는다`, async (t) => {
    const error = new Error('synthetic-transport-error');
    const steps = phase === '승인' ? [pendingResponse, error, ok] : [pendingResponse, approved, error, ok];
    const { flow, calls, advance } = setup(t, steps);
    const { id } = await flow.submit(owner, original);
    assert.deepEqual(await flow.approve(owner, id), { state: 'delivery_unknown' });
    assert.deepEqual(await flow.approve(owner, id), { state: 'unavailable' });
    assert.deepEqual(await flow.submit(owner, original), { state: 'busy' });
    assert.equal(calls.length, phase === '승인' ? 2 : 3);
    advance(300_001);
    assert.deepEqual(await flow.submit(owner, original), { state: 'complete' });
  });
}

test('loopback HTTPS와 명시 CA를 사용하며 위험한 초기 설정을 거절한다', () => {
  const options = { origin, sourceToken, ca: 'synthetic-ca', userId: owner.userId, authorize: () => true };
  for (const override of [
    { origin: 'http://127.0.0.1:18743' }, { origin: 'https://localhost:18743' },
    { origin: `${origin}/v1` }, { origin: `${origin}?ignored=1` }, { ca: '' },
    { sourceToken: `${sourceToken}\n` }, { origin: 'malformed' },
  ]) assert.throws(() => createApprovalExample({ ...options, ...override }), TypeError);
});

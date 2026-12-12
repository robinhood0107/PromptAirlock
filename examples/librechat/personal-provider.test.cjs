const assert = require('node:assert/strict');
const test = require('node:test');
const { createPersonal, sealKey, openKey } = require('./personal-provider.cjs');

const topic = 'Prompt Airlock Personal ';
const first = '1'.repeat(24);
const second = '2'.repeat(24);
const modelRole = 'model-reply';
const signal = new AbortController().signal;
const profiles = [
  { endpoint: topic + 'Chat', origin: 'https://chat.example.test', protocol: 'chat_completions',
    catalog: '/v1/models', generate: '/v1/chat/completions', models: ['first-model', 'second-model'] },
  { endpoint: topic + 'Content', origin: 'https://content.example.test', protocol: 'generate_content',
    credentialMode: 'api_key_header', catalog: '/v1beta/models', generate: '/v1beta/models/{model}:generateContent',
    models: ['first-model', 'second-model'] },
  { endpoint: topic + 'Messages', origin: 'https://messages.example.test', protocol: 'messages',
    versionHeader: 'provider-version', apiVersion: '2023-06-01', catalog: '/v1/models',
    generate: '/v1/messages', models: ['first-model', 'second-model'] },
  { endpoint: topic + 'Cloud', origin: 'https://cloud.example.test', protocol: 'generate_content',
    credentialMode: 'api_key_header', generate: '/v1/publishers/google/models/{model}:generateContent',
    models: ['approved-cloud-model'] },
];

function fixture(custom, now) {
  const keys = new Map([[first, { apiKey: 'synthetic-first', revision: '1' }],
    [second, { apiKey: 'synthetic-second', revision: '2' }]]);
  const calls = [];
  const personal = createPersonal({
    profiles, modelRole, now,
    readKey: async ({ userId }) => keys.get(userId),
    call: async (url, headers, body) => {
      calls.push({ url: new URL(url), headers, body });
      if (custom) return custom(url, headers, body);
      const model = Object.values(headers).some((field) => field.endsWith('synthetic-first')) ? 'first-model' : 'second-model';
      if (body === undefined) {
        return { status: 200, data: url.hostname === 'content.example.test'
          ? { models: [{ name: 'models/' + model, supportedGenerationMethods: ['generateContent'] },
            { name: 'models/reject-model', supportedGenerationMethods: ['embedContent'] }] }
          : { data: [{ id: model }, { id: 'reject-model' }] } };
      }
      return { status: 200, data: url.hostname === 'messages.example.test'
        ? { content: [{ type: 'text', text: 'protected' }] }
        : url.hostname === 'chat.example.test'
          ? { choices: [{ message: { role: modelRole, content: 'protected' } }] }
          : { candidates: [{ content: { parts: [{ text: 'protected' }] } }] } };
    },
  });
  return { personal, keys, calls };
}

const bodyFor = (model) => ({ model, messages: [{ role: 'user', content: '가명 상태 합성 문장' }], max_tokens: 42 });

test('암호화한 키는 발급한 계정과 연결에서만 읽힌다', () => {
  const before = process.env.CREDS_KEY;
  process.env.CREDS_KEY = 'ab'.repeat(32);
  try {
    const endpoint = topic + 'Chat';
    const key = 'synthetic-first';
    const saved = sealKey(first, endpoint, key);
    assert.notEqual(saved, sealKey(first, endpoint, key));
    assert.equal(openKey(first, endpoint, saved), key);
    assert.throws(() => openKey(second, endpoint, saved));
    assert.throws(() => openKey(first, topic + 'Content', saved));
    assert.throws(() => openKey(first, endpoint, (saved[0] === 'a' ? 'b' : 'a') + saved.slice(1)));
  } finally {
    if (before === undefined) delete process.env.CREDS_KEY;
    else process.env.CREDS_KEY = before;
  }
});

test('두 계정의 모델 목록과 전송 자격이 섞이지 않는다', async () => {
  const { personal, calls } = fixture();
  const endpoint = topic + 'Chat';
  assert.deepEqual(await Promise.all([personal.list(first, endpoint), personal.list(second, endpoint)]),
    [['first-model'], ['second-model']]);
  assert(calls.every((call) => call.body === undefined));
  assert.equal(await personal.reserve(second, endpoint, 'first-model'), undefined);
  const refs = await Promise.all([personal.reserve(first, endpoint, 'first-model'),
    personal.reserve(second, endpoint, 'second-model')]);
  assert(refs.every(Boolean));
  const replies = await Promise.all(refs.map((ref) => personal.complete(bodyFor(ref), signal)));
  assert(replies.every(({ status }) => status === 200));
  const egress = calls.filter((call) => call.body !== undefined);
  assert.deepEqual(egress.map(({ body, headers }) => [body.model, headers.Authorization]),
    [['first-model', 'Bearer synthetic-first'], ['second-model', 'Bearer synthetic-second']]);
  assert.equal((await personal.complete(bodyFor(refs[0]), signal)).status, 403);
  assert.equal(calls.filter((call) => call.body !== undefined).length, 2);
});

test('취소와 키 삭제, 동일 값 재등록, 만료 요청은 호출 없이 거절한다', async () => {
  let time = 0;
  const { personal, keys, calls } = fixture(undefined, () => time);
  const endpoint = topic + 'Chat';
  const [cancel, rotate, remove, expired] = await Promise.all(Array.from({ length: 4 }, () =>
    personal.reserve(first, endpoint, 'first-model')));
  personal.release(cancel);
  assert.equal((await personal.complete(bodyFor(cancel), signal)).status, 403);
  time = 320_000;
  assert.equal((await personal.complete(bodyFor(expired), signal)).status, 403);
  time = 0;
  keys.set(first, { apiKey: 'synthetic-first', revision: 'new-record' });
  assert.equal((await personal.complete(bodyFor(rotate), signal)).status, 403);
  keys.delete(first);
  assert.equal((await personal.complete(bodyFor(remove), signal)).status, 403);
  assert.deepEqual(await personal.list(first, endpoint), []);
  assert(calls.every((call) => call.body === undefined));
});

test('세 요청 규격과 별도 승인된 클라우드 모델을 요청별로 구성한다', async () => {
  const { personal, calls } = fixture();
  for (const [suffix, id] of [['Content', 'first-model'], ['Messages', 'first-model'], ['Cloud', 'approved-cloud-model']]) {
    const endpoint = topic + suffix;
    assert.deepEqual(await personal.list(first, endpoint), [id]);
    const ref = await personal.reserve(first, endpoint, id);
    const result = await personal.complete(bodyFor(ref), signal);
    assert.equal(result.status, 200);
    assert.equal(result.data.choices[0].message.role, modelRole);
  }
  const [content, messages, cloud] = calls.filter((call) => call.body !== undefined);
  assert.equal(content.headers['x-goog-api-key'], 'synthetic-first');
  assert.equal(content.url.pathname, '/v1beta/models/first-model:generateContent');
  assert.equal(messages.headers['x-api-key'], 'synthetic-first');
  assert.equal(messages.headers['provider-version'], '2023-06-01');
  assert.equal(cloud.url.pathname, '/v1/publishers/google/models/approved-cloud-model:generateContent');
});

test('목록 오류와 허용 밖 호스트 형식은 모델 전송으로 이어지지 않는다', async () => {
  const { personal, calls } = fixture(async () => ({ status: 401 }));
  await assert.rejects(personal.list(first, topic + 'Chat'));
  await assert.rejects(personal.reserve(first, topic + 'Chat', 'first-model'));
  assert(calls.every((call) => call.body === undefined));
  assert.throws(() => createPersonal({ profiles: [{ ...profiles[0], origin: 'http://chat.example.test' }], modelRole }));
});

const { createCipheriv, createDecipheriv, createHmac, randomBytes, timingSafeEqual } = require('node:crypto');
const { createServer, request } = require('node:https');
const { readFileSync } = require('node:fs');

const prefix = 'Prompt Airlock Personal ';
const path = '/v1/chat/completions';
const grantFormat = /^pa-[a-f0-9]{32}$/;
const userFormat = /^[a-f0-9]{24}$/;
const endpointFormat = /^Prompt Airlock Personal [A-Za-z0-9 -]{1,32}$/;
const modelFormat = /^[A-Za-z0-9][A-Za-z0-9_.-]{0,95}$/;
const maxBody = 2 * 1024 * 1024;
const credentialFormat = /^[!-~]{8,2048}$/;
const formats = new Set(['chat_completions', 'generate_content', 'messages']);
const valid = (pattern, value) => typeof value === 'string' && pattern.test(value) && !/[\r\n]/.test(value);
const isPersonalEndpoint = (name) => typeof name === 'string' && name.startsWith(prefix);

function credentialContext(userId, name) {
  const seed = process.env.CREDS_KEY;
  if (!valid(/^[a-fA-F0-9]{64}$/, seed) || !valid(userFormat, userId) || !valid(endpointFormat, name)) {
    throw new Error('invalid credential scope');
  }
  return {
    key: createHmac('sha256', Buffer.from(seed, 'hex')).update('prompt-airlock/personal/key/v1').digest(),
    aad: Buffer.from(JSON.stringify([userId, name])),
  };
}

function sealKey(userId, name, value) {
  if (!valid(credentialFormat, value)) throw new Error('invalid personal key');
  const { key, aad } = credentialContext(userId, name);
  const iv = randomBytes(12);
  const cipher = createCipheriv('aes-256-gcm', key, iv);
  cipher.setAAD(aad);
  const text = Buffer.concat([cipher.update(value, 'utf8'), cipher.final()]);
  return Buffer.concat([iv, cipher.getAuthTag(), text]).toString('base64url');
}

function openKey(userId, name, value) {
  if (!valid(/^[a-zA-Z0-9_-]{48,2800}$/, value)) throw new Error('invalid stored key');
  const { key, aad } = credentialContext(userId, name);
  const stored = Buffer.from(value, 'base64url');
  const decipher = createDecipheriv('aes-256-gcm', key, stored.subarray(0, 12));
  decipher.setAAD(aad);
  decipher.setAuthTag(stored.subarray(12, 28));
  return Buffer.concat([decipher.update(stored.subarray(28)), decipher.final()]).toString('utf8');
}

function target(value) {
  if (typeof value !== 'string') throw new Error('invalid provider address');
  const url = new URL(value);
  if (url.protocol !== 'https:' || url.username || url.password || url.search || url.hash ||
      value.includes('\\') || url.hostname === 'localhost') throw new Error('invalid provider address');
  return url;
}

function parseProfiles(profiles) {
  if (!Array.isArray(profiles) || !profiles.length || profiles.length > 8) throw new Error('invalid providers');
  const result = new Map();
  for (const row of profiles) {
    if (!row || !valid(endpointFormat, row.endpoint) || result.has(row.endpoint) || !formats.has(row.protocol) ||
        !Array.isArray(row.models) || !row.models.length || row.models.length > 128 ||
        !row.models.every((id) => valid(modelFormat, id))) throw new Error('invalid provider profile');
    const origin = target(row.origin);
    if (origin.href !== origin.origin + '/') throw new Error('invalid provider origin');
    const makePath = (value, model) => {
      if (typeof value !== 'string' || !/^\/[A-Za-z0-9_./:{}-]+$/.test(value) ||
          value.startsWith('//') || value.split('/').some((part) => part === '..' || part === '.')) {
        throw new Error('invalid provider path');
      }
      const resolved = target(value.replace('{model}', model).replace(/^\//, origin.origin + '/'));
      if (resolved.origin !== origin.origin || /[{}]/.test(resolved.pathname)) throw new Error('invalid provider path');
      return resolved;
    };
    const generate = (model) => makePath(row.generate, model);
    generate('check');
    const catalog = row.catalog === undefined ? null : makePath(row.catalog, '');
    if (row.protocol === 'generate_content' &&
        (!row.generate.includes('{model}') || !['bearer', 'api_key_header'].includes(row.credentialMode))) {
      throw new Error('invalid content provider');
    }
    if (row.protocol === 'messages' && (!valid(/^[a-z][a-z0-9-]{0,31}-version$/, row.versionHeader) ||
        !valid(/^\d{4}-\d{2}-\d{2}$/, row.apiVersion))) {
      throw new Error('invalid message provider version');
    }
    if (!catalog && row.protocol !== 'generate_content') throw new Error('missing provider catalog');
    result.set(row.endpoint, { ...row, models: new Set(row.models), catalog, generate });
  }
  return result;
}

async function readJson(stream) {
  const buffers = [];
  let size = 0;
  for await (const chunk of stream) {
    size += chunk.length;
    if (size > maxBody) throw new Error('response size limit');
    buffers.push(chunk);
  }
  return JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(Buffer.concat(buffers)));
}

function callProvider(url, headers, body, signal) {
  return new Promise((resolve, reject) => {
    const payload = body === undefined ? undefined : JSON.stringify(body);
    const outgoing = request(url, {
      method: payload === undefined ? 'GET' : 'POST',
      headers: payload === undefined ? headers : { ...headers, 'Content-Type': 'application/json' },
      agent: false,
      rejectUnauthorized: true,
      signal,
    }, (res) => {
      if (res.statusCode !== 200) {
        res.destroy();
        return resolve({ status: res.statusCode });
      }
      readJson(res).then((data) => resolve({ status: 200, data }), reject);
    });
    outgoing.once('error', reject);
    outgoing.end(payload);
  });
}

function providerHeaders(profile, key) {
  if (profile.protocol === 'messages') {
    return { 'x-api-key': key, [profile.versionHeader]: profile.apiVersion };
  }
  if (profile.protocol === 'generate_content' && profile.credentialMode === 'api_key_header') {
    return { 'x-goog-api-key': key };
  }
  return { Authorization: 'Bearer ' + key };
}

function modelList(profile, data) {
  if (profile.protocol === 'generate_content') {
    if (!Array.isArray(data?.models)) throw new Error('bad model catalog');
    return data.models.filter((model) => typeof model?.name === 'string' && model.name.startsWith('models/') &&
      Array.isArray(model.supportedGenerationMethods) && model.supportedGenerationMethods.includes('generateContent'))
      .map((model) => model.name.slice(7));
  }
  if (!Array.isArray(data?.data)) throw new Error('bad model catalog');
  return data.data.map((model) => model?.id);
}

function providerBody(protocol, model, body, modelRole) {
  if (protocol === 'chat_completions') return { ...body, model };
  if (!Array.isArray(body.messages) || !Number.isSafeInteger(body.max_tokens) || body.max_tokens < 1 ||
      (body.response_format && body.response_format.type !== 'text')) {
    throw new Error('invalid protected prompt');
  }
  const messages = [];
  const system = [];
  for (const item of body.messages) {
    const text = typeof item?.content === 'string' ? item.content
      : Array.isArray(item?.content) && item.content.every((part) => part?.type === 'text' && typeof part.text === 'string')
        ? item.content.map((part) => part.text).join('\n') : null;
    if (text === null) throw new Error('nontext protected prompt');
    if (item.role === 'system' || item.role === 'developer') system.push(text);
    else if (item.role === 'user' || item.role === modelRole) messages.push({ role: item.role, content: text });
    else throw new Error('unsupported protected role');
  }
  const options = { temperature: body.temperature, top_p: body.top_p, stop_sequences: body.stop };
  if (protocol === 'messages') {
    return { model, messages, max_tokens: body.max_tokens, ...options, ...(system.length ? { system: system.join('\n') } : {}) };
  }
  return {
    contents: messages.map(({ role, content }) => ({ role: role === 'user' ? 'user' : 'model', parts: [{ text: content }] })),
    generationConfig: { maxOutputTokens: body.max_tokens, temperature: body.temperature,
      topP: body.top_p, stopSequences: body.stop },
    ...(system.length ? { systemInstruction: { parts: [{ text: system.join('\n') }] } } : {}),
  };
}

function protectedReply(protocol, data, modelRole) {
  const parts = protocol === 'messages' ? data?.content : data?.candidates?.[0]?.content?.parts;
  if (protocol === 'generate_content' && data?.candidates?.length !== 1) throw new Error('bad provider reply');
  if (protocol === 'chat_completions') {
    if (data?.choices?.length !== 1 || data.choices[0]?.message?.role !== modelRole ||
        typeof data.choices[0]?.message?.content !== 'string' ||
        data.choices[0].message.tool_calls != null || data.choices[0].message.function_call != null) {
      throw new Error('bad provider reply');
    }
    return { choices: [{ message: { role: modelRole, content: data.choices[0].message.content },
      finish_reason: data.choices[0].finish_reason === 'length' ? 'length' : 'stop' }] };
  }
  if (!Array.isArray(parts) || !parts.length || !parts.every((part) =>
    typeof part?.text === 'string' && (protocol !== 'messages' || part.type === 'text') &&
    !Object.keys(part).some((key) => !['text', 'type'].includes(key)))) throw new Error('nontext provider reply');
  return { choices: [{ message: { role: modelRole, content: parts.map((part) => part.text).join('') } }] };
}

function createPersonal({ profiles, readKey, modelRole, call = callProvider, now = Date.now, lifetime = 310_000 }) {
  if (!valid(/^[a-z-]{1,24}$/, modelRole)) throw new Error('invalid model role');
  const policy = parseProfiles(profiles);
  const grants = new Map();
  const fingerprintSecret = randomBytes(32);
  const version = (entry) => createHmac('sha256', fingerprintSecret)
    .update(JSON.stringify([entry.apiKey, entry.revision])).digest('hex');
  async function keyFor(userId, endpoint) {
    if (!valid(userFormat, userId) || !policy.has(endpoint)) return;
    const stored = await readKey({ userId, name: endpoint });
    if (valid(credentialFormat, stored?.apiKey) && typeof stored.revision === 'string' && stored.revision) return stored;
  }
  async function discover(profile, key) {
    if (!profile.catalog) return [...profile.models];
    const found = new Set();
    const url = new URL(profile.catalog);
    const signal = AbortSignal.timeout(8000);
    const seen = new Set();
    for (let page = 0; page < 8; page++) {
    const result = await call(url, providerHeaders(profile, key.apiKey), undefined, signal);
      if (result.status !== 200) throw new Error('model catalog unavailable');
      for (const id of modelList(profile, result.data)) if (profile.models.has(id)) found.add(id);
      const content = profile.protocol === 'generate_content';
      const next = content ? result.data.nextPageToken : result.data.has_more === true ? result.data.last_id : undefined;
      if (next === undefined || next === '' || found.size === profile.models.size) return [...found];
      if (!valid(/^[!-~]{1,1024}$/, next) || seen.has(next)) throw new Error('invalid catalog page marker');
      seen.add(next);
      url.searchParams.set(content ? 'pageToken' : 'after_id', next);
    }
    throw new Error('model catalog page limit');
  }
  async function list(userId, endpoint) {
    const profile = policy.get(endpoint);
    if (!profile) return [];
    const key = await keyFor(userId, endpoint);
    if (!key) return [];
    const models = await discover(profile, key);
    // 외부 목록이 도착하는 동안 교체된 자격으로 조회한 결과는 버린다.
    const current = await keyFor(userId, endpoint);
    return current && version(key) === version(current) ? models : [];
  }
  async function reserve(userId, endpoint, model) {
    const profile = policy.get(endpoint);
    if (!profile?.models.has(model)) return;
    const key = await keyFor(userId, endpoint);
    if (!key || !(await discover(profile, key)).includes(model)) return;
    const current = await keyFor(userId, endpoint);
    if (!current || version(current) !== version(key)) return;
    const time = now();
    for (const [id, grant] of grants) if (grant.expires <= time) grants.delete(id);
    if (grants.size >= 128) return;
    const id = 'pa-' + randomBytes(16).toString('hex');
    grants.set(id, { userId, endpoint, model, version: version(key), expires: time + lifetime });
    return id;
  }
  async function complete(body, signal) {
    const id = body?.model;
    if (!valid(grantFormat, id)) return { status: 403 };
    const grant = grants.get(id);
    grants.delete(id); // 외부 호출이 실패해도 같은 참조를 재사용하지 않는다.
    if (!grant || grant.expires <= now() || signal.aborted) return { status: 403 };
    const key = await keyFor(grant.userId, grant.endpoint);
    if (!key || version(key) !== grant.version || grant.expires <= now() || signal.aborted) return { status: 403 };
    const profile = policy.get(grant.endpoint);
    const payload = providerBody(profile.protocol, grant.model, body, modelRole);
    const response = await call(profile.generate(grant.model), providerHeaders(profile, key.apiKey), payload, signal);
    if (response.status !== 200) return { status: [401, 403, 429].includes(response.status) ? response.status : 502 };
    return { status: 200, data: protectedReply(profile.protocol, response.data, modelRole) };
  }
  return { list, reserve, complete, hasModel: (endpoint, model) => policy.get(endpoint)?.models.has(model) === true,
    release: (id) => grants.delete(id) };
}

function listenPersonal(personal, { port, key, cert, token }) {
  const expected = Buffer.from('Bearer ' + token);
  if (!Number.isInteger(port) || port < 1024 || port > 65535 || !valid(/^[A-Za-z0-9_-]{32,128}$/, token)) {
    throw new Error('invalid broker settings');
  }
  const server = createServer({ key, cert, minVersion: 'TLSv1.2', requestTimeout: 20_000 }, async (req, res) => {
    const given = Buffer.from(req.headers.authorization ?? '');
    if (req.method !== 'POST' || req.url !== path || given.length !== expected.length ||
        !timingSafeEqual(given, expected)) {
      return res.writeHead(403).end();
    }
    const cancel = new AbortController();
    res.once('close', () => cancel.abort());
    try {
      const body = await readJson(req);
      const reply = await personal.complete(body, AbortSignal.any([cancel.signal, AbortSignal.timeout(115_000)]));
      res.writeHead(reply.status, { 'content-type': 'application/json', 'cache-control': 'no-store' })
        .end(JSON.stringify(reply.data ?? { error: { code: 'personal_request_rejected' } }));
    } catch {
      if (!res.destroyed) res.writeHead(502).end();
    }
  });
  server.maxConnections = 32;
  server.listen({ host: '127.0.0.1', port, exclusive: true });
  return server;
}

let personal;
function configured(readKey, modelRole) {
  if (process.env.PROMPT_AIRLOCK_PERSONAL !== '1') return;
  if (personal) return personal;
  const profiles = JSON.parse(readFileSync(process.env.PROMPT_AIRLOCK_PERSONAL_PROFILES_FILE, 'utf8'));
  const candidate = createPersonal({ profiles, readKey, modelRole });
  const listener = listenPersonal(candidate, {
    port: Number(process.env.PROMPT_AIRLOCK_PERSONAL_PORT),
    key: readFileSync(process.env.PROMPT_AIRLOCK_PERSONAL_TLS_KEY_FILE),
    cert: readFileSync(process.env.PROMPT_AIRLOCK_PERSONAL_TLS_CERT_FILE),
    token: readFileSync(process.env.PROMPT_AIRLOCK_PERSONAL_TOKEN_FILE, 'utf8').trim(),
  });
  listener.on('error', () => {
    personal = undefined;
    listener.close();
  });
  personal = candidate;
  return personal;
}

module.exports = { configured, createPersonal, isPersonalEndpoint, listenPersonal, sealKey, openKey };

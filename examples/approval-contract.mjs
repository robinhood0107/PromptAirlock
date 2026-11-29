import { randomUUID } from 'node:crypto';
import https from 'node:https';
import { performance } from 'node:perf_hooks';

const chatPath = '/v1/chat/completions';
const approvePath = '/v1/confirmations/approve';
const lifetime = 5 * 60_000;
const maxRequestBytes = 44 * 1024 * 1024;
const maxResponseBytes = 2 * 1024 * 1024;

function post(gateway, ca, sourceToken, path, body) {
  return new Promise((resolve, reject) => {
    const request = https.request(new URL(path, gateway), {
      method: 'POST',
      agent: false,
      ca,
      rejectUnauthorized: true,
      signal: AbortSignal.timeout(155_000),
      headers: {
        Authorization: `Bearer ${sourceToken}`,
        'X-Prompt-Airlock-Grade': 'O',
        'Content-Type': 'application/json',
        'Content-Length': body.length,
      },
    }, async (response) => {
      try {
        const chunks = [];
        let size = 0;
        for await (const chunk of response) {
          size += chunk.length;
          if (size > maxResponseBytes) throw new Error('response_limit');
          chunks.push(chunk);
        }
        const text = new TextDecoder('utf-8', { fatal: true }).decode(Buffer.concat(chunks));
        resolve({ status: response.statusCode, data: JSON.parse(text) });
      } catch {
        reject(new Error('response_failed'));
      }
    });
    request.once('error', reject);
    request.end(body);
  });
}

function classify({ status, data }, approvalPrefix) {
  const code = data?.error?.code;
  const notice = data?.prompt_airlock;
  if ((status === 200 && notice?.decision === 'blocked') ||
      (status === 400 && code === 'entity_blocked') ||
      (status === 403 && ['grade_classified', 'grade_sensitive', 'grade_unresolved'].includes(code))) {
    return { state: 'blocked' };
  }

  let token;
  if (status === 409 && notice === undefined && code === 'confirmation_required') {
    token = data.error.confirm_token;
  } else if (status === 200 && data?.error === undefined && notice?.decision === 'confirmation_required') {
    const link = notice.approval_url;
    if (typeof link === 'string' && link.startsWith(approvalPrefix)) {
      token = link.slice(approvalPrefix.length);
    }
  } else if (status === 200 && data?.error === undefined && Array.isArray(data?.choices) &&
      data.choices.length === 1 && typeof data.choices[0]?.message?.content === 'string') {
    const hasOnlyDocumentStats = Array.isArray(notice?.documents) && Object.keys(notice).length === 1;
    if (notice === undefined || hasOnlyDocumentStats) {
      return { state: 'complete', text: data.choices[0].message.content };
    }
  }

  return typeof token === 'string' && token.length === 32 && /^[a-f0-9]+$/.test(token)
    ? { state: 'confirmation_required', token }
    : { state: 'error' };
}

export function createApprovalExample({
  origin, sourceToken, ca, userId, authorize, onReply = () => {}, now = () => performance.now(),
}) {
  const gateway = typeof origin === 'string' && URL.canParse(origin) && new URL(origin);
  if (!gateway || gateway.protocol !== 'https:' || gateway.hostname !== '127.0.0.1' || gateway.port === '0' ||
      (origin !== gateway.origin && origin !== `${gateway.origin}/`) ||
      typeof sourceToken !== 'string' || !/^[A-Za-z0-9_-]+$/.test(sourceToken) ||
      /\s/.test(sourceToken) || !ca?.length || typeof userId !== 'string' || !userId ||
      typeof authorize !== 'function' || typeof onReply !== 'function') {
    throw new TypeError('invalid_approval_example_configuration');
  }
  const approvalPrefix = `${gateway.origin}/console/confirm?token=`;
  let pending;
  let busy = false;
  let pausedUntil = 0;

  async function authorizedScope(input) {
    try {
      const { userId: user, sessionId, conversationId } = input ?? {};
      if (user !== userId || ![sessionId, conversationId].every(value => typeof value === 'string' && value)) {
        return undefined;
      }
      const scope = Object.freeze({ userId: user, sessionId, conversationId });
      return await authorize(scope) === true ? scope : undefined;
    } catch {
      return undefined;
    }
  }

  function take() {
    const item = pending;
    pending = undefined;
    clearTimeout(item.timer);
    return item;
  }

  function expire() {
    if (pending && now() >= pending.deadline) take().body.fill(0);
  }

  function owns(scope, id) {
    return pending && pending.id === id && pending.scope.sessionId === scope.sessionId &&
      pending.scope.conversationId === scope.conversationId;
  }

  async function finish(scope, result) {
    if (result.state === 'complete') {
      try {
        await onReply(scope, result.text);
      } catch {
        return { state: 'delivery_unknown' };
      }
    }
    return { state: result.state };
  }

  return {
    async submit(input, rawBody) {
      if (!Buffer.isBuffer(rawBody) || !rawBody.length || rawBody.length > maxRequestBytes) {
        return { state: 'error' };
      }
      const body = Buffer.from(rawBody);
      const scope = await authorizedScope(input);
      if (!scope) {
        body.fill(0);
        return { state: 'unavailable' };
      }
      expire();
      if (busy || pending || now() < pausedUntil) {
        body.fill(0);
        return { state: 'busy' };
      }

      const deadline = now() + lifetime;
      busy = true;
      try {
        const result = classify(await post(gateway, ca, sourceToken, chatPath, body), approvalPrefix);
        if (result.state !== 'confirmation_required') return await finish(scope, result);
        const received = now();
        const remaining = deadline - received;
        if (remaining <= 0) return { state: 'unavailable' };
        const id = randomUUID();
        // 사용자가 돌아오지 않아도 보류한 본문을 지운다.
        const timer = setTimeout(() => {
          if (pending?.id === id) take().body.fill(0);
        }, remaining).unref();
        pending = { id, scope, body, token: result.token, deadline, lastExpiry: received + lifetime, timer };
        return { state: 'confirmation_required', id };
      } catch {
        return { state: 'delivery_unknown' };
      } finally {
        if (pending?.body !== body) body.fill(0);
        busy = false;
      }
    },

    async cancel(input, id) {
      const scope = await authorizedScope(input);
      if (!scope) return { state: 'unavailable' };
      expire();
      if (!owns(scope, id)) return { state: 'unavailable' };
      take().body.fill(0);
      return { state: 'cancelled' };
    },

    async approve(input, id) {
      const scope = await authorizedScope(input);
      if (!scope) return { state: 'unavailable' };
      expire();
      if (!owns(scope, id)) return { state: 'unavailable' };

      // 첫 await 전에 핸들을 꺼내서 승인·취소가 같은 요청을 잡지 못하게 한다.
      const item = take();
      busy = true;
      pausedUntil = item.lastExpiry;
      try {
        const reply = await post(gateway, ca, sourceToken, approvePath,
          Buffer.from(JSON.stringify({ token: item.token })));
        if (reply.status !== 200 || reply.data?.approved !== true) return { state: 'error' };
        if (!await authorizedScope(scope) || now() >= item.deadline) return { state: 'unavailable' };
        const result = classify(await post(gateway, ca, sourceToken, chatPath, item.body), approvalPrefix);
        if (result.state === 'confirmation_required') return { state: 'error' };
        const finished = await finish(scope, result);
        if (finished.state === 'complete') pausedUntil = 0;
        return finished;
      } catch {
        return { state: 'delivery_unknown' };
      } finally {
        item.body.fill(0);
        busy = false;
      }
    },
  };
}

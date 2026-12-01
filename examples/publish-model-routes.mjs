import { randomBytes } from 'node:crypto';
import { readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const idPattern = /^[a-z0-9][a-z0-9_.-]{0,79}(?![\s\S])/;
const originPattern = /^https:\/\/127\.0\.0\.1:([1-9][0-9]{0,4})(?![\s\S])/;

export function selectRoutes(declared, catalogs) {
  if (!Array.isArray(declared) || !Array.isArray(catalogs)) throw new Error('invalid_model_policy');
  const lookup = new Map();
  for (const snapshot of catalogs) {
    const { provider, models } = snapshot ?? {};
    if (typeof provider !== 'string' || !idPattern.test(provider) || lookup.has(provider) ||
        !Array.isArray(models) || models.some((model) => typeof model !== 'string')) {
      throw new Error('invalid_provider_catalog');
    }
    lookup.set(provider, new Set(models));
  }
  const ids = new Set();
  const origins = new Set();
  const models = [];
  for (const row of declared) {
    const { provider, providerModel, id, label, origin, enabled } = row ?? {};
    const port = typeof origin === 'string' ? origin.match(originPattern)?.[1] : null;
    if (typeof provider !== 'string' || !idPattern.test(provider) ||
        typeof providerModel !== 'string' || !providerModel || typeof enabled !== 'boolean' ||
        typeof id !== 'string' || !idPattern.test(id) || ids.has(id) ||
        typeof label !== 'string' || !label || [...label].length > 80 || /[\x00-\x1f\x7f]/.test(label) ||
        !port || Number(port) > 65535 || origins.has(origin)) {
      throw new Error('invalid_model_policy');
    }
    ids.add(id);
    origins.add(origin);
    if (enabled && lookup.get(provider)?.has(providerModel)) models.push({ id, label, origin });
  }
  return { models };
}

export function publishRoutes(target, routes) {
  const content = JSON.stringify(routes, null, 2) + '\n';
  if (Buffer.byteLength(content) > 32768) throw new Error('model_routes_too_large');
  const temp = target + '.' + randomBytes(8).toString('hex');
  writeFileSync(temp, content, { mode: 0o600, flag: 'wx' });
  try {
    renameSync(temp, target);
  } finally {
    rmSync(temp, { force: true });
  }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [target, policy, ...snapshots] = process.argv.slice(2);
  const read = (file) => JSON.parse(readFileSync(file, 'utf8'));
  try {
    if (!target || !policy || !snapshots.length) throw new Error('missing_catalog_inputs');
    const routes = selectRoutes(read(policy), snapshots.map(read));
    publishRoutes(target, routes);
    console.log('published_model_routes=' + routes.models.length);
  } catch (error) {
    console.error(/^[a-z0-9_]+$/.test(error?.message) ? error.message : 'model_publish_failed');
    process.exitCode = 1;
  }
}

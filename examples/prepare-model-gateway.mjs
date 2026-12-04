import { readFileSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const efforts = new Set(['low', 'medium', 'high', 'xhigh', 'max', 'ultra']);

export function prepareModelGateway(template, policy, id, provider) {
  const rows = Array.isArray(policy) ? policy.filter((row) => row?.id === id) : [];
  const row = rows[0];
  if (rows.length !== 1 || row.provider !== provider || row.enabled !== true ||
      typeof row.providerModel !== 'string' || !/^[\x21-\x7e]{1,128}(?![\s\S])/.test(row.providerModel) ||
      !template?.provider || typeof template.provider !== 'object' || Array.isArray(template.provider)) {
    throw new Error('invalid_gateway_model_policy');
  }

  const config = structuredClone(template);
  const target = config.provider;
  const supportsEffort = target.protocol === 'local_cli' && target.cli?.result_format === 'json_lines';
  if (Object.hasOwn(row, 'reasoningEffort') && (!supportsEffort || !efforts.has(row.reasoningEffort))) {
    throw new Error('invalid_gateway_reasoning_effort');
  }
  target.model = row.providerModel;
  if (supportsEffort) {
    if (row.reasoningEffort === undefined) delete target.cli.reasoning_effort;
    else target.cli.reasoning_effort = row.reasoningEffort;
  }
  return config;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [template, policy, id, provider, destination] = process.argv.slice(2);
  const read = (file) => JSON.parse(readFileSync(file, 'utf8'));
  try {
    if (!template || !policy || !id || !provider || !destination) throw new Error('missing_gateway_model_inputs');
    const config = prepareModelGateway(read(template), read(policy), id, provider);
    writeFileSync(destination, JSON.stringify(config, null, 2) + '\n', { mode: 0o600, flag: 'wx' });
    console.log('gateway_model_config_prepared=1');
  } catch (error) {
    const known = ['invalid_gateway_model_policy', 'invalid_gateway_reasoning_effort', 'missing_gateway_model_inputs'];
    console.error(known.includes(error?.message) ? error.message : 'gateway_config_prepare_failed');
    process.exitCode = 1;
  }
}

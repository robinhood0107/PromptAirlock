import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { publishRoutes, selectRoutes } from './publish-model-routes.mjs';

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

export function prepareModelGateways(templates, policy, catalogs) {
  const routes = selectRoutes(policy, catalogs);
  const instances = routes.models.map(({ id, origin }) => {
    const { provider } = policy.find((row) => row.id === id);
    const template = Object.hasOwn(templates, provider) ? templates[provider] : undefined;
    if (template?.listen?.address !== '127.0.0.1') throw new Error('invalid_gateway_template_listener');
    const config = prepareModelGateway(template, policy, id, provider);
    config.listen.port = Number(new URL(origin).port || 443);
    return { id, config };
  });
  return { instances, routes };
}

function loadTemplates(mapFile, read) {
  const files = read(mapFile);
  if (!files || typeof files !== 'object' || Array.isArray(files)) throw new Error('invalid_gateway_template_map');
  return Object.fromEntries(Object.entries(files).map(([name, file]) => {
    const filename = resolve(dirname(resolve(mapFile)), file);
    const config = read(filename);
    const base = dirname(filename);
    // 설정 파일을 옮겨도 원래 인증서와 자격 파일을 가리키도록 경로를 고정한다.
    for (const key of ['certificate_chain', 'private_key']) {
      if (config.listen?.[key]) config.listen[key] = resolve(base, config.listen[key]);
    }
    for (const key of ['credential_file', 'trust_file']) {
      if (config.provider?.[key]) config.provider[key] = resolve(base, config.provider[key]);
    }
    return [name, config];
  }));
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const args = process.argv.slice(2);
  const read = (file) => JSON.parse(readFileSync(file, 'utf8'));
  try {
    if (args[0] === '--batch') {
      const [, templatesFile, policyFile, output, ...snapshots] = args;
      if (!templatesFile || !policyFile || !output || !snapshots.length) throw new Error('missing_gateway_model_inputs');
      const { instances, routes } = prepareModelGateways(loadTemplates(templatesFile, read), read(policyFile), snapshots.map(read));
      mkdirSync(output, { mode: 0o700 });
      for (const instance of instances) {
        writeFileSync(join(output, `config-${instance.id}.json`), JSON.stringify(instance.config, null, 2) + '\n',
          { mode: 0o600, flag: 'wx' });
      }
      publishRoutes(join(output, 'routes.candidate.json'), routes);
      console.log('gateway_model_configs_prepared=' + instances.length);
    } else {
      const [template, policy, id, provider, destination] = args;
      if (!template || !policy || !id || !provider || !destination) throw new Error('missing_gateway_model_inputs');
      const config = prepareModelGateway(read(template), read(policy), id, provider);
      writeFileSync(destination, JSON.stringify(config, null, 2) + '\n', { mode: 0o600, flag: 'wx' });
      console.log('gateway_model_config_prepared=1');
    }
  } catch (error) {
    const known = ['invalid_gateway_model_policy', 'invalid_gateway_reasoning_effort', 'missing_gateway_model_inputs',
      'invalid_gateway_template_listener', 'invalid_gateway_template_map', 'invalid_model_policy', 'invalid_provider_catalog'];
    console.error(known.includes(error?.message) ? error.message : 'gateway_config_prepare_failed');
    process.exitCode = 1;
  }
}

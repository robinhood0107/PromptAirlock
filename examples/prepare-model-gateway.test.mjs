import assert from 'node:assert/strict';
import test from 'node:test';
import { prepareModelGateway, prepareModelGateways } from './prepare-model-gateway.mjs';

const template = { origins: [{ name: 'sample-source', grade_policy: 'o-only' }],
  provider: { protocol: 'local_cli', model: 'old-model',
    cli: { executable: '/sample/cli', result_format: 'json_lines', reasoning_effort: 'medium' } } };
const row = { id: 'office-local', provider: 'local', providerModel: 'sample-model', enabled: true };

test('중앙 파일에서 지정한 모델과 강도만 인스턴스에 적용한다', () => {
  const result = prepareModelGateway(template, [{ ...row, reasoningEffort: 'xhigh' }], row.id, row.provider);
  assert.deepEqual(result, { ...template, provider: { ...template.provider, model: 'sample-model',
    cli: { ...template.provider.cli, reasoning_effort: 'xhigh' } } });
  assert.equal(template.provider.cli.reasoning_effort, 'medium');
  assert.equal(prepareModelGateway(template, [row], row.id, row.provider).provider.cli.reasoning_effort, undefined);
});

test('불명확한 모델과 지원하지 않는 강도는 설정을 생성하지 않는다', () => {
  const cloud = { provider: { protocol: 'chat_completions', model: 'original' } };
  for (const policy of [[row, row], [{ ...row, enabled: false }], [{ ...row, provider: 'other' }],
    [{ ...row, reasoningEffort: 'high --arbitrary' }], [{ ...row, reasoningEffort: null }]]) {
    assert.throws(() => prepareModelGateway(template, policy, row.id, row.provider));
  }
  assert.throws(() => prepareModelGateway(cloud, [{ ...row, reasoningEffort: 'low' }], row.id, row.provider));
  assert.equal(prepareModelGateway(cloud, [row], row.id, row.provider).provider.model, row.providerModel);
});

test('두 제공자의 허용 모델마다 동일 정책과 별도 포트를 준비한다', () => {
  const listen = { address: '127.0.0.1', port: 9443 };
  const local = { ...template, listen };
  const cloud = { listen, provider: { protocol: 'chat_completions', url: 'https://cloud.example.test/v1/chat/completions' } };
  const declared = [
    { ...row, label: 'Local', origin: 'https://127.0.0.1:7201' },
    { id: 'office-cloud', label: 'Cloud', provider: 'cloud', providerModel: 'sample-cloud',
      origin: 'https://127.0.0.1:7202', enabled: true },
    { ...row, id: 'unlisted', providerModel: 'unlisted-model', label: 'Unlisted', origin: 'https://127.0.0.1:7203' },
  ];
  const catalogs = [{ provider: 'local', models: ['sample-model'] }, { provider: 'cloud', models: ['sample-cloud'] }];
  const result = prepareModelGateways({ local, cloud }, declared, catalogs);
  assert.deepEqual(result.routes.models.map(({ id }) => id), ['office-local', 'office-cloud']);
  assert.deepEqual(result.instances.map(({ config }) => config.listen.port), [7201, 7202]);
  assert.deepEqual(result.instances[0].config.origins, template.origins);
  assert.equal(result.instances[1].config.provider.url, cloud.provider.url);
  assert.equal(cloud.listen.port, 9443);
  assert.throws(() => prepareModelGateways({ local, cloud: { ...cloud, listen: { address: '0.0.0.0' } } },
    declared, catalogs), /invalid_gateway_template_listener/);
});

import assert from 'node:assert/strict';
import test from 'node:test';
import { prepareModelGateway } from './prepare-model-gateway.mjs';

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

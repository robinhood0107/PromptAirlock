import assert from 'node:assert/strict';
import test from 'node:test';
import { selectRoutes } from './publish-model-routes.mjs';

const managed = { provider: 'cloud', providerModel: 'sample/model', id: 'managed',
  label: '관리형 모델', origin: 'https://127.0.0.1:18743', enabled: true };
const local = { provider: 'cli', providerModel: 'sample-local', id: 'local',
  label: '로컬 모델', origin: 'https://127.0.0.1:18744', enabled: true };
const catalog = [{ provider: 'cloud', models: [managed.providerModel, 'unused'] },
  { provider: 'cli', models: [local.providerModel] }];

test('관리자가 허용하고 제공자가 조회한 모델만 게시한다', () => {
  assert.deepEqual(selectRoutes([managed, { ...local, enabled: false }], catalog),
    { models: [{ id: managed.id, label: managed.label, origin: managed.origin }] });
  assert.deepEqual(selectRoutes([managed, local], []).models, []);
  assert.deepEqual(selectRoutes([managed], catalog.slice(1)).models, []);
});

test('충돌하는 경로와 외부 경로는 게시 전에 거절한다', () => {
  assert.throws(() => selectRoutes([managed, { ...local, origin: managed.origin }], catalog), /invalid_model_policy/);
  assert.throws(() => selectRoutes([{ ...managed, origin: 'https://example.test:18743' }], catalog), /invalid_model_policy/);
  assert.throws(() => selectRoutes([managed], [catalog[0], catalog[0]]), /invalid_provider_catalog/);
});

import { spawnSync } from 'node:child_process';
import { lstatSync, mkdtempSync, renameSync, rmdirSync, unlinkSync, writeFileSync, existsSync } from 'node:fs';
import { isAbsolute, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const cwd = fileURLToPath(new URL('.', import.meta.url));
const [settings = 'gateway.settings.yaml', envFile = '.env'] = process.argv.slice(2);
const result = spawnSync('docker', ['compose', '--env-file', envFile, '-f', 'compose.yaml', '-f', settings,
  'config', '--format', 'json'], { cwd, encoding: 'utf8', windowsHide: true, maxBuffer: 2 * 1024 * 1024 });

try {
  if (result.status !== 0) throw new Error('compose');
  const compose = JSON.parse(result.stdout);
  const config = compose['x-prompt-airlock'];
  const gateway = compose.services?.gateway;
  const mounts = gateway?.volumes?.filter(({ target }) => target === '/run/prompt-airlock') ?? [];
  const mount = mounts[0];
  if (!config || typeof config !== 'object' || Array.isArray(config) ||
      gateway?.environment?.PA_GATEWAY_MANAGED_CONFIG !== '1' || mounts.length !== 1 ||
      mount.type !== 'bind' || mount.read_only !== true || !isAbsolute(mount.source) ||
      !lstatSync(mount.source).isDirectory()) throw new Error('settings');
  if (gateway.network_mode === 'host' && config.listen?.address !== '127.0.0.1') {
    throw new Error('bind_address');
  }

  const temp = mkdtempSync(join(mount.source, '.config-render-'));
  const staged = join(temp, 'config.json');
  try {
    writeFileSync(staged, JSON.stringify(config, null, 2) + '\n', { mode: 0o600, flag: 'wx' });
    renameSync(staged, join(mount.source, 'config.json'));
  } finally {
    if (existsSync(staged)) unlinkSync(staged);
    rmdirSync(temp);
  }
  console.log('gateway_config_rendered=1');
} catch (error) {
  const stage = ['compose', 'bind_address'].includes(error.message) ? error.message : 'runtime';
  console.error('gateway_config_render_failed=' + stage);
  process.exitCode = 1;
}

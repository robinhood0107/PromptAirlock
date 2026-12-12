import { readFileSync, copyFileSync } from 'node:fs';

const settings = JSON.parse(readFileSync('/run/librechat/trust/settings.json', 'utf8'));
copyFileSync('/assets/librechat.yaml', '/app/librechat.yaml');
const environment = {
  ...process.env,
  CREDS_KEY: settings.CREDS_KEY, CREDS_IV: settings.CREDS_IV,
  JWT_SECRET: settings.JWT_SECRET, JWT_REFRESH_SECRET: settings.JWT_REFRESH_SECRET,
  PROMPT_AIRLOCK_TOKEN: settings.PROMPT_AIRLOCK_TOKEN,
  MONGO_URI: 'mongodb://librechat:' + encodeURIComponent(settings.MONGO_APP_PASSWORD) + '@127.0.0.1:27017/LibreChat?authSource=LibreChat',
  ENDPOINTS: 'custom', HOST: '127.0.0.1', NODE_ENV: 'production',
  DOMAIN_SERVER: process.env.DOMAIN_CLIENT, NODE_EXTRA_CA_CERTS: '/run/librechat/trust/ca.pem',
  RUM_ENABLED: 'false', SCARF_ANALYTICS: 'false',
};
process.execve('/usr/local/bin/docker-entrypoint.sh', ['docker-entrypoint.sh', 'npm', 'run', 'backend'], environment);

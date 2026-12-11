#!/bin/sh
set -eu
if [ "${MONGO_MAJOR:-}" = 4.4 ]; then
  client=mongo
else
  client=mongosh
fi
exec "$client" --quiet --norc --host 127.0.0.1 --port 27017 \
  --eval 'quit(db.adminCommand({ping: 1}).ok ? 0 : 1)'

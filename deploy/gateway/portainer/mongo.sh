#!/bin/sh
set -eu
# 다른 스택의 DB에 새로 생성한 자격을 연결하는 실수를 기동 전에 잡습니다.
marker=/data/db/.prompt-airlock-volume-id
if [ -e "$marker" ]; then
  cmp -s /db-auth/volume-id "$marker" || { echo 'Database and application state belong to different installations.' >&2; exit 1; }
elif [ -e /data/db/WiredTiger ] && [ "$(cat /db-auth/adopt-existing)" != yes ]; then
  echo 'Existing database requires its original database credentials.' >&2
  exit 1
else
  install -m 0600 /db-auth/volume-id "$marker.new"
  mv "$marker.new" "$marker"
fi
export MONGO_INITDB_ROOT_USERNAME=root MONGO_INITDB_DATABASE=LibreChat LIBRECHAT_DB_USER=librechat
MONGO_INITDB_ROOT_PASSWORD=$(cat /db-auth/root-password)
LIBRECHAT_DB_PASSWORD=$(cat /db-auth/app-password)
export MONGO_INITDB_ROOT_PASSWORD LIBRECHAT_DB_PASSWORD
install -m 0644 /assets/mongo-init.js /docker-entrypoint-initdb.d/10-create-app-user.js
exec docker-entrypoint.sh mongod --bind_ip 127.0.0.1 --port 27017 --auth

#!/bin/sh
set -eu
# 기존 데이터 파일을 다른 MongoDB 계열로 여는 것을 막습니다.
series=${MONGO_MAJOR:?Missing MongoDB series}
series_file=/data/db/.prompt-airlock-mongo-series
if [ -e "$series_file" ]; then
  if [ "$(cat "$series_file")" != "$series" ]; then
    echo 'MongoDB series differs from the data volume. Use a separate volume.' >&2
    exit 1
  fi
elif [ "$series" = 4.4 ] && [ -e /data/db/WiredTiger ]; then
  echo 'MongoDB 4.4 requires an empty data volume on first deployment.' >&2
  exit 1
fi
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
if [ ! -e "$series_file" ]; then
  (umask 077; printf '%s\n' "$series" > "$series_file.new")
  mv "$series_file.new" "$series_file"
fi
export MONGO_INITDB_ROOT_USERNAME=root MONGO_INITDB_DATABASE=LibreChat LIBRECHAT_DB_USER=librechat
MONGO_INITDB_ROOT_PASSWORD=$(cat /db-auth/root-password)
LIBRECHAT_DB_PASSWORD=$(cat /db-auth/app-password)
export MONGO_INITDB_ROOT_PASSWORD LIBRECHAT_DB_PASSWORD
install -m 0644 /assets/mongo-init.js /docker-entrypoint-initdb.d/10-create-app-user.js
exec docker-entrypoint.sh mongod --bind_ip 127.0.0.1 --port 27017 --auth

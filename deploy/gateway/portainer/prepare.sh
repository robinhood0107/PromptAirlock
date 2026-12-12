#!/bin/sh
set -eu
if [ -z "${PA_DATA_ROOT:-}" ]; then
  chown 1000:1000 /owned/input /owned/trust /owned/runtime /owned/audit /owned/models /owned/uploads
fi
chown 1000:1000 /db-auth
for file in /opt/prompt-airlock/portainer/*; do
  name=${file##*/}
  install -m 0644 "$file" "/assets/.$name.new"
  mv -f "/assets/.$name.new" "/assets/$name"
done

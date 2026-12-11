#!/bin/sh
set -eu
umask 077
mkdir -p /seed/certs /seed/secrets
if [ -f /existing/.runtime-seeded ]; then
  app_ca=/existing/certs/ca.pem
else
  if [ ! -e /seed/certs/server.pem ] && [ ! -e /seed/certs/server.key ] && [ ! -e /seed/certs/ca.pem ]; then
    cert_stage=$(mktemp -d /seed/.tls.XXXXXX)
    trap 'rm -f "$cert_stage/server.pem" "$cert_stage/server.key"; rmdir "$cert_stage"' EXIT
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 365 \
      -subj /CN=prompt-airlock -addext subjectAltName=IP:127.0.0.1 \
      -keyout "$cert_stage/server.key" -out "$cert_stage/server.pem" 2>/dev/null
    if ! { install -m 0600 "$cert_stage/server.key" /seed/certs/server.key &&
           install -m 0644 "$cert_stage/server.pem" /seed/certs/server.pem &&
           install -m 0644 "$cert_stage/server.pem" /seed/certs/ca.pem; }; then
      rm -f /seed/certs/server.key /seed/certs/server.pem /seed/certs/ca.pem
      exit 1
    fi
  fi
  test -s /seed/certs/server.pem
  test -s /seed/certs/server.key
  app_ca=/seed/certs/ca.pem
fi
test -s "$app_ca"
test -e /seed/certs/provider-ca.pem ||
  install -m 0644 /etc/ssl/certs/ca-certificates.crt /seed/certs/provider-ca.pem
install -m 0644 "$app_ca" /app-trust/ca.pem
if [ "$#" -gt 0 ]; then
  "$@"
else
  mongosh --nodb --norc --quiet --file /assets/settings.js
fi

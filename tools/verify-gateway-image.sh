#!/usr/bin/env bash
set -euo pipefail

reference=${1:?}
version=${2:-}
revision=${3:-}
test "$(docker image inspect --format '{{.Os}}/{{.Architecture}} {{.Config.User}}' "$reference")" = 'linux/amd64 1000:1000'
if [[ -n "$version" ]]; then
  test "$(docker image inspect --format '{{index .Config.Labels "org.opencontainers.image.version"}}' "$reference")" = "$version"
  test "$(docker image inspect --format '{{index .Config.Labels "org.opencontainers.image.revision"}}' "$reference")" = "$revision"
fi
docker run --rm --network none --read-only --cap-drop ALL \
  --security-opt no-new-privileges:true --entrypoint sh "$reference" \
  -c 'test -x /opt/prompt-airlock/bin/prompt-airlock && test ! -e /opt/prompt-airlock/share/models'

scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
docker save --output "$scratch/gateway.tar" "$(docker image inspect --format '{{.Id}}' "$reference")"
tar -xOf "$scratch/gateway.tar" manifest.json | jq -er '.[0].Layers[]' > "$scratch/layers"
while IFS= read -r layer; do
  tar -xOf "$scratch/gateway.tar" "$layer" | tar -tf - > "$scratch/layer-files"
  if grep -Eq '(^|/)opt/prompt-airlock/share/models(/|$)|\.onnx$' "$scratch/layer-files"; then
    echo 'A model file was found in an image layer.' >&2
    exit 1
  fi
done < "$scratch/layers"

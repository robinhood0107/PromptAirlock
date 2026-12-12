#!/usr/bin/env bash
set -euo pipefail

version=${1:?}
revision=${2:?}
candidate=${3:?}
image=pjjpjj111/prompt-airlock
number='(0|[1-9][0-9]*)'
version_pattern="^$number\.$number\.$number$"
[[ "$version" =~ $version_pattern && "$revision" =~ ^[a-f0-9]{40}$ ]]

scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
mkdir -- "$scratch/authorized" "$scratch/anonymous"
export DOCKER_CONFIG="$scratch/authorized"
printf '%s' "${DOCKERHUB_TOKEN:?}" | docker login --username pjjpjj111 --password-stdin
unset DOCKERHUB_TOKEN

digest_of() {
  docker buildx imagetools inspect --format '{{.Manifest.Digest}}' "$1"
}

release_ref="$image:$version"
# 등록된 버전은 그대로 검증한다. 중단 뒤 재실행해도 태그의 이미지를 다시 밀지 않는다.
if ! digest=$(digest_of "$release_ref" 2>"$scratch/inspect-error"); then
  grep -Fxq "ERROR: docker.io/$release_ref: not found" "$scratch/inspect-error" || {
    cat "$scratch/inspect-error" >&2
    exit 1
  }
  docker tag "$candidate" "$release_ref"
  docker push "$release_ref"
  digest=$(digest_of "$release_ref")
fi
[[ "$digest" =~ ^sha256:[a-f0-9]{64}$ ]]
DOCKER_CONFIG="$scratch/anonymous" docker pull --platform linux/amd64 "$image@$digest"
bash tools/verify-gateway-image.sh "$image@$digest" "$version" "$revision"
test "$(DOCKER_CONFIG="$scratch/anonymous" digest_of "$release_ref")" = "$digest"

latest_ref="$image:latest"
current=$(digest_of "$latest_ref")
[[ "$current" =~ ^sha256:[a-f0-9]{64}$ ]]
DOCKER_CONFIG="$scratch/anonymous" docker pull --platform linux/amd64 "$image@$current"
current_version=$(docker image inspect --format '{{index .Config.Labels "org.opencontainers.image.version"}}' "$image@$current")
[[ "$current_version" =~ $version_pattern ]]
if [[ "$current_version" == "$version" ]]; then
  test "$current" = "$digest"
elif [[ "$(printf '%s\n' "$current_version" "$version" | sort -V | tail -n 1)" == "$version" ]]; then
  docker buildx imagetools create --prefer-index=false --tag "$latest_ref" "$image@$digest"
else
  printf 'Published %s at %s. Latest remains %s.\n' "$release_ref" "$digest" "$current_version"
  exit 0
fi
test "$(DOCKER_CONFIG="$scratch/anonymous" digest_of "$latest_ref")" = "$digest"
printf 'Verified %s and %s at %s from %s\n' "$release_ref" "$latest_ref" "$digest" "$revision"

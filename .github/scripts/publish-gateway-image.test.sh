#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
mkdir "$scratch/bin" "$scratch/tools"
cd "$scratch"
export PATH="$scratch/bin:$PATH" STATE="$scratch" DOCKERHUB_TOKEN=synthetic-token
printf -v candidate_digest 'sha256:%064d' 1
printf -v previous_digest 'sha256:%064d' 2
export candidate_digest previous_digest
printf -v revision '%040d' 3

cat > bin/docker <<'DOCKER'
#!/usr/bin/env bash
set -euo pipefail
image=pjjpjj111/prompt-airlock
case "$1 $2" in
  'login --username') test "$(cat)" = synthetic-token ;;
  'tag prompt-airlock-release') printf 'tag\n' >> "$STATE/events" ;;
  "push $image:"*) printf 'push\n' >> "$STATE/events"; touch "$STATE/version-exists" ;;
  'pull --platform') [[ "$DOCKER_CONFIG" == */anonymous && ( "$4" == "$image@$candidate_digest" || "$4" == "$image@$previous_digest" ) ]] ;;
  'image inspect') cat "$STATE/latest-version" ;;
  'buildx imagetools')
    case "$3 $5" in
      'create --tag') printf 'promote\n' >> "$STATE/events"; printf '%s\n' "$candidate_digest" > "$STATE/latest-digest" ;;
      'inspect '*'Manifest.Digest'*)
        if [[ "$6" == "$image:latest" ]]; then cat "$STATE/latest-digest"
        elif [[ -e "$STATE/version-exists" ]]; then printf '%s\n' "$candidate_digest"
        else printf 'ERROR: docker.io/%s: not found\n' "$6" >&2; exit 1
        fi ;;
      *) exit 1 ;;
    esac ;;
  *) exit 1 ;;
esac
DOCKER
cat > tools/verify-gateway-image.sh <<'VERIFY'
set -eu
test "$1" = "pjjpjj111/prompt-airlock@$candidate_digest"
test -z "${DOCKERHUB_TOKEN:-}"
printf 'verify\n' >> "$STATE/events"
test ! -e "$STATE/reject"
VERIFY
chmod +x bin/docker

run_case() {
  local version=$1 latest=$2 expected=$3
  shift 3
  rm -f version-exists reject events
  printf '%s\n' "$previous_digest" > latest-digest
  printf '%s\n' "$latest" > latest-version
  for file in "$@"; do touch "$file"; done
  if bash "$repo/tools/publish-gateway-image.sh" "$version" "$revision" prompt-airlock-release; then
    test "$expected" != rejected
  else
    test "$expected" = rejected
  fi
  if [[ "$expected" == promoted ]]; then test "$(cat latest-digest)" = "$candidate_digest"
  else test "$(cat latest-digest)" = "$previous_digest"
  fi
  test "$(grep -c '^push$' events || true)" = "$([[ " $* " == *' version-exists '* ]] && echo 0 || echo 1)"
}

run_case 1.10.0 1.9.9 promoted
run_case 1.0.10 1.1.0 retained
run_case 1.10.0 1.9.9 promoted version-exists
run_case 1.10.0 1.9.9 rejected reject
run_case 1.10.0 1.10.0 rejected version-exists
printf 'Docker release policy tests passed.\n'

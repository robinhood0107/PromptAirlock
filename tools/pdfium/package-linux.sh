#!/usr/bin/env bash
# PDFium 빌드 결과를 우리 빌드가 읽는 모양으로 묶는다: <pkg>/include/*.h, <pkg>/lib/libpdfium.a, REVISION, SHA256SUMS, LICENSES/
set -euo pipefail
script_dir="$(cd -- "$(dirname -- "$0")" && pwd)"
repo="$(cd -- "$script_dir/../.." && pwd)"
base=$HOME/.cache/prompt-airlock/pdfium
src=$base/src/pdfium
pkg="$base/pkg/linux-x64"
if [[ "$#" -gt 1 ]]; then
  printf 'pdfium_package_failed code=unexpected_arguments\n' >&2
  exit 1
fi
if [[ "$#" -eq 1 ]]; then pkg="$1"; fi
pdfium_config="$repo/cmake/Pdfium.cmake"
expected_revision="$(sed -n 's/^set(PA_PDFIUM_REVISION \([0-9a-f]\{40\}\))$/\1/p' "$pdfium_config")"
expected_library_sha="$(sed -n '/^else()$/,/^endif()$/s/^  set(PA_PDFIUM_SHA256 \([0-9a-f]\{64\}\))$/\1/p' "$pdfium_config")"
license_list="$repo/tools/pdfium/license-files.list"

fail() {
  printf 'pdfium_package_failed code=%s\n' "$1" >&2
  exit 1
}

[[ -n "$expected_revision" && -n "$expected_library_sha" ]] || fail pdfium_pin_missing
[[ -d "$src" ]] || fail source_missing
[[ "$(git -C "$src" rev-parse HEAD 2>/dev/null)" == "$expected_revision" ]] || fail source_revision_mismatch
[[ -z "$(git -C "$src" status --porcelain 2>/dev/null)" ]] || fail source_dirty
[[ -f "$src/LICENSE" ]] || fail source_license_missing
[[ -f "$src/out/linux-release/obj/libpdfium.a" ]] || fail library_missing
[[ -f "$src/out/linux-release/args.gn" ]] || fail build_args_missing
[[ "$(sha256sum "$src/out/linux-release/obj/libpdfium.a" | cut -d' ' -f1)" == "$expected_library_sha" ]] || fail library_sha_mismatch
[[ -f "$license_list" && -f "$repo/THIRD_PARTY_NOTICES.md" ]] || fail license_manifest_missing
[[ "$(cut -d '|' -f2 "$license_list" | sort | uniq -d | wc -l | tr -d '[:space:]')" == 0 ]] || fail duplicate_license_destination
while IFS='|' read -r source_relative target_relative role extra; do
  [[ -n "$source_relative" ]] || continue
  [[ -z "$extra" && "$source_relative" != /* && "$target_relative" != /* ]] || fail license_manifest_invalid
  [[ "/$source_relative/" != *"/../"* && "/$target_relative/" != *"/../"* ]] || fail license_manifest_invalid
  case "$role" in license|metadata) ;; *) fail license_manifest_invalid ;; esac
  [[ -f "$src/$source_relative" ]] || fail license_source_missing
done < "$license_list"
[[ ! -e "$pkg" && ! -L "$pkg" ]] || fail package_destination_exists
mkdir -p -- "$(dirname -- "$pkg")"
mkdir -- "$pkg"
mkdir -p -- "$pkg/include/cpp" "$pkg/lib" "$pkg/LICENSES"
cp -- "$src"/public/*.h "$pkg/include/"
cp -- "$src"/public/cpp/*.h "$pkg/include/cpp/"
install -m 0644 -- "$src/out/linux-release/obj/libpdfium.a" "$pkg/lib/libpdfium.a"
install -m 0644 -- "$src/out/linux-release/args.gn" "$pkg/args.gn"
while IFS='|' read -r source_relative target_relative role extra; do
  [[ -n "$source_relative" ]] || continue
  destination="$pkg/LICENSES/$target_relative"
  mkdir -p -- "$(dirname -- "$destination")"
  install -m 0644 -- "$src/$source_relative" "$destination"
done < "$license_list"
install -m 0644 -- "$repo/THIRD_PARTY_NOTICES.md" "$pkg/LICENSES/THIRD_PARTY_NOTICES.md"
printf '%s %s\n' "$expected_revision" "$(git -C "$src" log -1 --format='%cI')" > "$pkg/REVISION"
(
  cd -- "$pkg"
  find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS
)
file_count="$(find "$pkg" -type f ! -name SHA256SUMS | wc -l | tr -d '[:space:]')"
manifest_count="$(wc -l < "$pkg/SHA256SUMS" | tr -d '[:space:]')"
license_count="$(wc -l < "$license_list" | tr -d '[:space:]')"
[[ "$file_count" == "$manifest_count" ]] || fail manifest_incomplete
printf 'package_ready revision=%s files=%s license_entries=%s manifest_entries=%s library_sha=%s\n' "$expected_revision" "$file_count" "$license_count" "$manifest_count" "$expected_library_sha"

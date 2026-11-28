#!/usr/bin/env bash
set -euo pipefail

repo="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)"
build_root="${1:?}"
destination="${2:?}"
pdfium_package_override=""
if [[ "$#" -gt 3 ]]; then
  printf 'package_failed code=unexpected_arguments\n' >&2
  exit 1
fi
if [[ "$#" -ge 3 ]]; then pdfium_package_override="$3"; fi
build_root="$(cd -- "$build_root" && pwd)"
app_source="$build_root/apps/prompt-airlock"
vault_source="$build_root/cargo/release/prompt-airlock-vault"
model_source="$build_root/models/ner"

test -x "$app_source/prompt-airlock"
test -x "$app_source/prompt-airlock-extract"
test -x "$vault_source"
test -f "$model_source/model.onnx"
test -f "$build_root/CMakeCache.txt"

mkdir -p -- "$destination"
test -z "$(find "$destination" -mindepth 1 -print -quit)"
mkdir -p -- "$destination/bin" "$destination/lib" "$destination/libexec" "$destination/share/models/ner" "$destination/share/licenses"
install -m 0755 -- "$app_source/prompt-airlock" "$destination/bin/prompt-airlock"
install -m 0755 -- "$app_source/prompt-airlock-extract" "$destination/bin/prompt-airlock-extract"
install -m 0755 -- "$vault_source" "$destination/libexec/prompt-airlock-vault"
cp -a -- "$model_source/." "$destination/share/models/ner/"
install -m 0644 -- "$repo/LICENSE" "$destination/share/licenses/PromptAirlock-LICENSE"
install -m 0755 -- "$repo/deploy/native/linux/start.sh" "$destination/start.sh"
install -m 0644 -- "$repo/deploy/native/linux/prompt-airlock.service" "$destination/prompt-airlock.service"

installed="$(sed -n 's/^VCPKG_INSTALLED_DIR:PATH=//p' "$build_root/CMakeCache.txt" | head -n 1)"
triplet="$(sed -n 's/^VCPKG_TARGET_TRIPLET:STRING=//p' "$build_root/CMakeCache.txt" | head -n 1)"
ort_version="$(sed -n 's/^set(PA_ORT_VERSION \(.*\))$/\1/p' "$repo/cmake/OnnxRuntime.cmake" | head -n 1)"
test -n "$installed"
test -n "$triplet"
test -n "$ort_version"
case "$installed" in
  /*) ;;
  *) installed="$build_root/$installed" ;;
esac
test -d "$installed/$triplet/share"
test -d "$installed/$triplet/lib"
for library in "$installed/$triplet"/lib/*.so*; do
  test -e "$library" || continue
  cp -a -- "$library" "$destination/lib/"
done
ort_root="$repo/_deps/onnxruntime-linux-x64-$ort_version"
test -f "$ort_root/lib/libonnxruntime.so.$ort_version"
test -f "$ort_root/LICENSE"
test -f "$ort_root/ThirdPartyNotices.txt"
for library in "$ort_root"/lib/*.so*; do
  test -e "$library" || continue
  cp -L -- "$library" "$destination/lib/$(basename "$library")"
done
mkdir -p -- "$destination/share/licenses/onnxruntime"
install -m 0644 -- "$ort_root/LICENSE" "$ort_root/ThirdPartyNotices.txt" "$destination/share/licenses/onnxruntime/"
while IFS= read -r -d '' copyright; do
  package="$(basename "$(dirname "$copyright")")"
  mkdir -p -- "$destination/share/licenses/vcpkg/$package"
  install -m 0644 -- "$copyright" "$destination/share/licenses/vcpkg/$package/copyright"
done < <(find "$installed/$triplet/share" -mindepth 2 -maxdepth 2 -type f -name copyright -print0)

grep -q '^PA_PDFIUM_DIR:PATH=' "$build_root/CMakeCache.txt" || {
  printf 'package_failed code=pdfium_config_missing\n' >&2
  exit 1
}
pdfium_cache_dir="$(sed -n 's/^PA_PDFIUM_DIR:PATH=//p' "$build_root/CMakeCache.txt" | head -n 1)"
if [[ -z "$pdfium_cache_dir" ]]; then
  [[ -z "$pdfium_package_override" ]] || {
    printf 'package_failed code=pdfium_override_when_disabled\n' >&2
    exit 1
  }
else
  pdfium_config="$repo/cmake/Pdfium.cmake"
  expected_revision="$(sed -n 's/^set(PA_PDFIUM_REVISION \([0-9a-f]\{40\}\))$/\1/p' "$pdfium_config")"
  expected_library_sha="$(sed -n '/^else()$/,/^endif()$/s/^  set(PA_PDFIUM_SHA256 \([0-9a-f]\{64\}\))$/\1/p' "$pdfium_config")"
  [[ -n "$expected_revision" && -n "$expected_library_sha" ]] || {
    printf 'package_failed code=pdfium_pin_missing\n' >&2
    exit 1
  }
  case "$pdfium_cache_dir" in
    /*) ;;
    *) pdfium_cache_dir="$build_root/$pdfium_cache_dir" ;;
  esac
  pdfium_package="$pdfium_cache_dir"
  if [[ -n "$pdfium_package_override" ]]; then
    [[ -d "$pdfium_package_override" ]] || {
      printf 'package_failed code=pdfium_package_missing\n' >&2
      exit 1
    }
    pdfium_package="$(cd -- "$pdfium_package_override" && pwd)"
  fi
  for package in "$pdfium_cache_dir" "$pdfium_package"; do
    test -f "$package/REVISION" || {
      printf 'package_failed code=pdfium_revision_missing\n' >&2
      exit 1
    }
    test -f "$package/lib/libpdfium.a" || {
      printf 'package_failed code=pdfium_library_missing\n' >&2
      exit 1
    }
  done
  cache_revision="$(sed -n '1s/ .*//p' "$pdfium_cache_dir/REVISION")"
  package_revision="$(sed -n '1s/ .*//p' "$pdfium_package/REVISION")"
  cache_sha="$(sha256sum "$pdfium_cache_dir/lib/libpdfium.a" | cut -d' ' -f1)"
  package_sha="$(sha256sum "$pdfium_package/lib/libpdfium.a" | cut -d' ' -f1)"
  [[ "$cache_revision" == "$expected_revision" && "$package_revision" == "$expected_revision" &&
     "$cache_sha" == "$expected_library_sha" && "$package_sha" == "$expected_library_sha" ]] || {
    printf 'package_failed code=pdfium_package_mismatch\n' >&2
    exit 1
  }
  test -f "$pdfium_package/SHA256SUMS" || {
    printf 'package_failed code=pdfium_manifest_missing\n' >&2
    exit 1
  }
  license_list="$repo/tools/pdfium/license-files.list"
  test -f "$license_list" || {
    printf 'package_failed code=pdfium_license_list_missing\n' >&2
    exit 1
  }
  test -f "$pdfium_package/LICENSES/THIRD_PARTY_NOTICES.md" || {
    printf 'package_failed code=pdfium_notice_missing\n' >&2
    exit 1
  }
  copy_pdfium_license() {
    local relative="$1"
    local missing_code="$2"
    local manifest_code="$3"
    local source="$pdfium_package/LICENSES/$relative"
    local sha
    local target="$destination/share/licenses/pdfium/$relative"
    [[ -f "$source" ]] || {
      printf 'package_failed code=%s\n' "$missing_code" >&2
      exit 1
    }
    sha="$(sha256sum "$source" | cut -d' ' -f1)"
    grep -Fqx -- "$sha  ./LICENSES/$relative" "$pdfium_package/SHA256SUMS" || {
      printf 'package_failed code=%s\n' "$manifest_code" >&2
      exit 1
    }
    mkdir -p -- "$(dirname -- "$target")"
    install -m 0644 -- "$source" "$target"
  }
  while IFS='|' read -r source_relative target_relative role extra; do
    [[ -n "$source_relative" ]] || continue
    [[ -n "$target_relative" && -z "$extra" && "$target_relative" != /* &&
       "/$target_relative/" != *"/../"* ]] || {
      printf 'package_failed code=pdfium_license_list_invalid\n' >&2
      exit 1
    }
    case "$role" in license|metadata) ;; *)
      printf 'package_failed code=pdfium_license_list_invalid\n' >&2
      exit 1
      ;;
    esac
    copy_pdfium_license "$target_relative" pdfium_license_missing pdfium_license_not_manifested
  done < "$license_list"
  copy_pdfium_license THIRD_PARTY_NOTICES.md pdfium_notice_missing pdfium_notice_not_manifested
fi

(
  cd -- "$destination"
  find . -type f ! -name manifest.sha256 -print0 | sort -z | xargs -0 sha256sum > manifest.sha256
)

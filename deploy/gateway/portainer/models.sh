#!/bin/sh
set -eu
verify_models() (
  cd "$1" && sha256sum -c - >/dev/null 2>&1 <<'MODEL_HASHES'
7794bdaa2daaa524d1e7f5e4f80e6b62c6fe3bf36d7a9175f4cd4c011837ddc3  model.onnx
9bc85a2412ae3694bffac69cb152a9aafd59fd0357e540a343fa9daa62099c38  tokenizer.json
65b1c2e17c4eb6d4f5be29e4374784a03c7b886229af948757e55f3b79444a23  config.json
MODEL_HASHES
)
if [ -d /models/ner ] && verify_models /models/ner; then
  exit 0
fi
if [ "$PA_FETCH_MODELS" != true ]; then
  echo 'Provide the approved models in models/ner or enable PA_FETCH_MODELS.' >&2
  exit 1
fi
staged=$(mktemp -d /models/.ner.XXXXXX)
trap 'rm -f "$staged/model.onnx" "$staged/tokenizer.json" "$staged/config.json"; rmdir "$staged"' EXIT
origin=https://huggingface.co/atonlee/koelectra-ko-pii-ner/resolve/1e75c01e707232401883cf364151bbe2e560c708
wget -q -T 60 -O "$staged/model.onnx" "$origin/onnx/model.onnx"
wget -q -T 60 -O "$staged/tokenizer.json" "$origin/tokenizer.json"
wget -q -T 60 -O "$staged/config.json" "$origin/config.json"
verify_models "$staged"
mkdir -p /models/ner
for name in model.onnx tokenizer.json config.json; do
  mv -f "$staged/$name" "/models/ner/$name"
done

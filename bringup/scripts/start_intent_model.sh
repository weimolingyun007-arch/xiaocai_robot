#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
workspace="$(cd -- "$script_dir/../.." && pwd)"
assets="${XIAOCAI_RESOURCE_ROOT:-$workspace/resource}/intent"
runtime="$workspace/thirdparty/llama"
if [[ -x "$runtime/llama-server" ]]; then
  launcher=("$runtime/llama-server")
else
  launcher=("$runtime/llama" server)
fi
export LD_LIBRARY_PATH="$runtime:${LD_LIBRARY_PATH:-}"
exec nice -n 5 "${launcher[@]}" \
  --host 127.0.0.1 --port 8083 --alias xiaocai-intent \
  --model "$assets/LFM2.5-350M-QAD-Q4_0.gguf" \
  --lora "$assets/xiaocai-intent-lora.gguf" \
  --ctx-size 512 --parallel 1 --threads 2 --threads-batch 2 \
  --reasoning off --no-webui --no-warmup

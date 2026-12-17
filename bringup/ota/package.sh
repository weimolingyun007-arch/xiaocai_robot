#!/usr/bin/env bash
set -euo pipefail

script_path="$(readlink -f "${BASH_SOURCE[0]}")"
workspace="$(cd "$(dirname "$script_path")/../.." && pwd)"

binary_root="$workspace/build"

if ! command -v readelf >/dev/null 2>&1; then
  echo "readelf is required to verify AArch64 executables." >&2
  exit 127
fi

temp_dir="$(mktemp -d "${TMPDIR:-/tmp}/xiaocai-package.XXXXXX")"
temp_archive=""
Cleanup() {
  if [[ -n "$temp_archive" ]]; then
    rm -f "$temp_archive"
  fi
  rm -rf "$temp_dir"
}
trap Cleanup EXIT

payload="$temp_dir/xiaocai_robot"
mkdir -p "$payload/bin" "$payload/config" "$payload/resource" "$payload/thirdparty" "$payload/msgs" "$payload/bringup/scripts" "$payload/bringup/systemd"
install -D -m 0644 "$workspace/audio_io_node/assets/boot_music.wav" "$payload/resource/audio/boot_music.wav"
install -D -m 0644 "$workspace/music_node/config/ncm_player_compat.cjs" "$payload/config/music_node/ncm_player_compat.cjs"
install -D -m 0644 "$workspace/music_node/config/ncm_prefetch.lua" "$payload/config/music_node/ncm_prefetch.lua"
install -D -m 0644 "$workspace/speech_input_node/config/sense_voice_cpu.conf" "$payload/config/speech_input_node/sense_voice_cpu.conf"
install -D -m 0755 "$binary_root/mcp_server_node/libxiaocai_mcp_audio_control.so" "$payload/plugins/mcp_server_node/libxiaocai_mcp_audio_control.so"
install -D -m 0755 "$binary_root/mcp_server_node/libxiaocai_mcp_get_weather.so" "$payload/plugins/mcp_server_node/libxiaocai_mcp_get_weather.so"
install -D -m 0755 "$binary_root/mcp_server_node/libxiaocai_mcp_command_query.so" "$payload/plugins/mcp_server_node/libxiaocai_mcp_command_query.so"
install -D -m 0755 "$binary_root/mcp_server_node/libxiaocai_mcp_music_control.so" "$payload/plugins/mcp_server_node/libxiaocai_mcp_music_control.so"
install -D -m 0755 "$binary_root/mcp_server_node/libxiaocai_mcp_memory.so" "$payload/plugins/mcp_server_node/libxiaocai_mcp_memory.so"
intent_runtime="${XIAOCAI_INTENT_RUNTIME_DIR:-$binary_root/intent_runtime/bin}"
intent_assets="$workspace/intent_node/assets"
install -D -m 0644 "$workspace/intent_node/config/route_prompt.txt" "$payload/config/intent_node/route_prompt.txt"
for artifact in LFM2.5-350M-QAD-Q4_0.gguf xiaocai-intent-lora.gguf; do
  if [[ ! -s "$intent_assets/$artifact" ]]; then
    echo "Missing local intent model asset: $intent_assets/$artifact. See intent_node/training/README.md." >&2
    exit 1
  fi
  install -D -m 0644 "$intent_assets/$artifact" "$payload/resource/intent/$artifact"
done
intent_launcher="$intent_runtime/llama-server"
[[ -f "$intent_launcher" ]] || intent_launcher="$intent_runtime/llama"
intent_runtime_files=("$intent_launcher")
for library in "$intent_runtime"/lib*.so "$intent_runtime"/lib*.so.[0-9]*; do
  [[ -f "$library" ]] || continue
  name="$(basename "$library")"
  if [[ "$name" =~ \.so(\.[0-9]+)?$ ]]; then
    intent_runtime_files+=("$library")
  fi
done
for source in "${intent_runtime_files[@]}"; do
  if [[ ! -f "$source" || "$(readelf -h "$source" | awk '/Machine:/{print $2}')" != AArch64 ]]; then
    echo "Expected an AArch64 intent runtime file: $source" >&2
    exit 1
  fi
  install -D -m 0755 "$source" "$payload/thirdparty/llama/$(basename "$source")"
done
for expression in idle listening thinking speaking quiet muted; do
  install -D -m 0644 "$workspace/display_node/assets/$expression.webp" \
    "$payload/resource/display/$expression.webp"
done

modules=(audio_io_node memory_node intent_node mcp_server_node dialogue_node tts_node speech_input_node music_node wifi_manager ble_manager display_node)
for module in "${modules[@]}"; do
  install -D -m 0644 "$workspace/$module/config/biz_config.toml" "$payload/config/$module/biz_config.toml"
done
for module in "${modules[@]}"; do
  binary="$binary_root/$module/$module"
  if [[ ! -x "$binary" ]]; then
    echo "Built executable not found: $binary. Run 'make build' first." >&2
    exit 1
  fi
  machine="$(readelf -h "$binary" | awk -F: '/Machine:/{gsub(/^ +/,"",$2); print $2}')"
  if [[ "$machine" != AArch64 ]]; then
    echo "Expected an AArch64 executable, got '$machine': $binary" >&2
    exit 1
  fi
  install -D -m 0755 "$binary" "$payload/bin/$module"
done

runtime_libraries=(
  "$workspace/thirdparty/onnxruntime/libonnxruntime.so"
  "$workspace/thirdparty/sherpa-onnx/libsherpa-onnx-c-api.so"
  "$workspace/thirdparty/vosk/libvosk.so"
)
library_count=0
for library in "${runtime_libraries[@]}"; do
  if [[ ! -f "$library" ]]; then
    echo "Runtime dependency library not found: $library" >&2
    exit 1
  fi
  machine="$(readelf -h "$library" | awk -F: '/Machine:/{gsub(/^ +/,"",$2); print $2}')"
  if [[ "$machine" != AArch64 ]]; then
    echo "Expected an AArch64 dependency library, got '$machine': $library" >&2
    exit 1
  fi
  install -D -m 0755 "$library" "$payload/thirdparty/$(basename "$library")"
  library_count=$((library_count + 1))
done
if [[ "$library_count" -ne 3 ]]; then
  echo "Expected all three runtime shared libraries, found $library_count." >&2
  exit 1
fi

interface_library_count=0
for library in "$binary_root/install/lib"/libxiaocai_msgs*.so; do
  [[ -f "$library" ]] || continue
  machine="$(readelf -h "$library" | awk -F: '/Machine:/{gsub(/^ +/,"",$2); print $2}')"
  if [[ "$machine" != AArch64 ]]; then
    echo "Expected an AArch64 interface library, got '$machine': $library" >&2
    exit 1
  fi
  install -D -m 0755 "$library" "$payload/msgs/$(basename "$library")"
  interface_library_count=$((interface_library_count + 1))
done
if [[ "$interface_library_count" -eq 0 ]]; then
  echo "Generated xiaocai_msgs runtime libraries not found in $binary_root/install/lib. Run 'make build' first." >&2
  exit 1
fi

# A node can link against the dispatch library while the dynamically loaded
# FastRTPS library still belongs to an older interface build.
fastrtps_library="$payload/msgs/libxiaocai_msgs__rosidl_typesupport_fastrtps_cpp.so"
if [[ ! -f "$fastrtps_library" ]]; then
  echo "FastRTPS C++ message support library is missing. Rebuild and install xiaocai_msgs before packaging." >&2
  exit 1
fi
fastrtps_symbols="$(readelf --wide --dyn-syms "$fastrtps_library")"
while IFS= read -r message; do
  symbol="rosidl_typesupport_fastrtps_cpp__get_message_type_support_handle__xiaocai_msgs__msg__$message"
  if ! awk -v symbol="$symbol" '$7 != "UND" && $8 == symbol { found=1 } END { exit !found }' <<< "$fastrtps_symbols"; then
    echo "FastRTPS support for $message is missing. Rebuild and install xiaocai_msgs before packaging." >&2
    exit 1
  fi
done < <(sed -n 's/^[[:space:]]*"msg\/\([^"]*\)\.msg".*/\1/p' "$workspace/xiaocai_msgs/CMakeLists.txt")

speech_assets="$workspace/speech_input_node/assets"
speech_payload="$payload/resource/speech"
vosk_model=vosk-model-small-cn-0.22
sense_model=sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17
install -D -m 0644 "$speech_assets/wake_ack.wav" "$speech_payload/wake_ack.wav"
install -D -m 0644 "$speech_assets/silero_vad.onnx" "$speech_payload/silero_vad.onnx"
for asset in \
  am/final.mdl \
  conf/mfcc.conf \
  conf/model.conf \
  graph/Gr.fst \
  graph/HCLr.fst \
  graph/disambig_tid.int \
  graph/phones/word_boundary.int \
  ivector/final.dubm \
  ivector/final.ie \
  ivector/final.mat \
  ivector/global_cmvn.stats \
  ivector/online_cmvn.conf \
  ivector/splice.conf; do
  install -D -m 0644 "$speech_assets/$vosk_model/$asset" "$speech_payload/$vosk_model/$asset"
done
install -D -m 0644 "$speech_assets/$sense_model/model.int8.onnx" "$speech_payload/$sense_model/model.int8.onnx"
install -D -m 0644 "$speech_assets/$sense_model/tokens.txt" "$speech_payload/$sense_model/tokens.txt"

tts_assets="$workspace/tts_node/assets/sherpa-onnx-vits-zh-ll"
tts_payload="$payload/resource/tts/sherpa-onnx-vits-zh-ll"
for asset in model.onnx lexicon.txt tokens.txt phone.fst date.fst number.fst; do
  install -D -m 0644 "$tts_assets/$asset" "$tts_payload/$asset"
done

for script in start_all_node.sh stop_all_node.sh start_intent_model.sh; do
  install -D -m 0755 "$workspace/bringup/scripts/$script" "$payload/bringup/scripts/$script"
done
install -D -m 0644 "$workspace/bringup/ota/xiaocai.service" "$payload/bringup/systemd/xiaocai.service"

package_name="xiaocai_robot_$(date +%Y%m%d_%H%M%S).tar.gz"
archive="$workspace/$package_name"
temp_archive="$archive.tmp.$$"
tar -C "$temp_dir" -czf "$temp_archive" xiaocai_robot
gzip -t "$temp_archive"

if ! tar -tzf "$temp_archive" | awk '
BEGIN {
  split("audio_io_node memory_node intent_node mcp_server_node dialogue_node tts_node speech_input_node music_node wifi_manager ble_manager display_node", names, " ")
  for (i in names) node[names[i]]=1
}
{
  path=$0
  sub(/\/$/, "", path)
  if (path == "xiaocai_robot" || path == "xiaocai_robot/bin" || path == "xiaocai_robot/config" || path == "xiaocai_robot/plugins" || path == "xiaocai_robot/plugins/mcp_server_node" || path == "xiaocai_robot/resource" || path == "xiaocai_robot/resource/speech" || path == "xiaocai_robot/resource/tts" || path == "xiaocai_robot/resource/audio" || path == "xiaocai_robot/resource/intent" || path == "xiaocai_robot/resource/display" || path == "xiaocai_robot/thirdparty" || path == "xiaocai_robot/thirdparty/llama" || path == "xiaocai_robot/msgs" || path == "xiaocai_robot/bringup" || path == "xiaocai_robot/bringup/scripts" || path == "xiaocai_robot/bringup/systemd") next
  count=split(path, part, "/")
  if (path == "xiaocai_robot/config/music_node/ncm_player_compat.cjs") { music_compat++; next }
  if (path == "xiaocai_robot/config/music_node/ncm_prefetch.lua") { music_prefetch++; next }
  if (path == "xiaocai_robot/config/speech_input_node/sense_voice_cpu.conf") { sense_voice_cpu++; next }
  if (path == "xiaocai_robot/plugins/mcp_server_node/libxiaocai_mcp_audio_control.so") { mcp_plugin++; next }
  if (path == "xiaocai_robot/plugins/mcp_server_node/libxiaocai_mcp_get_weather.so") { mcp_weather_plugin++; next }
  if (path == "xiaocai_robot/plugins/mcp_server_node/libxiaocai_mcp_command_query.so") { mcp_command_plugin++; next }
  if (path == "xiaocai_robot/plugins/mcp_server_node/libxiaocai_mcp_music_control.so") { mcp_control_music_plugin++; next }
  if (path == "xiaocai_robot/plugins/mcp_server_node/libxiaocai_mcp_memory.so") { mcp_memory_plugin++; next }
  if (count == 3 && part[1] == "xiaocai_robot" && part[2] == "config" && (part[3] in node)) next
  if (count == 4 && part[1] == "xiaocai_robot" && part[2] == "config" && (part[3] in node) && part[4] == "biz_config.toml") { configs[part[3]]++; next }
  if (count == 3 && part[1] == "xiaocai_robot" && part[2] == "bin" && (part[3] in node)) {
    executable[part[3]]++
    next
  }
  if (count == 3 && part[1] == "xiaocai_robot" && part[2] == "thirdparty" && part[3] ~ /\.so$/) { libraries++; next }
  if (count == 3 && part[1] == "xiaocai_robot" && part[2] == "msgs" && part[3] ~ /^libxiaocai_msgs.*\.so$/) { interface_libraries++; next }
  if (path == "xiaocai_robot/bringup/scripts/start_all_node.sh") { start_script++; next }
  if (path == "xiaocai_robot/bringup/scripts/start_intent_model.sh") { start_intent_model++; next }
  if (path == "xiaocai_robot/bringup/scripts/stop_all_node.sh") { stop_script++; next }
  if (path == "xiaocai_robot/bringup/systemd/xiaocai.service") { service_unit++; next }
  if (count >= 4 && part[1] == "xiaocai_robot" && part[2] == "resource" && (part[3] == "speech" || part[3] == "tts")) { assets++; next }
  if (count == 4 && part[1] == "xiaocai_robot" && part[2] == "resource" && part[3] == "display" && part[4] ~ /^(idle|listening|thinking|speaking|quiet|muted)\.webp$/) { display_assets++; next }
  if (path == "xiaocai_robot/resource/audio/boot_music.wav") { boot_music++; next }
  if (path == "xiaocai_robot/config/intent_node/route_prompt.txt") { intent_prompt++; next }
  if (path == "xiaocai_robot/resource/intent/LFM2.5-350M-QAD-Q4_0.gguf") { intent_model++; next }
  if (path == "xiaocai_robot/resource/intent/xiaocai-intent-lora.gguf") { intent_adapter++; next }
  if (path ~ /^xiaocai_robot\/thirdparty\/llama\/(llama|llama-server)$/) { intent_runtime++; next }
  if (path ~ /^xiaocai_robot\/thirdparty\/llama\/lib[^/]+\.so(\.[0-9]+)?$/) next
  print "Unexpected package entry: " path > "/dev/stderr"
  invalid=1
}
END {
  for (name in node) if (executable[name] != 1) { print "Missing executable: " name > "/dev/stderr"; invalid=1 }
  for (name in node) if (configs[name] != 1) { print "Missing node config: " name > "/dev/stderr"; invalid=1 }
  if (sense_voice_cpu != 1) { print "Missing SenseVoice CPU config" > "/dev/stderr"; invalid=1 }
  if (libraries == 0 || interface_libraries == 0 || assets == 0 || display_assets != 6 || boot_music != 1 || intent_model != 1 || intent_adapter != 1 || intent_prompt != 1 || intent_runtime != 1 || music_compat != 1 || music_prefetch != 1 || mcp_plugin != 1 || mcp_weather_plugin != 1 || mcp_command_plugin != 1 || mcp_control_music_plugin != 1 || mcp_memory_plugin != 1 || start_script != 1 || start_intent_model != 1 || stop_script != 1 || service_unit != 1) { print "Missing runtime dependency, custom message library, asset, MCP plugin, startup music, intent model, music compatibility adapter, bringup script, or systemd unit" > "/dev/stderr"; invalid=1 }
  if (invalid) exit 1
}'; then
  echo "Package must contain only node executables, runtime libraries, model assets, bringup scripts, and the systemd unit." >&2
  exit 1
fi

mv "$temp_archive" "$archive"
temp_archive=""
for old_archive in "$workspace"/xiaocai_robot_*.tar.gz; do
  [[ -f "$old_archive" ]] || continue
  [[ "$old_archive" == "$archive" ]] && continue
  rm -f -- "$old_archive"
done

echo "Package created: $archive"
du -h "$archive"
sha256sum "$archive"

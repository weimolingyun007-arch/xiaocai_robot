#!/usr/bin/env bash
# Standalone integration test with real MPV and a fake curl. Never open a URL.
set -euo pipefail
script=${1:-"$(dirname "$0")/../config/ncm_prefetch.lua"}
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
export PREFETCH_TEST_DIR="$work"
export PATH="$work:$PATH"
cat >"$work/curl" <<'SH'
#!/usr/bin/env bash
set -eu
cd "$PREFETCH_TEST_DIR"
grep -Fxq 'url = "https://iot202.music.126.net/song?token=example"'
while [[ $1 != --output ]]; do shift; done
printf '%s\n' "$2" >> attempts
printf audio >"$2"
case "$MODE" in
  retry) if [[ $(wc -l < attempts) == 1 ]]; then exit 28; fi ;;
  oversized) exit 63 ;;
  interrupted) exit 18 ;;
  invalid) printf '200 5 text/html'; exit 0 ;;
esac
printf '200 5 audio/mpeg'
SH
chmod +x "$work/curl"
cat >"$work/check.lua" <<'LUA'
mp.add_hook("on_load", 20, function()
    local source = mp.get_property("stream-open-filename")
    local verdict = "original"
    if source ~= mp.get_property("path") then
        local f = assert(io.open(source, "rb"))
        assert(f:read("*a") == "audio")
        f:close()
        verdict = "cached"
    end
    local out = assert(io.open(os.getenv("PREFETCH_TEST_DIR") .. "/result", "w"))
    out:write(verdict)
    out:close()
    mp.set_property("stream-open-filename", "/dev/null")
end)
LUA
check() {
  local mode=$1 expected=$2 attempts=$3 host=${4:-iot202.music.126.net}
  : > "$work/attempts"
  : > "$work/result"
  MODE="$mode" timeout 8 mpv --no-config --no-ytdl --no-video --ao=null \
    --script="$script" --script="$work/check.lua" \
    "https://$host/song?token=example" >"$work/log" 2>&1 || [[ $? == 2 ]]
  [[ $(cat "$work/result") == "$expected" && $(wc -l < "$work/attempts") == "$attempts" ]] ||
    { cat "$work/log"; echo "FAIL $mode"; exit 1; }
  while read -r file; do [[ ! -e "$file" ]]; done < "$work/attempts"
  echo "PASS $mode"
}
check normal cached 1
check retry cached 2
check oversized original 1
check interrupted original 2
check invalid original 1
check unrelated original 0 other.invalid

-- MPV's network stream can stay below the song bitrate even with an empty
-- demuxer cache. Fetch one compressed track on a fresh connection before
-- decoding. Keep the playlist URL and all PCM output settings unchanged.
local limit = tostring(12 * 1024 * 1024)
local temporary

local function cleanup()
    if temporary then
        os.remove(temporary)
        temporary = nil
    end
end

-- On Linux the open descriptor remains readable after unlink, even on seek.
mp.register_event("file-loaded", cleanup)
mp.register_event("end-file", cleanup)
mp.register_event("shutdown", cleanup)

local function run(args, input)
    return mp.command_native({
        name = "subprocess", args = args, playback_only = true,
        capture_stdout = true, capture_stderr = true, stdin_data = input,
    })
end

mp.add_hook("on_load", 10, function()
    cleanup()
    local url = mp.get_property("stream-open-filename", "")
    if not url:match("^https?://[%w.-]+%.music%.126%.net/") or
       url:find('[%c"\\]') then
        return
    end

    local file = run({"mktemp", "/dev/shm/xiaocai-track.XXXXXXXX"})
    if not file or file.status ~= 0 then return end
    temporary = file.stdout:match("^(/dev/shm/xiaocai%-track%.%w+)\n$")
    if not temporary then return end

    -- Feed the signed URL through stdin. prlimit covers chunked responses
    -- where the board's curl cannot enforce --max-filesize in advance.
    local args = {
        "prlimit", "--fsize=" .. limit, "--", "curl", "--disable",
        "--silent", "--fail", "--globoff", "--proto", "=http,https",
        "--location", "--max-redirs", "3", "--connect-timeout", "2",
        "--max-time", "6", "--speed-limit", "32768", "--speed-time", "3",
        "--max-filesize", limit, "--output", temporary,
        "--write-out", "%{http_code} %{size_download} %{content_type}", "--config", "-",
    }
    for attempt = 1, 2 do
        local result = run(args, 'url = "' .. url .. '"\n')
        if not result or result.killed_by_us then break end
        if result.status == 0 then
            local size, kind = result.stdout:match("^200 (%d+) ([^; ]+)")
            if size and tonumber(size) > 0 and
               (kind:match("^audio/") or kind == "application/octet-stream") then
                mp.set_property("stream-open-filename", temporary)
                return
            end
        end
        -- Only retry a slow, interrupted or failed connection. On other
        -- errors (including oversized tracks) let MPV open the original URL.
        if result.status ~= 28 and result.status ~= 18 and
           result.status ~= 7 and result.status ~= 56 then break end
    end
    cleanup()
end)

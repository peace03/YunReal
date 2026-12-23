-- Item 239: cutscene desk. Opens a sequence for scrubbing, live on the running scene. Run:
--   yunreal_player --scene samples/skyline42/skyline42_d1d.yun.scene.json --play samples/skyline42/scripts/director.luau
-- (d1d has no trigger volumes, so nothing starts the cutscene behind your back.)
-- Edit and save the *.yun.seq.json while this runs: it reloads and keeps the time.
-- Space play / pause, Left / Right scrub (Shift = fine), Home / End, Backspace skip, Enter reopen.

local SEQUENCE = "sequences/terrace_standoff.yun.seq.json" -- relative to the scene file
local BAR = 60

local function define(yr)
    yr.define("director", {
        { name = "toggle", bindings = { "key:space", "pad:a" } },
        { name = "scrub", kind = "Axis", bindings = { "-key:left", "key:right", "-pad:leftshoulder", "pad:rightshoulder" } },
        { name = "fine", bindings = { "key:shift", "pad:righttrigger" } },
        { name = "first", bindings = { "key:home", "pad:dpleft" } },
        { name = "last", bindings = { "key:end", "pad:dpright" } },
        { name = "skip", bindings = { "key:backspace", "pad:y" } },
        { name = "open", bindings = { "key:return", "pad:start" } },
    })
end

local function open(yr, state)
    local r = yr.call("sequence.play", { path = SEQUENCE, paused = true, watch = true })
    state.t = 0
    state.message = if r then "" else "Cannot open the sequence (see the log)."
end

local function update(yr, batch, state, dt)
    define(yr)
    if state.frame == 0 then open(yr, state) end
    state.frame += 1
    local s = yr.call("sequence.status", { after = state.serial })
    if not s then return end
    state.serial = s.serial
    for _, e in s.events or {} do
        state.message = string.format("%.2f s  %s  %s %s", e.t, e.kind, e.name, e.detail)
    end
    if not s.active then
        if yr.pressed("open") then open(yr, state) end
        yr.hud("director_bar", "Sequence ended (" .. tostring(s.end_reason) .. ").  Enter / START = open again", 24, 24, 24, 1.0, 0.85, 0.5)
        yr.hud("director_info", state.message, 24, 56, 20, 0.7, 0.9, 1.0)
        return
    end

    local t = s.time_s
    local function seek(to)
        yr.call("sequence.control", { action = "seek", time_s = math.clamp(to, 0, s.duration_s) })
    end
    if yr.pressed("toggle") then
        yr.call("sequence.control", { action = if s.state == "paused" then "resume" else "pause" })
    elseif yr.pressed("skip") then
        yr.call("sequence.control", { action = "skip" })
    elseif yr.pressed("first") then
        seek(0)
    elseif yr.pressed("last") then
        seek(s.duration_s)
    else
        local axis = yr.axis("scrub")
        if axis ~= 0 then
            if s.state ~= "paused" then yr.call("sequence.control", { action = "pause" }) end
            seek(t + axis * (if yr.down("fine") then 0.25 else 2.0) * dt)
        end
    end

    local at = math.floor(t / s.duration_s * BAR + 0.5)
    yr.hud("director_bar", string.format("[%s|%s]  %05.2f / %05.2f s  %s", string.rep("=", at), string.rep("-", BAR - at),
        t, s.duration_s, s.state), 24, 24, 24, 1.0, 0.85, 0.5)
    yr.hud("director_info", string.format("shot %s   hash %s   %s", if s.camera then s.camera.shot else "-", s.hash, state.message),
        24, 56, 20, 0.7, 0.9, 1.0)
    yr.hud("director_help", "Space play/pause   Left/Right scrub (Shift fine)   Home/End   Backspace skip", 24, 84, 18, 0.7, 0.75, 0.8)
end

return {
    entities = { "Camera" },
    init = function(state, yr)
        define(yr)
        yr.push_context("director", 25, true) -- above the cutscene layer (20)
        state.frame, state.serial, state.t, state.message = 0, 0, 0, ""
    end,
    restored = function(state, yr)
        define(yr)
        yr.push_context("director", 25, true)
        state.frame, state.serial = 0, 0
    end,
    update = update,
}

-- Item 234: playable Skyline 42 (unit 4207). Run:
--   yunreal_player --scene samples/skyline42/skyline42_d1d.yun.scene.json --play samples/skyline42/scripts/play.luau
-- Whole game (title, save slots, settings, ending screen): add --frontend-ui. Texts: play.strings.json.
-- Hot swap: save this file while playing; `state` survives.

local KMOVE = { "-key:a", "key:d", "key:w>y", "-key:s>y", "pad:leftx", "-pad:lefty>y" }

local RESTART = { name = "restart", bindings = { "key:backspace", "pad:back" }, trigger = "Hold", trigger_s = 1.0 }
local ENDING_HOLD_S = 6.0 -- cutscene shot before the ending screen

local function define(yr)
    yr.define("movement", {
        { name = "move", kind = "Axis2", bindings = KMOVE },
        { name = "sprint", bindings = { "key:shift", "pad:leftstick", "pad:righttrigger" } },
        { name = "scan", bindings = { "key:q", "pad:x" } },
        { name = "talk", bindings = { "key:e", "pad:a" } },
        { name = "timeline", bindings = { "key:t", "pad:y" } },
        -- Look: degrees = mouse pixels * 0.1, or stick * 600 per second * scale; the player's sensitivity
        -- and invert-Y settings are applied by the input system.
        { name = "look_x", kind = "Delta", bindings = { "mouse:x" }, scale = 0.1 },
        { name = "look_y", kind = "Delta", bindings = { "mouse:y" }, scale = 0.1 },
        { name = "stick_x", kind = "Delta", bindings = { "pad:rightx" }, scale = 0.28 },
        { name = "stick_y", kind = "Delta", bindings = { "pad:righty" }, scale = 0.18 },
        { name = "recenter", bindings = { "key:c", "mouse:middle", "pad:rightstick" } },
        RESTART,
    })
    -- Time bar: blocks movement and look while it is open.
    yr.define("timeline", {
        { name = "timeline", bindings = { "key:t", "pad:y" } },
        { name = "scrub", kind = "Axis", bindings = { "-key:left", "key:right", "-pad:leftshoulder", "pad:rightshoulder" } },
        RESTART,
    })
    yr.define("ui", {
        { name = "up", bindings = { "key:w", "key:up", "pad:dpup", "pad:lefty-" } },
        { name = "down", bindings = { "key:s", "key:down", "pad:dpdown", "pad:lefty+" } },
        { name = "confirm", bindings = { "key:e", "key:return", "pad:a" } },
        { name = "cancel", bindings = { "key:tab", "pad:b" } },
    })
    -- Cutscene layer: swallows movement and look.
    yr.define("cutscene", { { name = "skip", bindings = { "key:e", "pad:a" } }, RESTART })
end

-- id -> label of everything that is not found by scanning (deductions, events, dialogue, endings).
local CHOICES = {
    { "r_trajectory", "Reconstruct: casing + broken partition" },
    { "d_motive", "Connect: access log + termination notice" },
    { "d_weakness", "Deduce: he is hypoglycemic" },
    { "d_hostage_hurt", "Connect: blood drops + phone call" },
    { "d_daughter", "Connect: photo + motive" },
    { "e_terrace_open", "Open the terrace door" },
    { "t_greet", "SAY: approach slowly" },
    { "t_empathy", "SAY: twenty-two years" },
    { "t_sugar", "SAY: offer juice" },
    { "t_daughter", "SAY: mention Ana" },
    { "t_ask_mira", "SAY: ask about Mira's hand" },
    { "t_reassure_shot", "SAY: the shot went high" },
    { "t_lie", "SAY: promise no charges" },
    { "t_threaten", "SAY: order him down" },
    { "t_stall", "SAY: keep him talking" },
    { "ev_snipers_ready", "RADIO: overwatch report" },
    { "end_surrender", "ENDING: let him surrender" },
    { "end_sniper", "ENDING: authorise overwatch" },
    { "end_fall", "ENDING: ..." },
    { "end_mira_hurt", "ENDING: ..." },
}
local CLUES = {
    c_door_log = "Door access log", c_phone = "Mira's phone", c_blood = "Blood drops",
    c_notice = "Termination notice", c_insulin = "Empty insulin pen", c_casing = "Casing",
    c_photo = "Opening day photo", c_glass = "Broken partition",
}
local LABEL, TALK = {}, {} -- TALK: choices with a subtitle line in play.strings.json
for _, c in CHOICES do
    LABEL[c[1]] = c[2]
    local kind = string.match(c[1], "^(%a+)_")
    if kind ~= "d" and kind ~= "r" then TALK[c[1]] = true end
end

local function init(state, yr)
    state.moving = false
    state.ref_yaw = 0
    state.scan_left = 0
    state.scrubbing = false
    state.scrub_s = 0
    state.menu = false
    state.cursor = 1
    state.items = {}
    state.frame = 0
    state.message = "Find out what happened in 4207."
    state.ending = ""
    state.ending_s = 0
    state.free_look = false
    state.trust, state.findings = 0, 0
    yr.call("narrative.act", { reset = true })
    yr.call("forensics.scan", { active = false })
end

-- A saved game: the scene and the case progress are back, short-lived things start fresh.
local function restored(state, yr)
    define(yr)
    state.moving = true -- the first update without stick input stops a saved walk
    state.scan_left, state.scrub_s = 0, 0
    state.scrubbing, state.menu, state.free_look = false, false, false
    state.items, state.cursor = {}, 1
    if state.message == "Scanning..." then state.message = "" end
    yr.call("forensics.scan", { active = false })
    yr.call("forensics.timeline", { mode = "record", time_s = 0 })
    if state.ending ~= "" then
        yr.push_context("cutscene", 20, true)
        yr.call("camera.director", { entity = "Camera", push = "cutscene", shot_entity = "ShotStandoff" })
    end
end

local function look(yr, state)
    if yr.pressed("recenter") then
        yr.call("camera.look", { entity = "Camera", recenter = true })
        state.free_look = false
    end
    local dx = yr.axis("look_x") + yr.axis("stick_x")
    local dy = yr.axis("look_y") + yr.axis("stick_y")
    if dx ~= 0 or dy ~= 0 then -- right / down on the device turns right / down
        local r = yr.call("camera.look", { entity = "Camera", yaw_delta_deg = -dx, pitch_delta_deg = -dy })
        if r and r.accepted then state.free_look = true end
    end
end

local function walkable(yr, x, y, z, dx, dz, dist)
    local longest = dist
    for _, height in { 0.5, 1.1 } do
        local r = yr.call("physics.raycast", { from = { x, y + height, z }, dir = { dx, 0, dz }, max = dist + 0.35 })
        if r and r.hit then longest = math.min(longest, r.distance - 0.35) end
    end
    return longest
end

local function move(yr, state, px, py, pz, cam_yaw)
    local mx, my = yr.axis2("move")
    local len = math.sqrt(mx * mx + my * my)
    if len < 0.2 then
        -- An empty Luau table becomes a JSON object, so "stop here" is a one-point path.
        if state.moving then yr.call("character.drive", { entity = "SN4", path = { { px, py, pz } } }) end
        state.moving = false
        return
    end
    -- The automatic camera swings behind the walk, so its yaw is latched; a camera the player turned
    -- stays where it is and steers the walk.
    if not state.moving or state.free_look then state.ref_yaw = cam_yaw end
    state.moving = true
    local y = math.rad(state.ref_yaw)
    local fx, fz = -math.sin(y), -math.cos(y)
    local dx = (math.cos(y) * mx + fx * my) / len
    local dz = (-math.sin(y) * mx + fz * my) / len
    local reach = walkable(yr, px, py, pz, dx, dz, 1.2)
    if reach < 0.15 then -- slide along the wall
        for _, axis in { { if dx >= 0 then 1 else -1, 0, math.abs(dx) }, { 0, if dz >= 0 then 1 else -1, math.abs(dz) } } do
            if axis[3] > 0.25 then
                local r = walkable(yr, px, py, pz, axis[1], axis[2], 1.2)
                if r >= 0.15 then
                    dx, dz, reach = axis[1], axis[2], r
                    break
                end
            end
        end
    end
    local speed = (if yr.down("sprint") then 2.4 else 1.5) * math.min(len, 1)
    local path = { { px, py, pz } }
    if reach >= 0.15 then path = { { px + dx * reach, py, pz + dz * reach } } end
    yr.call("character.drive", { entity = "SN4", path = path, loop = false, speed_mps = speed })
end

local function open_menu(yr, state, near_varga)
    local status = yr.call("narrative.status", { take_events = false })
    if not status then return end
    local enabled = {}
    for _, id in status.enabled or {} do enabled[id] = true end
    local items = {}
    for _, c in CHOICES do
        local id = c[1]
        local needs_varga = string.sub(id, 1, 2) == "t_" or string.sub(id, 1, 4) == "end_"
        if enabled[id] and (near_varga or not needs_varga) then table.insert(items, id) end
    end
    if #items == 0 then
        state.message = "Nothing to conclude yet. Scan more (Q / X)."
        return
    end
    state.items, state.cursor, state.menu = items, 1, true
    yr.push_context("ui", 30, true)
    if near_varga then yr.call("camera.director", { entity = "Camera", push = "dialogue", partner = "Varga" }) end
end

local function close_menu(yr, state)
    state.menu = false
    yr.pop_context("ui")
    yr.call("camera.director", { entity = "Camera", pop_kind = "dialogue" })
    for i = 1, 12 do yr.hud("menu" .. i, nil) end
    yr.hud("menutitle", nil)
end

local function choose(yr, state, id)
    local r = yr.call("narrative.act", { node = id })
    if not r then return end
    if r.accepted == false then
        state.message = "That does not work yet."
        return
    end
    state.message = LABEL[id] or id
    if TALK[id] then yr.call("game.subtitle", { key = "sub." .. id, seconds = 6 }) end
    if id == "r_trajectory" then yr.call("forensics.break", { entity = "GlassPane" }) end
    if string.sub(id, 1, 4) == "end_" then
        state.ending = id
        state.ending_s = 0
        yr.push_context("cutscene", 20, true)
        yr.call("camera.director", { entity = "Camera", push = "cutscene", shot_entity = "ShotStandoff" })
    end
end

local function menu_update(yr, state)
    local n = #state.items
    if yr.pressed("down") then state.cursor = state.cursor % n + 1 end
    if yr.pressed("up") then state.cursor = (state.cursor - 2) % n + 1 end
    if yr.pressed("cancel") then
        close_menu(yr, state)
    elseif yr.pressed("confirm") then
        local id = state.items[state.cursor]
        close_menu(yr, state)
        choose(yr, state, id)
    end
end

local function draw(yr, state)
    local pad = yr.device() == "gamepad"
    yr.hud("help", if pad
        then "L-stick move (R2 run)   R-stick look (R3 recenter)   X scan   A conclude / talk   Y timeline (LB/RB)   hold BACK restart"
        else "WASD move (Shift run)   Mouse look (C recenter)   Q scan   E conclude / talk   T timeline (arrows)   hold Backspace restart",
        24, 24, 20, 0.75, 0.8, 0.85)
    yr.hud("message", state.message, 24, 56, 28, 1.0, 0.95, 0.7)
    if state.menu then
        yr.hud("menutitle", if pad then "Choose  (A confirm, B back)" else "Choose  (E confirm, Tab back)",
            24, 130, 24, 0.4, 0.9, 1.0)
        for i = 1, 12 do
            local id = state.items[i]
            if id then
                local mark = if i == state.cursor then "> " else "   "
                local shade = if i == state.cursor then 1.0 else 0.65
                yr.hud("menu" .. i, mark .. LABEL[id], 24, 132 + i * 34, 26, shade, shade, shade)
            else
                yr.hud("menu" .. i, nil)
            end
        end
    end
    if state.scrubbing then
        yr.hud("scrub", string.format("TIMELINE  %.1f s", state.scrub_s), 24, 96, 24, 1.0, 0.6, 0.4)
    else
        yr.hud("scrub", nil)
    end
end

local function update(yr, batch, state, dt)
    define(yr) -- idempotent; keeps bindings current after a hot swap
    state.frame += 1
    -- Batch order matches `entities`: SN4, Camera, Varga.
    local px = buffer.readf32(batch.pos, 0)
    local py = buffer.readf32(batch.pos, 4)
    local pz = buffer.readf32(batch.pos, 8)
    local cam_yaw = buffer.readf32(batch.yaw, 4)
    local vx, vz = buffer.readf32(batch.pos, 24), buffer.readf32(batch.pos, 32)
    local near_varga = math.sqrt((px - vx) ^ 2 + (pz - vz) ^ 2) < 3.5

    if yr.pressed("restart") then
        yr.call("narrative.act", { reset = true })
        yr.call("forensics.scan", { active = false })
        yr.call("camera.director", { entity = "Camera", clear = true })
        if state.ending ~= "" then yr.pop_context("cutscene") end
        if state.scrubbing then
            yr.pop_context("timeline")
            yr.call("forensics.timeline", { mode = "record", time_s = 0 })
            state.scrubbing, state.scrub_s = false, 0
        end
        state.ending = ""
        state.message = "Case restarted."
    end

    if state.menu then
        menu_update(yr, state)
    elseif state.ending ~= "" then
        local before = state.ending_s
        state.ending_s = if yr.pressed("skip") then ENDING_HOLD_S else math.min(before + dt, ENDING_HOLD_S)
        if before < ENDING_HOLD_S and state.ending_s >= ENDING_HOLD_S then
            local r = yr.call("game.ending", { id = state.ending,
                params = { findings = tostring(state.findings), trust = tostring(state.trust) } })
            if not (r and r.shown) then state.message = "Case closed. Hold BACK / Backspace to restart." end
        end
    else
        look(yr, state)
        move(yr, state, px, py, pz, cam_yaw)
        if yr.pressed("talk") then open_menu(yr, state, near_varga) end
        if yr.pressed("scan") and state.scan_left <= 0 then
            yr.call("forensics.scan", { active = true, restart = true, origin_camera = false,
                origin = { px, py + 1.0, pz }, range_m = 3.0, wave_speed_mps = 6.0 })
            yr.call("camera.director", { entity = "Camera", push = "scan" })
            state.scan_left = 2.5
            state.message = "Scanning..."
        end
        if yr.pressed("timeline") then
            state.scrubbing = not state.scrubbing
            state.scrub_s = if state.scrubbing then 10 else 0
            if state.scrubbing then yr.push_context("timeline", 10, true) else yr.pop_context("timeline") end
            yr.call("forensics.timeline", { mode = if state.scrubbing then "scrub" else "record", time_s = state.scrub_s })
        end
        if state.scrubbing then
            local s = yr.axis("scrub")
            if s ~= 0 then
                state.scrub_s = math.clamp(state.scrub_s + s * 4 * dt, 0, 20)
                yr.call("forensics.timeline", { time_s = state.scrub_s })
            end
        end
    end

    if state.scan_left > 0 then
        state.scan_left -= dt
        if state.scan_left <= 0 then
            yr.call("forensics.scan", { active = false })
            yr.call("camera.director", { entity = "Camera", pop_kind = "scan" })
            if state.message == "Scanning..." then state.message = "Nothing new here." end
        end
    end

    if state.frame % 6 == 0 then
        local status = yr.call("narrative.status", { take_events = true })
        if status then
            for _, event in status.events or {} do
                local id = string.match(event, "^fired:(.+)$")
                if id and CLUES[id] then state.message = "Clue found: " .. CLUES[id] end
            end
            local trust = status.meters and status.meters.trust or 0
            local hint = if status.hint and status.hint.level > 0 then "Hint: " .. status.hint.text else ""
            state.trust, state.findings = trust, #(status.fired or {})
            yr.hud("trust", string.format("Trust %d   Findings %d", trust, #(status.fired or {})), 24, 690, 20, 0.6, 1.0, 0.7)
            yr.hud("hint", hint, 24, 660, 20, 1.0, 0.8, 0.5)
        end
    end
    draw(yr, state)
end

return {
    entities = { "SN4", "Camera", "Varga" },
    init = function(state, yr)
        define(yr)
        init(state, yr)
    end,
    restored = restored,
    update = update,
}

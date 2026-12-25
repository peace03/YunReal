-- Phase I-4 effect demo. Run: yunreal_player --scene samples/fx/fx_showcase.yun.scene.json --play samples/fx/fx_play.luau
-- 1 dissolve / rebuild   2 cloak   3 shield + portal   4 underwater   5 scan reveal   6 HUD dissolve
-- F shockwave            hold E (pad A) = charge, then a mode change through the refracting reveal
local KEYS = { "1", "2", "3", "4", "5", "6" }

local function text(yr, id, s, y) yr.hud(id, s, 24, y, 16, 0.85, 0.93, 1.0) end

return {
    init = function(state, yr)
        local actions = {
            { name = "warp", bindings = { "key:e", "pad:a" }, trigger = "Hold", trigger_s = 1.2 },
            { name = "wave", bindings = { "key:f", "pad:x" } },
        }
        for i, k in KEYS do table.insert(actions, { name = "fx" .. i, bindings = { "key:" .. k } }) end
        yr.define("movement", actions)
        state.on = {}
        state.warm = false
        yr.call("screen_fx.set", { transition = { enabled = true, hold_action = "warp" } })
    end,
    update = function(yr, batch, state, dt)
        local function toggled(i)
            if not yr.pressed("fx" .. i) then return nil end
            state.on[tostring(i)] = not state.on[tostring(i)]
            return state.on[tostring(i)]
        end
        local v = toggled(1)
        if v ~= nil then
            yr.call("surface_fx.set", { entity = "Vase", preset = "burn_away", animate_to = v and 1 or 0, duration_s = 1.5 })
            yr.call("surface_fx.set", { entity = "Crate", preset = "hologram_build", animate_to = v and 1 or 0, duration_s = 1.5 })
        end
        v = toggled(2)
        if v ~= nil then
            yr.call("surface_fx.set", { entity = "Android", preset = "stealth_cloak", animate_to = v and 1 or 0, duration_s = 1.2 })
        end
        v = toggled(3)
        if v ~= nil then
            yr.call("surface_fx.set", { entity = "Shield", preset = "energy_shield", fluid = { enabled = v } })
            yr.call("surface_fx.set", { entity = "Portal", preset = "portal", fluid = { enabled = v } })
        end
        v = toggled(4)
        if v ~= nil then yr.call("screen_fx.set", { preset = "underwater", distortion = { enabled = v } }) end
        v = toggled(5)
        if v ~= nil then
            yr.call("screen_fx.set", { preset = "scan_reveal", reveal = { layer = "scene", progress = v and 0 or 1 },
                                       animate_to = 1, duration_s = 2.0 })
        end
        v = toggled(6)
        if v ~= nil then
            yr.call("screen_fx.set", { preset = "ui_dissolve", reveal = { progress = v and 1 or 0 }, animate_to = v and 0 or 1, duration_s = 1.0 })
        end
        if yr.pressed("wave") then
            yr.call("screen_fx.shockwave", { entity = "Crate", radius = 4, strength = 0.9 })
        end
        if yr.pressed("warp") then -- the hold completed: change the "mode" behind the frozen image
            yr.call("screen_fx.transition", {})
            state.warm = not state.warm
            yr.call("surface_fx.set", { entity = "BackWall", fluid = { enabled = state.warm, space = "world", tiling = { 0.35, 0.35 },
                color_a = { 0.9, 0.35, 0.1 }, color_b = { 0.12, 0.02, 0.06 }, intensity = 0.7, viscosity = 0.4 } })
        end
        text(yr, "a", "1 dissolve  2 cloak  3 shield + portal  4 underwater  5 scan  6 HUD dissolve  F shockwave", 24)
        text(yr, "b", string.format("hold E: %d%%", math.floor(yr.hold("warp") * 100)), 48)
    end,
}

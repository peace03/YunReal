// Item 234: Luau host (see luau_system.hpp).
#include "yunreal/script/luau_system.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/platform/input_actions.hpp"

#include <glaze/glaze.hpp>
#include <lua.h>
#include <luacode.h>
#include <lualib.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

template <> struct glz::meta<yr::platform::ActionKind> {
    using enum yr::platform::ActionKind;
    static constexpr auto value = glz::enumerate(Button, Axis, Delta, Axis2);
};
template <> struct glz::meta<yr::platform::Trigger> {
    using enum yr::platform::Trigger;
    static constexpr auto value = glz::enumerate(Down, Tap, Hold, DoubleTap);
};

namespace yr::script {

struct LuauSystem::Impl {
    lua_State* L = nullptr;
    LuauHost host;
    usize used = 0;
    usize limit = 0;
    f32 time_limit_ms = 0.0f;
    std::chrono::steady_clock::time_point deadline{};
    int module_ref = LUA_NOREF;
    int state_ref = LUA_NOREF;
    int yr_ref = LUA_NOREF;
    bool restored = false; ///< restore_state() was given: the first load calls `restored`, not `init`
    std::filesystem::path path;
    std::filesystem::file_time_type stamp{};
    std::vector<std::string> entities;
    std::vector<ScriptHudCommand> hud;
};

namespace {

constexpr int kMaxDepth = 32;

void* allocate(void* ud, void* ptr, size_t old_size, size_t new_size) {
    auto& s = *static_cast<LuauSystem::Impl*>(ud);
    if (new_size == 0) {
        s.used -= old_size;
        std::free(ptr);
        return nullptr;
    }
    if (new_size > old_size && s.used + (new_size - old_size) > s.limit) return nullptr;
    void* out = std::realloc(ptr, new_size);
    if (out != nullptr) s.used = s.used - old_size + new_size;
    return out;
}

void interrupt(lua_State* L, int gc) {
    if (gc >= 0) return;
    const auto& s = *static_cast<LuauSystem::Impl*>(lua_callbacks(L)->userdata);
    if (std::chrono::steady_clock::now() > s.deadline) luaL_error(L, "script time limit exceeded");
}

[[nodiscard]] LuauSystem::Impl& self(lua_State* L) {
    return *static_cast<LuauSystem::Impl*>(lua_callbacks(L)->userdata);
}

/// Lua value at `index` -> JSON value. False on functions, userdata, cycles (depth) or NaN.
[[nodiscard]] bool to_json(lua_State* L, int index, glz::generic& out, int depth = 0) {
    index = lua_absindex(L, index);
    switch (lua_type(L, index)) {
    case LUA_TNIL: out = nullptr; return true;
    case LUA_TBOOLEAN: out = lua_toboolean(L, index) != 0; return true;
    case LUA_TNUMBER: {
        const double v = lua_tonumber(L, index);
        out = v;
        return std::isfinite(v);
    }
    case LUA_TSTRING: {
        size_t len = 0;
        const char* s = lua_tolstring(L, index, &len);
        out = std::string(s, len);
        return true;
    }
    case LUA_TTABLE: break;
    default: return false;
    }
    if (depth >= kMaxDepth || !lua_checkstack(L, 4)) return false;
    const int n = lua_objlen(L, index);
    glz::generic::array_t array(static_cast<usize>(n));
    glz::generic::object_t object;
    int keys = 0;
    for (lua_pushnil(L); lua_next(L, index) != 0; lua_pop(L, 1)) {
        ++keys;
        glz::generic value;
        if (!to_json(L, -1, value, depth + 1)) {
            lua_pop(L, 2);
            return false;
        }
        if (lua_type(L, -2) == LUA_TSTRING) {
            object.emplace(lua_tostring(L, -2), std::move(value));
        } else if (lua_type(L, -2) == LUA_TNUMBER) {
            const double k = lua_tonumber(L, -2);
            if (n > 0 && k >= 1.0 && k <= n && k == std::floor(k)) array[static_cast<usize>(k) - 1u] = std::move(value);
            else { lua_pop(L, 2); return false; } // sparse / mixed number keys do not survive JSON
        } else {
            lua_pop(L, 2);
            return false;
        }
    }
    if (n > 0 && keys == n && object.empty()) out = std::move(array);
    else if (n > 0) return false;
    else out = std::move(object);
    return true;
}

void push_json(lua_State* L, const glz::generic& v, int depth = 0) {
    if (depth >= kMaxDepth || !lua_checkstack(L, 3)) {
        lua_pushnil(L);
    } else if (const auto* b = v.get_if<bool>()) {
        lua_pushboolean(L, *b ? 1 : 0);
    } else if (const auto* d = v.get_if<double>()) {
        lua_pushnumber(L, *d);
    } else if (const auto* s = v.get_if<std::string>()) {
        lua_pushlstring(L, s->data(), s->size());
    } else if (const auto* a = v.get_if<glz::generic::array_t>()) {
        lua_createtable(L, static_cast<int>(a->size()), 0);
        for (usize i = 0; i < a->size(); ++i) {
            push_json(L, (*a)[i], depth + 1);
            lua_rawseti(L, -2, static_cast<int>(i) + 1);
        }
    } else if (const auto* o = v.get_if<glz::generic::object_t>()) {
        lua_createtable(L, 0, static_cast<int>(o->size()));
        for (const auto& [key, value] : *o) {
            push_json(L, value, depth + 1);
            lua_setfield(L, -2, key.c_str());
        }
    } else {
        lua_pushnil(L);
    }
}

[[nodiscard]] std::string_view check_view(lua_State* L, int index) {
    size_t len = 0;
    const char* s = luaL_checklstring(L, index, &len);
    return {s, len};
}

// ---- yr table ------------------------------------------------------------------------------

int yr_down(lua_State* L) {
    auto* in = self(L).host.input;
    lua_pushboolean(L, in != nullptr && in->action(check_view(L, 1)));
    return 1;
}
int yr_pressed(lua_State* L) {
    auto* in = self(L).host.input;
    lua_pushboolean(L, in != nullptr && in->action_pressed(check_view(L, 1)));
    return 1;
}
int yr_hold(lua_State* L) {
    auto* in = self(L).host.input;
    lua_pushnumber(L, in != nullptr ? in->hold_progress(check_view(L, 1)) : 0.0);
    return 1;
}
int yr_axis(lua_State* L) {
    auto* in = self(L).host.input;
    lua_pushnumber(L, in != nullptr ? in->action_axis(check_view(L, 1)) : 0.0);
    return 1;
}
int yr_axis2(lua_State* L) {
    auto* in = self(L).host.input;
    const Vec2 v = in != nullptr ? in->action_axis2(check_view(L, 1)) : Vec2(0.0f);
    lua_pushnumber(L, v.x);
    lua_pushnumber(L, v.y);
    return 2;
}
int yr_device(lua_State* L) {
    auto* in = self(L).host.input;
    lua_pushstring(L, in != nullptr && in->last_device() == platform::InputDevice::Gamepad ? "gamepad" : "keyboard_mouse");
    return 1;
}
int yr_push_context(lua_State* L) {
    const std::string_view name = check_view(L, 1);
    const auto priority = static_cast<i32>(luaL_checkinteger(L, 2));
    if (auto* in = self(L).host.input) in->push_context(name, priority, lua_toboolean(L, 3) != 0);
    return 0;
}
int yr_pop_context(lua_State* L) {
    const std::string_view name = check_view(L, 1);
    if (auto* in = self(L).host.input) in->pop_context(name);
    return 0;
}

/// yr.define(context, { {name=, bindings={...}, kind=?, trigger=?, trigger_s=?, curve=?, scale=?}, ... })
int yr_define(lua_State* L) {
    const std::string_view context = check_view(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    glz::generic json;
    std::string text;
    std::vector<platform::ActionDef> defs;
    if (!to_json(L, 2, json) || glz::write_json(json, text)) luaL_error(L, "yr.define: bad action list");
    if (glz::read_json(defs, text)) luaL_error(L, "yr.define: bad action list");
    if (auto* in = self(L).host.input) in->define(context, std::move(defs));
    return 0;
}

/// Runs an engine tool with JSON parameters and pushes the result table, or nil + message.
int call_tool(lua_State* L, std::string_view tool, const std::string& params) {
    auto& s = self(L);
    const auto t0 = std::chrono::steady_clock::now();
    Result<std::string> result = s.host.call ? s.host.call(tool, params)
                                             : Result<std::string>(make_error(ErrorCode::NotFound, "no host"));
    s.deadline += std::chrono::steady_clock::now() - t0; // engine work is not script time
    glz::generic out;
    if (result && !glz::read_json(out, *result)) {
        push_json(L, out);
        return 1;
    }
    lua_pushnil(L);
    lua_pushstring(L, result ? "bad JSON result" : result.error().message.c_str());
    return 2;
}

/// yr.call(tool, params?) -> result table, or nil + message.
int yr_call(lua_State* L) {
    const std::string_view tool = check_view(L, 1);
    std::string params = "{}";
    if (!lua_isnoneornil(L, 2)) {
        glz::generic json;
        if (!to_json(L, 2, json) || glz::write_json(json, params)) luaL_error(L, "yr.call: params must be plain data");
    }
    return call_tool(L, tool, params);
}

/// fn(name, options?) as a tool call with `key` = name merged into the options.
int call_named(lua_State* L, std::string_view tool, const char* key) {
    std::string params = "{}";
    glz::generic json;
    if (lua_isnoneornil(L, 2)) {
        json = glz::generic::object_t{};
    } else if (!lua_istable(L, 2) || !to_json(L, 2, json)) {
        luaL_error(L, "options must be a table of plain data");
    }
    if (!json.is_object()) json = glz::generic::object_t{}; // an empty table
    json[key] = std::string(check_view(L, 1));
    if (glz::write_json(json, params)) luaL_error(L, "options must be a table of plain data");
    return call_tool(L, tool, params);
}

/// yr.render.set_style_preset("cel_shading", {outline = 0.5}?)
int yr_set_style_preset(lua_State* L) { return call_named(L, "render.set_style_preset", "preset"); }
/// yr.render.get_style_preset() -> {style = {...}, active, pixel_size, presets}
int yr_get_style_preset(lua_State* L) { return call_tool(L, "render.get_style_preset", "{}"); }
/// yr.render.set_projection("isometric", {target = "Hero", ortho_height_m = 10}?)
int yr_set_projection(lua_State* L) { return call_named(L, "camera.set_projection", "mode"); }

/// fn(options?) as a tool call with the table as its parameters.
int call_options(lua_State* L, std::string_view tool) {
    std::string params = "{}";
    if (!lua_isnoneornil(L, 1)) {
        glz::generic json;
        if (!lua_istable(L, 1) || !to_json(L, 1, json)) luaL_error(L, "options must be a table of plain data");
        if (!json.is_object()) json = glz::generic::object_t{}; // an empty table
        if (glz::write_json(json, params)) luaL_error(L, "options must be a table of plain data");
    }
    return call_tool(L, tool, params);
}

/// yr.camera.rig({move = "handheld", dutch_deg = 4}?), .impulse({trauma = 0.5}), .optics({focal_mm = 85}?)
int yr_camera_rig(lua_State* L) { return call_options(L, "camera.rig"); }
int yr_camera_impulse(lua_State* L) { return call_options(L, "camera.impulse"); }
int yr_camera_optics(lua_State* L) { return call_options(L, "camera.optics"); }

/// yr.hud(id, text?, x, y, size?, r?, g?, b?); nil text removes the line.
int yr_hud(lua_State* L) {
    ScriptHudCommand cmd;
    cmd.id = check_view(L, 1);
    if (lua_isnoneornil(L, 2)) {
        cmd.remove = true;
    } else {
        cmd.text = check_view(L, 2);
        cmd.x = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
        cmd.y = static_cast<f32>(luaL_optnumber(L, 4, 0.0));
        cmd.size = static_cast<f32>(luaL_optnumber(L, 5, 16.0));
        for (int i = 0; i < 3; ++i) cmd.color[i] = static_cast<f32>(luaL_optnumber(L, 6 + i, 1.0));
    }
    auto& hud = self(L).hud;
    if (hud.size() < 256u) hud.push_back(std::move(cmd));
    return 0;
}

int yr_log(lua_State* L) {
    log_info("[luau] " + std::string(check_view(L, 1)));
    return 0;
}

constexpr luaL_Reg kYr[] = {
    {"down", yr_down},       {"pressed", yr_pressed},           {"axis", yr_axis},
    {"axis2", yr_axis2},     {"hold", yr_hold},                 {"device", yr_device},             {"define", yr_define},
    {"push_context", yr_push_context}, {"pop_context", yr_pop_context},
    {"call", yr_call},       {"hud", yr_hud},                   {"log", yr_log},
    {nullptr, nullptr},
};

constexpr luaL_Reg kYrRender[] = {
    {"set_style_preset", yr_set_style_preset},
    {"get_style_preset", yr_get_style_preset},
    {"set_projection", yr_set_projection},
    {nullptr, nullptr},
};

constexpr luaL_Reg kYrCamera[] = {
    {"rig", yr_camera_rig},
    {"impulse", yr_camera_impulse},
    {"optics", yr_camera_optics},
    {nullptr, nullptr},
};

[[nodiscard]] Error script_error(lua_State* L, std::string_view what) {
    const char* msg = lua_tostring(L, -1);
    Error e{ErrorCode::InvalidArgument, std::string(what) + ": " + (msg != nullptr ? msg : "unknown error")};
    lua_pop(L, 1);
    return e;
}

[[nodiscard]] Result<void> protected_call(LuauSystem::Impl& s, int args, int results, std::string_view what) {
    s.deadline = std::chrono::steady_clock::now() +
                 std::chrono::microseconds(static_cast<i64>(s.time_limit_ms * 1000.0f));
    if (lua_pcall(s.L, args, results, 0) != LUA_OK) return std::unexpected(script_error(s.L, what));
    return {};
}

} // namespace

LuauSystem::LuauSystem() : impl_(std::make_unique<Impl>()) {}

LuauSystem::~LuauSystem() {
    if (impl_->L != nullptr) lua_close(impl_->L);
}

Result<std::unique_ptr<LuauSystem>> LuauSystem::create(const LuauDesc& desc, LuauHost host) {
    std::unique_ptr<LuauSystem> out(new LuauSystem());
    Impl& s = *out->impl_;
    s.host = std::move(host);
    s.limit = desc.memory_limit_bytes;
    s.time_limit_ms = desc.time_limit_ms;
    s.L = lua_newstate(allocate, &s);
    if (s.L == nullptr) return make_error(ErrorCode::Unknown, "Luau: cannot create a state");
    lua_State* L = s.L;
    lua_callbacks(L)->userdata = &s;
    lua_callbacks(L)->interrupt = interrupt;
    luaL_openlibs(L);
    // Deterministic simulation: no wall clock.
    lua_pushnil(L);
    lua_setglobal(L, "os");
    lua_pushcfunction(L, yr_log, "print"); // stdout belongs to JSON-RPC in MCP mode
    lua_setglobal(L, "print");
    lua_newtable(L);
    for (const luaL_Reg* r = kYr; r->name != nullptr; ++r) {
        lua_pushcfunction(L, r->func, r->name);
        lua_setfield(L, -2, r->name);
    }
    lua_newtable(L); // yr.render
    for (const luaL_Reg* r = kYrRender; r->name != nullptr; ++r) {
        lua_pushcfunction(L, r->func, r->name);
        lua_setfield(L, -2, r->name);
    }
    lua_setreadonly(L, -1, 1);
    lua_setfield(L, -2, "render");
    lua_newtable(L); // yr.camera
    for (const luaL_Reg* r = kYrCamera; r->name != nullptr; ++r) {
        lua_pushcfunction(L, r->func, r->name);
        lua_setfield(L, -2, r->name);
    }
    lua_setreadonly(L, -1, 1);
    lua_setfield(L, -2, "camera");
    lua_setreadonly(L, -1, 1);
    s.yr_ref = lua_ref(L, -1);
    lua_pop(L, 1);
    lua_newtable(L);
    s.state_ref = lua_ref(L, -1);
    lua_pop(L, 1);
    luaL_sandbox(L); // library tables and globals become read-only
    return out;
}

Result<void> LuauSystem::restore_state(std::string_view json) try {
    Impl& s = *impl_;
    if (s.module_ref != LUA_NOREF) return make_error(ErrorCode::InvalidArgument, "Luau: a script is already loaded");
    glz::generic state;
    const std::string buffer(json);
    if (glz::read_json(state, buffer) || !state.is_object()) {
        return make_error(ErrorCode::ParseError, "Luau: the saved state is not a JSON object");
    }
    push_json(s.L, state);
    lua_unref(s.L, s.state_ref);
    s.state_ref = lua_ref(s.L, -1);
    lua_pop(s.L, 1);
    s.restored = true;
    return {};
} catch (const std::exception& e) {
    return make_error(ErrorCode::Unknown, std::string("Luau: ") + e.what());
}

Result<void> LuauSystem::check_syntax(std::string_view source, std::string_view chunk_name) {
    size_t size = 0;
    char* bytecode = luau_compile(source.data(), source.size(), nullptr, &size);
    lua_State* L = luaL_newstate();
    if (bytecode == nullptr || L == nullptr) {
        std::free(bytecode);
        if (L != nullptr) lua_close(L);
        return make_error(ErrorCode::Unknown, "Luau: out of memory while compiling");
    }
    const std::string name = "=" + std::string(chunk_name);
    Result<void> out;
    if (luau_load(L, name.c_str(), bytecode, size, 0) != 0) out = std::unexpected(script_error(L, "Luau compile error"));
    std::free(bytecode);
    lua_close(L);
    return out;
}

Result<void> LuauSystem::load(std::string_view source, std::string_view chunk_name) try {
    Impl& s = *impl_;
    lua_State* L = s.L;
    const int top = lua_gettop(L);
    struct Restore {
        lua_State* L;
        int top;
        ~Restore() { lua_settop(L, top); }
    } restore{L, top};

    size_t size = 0;
    char* bytecode = luau_compile(source.data(), source.size(), nullptr, &size);
    if (bytecode == nullptr) return make_error(ErrorCode::Unknown, "Luau: out of memory while compiling");
    lua_State* thread = lua_newthread(L); // own global table per load
    luaL_sandboxthread(thread);
    const std::string name = "=" + std::string(chunk_name);
    const int loaded = luau_load(thread, name.c_str(), bytecode, size, 0);
    std::free(bytecode);
    if (loaded != 0) return std::unexpected(script_error(thread, "Luau compile error"));
    lua_xmove(thread, L, 1);
    if (auto r = protected_call(s, 0, 1, "Luau load error"); !r) return r;
    if (!lua_istable(L, -1)) return make_error(ErrorCode::InvalidArgument, "Luau: the script must return a table");
    const int module = lua_gettop(L);

    lua_getfield(L, module, "update");
    if (!lua_isfunction(L, -1)) return make_error(ErrorCode::InvalidArgument, "Luau: missing update function");
    lua_pop(L, 1);
    std::vector<std::string> entities;
    lua_getfield(L, module, "entities");
    if (lua_istable(L, -1)) {
        for (int i = 1, n = lua_objlen(L, -1); i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            if (const char* e = lua_tostring(L, -1)) entities.emplace_back(e);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    const bool first = s.module_ref == LUA_NOREF;
    if (first) {
        lua_getfield(L, module, s.restored ? "restored" : "init");
        if (lua_isfunction(L, -1)) {
            lua_getref(L, s.state_ref);
            lua_getref(L, s.yr_ref);
            if (auto r = protected_call(s, 2, 0, "Luau init error"); !r) return r;
        } else {
            lua_pop(L, 1);
        }
    } else {
        // Hot swap: the new code gets a data-only copy of the state.
        glz::generic state;
        lua_getref(L, s.state_ref);
        if (!to_json(L, -1, state)) {
            return make_error(ErrorCode::InvalidArgument,
                              "Luau hot swap: state must hold only booleans, numbers, strings and tables");
        }
        push_json(L, state);
        lua_unref(L, s.state_ref);
        s.state_ref = lua_ref(L, -1);
        lua_unref(L, s.module_ref);
    }
    s.module_ref = lua_ref(L, module);
    s.entities = std::move(entities);
    return {};
} catch (const std::exception& e) {
    return make_error(ErrorCode::Unknown, std::string("Luau: ") + e.what());
}

Result<void> LuauSystem::load_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return make_error(ErrorCode::IoError, "Luau: cannot read " + path.string());
    std::ostringstream text;
    text << in.rdbuf();
    std::error_code ec;
    impl_->path = path;
    impl_->stamp = std::filesystem::last_write_time(path, ec);
    return load(text.str(), path.filename().string());
}

Result<bool> LuauSystem::reload_if_changed() {
    if (impl_->path.empty()) return false;
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(impl_->path, ec);
    if (ec || stamp == impl_->stamp) return false;
    const std::filesystem::path path = impl_->path;
    if (auto r = load_file(path); !r) return std::unexpected(r.error());
    return true;
}

Result<void> LuauSystem::update(ecs::World& world, f32 dt) try {
    Impl& s = *impl_;
    if (s.module_ref == LUA_NOREF) return {};
    lua_State* L = s.L;
    const int top = lua_gettop(L);
    struct Restore {
        lua_State* L;
        int top;
        ~Restore() { lua_settop(L, top); }
    } restore{L, top};
    flecs::world& w = world.raw();
    const usize n = s.entities.size();

    // Gather: one struct-of-arrays batch for the whole call.
    std::vector<flecs::entity> ids(n);
    std::vector<f32> pos(n * 3u, 0.0f);
    std::vector<f32> yaw(n, 0.0f);
    std::vector<u8> alive(n, 0u);
    for (usize i = 0; i < n; ++i) {
        ids[i] = w.lookup(s.entities[i].c_str());
        const ecs::Transform* t = ids[i].is_valid() ? ids[i].try_get<ecs::Transform>() : nullptr;
        if (t == nullptr) continue;
        alive[i] = 1u;
        std::memcpy(&pos[i * 3u], t->position.data(), sizeof(f32) * 3u);
        yaw[i] = t->rotation_euler_deg[1];
    }

    lua_getref(L, s.module_ref);
    const int base = lua_gettop(L);
    // Luau buffers never move; the three stay on the stack below the call.
    const auto make = [&](const void* data, usize bytes) {
        void* out = lua_newbuffer(L, bytes);
        if (bytes > 0u) std::memcpy(out, data, bytes);
        return out;
    };
    const f32* out_pos = static_cast<const f32*>(make(pos.data(), pos.size() * sizeof(f32)));
    const f32* out_yaw = static_cast<const f32*>(make(yaw.data(), yaw.size() * sizeof(f32)));
    make(alive.data(), alive.size());
    lua_getfield(L, base, "update");
    lua_getref(L, s.yr_ref);
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, static_cast<int>(n));
    lua_setfield(L, -2, "n");
    lua_pushvalue(L, base + 1);
    lua_setfield(L, -2, "pos");
    lua_pushvalue(L, base + 2);
    lua_setfield(L, -2, "yaw");
    lua_pushvalue(L, base + 3);
    lua_setfield(L, -2, "alive");
    lua_getref(L, s.state_ref);
    lua_pushnumber(L, dt);
    if (auto r = protected_call(s, 4, 0, "Luau update error"); !r) return r;

    // Scatter: only values the script changed.
    for (usize i = 0; i < n; ++i) {
        if (alive[i] == 0u || !ids[i].is_alive()) continue;
        ecs::Transform* t = ids[i].try_get_mut<ecs::Transform>();
        if (t == nullptr) continue;
        for (usize c = 0; c < 3u; ++c) {
            if (out_pos[i * 3u + c] != pos[i * 3u + c] && std::isfinite(out_pos[i * 3u + c])) {
                t->position[c] = out_pos[i * 3u + c];
            }
        }
        if (out_yaw[i] != yaw[i] && std::isfinite(out_yaw[i])) t->rotation_euler_deg[1] = out_yaw[i];
    }
    return {};
} catch (const std::exception& e) {
    return make_error(ErrorCode::Unknown, std::string("Luau: ") + e.what());
}

Result<std::string> LuauSystem::state_json() const {
    lua_State* L = impl_->L;
    glz::generic state;
    lua_getref(L, impl_->state_ref);
    const bool ok = to_json(L, -1, state);
    lua_pop(L, 1);
    std::string out;
    if (!ok || glz::write_json(state, out)) return make_error(ErrorCode::InvalidArgument, "Luau: state is not plain data");
    return out;
}

std::vector<ScriptHudCommand> LuauSystem::take_hud_commands() { return std::exchange(impl_->hud, {}); }

} // namespace yr::script

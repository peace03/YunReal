// ECR-U01 ScriptContext members: ctx.ui.draw / remove / clear / toast. Trees cross the boundary
// as JSON and are validated by the host (depth, node count, finite numbers); here only sizes and
// the queue are bounded. Headless hosts drain and ignore the queue.
#include "script_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>

namespace yr::script::detail {

namespace {

constexpr std::size_t kMaxIdBytes = 64u;
constexpr std::size_t kMaxTreeBytes = 256u * 1024u;
constexpr std::size_t kMaxToastBytes = 512u;
constexpr std::size_t kMaxPendingCommands = 256u;
constexpr f64 kMinToastSeconds = 0.5;
constexpr f64 kMaxToastSeconds = 30.0;

[[nodiscard]] JsBridgeState* get_bridge(JSContext* ctx) noexcept {
    return static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
}

[[nodiscard]] std::optional<std::string> arg_string(JSContext* ctx, int argc, JSValueConst* argv, int i,
                                                    std::size_t max_bytes) {
    if (i >= argc || !JS_IsString(argv[i])) {
        return std::nullopt;
    }
    std::size_t len = 0;
    const char* raw = JS_ToCStringLen(ctx, &len, argv[i]);
    if (raw == nullptr) {
        return std::nullopt;
    }
    std::optional<std::string> out;
    if (len <= max_bytes) {
        out.emplace(raw, len);
    }
    JS_FreeCString(ctx, raw);
    return out;
}

[[nodiscard]] bool push(JsBridgeState& b, ScriptUiCommand cmd) {
    if (cmd.kind == ScriptUiCommand::Kind::Draw) {
        // Redrawing an id that is still queued replaces it (several fixed steps per frame).
        for (auto it = b.ui_commands.rbegin(); it != b.ui_commands.rend(); ++it) {
            if (it->kind == ScriptUiCommand::Kind::Clear || (it->id == cmd.id && it->kind != ScriptUiCommand::Kind::Draw)) {
                break;
            }
            if (it->kind == ScriptUiCommand::Kind::Draw && it->id == cmd.id) {
                it->json = std::move(cmd.json);
                return true;
            }
        }
    }
    if (cmd.kind == ScriptUiCommand::Kind::Clear) {
        b.ui_commands.clear(); // nothing queued before a clear can matter
    }
    if (b.ui_commands.size() >= kMaxPendingCommands) {
        return false;
    }
    b.ui_commands.push_back(std::move(cmd));
    return true;
}

JSValue js_ui_draw(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    const auto id = arg_string(ctx, argc, argv, 0, kMaxIdBytes);
    const auto json = arg_string(ctx, argc, argv, 1, kMaxTreeBytes);
    if (b == nullptr || !id || id->empty() || !json) {
        return JS_FALSE;
    }
    return JS_NewBool(ctx, push(*b, {.kind = ScriptUiCommand::Kind::Draw, .id = *id, .json = *json}));
}

JSValue js_ui_remove(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    if (const auto id = arg_string(ctx, argc, argv, 0, kMaxIdBytes); b != nullptr && id) {
        (void)push(*b, {.kind = ScriptUiCommand::Kind::Remove, .id = *id});
    }
    return JS_UNDEFINED;
}

JSValue js_ui_clear(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    if (auto* b = get_bridge(ctx)) {
        (void)push(*b, {.kind = ScriptUiCommand::Kind::Clear});
    }
    return JS_UNDEFINED;
}

JSValue js_ui_toast(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    const auto text = arg_string(ctx, argc, argv, 0, kMaxToastBytes);
    f64 seconds = 3.0;
    if (b == nullptr || !text || text->empty() || argc < 2 || JS_ToFloat64(ctx, &seconds, argv[1]) != 0 ||
        !std::isfinite(seconds)) {
        return JS_FALSE;
    }
    seconds = std::clamp(seconds, kMinToastSeconds, kMaxToastSeconds);
    return JS_NewBool(ctx, push(*b, {.kind = ScriptUiCommand::Kind::Toast,
                                     .json = *text,
                                     .seconds = static_cast<f32>(seconds)}));
}

constexpr const char* kUiJs = R"js(
(function(base) {
    var ui = {
        draw: function(id, tree) {
            var json = JSON.stringify(tree);
            return json === undefined ? false : __yr_ui_draw(String(id), json);
        },
        remove: function(id) { __yr_ui_remove(String(id)); },
        clear: function() { __yr_ui_clear(); },
        toast: function(text, o) {
            return __yr_ui_toast(String(text), o && o.seconds !== undefined ? Number(o.seconds) : 3);
        }
    };
    globalThis.__yr_create_context = function(entityId, props) {
        var c = base(entityId, props);
        c.ui = ui;
        return c;
    };
})(globalThis.__yr_create_context);
)js";

} // namespace

Result<void> install_ui_bindings(JSContext* ctx) {
    struct Fn {
        const char* name;
        JSCFunction* fn;
        int length;
    };
    static constexpr Fn kFns[] = {
        {"__yr_ui_draw", js_ui_draw, 2},
        {"__yr_ui_remove", js_ui_remove, 1},
        {"__yr_ui_clear", js_ui_clear, 0},
        {"__yr_ui_toast", js_ui_toast, 2},
    };
    ScopedJsValue global(ctx, JS_GetGlobalObject(ctx));
    for (const Fn& f : kFns) {
        JS_SetPropertyStr(ctx, global.get(), f.name, JS_NewCFunction(ctx, f.fn, f.name, f.length));
    }
    ScopedJsValue res(ctx, JS_Eval(ctx, kUiJs, std::strlen(kUiJs), "<yr_bootstrap_ui>", JS_EVAL_TYPE_GLOBAL));
    if (JS_IsException(res.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, "<yr_bootstrap_ui>");
        return make_error(ErrorCode::CompilationError, "Failed to initialize QuickJS ui bindings", diag.message);
    }
    return {};
}

} // namespace yr::script::detail

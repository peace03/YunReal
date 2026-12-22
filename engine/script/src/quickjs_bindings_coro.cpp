// Item 221 (Phase F2-a): ctx.coro - latent waits for scripts as Promises, the script-side twin of
// engine/coro (same rules): `await ctx.coro.nextFrame(n)`, `await ctx.coro.wait(seconds, unscaled)`,
// `await ctx.coro.until(() => cond)`. The host advances the clock once per step_update (frame + 1,
// game dt, unscaled dt) and resolves the due waits before the onUpdate hooks; a wait created during
// a step is checked from the next step on, so wait(0) yields one step. Waits belong to the entity
// that created them: detaching its script (or ctx.coro.cancelAll) drops them unresolved, so the
// awaiting async function never resumes into a destroyed entity (its frame is collected). With no
// pending wait the host does not enter JavaScript at all.
#include "script_internal.hpp"

#include <cstring>

namespace yr::script::detail {

namespace {

[[nodiscard]] JsBridgeState* get_bridge(JSContext* ctx) noexcept {
    return static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
}

JSValue js_coro_clock(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    const JsBridgeState* b = get_bridge(ctx);
    JSValue arr = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewFloat64(ctx, b ? static_cast<f64>(b->coro_frame) : 0.0));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewFloat64(ctx, b ? b->coro_time : 0.0));
    JS_SetPropertyUint32(ctx, arr, 2, JS_NewFloat64(ctx, b ? b->coro_unscaled_time : 0.0));
    return arr;
}

JSValue js_coro_pending(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    JsBridgeState* b = get_bridge(ctx);
    int32_t n = 0;
    if (b != nullptr && argc > 0 && JS_ToInt32(ctx, &n, argv[0]) == 0) b->coro_pending = n > 0 ? static_cast<u32>(n) : 0u;
    return JS_UNDEFINED;
}

constexpr const char* kCoroJs = R"js(
(function(base) {
    var waits = [];
    function sync() { __yr_coro_pending(waits.length); }
    function add(entity, kind, at, pred) {
        return new Promise(function(resolve, reject) {
            waits.push({ entity: entity, kind: kind, at: at, pred: pred, resolve: resolve, reject: reject });
            sync();
        });
    }
    globalThis.__yr_coro_tick = function() {
        var c = __yr_coro_clock();
        var due = [], keep = [];
        for (var i = 0; i < waits.length; ++i) {
            var w = waits[i], ok = false;
            if (w.kind === 0) ok = c[0] >= w.at;
            else if (w.kind === 1) ok = c[1] >= w.at;
            else if (w.kind === 2) ok = c[2] >= w.at;
            else {
                try { ok = !!w.pred(); } catch (e) { w.reject(e); continue; }
            }
            (ok ? due : keep).push(w);
        }
        waits = keep;
        sync();
        for (var j = 0; j < due.length; ++j) due[j].resolve(c[0]);
        return due.length;
    };
    globalThis.__yr_coro_drop = function(entity) {
        waits = waits.filter(function(w) { return w.entity !== entity; });
        sync();
    };
    function api(entity) {
        return {
            nextFrame: function(n) {
                n = n === undefined ? 1 : Math.max(1, Math.floor(Number(n)) || 1);
                return add(entity, 0, __yr_coro_clock()[0] + n);
            },
            wait: function(seconds, unscaled) {
                var c = __yr_coro_clock(), d = Math.max(0, Number(seconds) || 0);
                return unscaled ? add(entity, 2, c[2] + d) : add(entity, 1, c[1] + d);
            },
            until: function(pred) {
                if (typeof pred !== "function") throw new TypeError("ctx.coro.until needs a function");
                return add(entity, 3, 0, pred);
            },
            cancelAll: function() { __yr_coro_drop(entity); },
            pending: function() {
                var n = 0;
                for (var i = 0; i < waits.length; ++i) if (waits[i].entity === entity) ++n;
                return n;
            },
            frame: function() { return __yr_coro_clock()[0]; },
            time: function() { return __yr_coro_clock()[1]; }
        };
    }
    globalThis.__yr_create_context = function(entityId, props) {
        var c = base(entityId, props);
        c.coro = api(entityId);
        return c;
    };
})(globalThis.__yr_create_context);
)js";

} // namespace

Result<void> install_coro_bindings(JSContext* ctx) {
    ScopedJsValue global(ctx, JS_GetGlobalObject(ctx));
    JS_SetPropertyStr(ctx, global.get(), "__yr_coro_clock", JS_NewCFunction(ctx, js_coro_clock, "__yr_coro_clock", 0));
    JS_SetPropertyStr(ctx, global.get(), "__yr_coro_pending", JS_NewCFunction(ctx, js_coro_pending, "__yr_coro_pending", 1));
    ScopedJsValue res(ctx, JS_Eval(ctx, kCoroJs, std::strlen(kCoroJs), "<yr_bootstrap_coro>", JS_EVAL_TYPE_GLOBAL));
    if (JS_IsException(res.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, "<yr_bootstrap_coro>");
        return make_error(ErrorCode::CompilationError, "Failed to initialize QuickJS coro bindings", diag.message);
    }
    return {};
}

} // namespace yr::script::detail

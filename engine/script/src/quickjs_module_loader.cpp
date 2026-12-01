#include "script_internal.hpp"

#include <string>

namespace yr::script::detail {

Result<LoadedModule> eval_and_validate_module(JSContext* ctx,
                                              const std::filesystem::path& source_path,
                                              std::string_view path_utf8,
                                              std::string_view bundled_js,
                                              std::vector<ScriptDiagnostic>& diagnostics) {
    std::string wrapped;
    wrapped.reserve(bundled_js.size() + 128);
    wrapped.append("(function() {\n");
    wrapped.append(bundled_js);
    wrapped.append("\nreturn typeof __yrModule !== \"undefined\" ? __yrModule : {};\n})()");

    const std::string file_str(path_utf8);
    ScopedJsValue mod_val(
        ctx, JS_Eval(ctx, wrapped.c_str(), wrapped.size(), file_str.c_str(), JS_EVAL_TYPE_GLOBAL));

    if (JS_IsException(mod_val.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, path_utf8);
        diagnostics.push_back(diag);
        return make_error(ErrorCode::CompilationError,
                          "QuickJS module evaluation failed: " + file_str, diag.message);
    }

    if (!JS_IsObject(mod_val.get())) {
        const ScriptDiagnostic diag{
            .file = file_str,
            .line = 0,
            .column = 0,
            .message = "Bundled script module did not return an exports object",
            .is_error = true,
        };
        diagnostics.push_back(diag);
        return make_error(ErrorCode::CompilationError, diag.message);
    }

    LoadedModule loaded;
    loaded.source_path = source_path;
    loaded.source_utf8 = file_str;
    loaded.module_obj = std::move(mod_val);

    auto extract_hook = [&](const char* name, ScopedJsValue& out_fn) -> Result<bool> {
        ScopedJsValue prop(ctx, JS_GetPropertyStr(ctx, loaded.module_obj.get(), name));
        if (JS_IsException(prop.get())) {
            const ScriptDiagnostic diag = extract_js_exception(ctx, path_utf8);
            diagnostics.push_back(diag);
            return make_error(ErrorCode::CompilationError,
                              std::string("Exception reading export '") + name + "'", diag.message);
        }
        if (JS_IsUndefined(prop.get()) || JS_IsNull(prop.get())) {
            return false;
        }
        if (!JS_IsFunction(ctx, prop.get())) {
            const ScriptDiagnostic diag{
                .file = file_str,
                .line = 0,
                .column = 0,
                .message = std::string("Export '") + name + "' must be a function",
                .is_error = true,
            };
            diagnostics.push_back(diag);
            return make_error(ErrorCode::CompilationError, diag.message);
        }
        out_fn = std::move(prop);
        return true;
    };

    auto has_init = extract_hook("onInit", loaded.on_init);
    if (!has_init) return std::unexpected(has_init.error());
    auto has_fixed = extract_hook("onFixedUpdate", loaded.on_fixed_update);
    if (!has_fixed) return std::unexpected(has_fixed.error());
    auto has_update = extract_hook("onUpdate", loaded.on_update);
    if (!has_update) return std::unexpected(has_update.error());
    auto has_destroy = extract_hook("onDestroy", loaded.on_destroy);
    if (!has_destroy) return std::unexpected(has_destroy.error());
    auto has_reload = extract_hook("onHotReload", loaded.on_hot_reload);
    if (!has_reload) return std::unexpected(has_reload.error());

    if (!*has_init && !*has_fixed && !*has_update && !*has_destroy) {
        const ScriptDiagnostic diag{
            .file = file_str,
            .line = 0,
            .column = 0,
            .message = "Script module exports no lifecycle hooks (onInit, onFixedUpdate, onUpdate, onDestroy)",
            .is_error = true,
        };
        diagnostics.push_back(diag);
        return make_error(ErrorCode::CompilationError, diag.message);
    }
    return loaded;
}

Result<void> invoke_loaded_module_hook(JSContext* ctx,
                                       LoadedModule& mod,
                                       flecs::entity_t entity_id,
                                       JSValueConst props_val,
                                       HookKind kind,
                                       f32 dt,
                                       std::vector<ScriptDiagnostic>& diagnostics) {
    JSValue fn = JS_UNDEFINED;
    switch (kind) {
        case HookKind::Init:
            if (mod.on_init.is_valid()) fn = mod.on_init.get();
            break;
        case HookKind::FixedUpdate:
            if (mod.on_fixed_update.is_valid()) fn = mod.on_fixed_update.get();
            break;
        case HookKind::Update:
            if (mod.on_update.is_valid()) fn = mod.on_update.get();
            break;
        case HookKind::Destroy:
            if (mod.on_destroy.is_valid()) fn = mod.on_destroy.get();
            break;
        case HookKind::HotReload:
            if (mod.on_hot_reload.is_valid()) fn = mod.on_hot_reload.get();
            break;
    }
    if (JS_IsUndefined(fn)) {
        return {};
    }

    ScopedJsValue global(ctx, JS_GetGlobalObject(ctx));
    ScopedJsValue factory(ctx, JS_GetPropertyStr(ctx, global.get(), "__yr_create_context"));
    JSValue ctx_args[2] = {
        JS_NewFloat64(ctx, static_cast<double>(entity_id)),
        JS_DupValue(ctx, props_val),
    };
    ScopedJsValue ctx_obj(ctx, JS_Call(ctx, factory.get(), global.get(), 2, ctx_args));
    JS_FreeValue(ctx, ctx_args[0]);
    JS_FreeValue(ctx, ctx_args[1]);

    if (JS_IsException(ctx_obj.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, mod.source_utf8);
        diagnostics.push_back(diag);
        return make_error(ErrorCode::Unknown, "Failed to construct ScriptContext", diag.message);
    }

    ScopedJsValue call_res;
    if (kind == HookKind::FixedUpdate || kind == HookKind::Update) {
        JSValue args[3] = {
            ctx_obj.get(),
            JS_NewFloat64(ctx, static_cast<double>(dt)),
            props_val,
        };
        call_res = ScopedJsValue(ctx, JS_Call(ctx, fn, mod.module_obj.get(), 3, args));
        JS_FreeValue(ctx, args[1]);
    } else {
        JSValue args[2] = {ctx_obj.get(), props_val};
        call_res = ScopedJsValue(ctx, JS_Call(ctx, fn, mod.module_obj.get(), 2, args));
    }

    if (JS_IsException(call_res.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, mod.source_utf8);
        diagnostics.push_back(diag);
        return make_error(ErrorCode::Unknown,
                          "Script runtime exception in " + mod.source_utf8, diag.message);
    }
    return {};
}

} // namespace yr::script::detail

#include "yunreal/script/script_engine.hpp"

#include <quickjs.h>

namespace yr::script {

Result<std::unique_ptr<IScriptEngine>> create_quickjs_script_engine(const ScriptEngineDesc&) {
    return make_error(ErrorCode::NotImplemented, "QuickJS-NG script engine is scheduled for Phase 2.");
}

} // namespace yr::script

#pragma once
// Item 229 (Phase F3-A): shared runtime state header for the Subsystem Inspector.

#include "runtime_internal.hpp"
#include "yunreal/inspector/subsystem_inspector.hpp"

namespace yr::runtime {

struct EngineRuntime::Impl::InspectorRuntime {
    inspector::SubsystemInspector registry;
};

} // namespace yr::runtime

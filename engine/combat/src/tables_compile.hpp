#pragma once

#include "tables_json.hpp"
#include "yunreal/combat/tables.hpp"

namespace yr::combat {

[[nodiscard]] Result<Tables> compile_tables(const json::Root& root);

} // namespace yr::combat

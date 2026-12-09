#pragma once

// Private to yr_render_vfx: AI VFX P4 palette / colour-reference expansion (runs before schema
// validation, next to the motif expansion in vfx_recipe.cpp).

#include "yunreal/core/result.hpp"

#include <glaze/glaze.hpp>

namespace yr::render::vfx_detail {

/// Resolves the recipe's "palette" and every layer colour written as a string ("$name",
/// "$name@alpha", "#rrggbb[aa]", "#rrggbb[aa]@alpha") into linear RGBA arrays, then removes
/// "palette". True when the document changed. Errors are SchemaValidationError with a JSON path
/// and a " Fix: ..." hint.
[[nodiscard]] Result<bool> expand_vfx_palette(glz::generic& doc);

} // namespace yr::render::vfx_detail

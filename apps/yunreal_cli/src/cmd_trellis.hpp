#pragma once
// `yunreal_cli trellis import`: offline conversion of a TRELLIS.2 (or other generator) PBR .glb into
// a budgeted mesh, BC5 / BC7 textures and a .yun.mat.json. Talks to no server; the remote worker
// client is tools/trellis_bridge/trellis_client.py.
#include <span>
#include <string_view>

namespace yr::cli {

/// Returns a process exit code.
int handle_trellis(std::span<std::string_view> args);

} // namespace yr::cli

#include "yunreal/ai_bridge/mcp_server.hpp"

#include <glaze/glaze.hpp>
#include <glaze/json/schema.hpp>

namespace yr::ai_bridge {

Result<std::string> frame_report_to_json(const FrameReport& report) {
    std::string out;
    auto ec = glz::write_json(report, out);
    if (ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize FrameReport to JSON.");
    }
    return out;
}

Result<std::string> frame_report_schema_json() {
    std::string out;
    auto ec = glz::write_json_schema<FrameReport>(out);
    if (ec) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Failed to generate JSON Schema for FrameReport.");
    }
    return out;
}

} // namespace yr::ai_bridge

// The idea of sliding between the clay blocking and the finished render comes from nano-code2video
// (NVlabs/nanolize, Apache-2.0). Design reference only: no code or asset of it is used here.
#include "yunreal/asset/split_compare.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <utility>

namespace yr::asset {

namespace {

// Layout: ui-layout-spec "web report" row (Ant Design + Atlassian), 8 px rhythm, 48 px drag target.
constexpr std::string_view kPage = R"HTML(<!doctype html>
<html lang="ko">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; font-src data:; style-src 'unsafe-inline'; script-src 'unsafe-inline'">
<title>{{TITLE}}</title>
<!-- Noto Sans KR: Copyright 2014-2021 Adobe (http://www.adobe.com/), SIL Open Font License 1.1, https://openfontlicense.org -->
<style>
{{FONT}}
* { box-sizing: border-box; }
body { margin: 0; padding: 24px; background: #16181d; color: #f0f2f5; font: 16px/1.5 "YunReal Noto Sans KR", "Noto Sans KR", sans-serif; }
header { display: flex; flex-wrap: wrap; gap: 8px 16px; align-items: center; margin-bottom: 16px; }
h1 { flex: 1 1 240px; margin: 0; font-size: 24px; line-height: 32px; overflow-wrap: anywhere; }
output { min-width: 48px; text-align: right; font-variant-numeric: tabular-nums; }
button { height: 32px; padding: 0 16px; border: 1px solid #7d8590; border-radius: 4px; background: #262a32; color: inherit; font: inherit; font-size: 14px; cursor: pointer; }
button:hover { background: #343a45; }
button[aria-pressed="true"] { background: #1f5fbf; border-color: #8ab8ff; }
:focus-visible { outline: 2px solid #ffd54a; outline-offset: 2px; }
.scroll { overflow: auto; }
.stage { position: relative; margin: 0 auto; overflow: hidden; cursor: ew-resize; user-select: none; touch-action: pan-y pinch-zoom; aspect-ratio: {{WIDTH}} / {{HEIGHT}}; width: min(100%, max(240px, calc((100vh - 152px) * {{WIDTH}} / {{HEIGHT}}))); }
.actual .stage { width: calc({{WIDTH}}px / var(--dpr, 1)); max-width: none; }
.stage img { position: absolute; inset: 0; width: 100%; height: 100%; display: block; pointer-events: none; }
#left { clip-path: inset(0 calc(100% - var(--x)) 0 0); }
#handle { position: absolute; top: 0; bottom: 0; left: var(--x); width: 48px; margin-left: -24px; }
#handle:focus-visible { outline: none; }
#handle::before { content: ""; position: absolute; top: 0; bottom: 0; left: 23px; width: 2px; background: #fff; box-shadow: 0 0 0 1px rgb(0 0 0 / 60%); }
#knob { position: absolute; top: 50%; left: 8px; width: 32px; height: 32px; margin-top: -16px; border-radius: 50%; background: #fff; box-shadow: 0 0 0 1px rgb(0 0 0 / 60%); }
#handle:focus-visible #knob, #handle.keys:focus #knob { outline: 2px solid #ffd54a; outline-offset: 2px; }
#knob::before, #knob::after { content: ""; position: absolute; top: 12px; border: 4px solid transparent; }
#knob::before { left: 4px; border-right-color: #16181d; }
#knob::after { right: 4px; border-left-color: #16181d; }
.tag { position: absolute; bottom: 16px; max-width: calc(50% - 32px); padding: 4px 12px; border-radius: 4px; background: rgb(15 18 24 / 88%); font-size: 14px; pointer-events: none; }
#leftTag { left: 16px; }
#rightTag { right: 16px; }
p { margin: 8px 0 0; color: #b4bac4; font-size: 14px; }
@media (max-width: 599px) { body { padding: 16px; } }
</style>
</head>
<body>
<header>
<h1>{{TITLE}}</h1>
<output id="value" for="handle"></output>
<button id="center" type="button">가운데로</button>
<button id="actual" type="button" aria-pressed="false">실제 크기</button>
</header>
<div class="scroll" id="scroll">
<div class="stage" id="stage">
<img id="right" alt="{{RIGHT_LABEL}}" src="{{RIGHT_IMAGE}}">
<img id="left" alt="{{LEFT_LABEL}}" src="{{LEFT_IMAGE}}">
<span class="tag" id="leftTag">{{LEFT_LABEL}}</span>
<span class="tag" id="rightTag">{{RIGHT_LABEL}}</span>
<div id="handle" role="slider" tabindex="0" aria-label="비교 위치" aria-valuemin="0" aria-valuemax="100"><div id="knob"></div></div>
</div>
</div>
<p>그림 위에서 끌거나 화살표 키로 움직입니다(Shift: 10%, Home·End: 양 끝).</p>
<script>
"use strict";
const $ = (id) => document.getElementById(id);
const stage = $("stage"), handle = $("handle"), start = {{POSITION}};
let pos = start;
function show() {
  const w = stage.clientWidth, x = w * pos / 100, text = Math.round(pos) + "%";
  stage.style.setProperty("--x", pos + "%");
  $("value").textContent = text;
  handle.setAttribute("aria-valuenow", Math.round(pos));
  handle.setAttribute("aria-valuetext", $("leftTag").textContent + " " + text);
  $("leftTag").style.visibility = x >= $("leftTag").offsetWidth + 32 ? "visible" : "hidden";
  $("rightTag").style.visibility = w - x >= $("rightTag").offsetWidth + 32 ? "visible" : "hidden";
}
function move(p) { pos = Math.min(100, Math.max(0, p)); show(); }
function drag(e) { const r = stage.getBoundingClientRect(); move((e.clientX - r.left) / r.width * 100); }
stage.addEventListener("pointerdown", (e) => {
  if (e.button !== 0) return;
  stage.setPointerCapture(e.pointerId);
  handle.focus({ preventScroll: true });
  handle.classList.remove("keys");
  drag(e);
  e.preventDefault();
});
stage.addEventListener("pointermove", (e) => { if (stage.hasPointerCapture(e.pointerId)) drag(e); });
handle.addEventListener("keydown", (e) => {
  const step = e.shiftKey ? 10 : 1;
  const to = { ArrowLeft: pos - step, ArrowDown: pos - step, ArrowRight: pos + step, ArrowUp: pos + step,
               PageDown: pos - 10, PageUp: pos + 10, Home: 0, End: 100 }[e.key];
  if (to === undefined) return;
  handle.classList.add("keys"); // the ring also shows when the mouse gave the focus
  move(to);
  e.preventDefault();
});
$("center").addEventListener("click", () => move(50));
$("actual").addEventListener("click", (e) => {
  const on = $("scroll").classList.toggle("actual");
  document.documentElement.style.setProperty("--dpr", window.devicePixelRatio);
  e.currentTarget.setAttribute("aria-pressed", on);
  show();
});
function fromHash() { const m = /^#pos=(\d+(?:\.\d+)?)$/.exec(location.hash); move(m ? Number(m[1]) : start); }
window.addEventListener("hashchange", fromHash);
window.addEventListener("resize", show);
document.fonts.ready.then(show);
fromHash();
</script>
</body>
</html>
)HTML";

[[nodiscard]] std::string base64(const std::vector<u8>& in) {
    constexpr std::string_view kDigits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2u) / 3u * 4u);
    for (usize i = 0; i < in.size(); i += 3u) {
        const usize left = in.size() - i;
        const u32 v = u32{in[i]} << 16u | (left > 1u ? u32{in[i + 1u]} << 8u : 0u) | (left > 2u ? u32{in[i + 2u]} : 0u);
        out.push_back(kDigits[v >> 18u]);
        out.push_back(kDigits[v >> 12u & 63u]);
        out.push_back(left > 1u ? kDigits[v >> 6u & 63u] : '=');
        out.push_back(left > 2u ? kDigits[v & 63u] : '=');
    }
    return out;
}

[[nodiscard]] std::string escape_html(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out.push_back(c);
        }
    }
    return out;
}

[[nodiscard]] std::string_view mime_type(const std::vector<u8>& image) {
    const std::string_view head(reinterpret_cast<const char*>(image.data()), image.size());
    if (head.starts_with("\x89PNG\r\n")) return "image/png";
    if (head.starts_with("\xFF\xD8\xFF")) return "image/jpeg";
    return {};
}

/// @font-face of the bundled Noto Sans KR; empty when the file is missing (the reader's font is used).
[[nodiscard]] std::string font_face() {
    std::error_code ec;
    for (std::filesystem::path dir : {std::filesystem::current_path(ec), yr::source_path(__FILE__).parent_path()}) {
        for (int depth = 0; depth < 10 && !dir.empty(); ++depth) {
            std::ifstream in(dir / "assets/fonts/noto_sans_kr/NotoSansKR-Regular.otf", std::ios::binary);
            if (in) {
                const std::vector<u8> font{std::istreambuf_iterator<char>(in), {}};
                return "@font-face { font-family: \"YunReal Noto Sans KR\"; src: url(data:font/otf;base64," + base64(font) + ") format(\"opentype\"); }";
            }
            const std::filesystem::path parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }
    return {};
}

} // namespace

Result<void> write_split_compare_html(const std::filesystem::path& output, const SplitComparePage& page) {
    u32 width = 0;
    u32 height = 0;
    for (const SplitCompareSide* side : {&page.left, &page.right}) {
        const auto image = mime_type(side->image).empty() ? Result<ImageRgba8>(make_error(ErrorCode::InvalidArgument, "not a PNG or JPEG"))
                                                          : load_image_rgba8_from_memory(side->image);
        if (!image) return make_error(ErrorCode::InvalidArgument, "Split compare needs two PNG or JPEG images: " + image.error().message);
        if (width == 0u) {
            width = image->width;
            height = image->height;
        } else if (image->width != width || image->height != height) {
            return make_error(ErrorCode::InvalidArgument, std::format("Split compare needs images of one size: {}x{} and {}x{}.", width, height,
                                                                      image->width, image->height));
        }
    }
    const auto data_url = [](const std::vector<u8>& image) { return std::format("data:{};base64,", mime_type(image)) + base64(image); };
    const f32 position = std::isfinite(page.position) ? std::clamp(page.position, 0.0f, 1.0f) : 0.5f;
    const std::pair<std::string_view, std::string> values[] = {
        {"TITLE", escape_html(page.title)},
        {"LEFT_LABEL", escape_html(page.left.label)},
        {"RIGHT_LABEL", escape_html(page.right.label)},
        {"LEFT_IMAGE", data_url(page.left.image)},
        {"RIGHT_IMAGE", data_url(page.right.image)},
        {"FONT", font_face()},
        {"WIDTH", std::to_string(width)},
        {"HEIGHT", std::to_string(height)},
        {"POSITION", std::format("{:.2f}", position * 100.0f)},
    };
    // One pass over the template, so text the caller passed in is never expanded again.
    std::string html;
    for (std::string_view rest = kPage; !rest.empty();) {
        const usize open = rest.find("{{");
        html += rest.substr(0, open);
        if (open == std::string_view::npos) break;
        const usize close = rest.find("}}", open);
        const std::string_view key = rest.substr(open + 2u, close - open - 2u);
        html += std::ranges::find(values, key, &std::pair<std::string_view, std::string>::first)->second;
        rest.remove_prefix(close + 2u);
    }

    std::error_code ec;
    if (output.has_parent_path()) std::filesystem::create_directories(output.parent_path(), ec);
    std::ofstream file(output, std::ios::binary | std::ios::trunc);
    if (!file.write(html.data(), static_cast<std::streamsize>(html.size())) || !file.flush()) {
        return make_error(ErrorCode::IoError, "Cannot write the split compare page.");
    }
    return {};
}

} // namespace yr::asset

// Item 195 (Phase C2): MSDF glyph atlas (see msdf_font.hpp). stb_truetype reads the outlines only.
#include "yunreal/asset/msdf_font.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

namespace yr::asset {

namespace {

struct V2 {
    f64 x = 0.0, y = 0.0;
};
V2 operator-(V2 a, V2 b) { return {a.x - b.x, a.y - b.y}; }
V2 operator+(V2 a, V2 b) { return {a.x + b.x, a.y + b.y}; }
V2 operator*(V2 a, f64 s) { return {a.x * s, a.y * s}; }
f64 dot(V2 a, V2 b) { return a.x * b.x + a.y * b.y; }
f64 cross(V2 a, V2 b) { return a.x * b.y - a.y * b.x; }
f64 len(V2 a) { return std::sqrt(dot(a, a)); }
V2 norm(V2 a) {
    const f64 l = len(a);
    return l > 1e-12 ? a * (1.0 / l) : V2{0.0, 0.0};
}

constexpr u8 kRed = 1, kGreen = 2, kBlue = 4;
constexpr u8 kCyan = kGreen | kBlue, kMagenta = kRed | kBlue, kYellow = kRed | kGreen, kWhite = 7;

/// One outline edge (line or flattened curve) between two vertices of the contour.
struct Edge {
    std::vector<V2> pts; ///< >= 2 points
    u8 color = kWhite;
    [[nodiscard]] V2 dir_start() const { return norm(pts[1] - pts[0]); }
    [[nodiscard]] V2 dir_end() const { return norm(pts[pts.size() - 1] - pts[pts.size() - 2]); }
};
using Contour = std::vector<Edge>;

/// Flat segment for the distance queries; ext_* = may extend past this end (edge corners only).
struct Seg {
    V2 a, b;
    u8 color = kWhite;
    bool ext_start = false;
    bool ext_end = false;
};

[[nodiscard]] std::vector<Contour> glyph_contours(const stbtt_fontinfo& font, int glyph) {
    stbtt_vertex* verts = nullptr;
    const int n = stbtt_GetGlyphShape(&font, glyph, &verts);
    std::vector<Contour> contours;
    V2 cur{};
    for (int i = 0; i < n; ++i) {
        const stbtt_vertex& v = verts[i];
        const V2 p{static_cast<f64>(v.x), static_cast<f64>(v.y)};
        if (v.type == STBTT_vmove) {
            contours.emplace_back();
        } else if (!contours.empty()) {
            Edge e;
            e.pts.push_back(cur);
            if (v.type == STBTT_vline) {
                e.pts.push_back(p);
            } else if (v.type == STBTT_vcurve) {
                const V2 c{static_cast<f64>(v.cx), static_cast<f64>(v.cy)};
                for (int k = 1; k <= 6; ++k) {
                    const f64 t = k / 6.0;
                    e.pts.push_back(cur * ((1 - t) * (1 - t)) + c * (2 * (1 - t) * t) + p * (t * t));
                }
            } else { // cubic (CFF outlines)
                const V2 c0{static_cast<f64>(v.cx), static_cast<f64>(v.cy)};
                const V2 c1{static_cast<f64>(v.cx1), static_cast<f64>(v.cy1)};
                for (int k = 1; k <= 8; ++k) {
                    const f64 t = k / 8.0, u = 1 - t;
                    e.pts.push_back(cur * (u * u * u) + c0 * (3 * u * u * t) + c1 * (3 * u * t * t) + p * (t * t * t));
                }
            }
            if (len(e.pts.back() - e.pts.front()) > 1e-9 || e.pts.size() > 2) contours.back().push_back(std::move(e));
        }
        cur = p;
    }
    stbtt_FreeShape(&font, verts);
    std::erase_if(contours, [](const Contour& c) { return c.empty(); });
    return contours;
}

[[nodiscard]] bool is_corner(V2 a, V2 b, f64 sin_threshold) { return dot(a, b) <= 0.0 || std::abs(cross(a, b)) > sin_threshold; }

/// msdfgen-style simple edge colouring: splines between corners alternate cyan / magenta (yellow
/// for an odd last one), smooth contours stay white, a single corner splits the contour in thirds.
void color_contour(Contour& c, f64 sin_threshold) {
    std::vector<usize> corners;
    for (usize i = 0; i < c.size(); ++i) {
        const Edge& prev = c[(i + c.size() - 1) % c.size()];
        if (is_corner(prev.dir_end(), c[i].dir_start(), sin_threshold)) corners.push_back(i);
    }
    if (corners.empty()) {
        for (Edge& e : c) e.color = kWhite;
        return;
    }
    if (corners.size() == 1) {
        std::rotate(c.begin(), c.begin() + static_cast<std::ptrdiff_t>(corners[0]), c.end()); // corner first
        if (c.size() < 3) { // split the polyline edges into single segments so thirds exist
            Contour split;
            for (const Edge& e : c) {
                for (usize k = 0; k + 1 < e.pts.size(); ++k) split.push_back(Edge{.pts = {e.pts[k], e.pts[k + 1]}});
            }
            // keep the corner at the start of the split list
            c = std::move(split);
        }
        const usize m = c.size();
        const std::array<u8, 3> thirds{kMagenta, kWhite, kYellow};
        for (usize j = 0; j < m; ++j) c[j].color = thirds[std::min<usize>(j * 3 / m, 2)];
        return;
    }
    const usize splines = corners.size();
    for (usize s = 0; s < splines; ++s) {
        const u8 color = (s + 1 == splines && splines % 2 == 1) ? kYellow : (s % 2 == 0 ? kCyan : kMagenta);
        const usize from = corners[s];
        const usize to = corners[(s + 1) % splines];
        for (usize i = from; i != to; i = (i + 1) % c.size()) c[i].color = color;
    }
}

[[nodiscard]] std::vector<Seg> flatten(const std::vector<Contour>& contours) {
    std::vector<Seg> segs;
    for (const Contour& c : contours) {
        for (const Edge& e : c) {
            for (usize k = 0; k + 1 < e.pts.size(); ++k) {
                segs.push_back({.a = e.pts[k], .b = e.pts[k + 1], .color = e.color, .ext_start = k == 0,
                                .ext_end = k + 2 == e.pts.size()});
            }
        }
    }
    return segs;
}

[[nodiscard]] bool inside_nonzero(const std::vector<Seg>& segs, V2 p) {
    int winding = 0;
    for (const Seg& s : segs) {
        if ((s.a.y <= p.y) != (s.b.y <= p.y)) {
            const f64 t = (p.y - s.a.y) / (s.b.y - s.a.y);
            if (s.a.x + t * (s.b.x - s.a.x) > p.x) winding += s.b.y > s.a.y ? 1 : -1;
        }
    }
    return winding != 0;
}

struct Best {
    f64 dist = 1e30;
    f64 ortho = 0.0;
    const Seg* seg = nullptr;
    f64 t = 0.0;
};

/// Signed pseudo-distance (positive on the left of the segment direction).
[[nodiscard]] f64 signed_pseudo(const Best& b, V2 p) {
    const Seg& s = *b.seg;
    const V2 ab = s.b - s.a;
    const V2 d = norm(ab);
    if ((b.t < 0.0 && s.ext_start) || (b.t > 1.0 && s.ext_end)) {
        const V2 ref = b.t < 0.0 ? s.a : s.b;
        const f64 along = dot(p - ref, d);
        if ((b.t < 0.0 && along < 0.0) || (b.t > 1.0 && along > 0.0)) {
            const f64 pd = cross(d, p - s.a);
            if (std::abs(pd) <= b.dist) return pd;
        }
    }
    const V2 q = s.a + ab * std::clamp(b.t, 0.0, 1.0);
    const f64 c = cross(ab, p - q);
    const f64 sign = std::abs(c) > 1e-12 ? (c > 0.0 ? 1.0 : -1.0) : (cross(ab, p - s.a) >= 0.0 ? 1.0 : -1.0);
    return sign * b.dist;
}

[[nodiscard]] u8 encode(f64 sd_px, f64 range) {
    return static_cast<u8>(std::lround(std::clamp(0.5 + sd_px / range, 0.0, 1.0) * 255.0));
}

} // namespace

std::vector<char32_t> msdf_terminal_charset() {
    std::vector<char32_t> cps;
    for (char32_t c = 32; c < 127; ++c) cps.push_back(c);
    for (char32_t c : {U'\u2588', U'\u2591', U'\u2592', U'\u2593', U'\u2500', U'\u2502', U'\u25B6', U'\u25CF', U'\u00B0'}) {
        cps.push_back(c);
    }
    return cps;
}

std::vector<char32_t> utf8_to_codepoints(std::string_view s) {
    std::vector<char32_t> out;
    usize i = 0;
    while (i < s.size()) {
        const u8 c = static_cast<u8>(s[i]);
        const usize n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 99;
        if (n == 0) {
            out.push_back(c);
            ++i;
            continue;
        }
        if (n == 99 || i + n >= s.size()) {
            out.push_back(U'\uFFFD');
            ++i;
            continue;
        }
        char32_t cp = c & (0x3Fu >> n);
        bool ok = true;
        for (usize k = 1; k <= n; ++k) {
            const u8 cc = static_cast<u8>(s[i + k]);
            ok = ok && (cc & 0xC0) == 0x80;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        out.push_back(ok ? cp : U'\uFFFD');
        i += ok ? n + 1 : 1;
    }
    return out;
}

i32 msdf_glyph_index(const MsdfAtlas& atlas, char32_t cp) noexcept {
    for (usize i = 0; i < atlas.codepoints.size(); ++i) {
        if (atlas.codepoints[i] == cp) return static_cast<i32>(i);
    }
    return -1;
}

Result<MsdfAtlas> build_msdf_atlas(std::span<const u8> ttf, std::span<const char32_t> codepoints,
                                   const MsdfAtlasDesc& desc) {
    const auto t0 = std::chrono::steady_clock::now();
    if (ttf.size() < 64 || codepoints.empty()) {
        return make_error(ErrorCode::InvalidArgument, "MSDF atlas needs font data and code points.");
    }
    stbtt_fontinfo font{};
    const int offset = stbtt_GetFontOffsetForIndex(ttf.data(), 0);
    if (offset < 0 || !stbtt_InitFont(&font, ttf.data(), offset)) {
        return make_error(ErrorCode::InvalidArgument, "Not a readable TrueType font.");
    }
    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &gap);
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(&font, 'M', &adv, &lsb);
    if (ascent - descent <= 0 || adv <= 0) return make_error(ErrorCode::InvalidArgument, "Font has no usable metrics.");

    MsdfAtlas atlas;
    const u32 h = std::clamp(desc.cell_height_px, 8u, 256u);
    const f64 scale = static_cast<f64>(h) / static_cast<f64>(ascent - descent);
    const f64 width_mul = std::clamp(static_cast<f64>(desc.width_scale), 0.5, 4.0);
    const u32 w = (std::max)(1u, static_cast<u32>(std::lround(adv * scale * width_mul)));
    atlas.px_range = (std::max)(desc.px_range, 1.0f);
    atlas.pad_px = static_cast<u32>(std::ceil(atlas.px_range * 0.5f)) + 1u;
    atlas.cell_width_px = w + 2 * atlas.pad_px;
    atlas.cell_height_px = h + 2 * atlas.pad_px;
    atlas.columns = std::clamp(desc.columns, 1u, 64u);
    atlas.advance_over_height = static_cast<f32>(w) / static_cast<f32>(h);
    atlas.codepoints.assign(codepoints.begin(), codepoints.end());
    const u32 rows = (static_cast<u32>(codepoints.size()) + atlas.columns - 1) / atlas.columns;
    atlas.width = atlas.columns * atlas.cell_width_px;
    atlas.height = rows * atlas.cell_height_px;
    atlas.rgba.assign(usize{atlas.width} * atlas.height * 4, 0);
    const f64 range = atlas.px_range;

    for (usize gi = 0; gi < codepoints.size(); ++gi) {
        const int glyph = stbtt_FindGlyphIndex(&font, static_cast<int>(codepoints[gi]));
        std::vector<Contour> contours = glyph != 0 ? glyph_contours(font, glyph) : std::vector<Contour>{};
        for (Contour& c : contours) color_contour(c, desc.corner_sin);
        const std::vector<Seg> segs = flatten(contours);
        const u32 cx0 = static_cast<u32>(gi % atlas.columns) * atlas.cell_width_px;
        const u32 cy0 = static_cast<u32>(gi / atlas.columns) * atlas.cell_height_px;
        // Orientation: positive pseudo-distance must mean inside; count agreement to flip globally.
        struct Texel {
            f64 ch[3];
            f64 true_sd;
            bool inside;
        };
        std::vector<Texel> texels(usize{atlas.cell_width_px} * atlas.cell_height_px);
        i64 agree = 0;
        for (u32 py = 0; py < atlas.cell_height_px; ++py) {
            for (u32 px = 0; px < atlas.cell_width_px; ++px) {
                Texel& tx = texels[usize{py} * atlas.cell_width_px + px];
                const V2 p{(px + 0.5 - atlas.pad_px) / scale, ascent - (py + 0.5 - atlas.pad_px) / scale};
                if (segs.empty()) {
                    tx = {{-1e9, -1e9, -1e9}, -1e9, false};
                    continue;
                }
                std::array<Best, 3> best{};
                f64 min_dist = 1e30;
                for (const Seg& s : segs) {
                    const V2 ab = s.b - s.a;
                    const f64 l2 = dot(ab, ab);
                    const f64 t = l2 > 1e-18 ? dot(p - s.a, ab) / l2 : 0.0;
                    const V2 q = s.a + ab * std::clamp(t, 0.0, 1.0);
                    const f64 d = len(p - q);
                    min_dist = std::min(min_dist, d);
                    const f64 ortho = std::abs(cross(norm(ab), norm(p - q)));
                    for (int c = 0; c < 3; ++c) {
                        if (!(s.color & (1 << c))) continue;
                        Best& b = best[static_cast<usize>(c)];
                        if (d < b.dist - 1e-9 || (std::abs(d - b.dist) <= 1e-9 && ortho > b.ortho)) b = {d, ortho, &s, t};
                    }
                }
                tx.inside = inside_nonzero(segs, p);
                tx.true_sd = (tx.inside ? 1.0 : -1.0) * min_dist * scale;
                for (int c = 0; c < 3; ++c) {
                    const Best& b = best[static_cast<usize>(c)];
                    tx.ch[c] = b.seg ? signed_pseudo(b, p) * scale : tx.true_sd;
                }
                const f64 med = std::max(std::min(tx.ch[0], tx.ch[1]), std::min(std::max(tx.ch[0], tx.ch[1]), tx.ch[2]));
                if (std::abs(med) > 0.5) agree += ((med > 0.0) == tx.inside) ? 1 : -1;
            }
        }
        const f64 flip = agree < 0 ? -1.0 : 1.0;
        for (u32 py = 0; py < atlas.cell_height_px; ++py) {
            for (u32 px = 0; px < atlas.cell_width_px; ++px) {
                Texel& tx = texels[usize{py} * atlas.cell_width_px + px];
                std::array<f64, 3> ch{tx.ch[0] * flip, tx.ch[1] * flip, tx.ch[2] * flip};
                if (!desc.multichannel) {
                    ch = {tx.true_sd, tx.true_sd, tx.true_sd};
                } else {
                    const f64 med = std::max(std::min(ch[0], ch[1]), std::min(std::max(ch[0], ch[1]), ch[2]));
                    if ((med > 0.0) != tx.inside && !segs.empty()) { // error correction
                        ch = {tx.true_sd, tx.true_sd, tx.true_sd};
                        ++atlas.corrected_texels;
                    }
                }
                u8* out = &atlas.rgba[(usize{cy0 + py} * atlas.width + cx0 + px) * 4];
                for (int c = 0; c < 3; ++c) out[c] = encode(ch[static_cast<usize>(c)], range);
                out[3] = encode(tx.true_sd, range);
            }
        }
    }
    atlas.build_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return atlas;
}

} // namespace yr::asset

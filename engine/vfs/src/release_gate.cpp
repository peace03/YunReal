#include "yunreal/vfs/release_gate.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iterator>
#include <string_view>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace yr::vfs {

namespace {

[[nodiscard]] std::string utf8(const std::filesystem::path& p) {
    const auto s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

[[nodiscard]] std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

[[nodiscard]] std::unexpected<Error> blocked(std::string message) {
    return make_error(ErrorCode::SchemaValidationError, "Release blocked: " + std::move(message));
}

[[nodiscard]] bool read_json_file(const std::filesystem::path& path, glz::generic& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::string text{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    return !glz::read_json(out, text);
}

[[nodiscard]] const glz::generic* find(const glz::generic& node, std::string_view key) {
    if (!node.is_object()) return nullptr;
    const auto& obj = node.get_object();
    const auto it = obj.find(std::string(key));
    return it == obj.end() ? nullptr : &it->second;
}

[[nodiscard]] std::string text_of(const glz::generic& node, std::string_view key) {
    const auto* v = find(node, key);
    return (v != nullptr && v->is_string()) ? std::string(v->get_string()) : std::string{};
}

[[nodiscard]] bool only_keys(const glz::generic& node, std::initializer_list<std::string_view> keys) {
    return std::ranges::all_of(node.get_object(), [&](const auto& kv) {
        return std::ranges::find(keys, std::string_view(kv.first)) != keys.end();
    });
}

[[nodiscard]] bool unverified(std::string_view v) {
    const std::string l = lower(v);
    return l.empty() || l == "unverified" || l == "unknown" || l == "noassertion";
}

[[nodiscard]] bool iso_date(std::string_view v) {
    if (v.size() != 10) return false;
    for (usize i = 0; i < v.size(); ++i) {
        const bool dash = i == 4 || i == 7;
        if (dash ? v[i] != '-' : !std::isdigit(static_cast<unsigned char>(v[i]))) return false;
    }
    return true;
}

/// False = malformed (manifest error). Unverified values are appended to `why`.
[[nodiscard]] bool check_license(const glz::generic* lic, const std::string& where, std::vector<std::string>& why) {
    if (lic == nullptr || !lic->is_object() || !only_keys(*lic, {"spdx", "version", "url", "verified", "obligations"})) {
        return false;
    }
    for (std::string_view k : {"spdx", "version", "url", "verified"}) {
        const auto* v = find(*lic, k);
        if (v == nullptr || !v->is_string()) return false;
    }
    if (const auto* obl = find(*lic, "obligations")) {
        if (!obl->is_array() ||
            !std::ranges::all_of(obl->get_array(), [](const glz::generic& o) { return o.is_string(); })) {
            return false;
        }
    }
    if (unverified(text_of(*lic, "spdx"))) why.push_back(where + ": spdx is unverified");
    if (unverified(text_of(*lic, "version"))) why.push_back(where + ": version is unverified");
    if (!text_of(*lic, "url").starts_with("https://")) why.push_back(where + ": no https source url");
    if (!iso_date(text_of(*lic, "verified"))) why.push_back(where + ": not verified upstream");
    return true;
}

[[nodiscard]] bool check_sbom(const glz::generic& pack, std::vector<std::string>& why) {
    const std::string tier = text_of(pack, "commercial_tier");
    if (tier != "production" && tier != "experimental_only") return false;
    if (tier != "production") why.push_back("commercial_tier is " + tier);
    if (!check_license(find(pack, "code_license"), "code_license", why) ||
        !check_license(find(pack, "weights_license"), "weights_license", why)) {
        return false;
    }
    for (std::string_view key : {"base_model", "distilled_from"}) {
        const auto* v = find(pack, key);
        if (v == nullptr) return false;
        if (v->is_string() && v->get_string() == "unverified") {
            why.push_back(std::string(key) + " is unverified");
            continue;
        }
        if (!v->is_array()) return false;
        for (const auto& dep : v->get_array()) {
            if (!dep.is_object() || !only_keys(dep, {"id", "license", "note"})) return false;
            const std::string id = text_of(dep, "id");
            if (id.empty() || !check_license(find(dep, "license"), std::string(key) + " " + id, why)) return false;
        }
    }
    return true;
}

[[nodiscard]] Result<std::string> sha256_hex_of(std::span<const u8> bytes) {
#if defined(_WIN32)
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<u8, 32> digest{};
    bool ok = BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    for (usize off = 0; ok && off < bytes.size();) {
        const auto n = static_cast<ULONG>(std::min<usize>(bytes.size() - off, 1u << 30));
        ok = BCryptHashData(hash, const_cast<PUCHAR>(bytes.data() + off), n, 0) == 0;
        off += n;
    }
    ok = ok && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0;
    if (hash != nullptr) BCryptDestroyHash(hash);
    if (!ok) return make_error(ErrorCode::Unknown, "SHA-256 failed in the release gate.");
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (const u8 b : digest) {
        out += kHex[b >> 4u];
        out += kHex[b & 15u];
    }
    return out;
#else
    (void)bytes;
    return make_error(ErrorCode::UnsupportedFeature, "The release gate needs SHA-256 (Windows only today).");
#endif
}

[[nodiscard]] bool weight_extension(const std::filesystem::path& p) {
    // Not ".bin": glTF buffers use it. Registered .bin weights are still caught by their SHA-256.
    static constexpr std::string_view kExts[] = {".safetensors", ".onnx", ".gguf",  ".ckpt", ".pt",
                                                 ".pth",         ".npz",  ".h5",    ".tflite", ".pb"};
    return std::ranges::find(kExts, std::string_view(lower(utf8(p.extension())))) != std::end(kExts);
}

[[nodiscard]] Result<void> require_releasable(const SbomPack& pack, const std::string& file) {
    if (pack.block_reasons.empty()) return {};
    return blocked(file + " comes from pack '" + pack.id + "': " + pack.block_reasons.front());
}

} // namespace

Result<ReleaseGate> ReleaseGate::load(const std::filesystem::path& packs_json) {
    ReleaseGate gate;
    if (packs_json.empty()) return gate;
    glz::generic root{};
    const glz::generic* packs = read_json_file(packs_json, root) ? find(root, "packs") : nullptr;
    if (packs == nullptr || !packs->is_object()) {
        return blocked("pack manifest is missing or unreadable: " + utf8(packs_json));
    }
    for (const auto& [id, node] : packs->get_object()) {
        SbomPack pack;
        pack.id = std::string(id);
        if (!check_sbom(node, pack.block_reasons)) {
            return blocked("pack '" + pack.id + "' has missing or unknown AI SBOM fields");
        }
        const auto* redist = find(node, "redistributable");
        pack.redistributable = redist != nullptr && redist->is_boolean() && redist->get_boolean();
        if (const auto* files = find(node, "files"); files != nullptr && files->is_array()) {
            for (const auto& f : files->get_array()) {
                const auto* size = find(f, "size");
                pack.files.push_back({size != nullptr && size->is_number() ? static_cast<u64>(size->get_number()) : 0u,
                                      text_of(f, "sha256")});
            }
        }
        gate.packs_.push_back(std::move(pack));
    }
    return gate;
}

Result<void> ReleaseGate::check_file(const std::filesystem::path& source, std::span<const u8> bytes) const {
    const std::string name = utf8(source.filename());

    std::filesystem::path sidecar = source;
    sidecar += ".ai.json";
    std::error_code ec;
    const bool has_sidecar = std::filesystem::exists(sidecar, ec);
    if (ec) return blocked("cannot check the AI provenance of " + name);
    if (has_sidecar) {
        glz::generic doc{};
        const glz::generic* ids = read_json_file(sidecar, doc) ? find(doc, "ai_packs") : nullptr;
        if (ids == nullptr || !ids->is_array() || ids->get_array().empty() || !only_keys(doc, {"ai_packs"})) {
            return blocked("unreadable AI provenance sidecar of " + name);
        }
        for (const auto& id : ids->get_array()) {
            const auto it = std::ranges::find_if(
                packs_, [&](const SbomPack& p) { return id.is_string() && p.id == id.get_string(); });
            if (it == packs_.end()) return blocked(name + " names an unregistered AI pack");
            if (auto r = require_releasable(*it, name); !r) return r;
        }
    }

    // Hash only when a registered pack file has this size.
    std::string sha;
    bool registered = false;
    for (const SbomPack& pack : packs_) {
        for (const SbomPack::File& f : pack.files) {
            if (f.size != bytes.size()) continue;
            if (sha.empty()) {
                auto h = sha256_hex_of(bytes);
                if (!h) return std::unexpected(h.error());
                sha = std::move(*h);
            }
            if (f.sha256 != sha) continue;
            registered = true;
            if (auto r = require_releasable(pack, name); !r) return r;
            if (!pack.redistributable) {
                return blocked(name + " is a file of pack '" + pack.id + "', which is not redistributable");
            }
        }
    }
    if (!registered && weight_extension(source)) {
        return blocked(name + " looks like model weights and belongs to no registered pack");
    }
    return {};
}

} // namespace yr::vfs

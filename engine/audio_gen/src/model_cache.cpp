// Item 215 (Phase E5): on-demand model cache (SHA-256 pinned downloads, verification stamps).

#include "yunreal/audio_gen/model_cache.hpp"

#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <urlmon.h>
#endif

namespace yr::audio_gen {

namespace fs = std::filesystem;

namespace {

[[nodiscard]] fs::path env_path(const char* name) {
#ifdef _WIN32
    wchar_t buf[1024];
    std::wstring wname(name, name + std::char_traits<char>::length(name));
    const DWORD n = GetEnvironmentVariableW(wname.c_str(), buf, 1024);
    if (n > 0 && n < 1024) return fs::path(std::wstring(buf, n));
    return {};
#else
    const char* v = std::getenv(name);
    return v ? fs::path(v) : fs::path{};
#endif
}

[[nodiscard]] fs::path local_app_root() {
    fs::path base = env_path("LOCALAPPDATA");
    if (base.empty()) base = fs::temp_directory_path();
    return base / "YunReal";
}

#ifdef _WIN32
class Sha256 {
public:
    Sha256() {
        ok_ = BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
              BCryptCreateHash(alg_, &hash_, nullptr, 0, nullptr, 0, 0) == 0;
    }
    ~Sha256() {
        if (hash_) BCryptDestroyHash(hash_);
        if (alg_) BCryptCloseAlgorithmProvider(alg_, 0);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    void update(const u8* p, usize n) {
        if (ok_) ok_ = BCryptHashData(hash_, const_cast<PUCHAR>(p), static_cast<ULONG>(n), 0) == 0;
    }
    [[nodiscard]] std::string hex() {
        u8 out[32]{};
        if (!ok_ || BCryptFinishHash(hash_, out, 32, 0) != 0) return {};
        std::string s;
        for (u8 b : out) s += std::format("{:02x}", b);
        return s;
    }

private:
    BCRYPT_ALG_HANDLE alg_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool ok_ = false;
};
#endif

[[nodiscard]] std::string stamp_text(const fs::path& p, const std::string& sha) {
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    const auto time = fs::last_write_time(p, ec).time_since_epoch().count();
    return std::format("{} {} {}", sha, size, time);
}

[[nodiscard]] bool stamp_ok(const fs::path& p, const ModelFile& f) {
    std::ifstream s(fs::path(p).concat(".sha256ok"));
    std::string line;
    return s && std::getline(s, line) && line == stamp_text(p, f.sha256);
}

Result<void> download(const std::string& url, const fs::path& dst) {
#ifdef _WIN32
    const std::wstring wurl(url.begin(), url.end());
    const HRESULT hr = URLDownloadToFileW(nullptr, wurl.c_str(), dst.wstring().c_str(), 0, nullptr);
    if (FAILED(hr)) {
        return make_error(ErrorCode::IoError, "Model download failed.", std::format("{} (HRESULT 0x{:08x})", url, static_cast<u32>(hr)));
    }
    return {};
#else
    (void)url;
    (void)dst;
    return make_error(ErrorCode::UnsupportedFeature, "Model download is implemented for Windows only.");
#endif
}

} // namespace

fs::path model_cache_root() {
    const fs::path e = env_path("YR_MODEL_CACHE");
    return e.empty() ? local_app_root() / "models" : e;
}

fs::path audio_cache_root() {
    const fs::path e = env_path("YR_AUDIO_GEN_CACHE");
    return e.empty() ? local_app_root() / "audio_gen_cache" : e;
}

Result<std::string> sha256_file(const fs::path& path) {
#ifdef _WIN32
    std::ifstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::NotFound, "Cannot open file to hash.", path.string());
    Sha256 h;
    std::vector<char> buf(1 << 20);
    while (f) {
        f.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        h.update(reinterpret_cast<const u8*>(buf.data()), static_cast<usize>(f.gcount()));
    }
    std::string hex = h.hex();
    if (hex.empty()) return make_error(ErrorCode::Unknown, "SHA-256 failed.", path.string());
    return hex;
#else
    (void)path;
    return make_error(ErrorCode::UnsupportedFeature, "SHA-256 is implemented for Windows only.");
#endif
}

std::string sha256_hex(std::span<const u8> bytes) {
#ifdef _WIN32
    Sha256 h;
    h.update(bytes.data(), bytes.size());
    return h.hex();
#else
    (void)bytes;
    return {};
#endif
}

bool model_present(const ModelSpec& spec) {
    const fs::path dir = model_cache_root() / spec.id;
    for (const auto& f : spec.files) {
        std::error_code ec;
        const fs::path p = dir / fs::path(f.relative_path);
        if (!fs::exists(p, ec) || (f.size != 0 && fs::file_size(p, ec) != f.size)) return false;
    }
    return true;
}

Result<fs::path> ensure_model(const ModelSpec& spec, bool allow_download, CacheReport* report) {
    const auto t0 = std::chrono::steady_clock::now();
    const fs::path dir = model_cache_root() / spec.id;
    CacheReport local;
    for (const auto& f : spec.files) {
        const fs::path p = dir / fs::path(f.relative_path);
        std::error_code ec;
        if (!fs::exists(p, ec)) {
            if (!allow_download) {
                return make_error(ErrorCode::NotFound, "Model file is not in the cache (download disabled).", p.string());
            }
            fs::create_directories(p.parent_path(), ec);
            const fs::path part = fs::path(p).concat(".part");
            fs::remove(part, ec);
            if (auto d = download(f.url, part); !d) return std::unexpected(d.error());
            auto sha = sha256_file(part);
            if (!sha) return std::unexpected(sha.error());
            if (*sha != f.sha256) {
                fs::rename(part, fs::path(p).concat(".bad"), ec);
                return make_error(ErrorCode::IoError, "Downloaded model file hash mismatch.",
                                  std::format("{}: got {}, pinned {}", f.relative_path, *sha, f.sha256));
            }
            fs::rename(part, p, ec);
            if (ec) return make_error(ErrorCode::IoError, "Cannot move downloaded model file.", p.string());
            local.downloaded.push_back(f.relative_path);
            local.bytes_downloaded += fs::file_size(p, ec);
            std::ofstream(fs::path(p).concat(".sha256ok")) << stamp_text(p, f.sha256);
            continue;
        }
        if (stamp_ok(p, f)) continue;
        auto sha = sha256_file(p);
        if (!sha) return std::unexpected(sha.error());
        if (*sha != f.sha256) {
            return make_error(ErrorCode::IoError, "Cached model file hash mismatch.",
                              std::format("{}: got {}, pinned {}", p.string(), *sha, f.sha256));
        }
        std::ofstream(fs::path(p).concat(".sha256ok")) << stamp_text(p, f.sha256);
        local.verified.push_back(f.relative_path);
    }
    local.ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (report) *report = std::move(local);
    return dir;
}

const std::vector<std::string>& kokoro_known_voices() {
    // Pinned voice packs (onnx-community/Kokoro-82M-v1.0-ONNX @ 1939ad2, 510 x 256 float32 each).
    static const std::vector<std::string> v = {"af_heart", "af_bella", "am_michael", "am_adam"};
    return v;
}

ModelSpec kokoro_model_spec(const std::vector<std::string>& voices) {
    constexpr const char* kOnnx = "https://huggingface.co/onnx-community/Kokoro-82M-v1.0-ONNX/resolve/1939ad2a8e416c0acfeecc08a694d14ef25f2231/";
    constexpr const char* kCfg = "https://huggingface.co/hexgrad/Kokoro-82M/resolve/f3ff3571791e39611d31c381e3a41a3af07b4987/";
    constexpr const char* kMisaki = "https://raw.githubusercontent.com/hexgrad/misaki/fba1236595f2d2bf21d414ba6e57d25256afada3/misaki/data/";
    ModelSpec s{.id = "kokoro-82m-v1.0-onnx",
                .license = "Apache-2.0",
                .source = "onnx-community/Kokoro-82M-v1.0-ONNX@1939ad2, hexgrad/Kokoro-82M@f3ff357, hexgrad/misaki@fba1236"};
    s.files.push_back({"onnx/model_quantized.onnx", std::string(kOnnx) + "onnx/model_quantized.onnx",
                       "fbae9257e1e05ffc727e951ef9b9c98418e6d79f1c9b6b13bd59f5c9028a1478", 92361116});
    s.files.push_back({"config.json", std::string(kCfg) + "config.json",
                       "5abb01e2403b072bf03d04fde160443e209d7a0dad49a423be15196b9b43c17f", 0});
    s.files.push_back({"misaki/us_gold.json", std::string(kMisaki) + "us_gold.json",
                       "dc414872a49a28ae6c141463d502fd945f3b2fde040484fdc47d00cc4612686f", 3000469});
    s.files.push_back({"misaki/us_silver.json", std::string(kMisaki) + "us_silver.json",
                       "de8f67be911bb6c659187b4a65fd966b6a30e56350e0f790d763210b053ac475", 3099517});
    static const std::vector<std::pair<std::string, std::string>> kVoiceSha = {
        {"af_heart", "d583ccff3cdca2f7fae535cb998ac07e9fcb90f09737b9a41fa2734ec44a8f0b"},
        {"af_bella", "f69d836209b78eb8c66e75e3cda491e26ea838a3674257e9d4e5703cbaf55c8b"},
        {"am_michael", "1d1f21dd8da39c30705cd4c75d039d265e9bc4a2a93ed09bc9e1b1225eb95ba1"},
        {"am_adam", "162b035ed91cfc48b6046982184c645f72edcdd1b82843347f605d7bf7b15716"},
    };
    for (const auto& v : voices) {
        for (const auto& [name, sha] : kVoiceSha) {
            if (name == v) s.files.push_back({"voices/" + name + ".bin", std::string(kOnnx) + "voices/" + name + ".bin", sha, 522240});
        }
    }
    return s;
}

} // namespace yr::audio_gen

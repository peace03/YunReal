#include "yunreal/vfs/pak_crypto.hpp"
#include "yunreal/vfs/pak_format.hpp"

#include "yunreal/core/vfs.hpp"

#include <monocypher-ed25519.h>
#include <monocypher.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <random>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace yr::vfs {

namespace {

constexpr std::string_view kPakSignDomainTag = "YunReal.YPAK.v1.ManifestSig\0";

[[nodiscard]] Result<KeySeed> generate_os_seed() {
    KeySeed seed{};
#ifdef _WIN32
    const NTSTATUS status = BCryptGenRandom(
        nullptr,
        seed.data(),
        static_cast<ULONG>(seed.size()),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status != 0) {
        return make_error(ErrorCode::IoError, "BCryptGenRandom failed while generating Ed25519 seed.");
    }
#else
    std::random_device rd;
    for (usize i = 0; i < seed.size(); ++i) {
        seed[i] = static_cast<u8>(rd() & 0xFFu);
    }
#endif
    return seed;
}

[[nodiscard]] i32 hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

} // namespace

std::string normalize_virtual_path(std::string_view raw_path) {
    std::string out;
    out.reserve(raw_path.size());
    bool prev_slash = false;
    for (char c : raw_path) {
        if (c == '\\') c = '/';
        if (c == '/') {
            if (!out.empty() && !prev_slash) {
                out.push_back('/');
            }
            prev_slash = true;
        } else {
            out.push_back(c);
            prev_slash = false;
        }
    }
    while (out.starts_with("./")) {
        out.erase(0, 2);
    }
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    // Reject parent traversal segments cleanly by collapsing / returning empty on escape.
    std::vector<std::string_view> parts;
    usize pos = 0;
    while (pos < out.size()) {
        usize next = out.find('/', pos);
        if (next == std::string::npos) next = out.size();
        const std::string_view seg(out.data() + pos, next - pos);
        if (seg == "." || seg.empty()) {
            // skip
        } else if (seg == "..") {
            if (parts.empty()) {
                return {};
            }
            parts.pop_back();
        } else {
            parts.push_back(seg);
        }
        pos = (next < out.size()) ? next + 1 : next;
    }
    std::string canonical;
    for (usize i = 0; i < parts.size(); ++i) {
        if (i > 0) canonical.push_back('/');
        canonical.append(parts[i]);
    }
    return canonical;
}

Result<SigningKeyPair> generate_signing_keypair(std::optional<KeySeed> deterministic_seed) {
    KeySeed seed{};
    if (deterministic_seed.has_value()) {
        seed = *deterministic_seed;
    } else {
        auto os_seed = generate_os_seed();
        if (!os_seed) {
            return std::unexpected(os_seed.error());
        }
        seed = *os_seed;
    }
    SigningKeyPair pair{};
    // Monocypher wipes `seed` internally after key derivation.
    crypto_ed25519_key_pair(pair.secret_key.data(), pair.public_key.data(), seed.data());
    return pair;
}

Hash256 blake2b_256(std::span<const u8> data) noexcept {
    Hash256 out{};
    crypto_blake2b(out.data(), out.size(), data.data(), data.size());
    return out;
}

std::string to_hex(std::span<const u8> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(bytes.size() * 2u);
    for (usize i = 0; i < bytes.size(); ++i) {
        out[i * 2u] = kHex[(bytes[i] >> 4u) & 0x0Fu];
        out[i * 2u + 1u] = kHex[bytes[i] & 0x0Fu];
    }
    return out;
}

Result<std::vector<u8>> from_hex(std::string_view hex) {
    std::string cleaned;
    cleaned.reserve(hex.size());
    for (char c : hex) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            cleaned.push_back(c);
        }
    }
    if ((cleaned.size() % 2u) != 0u) {
        return make_error(ErrorCode::ParseError, "Hex string has odd length.");
    }
    std::vector<u8> out(cleaned.size() / 2u);
    for (usize i = 0; i < out.size(); ++i) {
        const i32 hi = hex_nibble(cleaned[i * 2u]);
        const i32 lo = hex_nibble(cleaned[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            return make_error(ErrorCode::ParseError, "Invalid hexadecimal character.");
        }
        out[i] = static_cast<u8>((hi << 4) | lo);
    }
    return out;
}

Signature ed25519_sign(const SecretKey& secret_key, std::span<const u8> message) noexcept {
    Signature sig{};
    crypto_ed25519_sign(sig.data(), secret_key.data(), message.data(), message.size());
    return sig;
}

bool ed25519_verify(const PublicKey& public_key,
                    const Signature& signature,
                    std::span<const u8> message) noexcept {
    return crypto_ed25519_check(signature.data(), public_key.data(), message.data(), message.size()) == 0;
}

Result<void> write_key_hex_file(const std::filesystem::path& path, std::span<const u8> bytes) {
    const std::string hex = to_hex(bytes) + "\n";
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    return yr::write_file_atomic(path, [&](std::ostream& os) {
        os.write(hex.data(), static_cast<std::streamsize>(hex.size()));
    });
}

Result<PublicKey> read_public_key_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to open public key file: " + path.string());
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto raw = from_hex(text);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    if (raw->size() != 32u) {
        return make_error(ErrorCode::ParseError, "Ed25519 public key must be exactly 32 bytes (64 hex chars).");
    }
    PublicKey key{};
    std::memcpy(key.data(), raw->data(), key.size());
    return key;
}

Result<SecretKey> read_secret_key_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to open secret key file: " + path.string());
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto raw = from_hex(text);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    if (raw->size() != 64u) {
        return make_error(ErrorCode::ParseError, "Ed25519 secret key must be exactly 64 bytes (128 hex chars).");
    }
    SecretKey key{};
    std::memcpy(key.data(), raw->data(), key.size());
    return key;
}

std::vector<u8> build_pak_signing_payload(std::span<const u8> header_prefix_64,
                                          std::span<const u8> manifest_bytes) {
    std::vector<u8> out;
    out.reserve(kPakSignDomainTag.size() + header_prefix_64.size() + manifest_bytes.size());
    out.insert(out.end(),
               reinterpret_cast<const u8*>(kPakSignDomainTag.data()),
               reinterpret_cast<const u8*>(kPakSignDomainTag.data() + kPakSignDomainTag.size()));
    out.insert(out.end(), header_prefix_64.begin(), header_prefix_64.end());
    out.insert(out.end(), manifest_bytes.begin(), manifest_bytes.end());
    return out;
}

} // namespace yr::vfs

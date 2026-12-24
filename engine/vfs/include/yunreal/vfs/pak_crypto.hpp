#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace yr::vfs {

using PublicKey = std::array<u8, 32>;
using SecretKey = std::array<u8, 64>; ///< Monocypher Ed25519 expanded secret key (seed || pub)
using Signature = std::array<u8, 64>;
using Hash256 = std::array<u8, 32>;
using KeySeed = std::array<u8, 32>;

struct SigningKeyPair {
    PublicKey public_key{};
    SecretKey secret_key{};
};

/// Generates an Ed25519 signing keypair using OS CSPRNG (or a deterministic 32-byte test seed).
/// Never commit generated private keys to source control.
[[nodiscard]] Result<SigningKeyPair> generate_signing_keypair(
    std::optional<KeySeed> deterministic_seed = std::nullopt);

/// Computes BLAKE2b-256 content hash.
[[nodiscard]] Hash256 blake2b_256(std::span<const u8> data) noexcept;

/// Hex encoding/decoding helpers.
[[nodiscard]] std::string to_hex(std::span<const u8> bytes);
[[nodiscard]] Result<std::vector<u8>> from_hex(std::string_view hex);

/// Signs a message with an Ed25519 secret key (domain-separated inside .pak manifest signing).
[[nodiscard]] Signature ed25519_sign(const SecretKey& secret_key, std::span<const u8> message) noexcept;

/// Verifies an Ed25519 signature in constant time.
[[nodiscard]] bool ed25519_verify(const PublicKey& public_key,
                                  const Signature& signature,
                                  std::span<const u8> message) noexcept;

/// Saves/loads hex-encoded keys on disk (for offline cooking tools; never commit secret keys).
[[nodiscard]] Result<void> write_key_hex_file(const std::filesystem::path& path, std::span<const u8> bytes);
[[nodiscard]] Result<PublicKey> read_public_key_file(const std::filesystem::path& path);
[[nodiscard]] Result<SecretKey> read_secret_key_file(const std::filesystem::path& path);

/// Builds the domain-separated signing payload covering header[0..64) and raw manifest bytes.
[[nodiscard]] std::vector<u8> build_pak_signing_payload(std::span<const u8> header_prefix_64,
                                                        std::span<const u8> manifest_bytes);

} // namespace yr::vfs

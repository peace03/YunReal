#include "yunreal/vfs/compression.hpp"

#include <zstd.h>

#include <memory>

// Compile-time enforcement matching cmake/CheckZstdVersion.cmake (CVE-2026-124851 fix in v1.6.0).
static_assert(ZSTD_VERSION_NUMBER >= 10600,
              "Zstd >= 1.6.0 (BSD-3-Clause) is required to mitigate CVE-2026-124851.");

namespace yr::vfs {

namespace {

struct ZstdCCtxDeleter {
    void operator()(ZSTD_CCtx* ctx) const noexcept {
        if (ctx) {
            ZSTD_freeCCtx(ctx);
        }
    }
};

struct ZstdDCtxDeleter {
    void operator()(ZSTD_DCtx* ctx) const noexcept {
        if (ctx) {
            ZSTD_freeDCtx(ctx);
        }
    }
};

} // namespace

ZstdVersion zstd_runtime_version() noexcept {
    const unsigned ver = ZSTD_versionNumber();
    return ZstdVersion{
        .major = static_cast<u32>(ver / 10000u),
        .minor = static_cast<u32>((ver / 100u) % 100u),
        .release = static_cast<u32>(ver % 100u),
        .version_number = static_cast<u32>(ver),
    };
}

Result<std::vector<u8>> zstd_compress(std::span<const u8> src, i32 level) {
    const usize bound = ZSTD_compressBound(src.size());
    if (ZSTD_isError(bound)) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string("ZSTD_compressBound failed: ") + ZSTD_getErrorName(bound));
    }
    std::unique_ptr<ZSTD_CCtx, ZstdCCtxDeleter> cctx(ZSTD_createCCtx());
    if (!cctx) {
        return make_error(ErrorCode::OutOfMemory, "Failed to allocate ZSTD_CCtx.");
    }
    if (const usize r = ZSTD_CCtx_setParameter(cctx.get(), ZSTD_c_compressionLevel, level); ZSTD_isError(r)) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string("ZSTD_CCtx_setParameter(level) failed: ") + ZSTD_getErrorName(r));
    }
    if (const usize r = ZSTD_CCtx_setParameter(cctx.get(), ZSTD_c_checksumFlag, 1); ZSTD_isError(r)) {
        return make_error(ErrorCode::IoError,
                          std::string("ZSTD_CCtx_setParameter(checksum) failed: ") + ZSTD_getErrorName(r));
    }

    std::vector<u8> dst(bound);
    const usize written = ZSTD_compress2(cctx.get(), dst.data(), dst.size(), src.data(), src.size());
    if (ZSTD_isError(written)) {
        return make_error(ErrorCode::IoError,
                          std::string("ZSTD_compress2 failed: ") + ZSTD_getErrorName(written));
    }
    dst.resize(written);
    return dst;
}

Result<std::vector<u8>> zstd_decompress(std::span<const u8> src, u64 expected_uncompressed_size) {
    if (expected_uncompressed_size == 0) {
        if (src.empty()) {
            return std::vector<u8>{};
        }
    }
    const unsigned long long frame_size = ZSTD_getFrameContentSize(src.data(), src.size());
    if (frame_size == ZSTD_CONTENTSIZE_ERROR) {
        return make_error(ErrorCode::ParseError, "Invalid Zstd frame header.");
    }
    if (frame_size != ZSTD_CONTENTSIZE_UNKNOWN && frame_size != expected_uncompressed_size) {
        return make_error(ErrorCode::ParseError,
                          "Zstd frame content size does not match manifest uncompressed_size.");
    }

    std::unique_ptr<ZSTD_DCtx, ZstdDCtxDeleter> dctx(ZSTD_createDCtx());
    if (!dctx) {
        return make_error(ErrorCode::OutOfMemory, "Failed to allocate ZSTD_DCtx.");
    }

    std::vector<u8> out(static_cast<usize>(expected_uncompressed_size));
    const usize decoded = ZSTD_decompressDCtx(
        dctx.get(),
        out.data(),
        out.size(),
        src.data(),
        src.size());
    if (ZSTD_isError(decoded)) {
        return make_error(ErrorCode::ParseError,
                          std::string("ZSTD_decompressDCtx failed: ") + ZSTD_getErrorName(decoded));
    }
    if (decoded != expected_uncompressed_size) {
        return make_error(ErrorCode::ParseError,
                          "Zstd decompressed byte count mismatch.");
    }
    return out;
}

} // namespace yr::vfs

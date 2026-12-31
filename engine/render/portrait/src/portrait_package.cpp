#include "portrait_package.hpp"

#include "yunreal/vfs/compression.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <fstream>
#include <limits>

namespace yr::render::portrait {

namespace {

constexpr std::string_view kPoolMagic = "YHPL0001", kPersonMagic = "YHUM0001";
constexpr u32 kVersion = 1;
constexpr u64 kMaxDecodedBytes = u64{256} << 20;

std::unexpected<Error> bad(std::string detail) {
    return make_error(ErrorCode::ParseError, "Invalid portrait package", std::move(detail));
}

u32 element_bytes(std::string_view type) {
    return type == "u8" ? 1u : type == "u16" ? 2u : (type == "u32" || type == "f32") ? 4u : 0u;
}

template <typename T>
T unzigzag(T v) {
    return static_cast<T>((v >> 1) ^ static_cast<T>(0u - (v & 1u)));
}

/// Paeth-like predictor used by the packer (median of left, up and left + up - upleft).
template <typename T>
T predict(T left, T up, T diag) {
    const T hi = std::max(left, up);
    const T lo = std::min(left, up);
    if (diag >= hi) return lo;
    if (diag <= lo) return hi;
    return static_cast<T>(left + up - diag);
}

template <typename T>
std::vector<u8> decode(const PackageEntry& e, const std::vector<u8>& raw, usize count) {
    std::vector<T> planar(count);
    for (usize b = 0; b < sizeof(T); ++b) {
        const u8* plane = raw.data() + b * count;
        for (usize i = 0; i < count; ++i) planar[i] = static_cast<T>(planar[i] | static_cast<T>(T{plane[i]} << (8 * b)));
    }
    std::vector<T> out(count);
    if (e.filter == "paeth") {
        const usize layers = e.shape[0], height = e.shape[1], width = e.shape[2], channels = e.shape[3];
        for (usize c = 0; c < channels; ++c) {
            for (usize l = 0; l < layers; ++l) {
                T* image = planar.data() + (c * layers + l) * height * width;
                T* dst = out.data() + l * height * width * channels + c;
                for (usize y = 0; y < height; ++y) {
                    for (usize x = 0; x < width; ++x) {
                        T* p = image + y * width + x;
                        const T guess = x > 0 && y > 0 ? predict(p[-1], *(p - width), *(p - width - 1)) : T{0};
                        *p = static_cast<T>(unzigzag(*p) + guess);
                        dst[(y * width + x) * channels] = static_cast<T>(*p << e.shift);
                    }
                }
            }
        }
    } else {
        const usize rows = e.shape[0];
        const usize columns = count / rows;
        for (usize c = 0; c < columns; ++c) {
            T sum = 0;
            for (usize i = 0; i < rows; ++i) {
                T v = planar[c * rows + i];
                if (e.filter == "delta") {
                    sum = static_cast<T>(sum + unzigzag(v));
                    v = sum;
                }
                out[i * columns + c] = static_cast<T>(v << e.shift);
            }
        }
    }
    std::vector<u8> bytes(count * sizeof(T));
    std::memcpy(bytes.data(), out.data(), bytes.size());
    return bytes;
}

} // namespace

Result<PortraitPackage> PortraitPackage::load(const std::filesystem::path& path, PackageKind kind) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return make_error(ErrorCode::NotFound, "Cannot open the portrait package", path.string());
    std::vector<u8> file(static_cast<usize>(in.tellg()));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(file.data()), static_cast<std::streamsize>(file.size()));
    if (!in) return make_error(ErrorCode::IoError, "Cannot read the portrait package", path.string());
    return parse(std::move(file), kind);
}

Result<PortraitPackage> PortraitPackage::parse(std::vector<u8> file, PackageKind kind) {
    const std::string_view magic = kind == PackageKind::Pool ? kPoolMagic : kPersonMagic;
    if (file.size() < 12 || std::memcmp(file.data(), magic.data(), magic.size()) != 0) return bad("signature");
    u32 header_bytes = 0;
    std::memcpy(&header_bytes, file.data() + 8, 4);
    if (header_bytes > file.size() - 12) return bad("header size");
    PackageHeader header;
    const std::string json(reinterpret_cast<const char*>(file.data()) + 12, header_bytes);
    if (auto ec = glz::read_json(header, json); ec) return bad(glz::format_error(ec, json));
    if (header.version != kVersion) return bad("version " + std::to_string(header.version));
    if (header.maps != "exact" && header.maps != "compact") return bad("maps");

    PortraitPackage out;
    out.blob_start_ = 12u + header_bytes;
    const u64 blob_bytes = file.size() - out.blob_start_;
    for (const PackageEntry& e : header.entries) {
        const u32 size = element_bytes(e.type);
        if (size == 0 || e.shape.empty() || e.shift >= 8 * size) return bad(e.name + ": type or shape");
        if (e.filter != "none" && e.filter != "delta" && e.filter != "paeth") return bad(e.name + ": filter");
        if (e.filter == "paeth" && e.shape.size() != 4) return bad(e.name + ": paeth needs layer, row, column, channel");
        u64 total = size;
        for (const u32 n : e.shape) {
            if (n == 0 || total > kMaxDecodedBytes / n) return bad(e.name + ": shape");
            total *= n;
        }
        if (e.offset > blob_bytes || e.bytes > blob_bytes - e.offset) return bad(e.name + ": data range");
    }
    out.header_ = std::move(header);
    out.file_ = std::move(file);
    return out;
}

Result<void> PortraitPackage::attach(const PortraitPackage& pool) {
    if (header_.pool != pool.header_.pool) {
        return make_error(ErrorCode::InvalidArgument, "This person belongs to another pool", header_.pool + " is not " + pool.header_.pool);
    }
    pool_ = &pool;
    return {};
}

const PackageEntry* PortraitPackage::find(std::string_view name) const noexcept {
    const auto it = std::ranges::find(header_.entries, name, &PackageEntry::name);
    return it == header_.entries.end() ? nullptr : &*it;
}

Result<PackageArray> PortraitPackage::read(std::string_view name) const {
    const PackageEntry* it = find(name);
    if (it == nullptr && pool_ != nullptr) return pool_->read(name);
    if (it == nullptr) return make_error(ErrorCode::NotFound, "Portrait package entry missing", std::string(name));
    usize count = 1;
    for (const u32 n : it->shape) count *= n;
    const u32 size = element_bytes(it->type);
    auto raw = vfs::zstd_decompress(std::span(file_).subspan(blob_start_ + it->offset, it->bytes), count * size);
    if (!raw) return std::unexpected(raw.error());
    PackageArray out{.type = it->type, .shape = it->shape};
    out.bytes = size == 1   ? decode<u8>(*it, *raw, count)
                : size == 2 ? decode<u16>(*it, *raw, count)
                            : decode<u32>(*it, *raw, count);
    return out;
}

Result<PersonSettings> read_person_settings(const PortraitPackage& package) {
    PersonSettings out;
    if (!package.has("person_settings")) return out;
    const auto a = package.read("person_settings");
    if (!a) return std::unexpected(a.error());
    if (a->bytes.size() != sizeof(out)) return make_error(ErrorCode::ParseError, "Invalid portrait package", "person_settings: size");
    std::memcpy(&out, a->bytes.data(), sizeof(out));
    return out;
}

} // namespace yr::render::portrait

#include "portrait_shaders.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace yr::render::portrait {
namespace {

// SPIR-V 1.6 opcodes, decorations and storage classes used below.
enum Op : u32 {
    kEntryPoint = 15, kTypeImage = 25, kTypeSampler = 26, kTypePointer = 32, kVariable = 59, kDecorate = 71, kMemberDecorate = 72,
};
enum Decoration : u32 { kNonWritable = 24, kBinding = 33, kDescriptorSet = 34 };
enum StorageClass : u32 { kUniformConstant = 0, kUniform = 2, kStorageBuffer = 12 };

struct Image {
    u32 dim = 0;
    bool arrayed = false;
    bool storage = false;
};
struct Pointer {
    u32 storage = 0;
    u32 target = 0;
};

} // namespace

Result<std::vector<SpirvBinding>> read_spirv_bindings(std::span<const u8> bytecode) {
    std::vector<u32> w(bytecode.size() / 4);
    std::memcpy(w.data(), bytecode.data(), w.size() * 4);
    if (w.size() < 5 || w[0] != 0x07230203u) return make_error(ErrorCode::ParseError, "Not a SPIR-V module.");

    std::unordered_map<u32, u32> sets, bindings;
    std::unordered_map<u32, Image> images;
    std::unordered_map<u32, Pointer> pointers;
    std::unordered_set<u32> samplers, read_only, interface;
    std::vector<std::pair<u32, u32>> variables; // pointer type, id
    for (usize i = 5; i < w.size();) {
        const u32 op = w[i] & 0xffffu;
        const u32 count = w[i] >> 16;
        if (count == 0 || count > w.size() - i) return make_error(ErrorCode::ParseError, "Broken SPIR-V instruction.");
        const std::span<const u32> a(w.data() + i + 1, count - 1);
        i += count;
        switch (op) {
        case kEntryPoint: {
            usize k = 2; // model, id, then the zero-terminated name
            while (k < a.size() && (a[k] >> 24) != 0u) ++k;
            for (++k; k < a.size(); ++k) interface.insert(a[k]);
            break;
        }
        case kTypeImage:
            if (a.size() >= 7) images[a[0]] = {.dim = a[2], .arrayed = a[4] != 0u, .storage = a[6] == 2u};
            break;
        case kTypeSampler:
            if (!a.empty()) samplers.insert(a[0]);
            break;
        case kTypePointer:
            if (a.size() >= 3) pointers[a[0]] = {a[1], a[2]};
            break;
        case kVariable:
            if (a.size() >= 3) variables.emplace_back(a[0], a[1]);
            break;
        case kDecorate:
            if (a.size() >= 3 && a[1] == kBinding) bindings[a[0]] = a[2];
            if (a.size() >= 3 && a[1] == kDescriptorSet) sets[a[0]] = a[2];
            if (a.size() >= 2 && a[1] == kNonWritable) read_only.insert(a[0]);
            break;
        case kMemberDecorate:
            if (a.size() >= 3 && a[2] == kNonWritable) read_only.insert(a[0]);
            break;
        default:
            break;
        }
    }

    std::vector<SpirvBinding> out;
    for (const auto& [type, id] : variables) {
        const auto binding = bindings.find(id);
        const auto pointer = pointers.find(type);
        if (binding == bindings.end() || pointer == pointers.end() || !interface.contains(id)) continue;
        SpirvBinding b{.set = sets[id], .binding = binding->second};
        const auto [storage, target] = pointer->second;
        const auto image = images.find(target);
        if (storage == kUniform) {
            b.kind = rhi::BindingKind::ConstantBuffer;
        } else if (storage == kStorageBuffer) {
            b.kind = read_only.contains(target) || read_only.contains(id) ? rhi::BindingKind::StorageBufferSrv : rhi::BindingKind::StorageBufferUav;
        } else if (storage == kUniformConstant && samplers.contains(target)) {
            b.kind = rhi::BindingKind::Sampler;
        } else if (storage == kUniformConstant && image != images.end()) {
            b.kind = image->second.storage ? rhi::BindingKind::TextureUav : rhi::BindingKind::TextureSrv;
            b.plain_2d = image->second.dim == 1u && !image->second.arrayed;
        } else {
            return make_error(ErrorCode::UnsupportedFeature, "Unsupported SPIR-V descriptor type.");
        }
        out.push_back(b);
    }
    std::ranges::sort(out, {}, [](const SpirvBinding& b) { return std::pair(b.set, b.binding); });
    return out;
}

} // namespace yr::render::portrait

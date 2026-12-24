#pragma once

// Phase G4-b: GPU crash diagnostics, created only when RhiDeviceDesc::gpu_diagnostics (or
// YR_GPU_DIAG) asks for it. Markers around every GPU command, a log of GPU address bindings, and
// the report written when the device is lost.
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/crash/crash.hpp"

#include <VkBootstrap.h>
#include <vulkan/vulkan.h>

#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::rhi {

/// One address of VK_EXT_device_fault.
struct FaultAddress {
    u64 address = 0;
    u64 precision = 1;
    std::string type;
};

class GpuDiag {
public:
    GpuDiag(GpuDiagnostics mode, std::filesystem::path root) : mode_(mode), root_(std::move(root)) {}
    GpuDiag(const GpuDiag&) = delete;
    GpuDiag& operator=(const GpuDiag&) = delete;
    ~GpuDiag(); ///< call before the device is destroyed

    void prepare_instance(vkb::InstanceBuilder& builder);
    void enable_device_extensions(vkb::PhysicalDevice& physical);
    void start(VkInstance instance, VkPhysicalDevice physical, VkDevice device);

    /// Buffers, images: the names address binding events are reported with.
    void note_object(u64 handle, std::string name);
    /// SPIR-V of every shader, so the report can name and save the one that hung.
    [[nodiscard]] u64 note_shader(const ShaderDesc& desc);
    [[nodiscard]] std::string shader_text(u64 hash) const;

    /// What commands with the same kind, pass and pipeline share; built once, so recording a
    /// command allocates nothing.
    struct CommandInfo {
        std::string label;
        std::vector<u64> shaders;
    };
    [[nodiscard]] const CommandInfo* find_info(u64 key) const;
    [[nodiscard]] const CommandInfo* add_info(u64 key, CommandInfo info);
    /// A command being recorded; returns its marker id.
    [[nodiscard]] u32 add_command(const CommandInfo& info, u64 a, u64 b, u64 c);
    void begin_command(VkCommandBuffer cmd, u32 id);
    void end_command(VkCommandBuffer cmd, u32 id);

    /// Writes the bundle after a device loss. `vendor_binary` may be empty.
    void report_lost(std::string_view where, const std::string& fault_text, std::span<const FaultAddress> addresses,
                     std::string vendor_binary, VkQueue queue) noexcept;

    [[nodiscard]] bool vendor_binary_supported() const noexcept { return vendor_binary_; }
    [[nodiscard]] std::filesystem::path last_bundle() const { return last_bundle_; }

private:
    static constexpr u32 kSlots = 8192;
    static constexpr usize kMaxBindings = 16384;

    struct Command {
        u32 id = 0;
        const CommandInfo* info = nullptr;
        u64 args[3]{};
    };
    struct Binding {
        u64 base = 0;
        u64 size = 0;
        u64 handle = 0;
        u32 object_type = 0;
        bool bound = true;
        u64 sequence = 0;
    };
    struct Shader {
        std::string name;
        std::string entry;
        std::vector<u8> spirv;
    };

    static VKAPI_ATTR VkBool32 VKAPI_CALL on_binding(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                     VkDebugUtilsMessageTypeFlagsEXT types,
                                                     const VkDebugUtilsMessengerCallbackDataEXT* data, void* user);
    [[nodiscard]] std::string unfinished_commands(VkQueue queue, std::vector<u64>& shaders) const;
    [[nodiscard]] std::string address_report(std::span<const FaultAddress> addresses) const;

    GpuDiagnostics mode_;
    std::filesystem::path root_;
    std::filesystem::path last_bundle_;
    std::filesystem::path cdl_dir_; ///< this process's layer output (CrashLayer mode)
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkBuffer marker_buffer_ = VK_NULL_HANDLE;
    VkDeviceMemory marker_memory_ = VK_NULL_HANDLE;
    const volatile u32* markers_ = nullptr; ///< kSlots pairs (begun id, finished id)
    PFN_vkCmdWriteBufferMarkerAMD write_marker_ = nullptr;
    PFN_vkCmdSetCheckpointNV set_checkpoint_ = nullptr;
    PFN_vkGetQueueCheckpointDataNV get_checkpoints_ = nullptr;
    PFN_vkCmdBeginDebugUtilsLabelEXT begin_label_ = nullptr;
    PFN_vkCmdEndDebugUtilsLabelEXT end_label_ = nullptr;
    bool binding_report_ = false;
    bool buffer_marker_ = false;
    bool checkpoints_ = false;
    bool coherent_memory_ = false;
    bool vendor_binary_ = false;

    mutable std::mutex mutex_;
    u32 next_id_ = 0;
    std::vector<Command> commands_{kSlots};
    std::deque<Binding> bindings_;
    u64 binding_sequence_ = 0;
    std::unordered_map<u64, std::string> object_names_;
    std::unordered_map<u64, Shader> shaders_;
    std::unordered_map<u64, CommandInfo> infos_; ///< node based: pointers stay valid
    std::unordered_map<const u8*, std::pair<usize, u64>> hashes_; ///< SPIR-V buffer -> (size, hash)
};

} // namespace yr::rhi

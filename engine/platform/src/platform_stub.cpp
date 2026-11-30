#include "yunreal/platform/file_watch.hpp"
#include "yunreal/platform/window.hpp"

namespace yr::platform {

namespace {

class HeadlessStubWindow final : public IWindow {
public:
    explicit HeadlessStubWindow(WindowDesc desc)
        : desc_(std::move(desc)) {
    }

    [[nodiscard]] UVec2 framebuffer_size() const noexcept override {
        return {desc_.width, desc_.height};
    }

    [[nodiscard]] bool is_headless() const noexcept override {
        return desc_.headless;
    }

    [[nodiscard]] bool should_close() const noexcept override {
        return should_close_;
    }

    void poll_events(std::vector<Event>& out_events) override {
        out_events.clear();
    }

    [[nodiscard]] void* native_handle() const noexcept override {
        return nullptr;
    }

    [[nodiscard]] std::vector<std::string> required_vulkan_extensions() const override {
        return {};
    }

    [[nodiscard]] Result<u64> create_vulkan_surface(void* /*vk_instance*/) const override {
        return make_error(ErrorCode::InvalidArgument,
                          "Headless window cannot create a Vulkan presentation surface.");
    }

private:
    WindowDesc desc_;
    bool should_close_ = false;
};

} // namespace

Result<std::unique_ptr<IWindow>> create_window(const WindowDesc& desc) {
    if (desc.headless) {
        return std::make_unique<HeadlessStubWindow>(desc);
    }
    return make_error(ErrorCode::NotImplemented,
                      "Windowed SDL3 platform backend is scheduled for Phase 1.");
}

void FileWatcher::watch(const std::string& path) {
    tracked_mtimes_ns_[path] = 0;
}

void FileWatcher::unwatch(const std::string& path) {
    tracked_mtimes_ns_.erase(path);
}

std::vector<std::string> FileWatcher::poll_changes() {
    return {};
}

} // namespace yr::platform

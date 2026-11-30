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

} // namespace yr::platform

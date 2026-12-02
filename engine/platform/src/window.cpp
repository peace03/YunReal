#include "yunreal/platform/window.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace yr::platform {

namespace {

[[nodiscard]] bool env_flag_enabled(const char* name) {
    const char* v = SDL_getenv(name);
    return v != nullptr && v[0] != '\0' && v[0] != '0';
}

[[nodiscard]] std::string lower_key_name(SDL_Keycode key) {
    std::string name = SDL_GetKeyName(key);
    for (char& c : name) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return name;
}

}  // namespace

std::string injected_key_name(i32 vk) {
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk - 'A' + 'a'));
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
    switch (vk) {
    case 0x25: return "left";
    case 0x26: return "up";
    case 0x27: return "right";
    case 0x28: return "down";
    case 0x20: return "space";
    case 0x1B: return "escape";
    case 0x0D: return "return";
    case 0x09: return "tab";
    case 0x08: return "backspace";
    case 0x10: return "shift";
    case 0x11: return "ctrl";
    default: return {};
    }
}

namespace {

class HeadlessWindow final : public IWindow {
public:
    explicit HeadlessWindow(WindowDesc desc)
        : desc_(std::move(desc)) {
    }

    [[nodiscard]] UVec2 framebuffer_size() const noexcept override {
        return {desc_.width, desc_.height};
    }

    [[nodiscard]] bool is_headless() const noexcept override {
        return true;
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

struct SdlVideoGuard {
    bool active = false;

    SdlVideoGuard() = default;
    explicit SdlVideoGuard(bool initialized) noexcept : active(initialized) {}

    ~SdlVideoGuard() {
        if (active) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            active = false;
        }
    }

    SdlVideoGuard(const SdlVideoGuard&) = delete;
    SdlVideoGuard& operator=(const SdlVideoGuard&) = delete;

    SdlVideoGuard(SdlVideoGuard&& other) noexcept
        : active(std::exchange(other.active, false)) {}

    SdlVideoGuard& operator=(SdlVideoGuard&& other) noexcept {
        if (this != &other) {
            if (active) {
                SDL_QuitSubSystem(SDL_INIT_VIDEO);
            }
            active = std::exchange(other.active, false);
        }
        return *this;
    }
};

class Sdl3Window final : public IWindow {
public:
    explicit Sdl3Window(SDL_Window* window, WindowDesc desc, SdlVideoGuard video_guard)
        : video_guard_(std::move(video_guard)),
          window_(window),
          desc_(std::move(desc)) {
    }

    ~Sdl3Window() override {
        if (window_) {
            SDL_DestroyWindow(window_);
            window_ = nullptr;
        }
    }

    Sdl3Window(const Sdl3Window&) = delete;
    Sdl3Window& operator=(const Sdl3Window&) = delete;
    Sdl3Window(Sdl3Window&&) = delete;
    Sdl3Window& operator=(Sdl3Window&&) = delete;

    [[nodiscard]] UVec2 framebuffer_size() const noexcept override {
        if (!window_) {
            return {desc_.width, desc_.height};
        }
        int w = 0;
        int h = 0;
        if (!SDL_GetWindowSizeInPixels(window_, &w, &h)) {
            return {desc_.width, desc_.height};
        }
        return {static_cast<u32>(std::max(0, w)), static_cast<u32>(std::max(0, h))};
    }

    [[nodiscard]] bool is_headless() const noexcept override {
        return false;
    }

    [[nodiscard]] bool should_close() const noexcept override {
        return should_close_;
    }

    void poll_events(std::vector<Event>& out_events) override {
        out_events.clear();
        const SDL_WindowID my_window_id = window_ ? SDL_GetWindowID(window_) : 0;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_EVENT_QUIT:
                should_close_ = true;
                out_events.push_back(Event{.type = EventType::Quit});
                break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                if (ev.window.windowID == my_window_id) {
                    should_close_ = true;
                    out_events.push_back(Event{.type = EventType::Quit});
                }
                break;
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                if (ev.window.windowID == my_window_id) {
                    out_events.push_back(Event{
                        .type = EventType::Resize,
                        .width = static_cast<u32>(std::max(0, ev.window.data1)),
                        .height = static_cast<u32>(std::max(0, ev.window.data2)),
                    });
                }
                break;
            case SDL_EVENT_KEY_DOWN:
                if (ev.key.windowID == 0 || ev.key.windowID == my_window_id) {
                    out_events.push_back(Event{
                        .type = EventType::KeyDown,
                        .key_code = static_cast<i32>(ev.key.key),
                        .key_name = lower_key_name(ev.key.key),
                    });
                }
                break;
            case SDL_EVENT_KEY_UP:
                if (ev.key.windowID == 0 || ev.key.windowID == my_window_id) {
                    out_events.push_back(Event{
                        .type = EventType::KeyUp,
                        .key_code = static_cast<i32>(ev.key.key),
                        .key_name = lower_key_name(ev.key.key),
                    });
                }
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (ev.motion.windowID == 0 || ev.motion.windowID == my_window_id) {
                    out_events.push_back(Event{
                        .type = EventType::MouseMove,
                        .mouse_x = ev.motion.x,
                        .mouse_y = ev.motion.y,
                    });
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (ev.button.windowID == 0 || ev.button.windowID == my_window_id) {
                    out_events.push_back(Event{
                        .type = EventType::MouseButtonDown,
                        .key_code = static_cast<i32>(ev.button.button),
                        .mouse_x = ev.button.x,
                        .mouse_y = ev.button.y,
                    });
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (ev.button.windowID == 0 || ev.button.windowID == my_window_id) {
                    out_events.push_back(Event{
                        .type = EventType::MouseButtonUp,
                        .key_code = static_cast<i32>(ev.button.button),
                        .mouse_x = ev.button.x,
                        .mouse_y = ev.button.y,
                    });
                }
                break;
            default:
                break;
            }
        }
    }

    void poll_injected_input(InjectedInput& out) override {
        out.keys = std::move(injected_keys_);
        injected_keys_.clear();
        out.mouse_samples = std::move(injected_mouse_);
        injected_mouse_.clear();
        out.text = std::move(injected_text_);
        injected_text_.clear();
        out.mouse_active =
            injected_mouse_ticks_ != 0 && SDL_GetTicks() - injected_mouse_ticks_ < 1500u;
    }

    [[nodiscard]] void* native_handle() const noexcept override {
        return window_;
    }

    /// Enables the PostMessage input channel. Messages are consumed here (SDL never sees them),
    /// so nothing touches the real cursor, keyboard state or window focus.
    void enable_injected_input() {
#ifdef _WIN32
        SDL_SetWindowsMessageHook(
            [](void* userdata, MSG* msg) -> bool {
                auto* self = static_cast<Sdl3Window*>(userdata);
                if (msg->message == kInjectedTextMessage) {
                    const auto cp = static_cast<char32_t>(msg->wParam);
                    // Reject NUL, surrogates and out-of-range values from a misbehaving sender.
                    if (cp != 0 && cp <= 0x10FFFFu && (cp < 0xD800u || cp > 0xDFFFu)) {
                        self->injected_text_.push_back(cp);
                    }
                    return false;
                }
                if (msg->message != kInjectedMouseMessage && msg->message != kInjectedKeyMessage) {
                    return true; // not ours: let SDL process it
                }
                if (msg->message == kInjectedMouseMessage) {
                    self->injected_mouse_.push_back(InjectedMouseSample{
                        .x = static_cast<f32>(static_cast<i16>(msg->lParam & 0xFFFF)),
                        .y = static_cast<f32>(static_cast<i16>((msg->lParam >> 16) & 0xFFFF)),
                        .buttons = static_cast<u32>(msg->wParam)});
                    self->injected_mouse_ticks_ = SDL_GetTicks() | 1u; // never 0 = "no message yet"
                } else {
                    self->injected_keys_.push_back(
                        InjectedKey{.vk = static_cast<i32>(msg->wParam), .down = msg->lParam != 0});
                }
                return false;
            },
            this);
#endif
    }

    [[nodiscard]] std::vector<std::string> required_vulkan_extensions() const override {
        Uint32 count = 0;
        const char* const* exts = SDL_Vulkan_GetInstanceExtensions(&count);
        std::vector<std::string> result;
        if (exts && count > 0) {
            result.reserve(count);
            for (Uint32 i = 0; i < count; ++i) {
                result.emplace_back(exts[i]);
            }
        }
        return result;
    }

    [[nodiscard]] Result<u64> create_vulkan_surface(void* vk_instance) const override {
        if (!window_) {
            return make_error(ErrorCode::IoError, "Window handle is null.");
        }
        VkSurfaceKHR surface = nullptr;
        const bool success = SDL_Vulkan_CreateSurface(
            window_,
            static_cast<VkInstance>(vk_instance),
            nullptr,
            &surface);
        if (!success || surface == nullptr) {
            return make_error(ErrorCode::IoError, SDL_GetError());
        }
        return static_cast<u64>(reinterpret_cast<uintptr_t>(surface));
    }

private:
    // Declared before window_ so video_guard_ outlives SDL_DestroyWindow in ~Sdl3Window.
    SdlVideoGuard video_guard_;
    SDL_Window* window_ = nullptr;
    WindowDesc desc_;
    bool should_close_ = false;
    std::vector<InjectedKey> injected_keys_;
    std::vector<InjectedMouseSample> injected_mouse_;
    std::u32string injected_text_;
    u64 injected_mouse_ticks_ = 0;
};

} // namespace

Result<std::unique_ptr<IWindow>> create_window(const WindowDesc& desc) {
    if (desc.headless) {
        return std::make_unique<HeadlessWindow>(desc);
    }

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        return make_error(ErrorCode::IoError, SDL_GetError());
    }
    SdlVideoGuard video_guard(true);

    SDL_WindowFlags flags = SDL_WINDOW_VULKAN;
    if (desc.resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    if (desc.hidpi) {
        flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
    }

    SDL_Window* window = SDL_CreateWindow(
        desc.title.c_str(),
        static_cast<int>(desc.width),
        static_cast<int>(desc.height),
        flags);
    if (!window) {
        const std::string err = SDL_GetError();
        return make_error(ErrorCode::IoError, err);
    }

    auto sdl_window = std::make_unique<Sdl3Window>(window, desc, std::move(video_guard));
    if (desc.accept_injected_input || env_flag_enabled("YR_BG_INPUT")) {
        sdl_window->enable_injected_input();
    }
    return sdl_window;
}

} // namespace yr::platform

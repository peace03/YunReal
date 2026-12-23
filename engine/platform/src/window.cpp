#include "yunreal/platform/window.hpp"

#include "gamepad_internal.hpp"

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

void precise_sleep(u64 ns) {
    if (ns > 0u) {
        SDL_DelayPrecise(ns);
    }
}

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

bool InjectedInputBuffer::push_message(u32 message, u64 wparam, i64 lparam, u64 now_ms) {
    InjectedEvent ev;
    if (message == kInjectedTextMessage) {
        const auto cp = static_cast<char32_t>(wparam);
        // Reject NUL, surrogates and out-of-range values from a misbehaving sender.
        if (cp != 0 && cp <= 0x10FFFFu && (cp < 0xD800u || cp > 0xDFFFu)) {
            ev.kind = InjectedEvent::Kind::Text;
            ev.codepoint = cp;
            events_.push_back(ev);
        }
        return true;
    }
    if (message == kInjectedMouseMessage) {
        last_.x = static_cast<f32>(static_cast<i16>(lparam & 0xFFFF));
        last_.y = static_cast<f32>(static_cast<i16>((lparam >> 16) & 0xFFFF));
        last_.buttons = static_cast<u32>(wparam);
        last_.wheel_x = last_.wheel_y = 0.0f;
        ev.mouse = last_;
    } else if (message == kInjectedWheelMessage) {
        ev.mouse = last_;
        const f32 notches = static_cast<f32>(static_cast<i16>(wparam & 0xFFFF)) / 120.0f;
        (lparam & 1 ? ev.mouse.wheel_x : ev.mouse.wheel_y) = notches;
    } else if (message == kInjectedKeyMessage) {
        const i32 vk = static_cast<i32>(wparam);
        const bool down = lparam != 0;
        u32 bit = 0;
        if (vk == 0x10 || vk == 0xA0 || vk == 0xA1) bit = kInjectedModShift;
        if (vk == 0x11 || vk == 0xA2 || vk == 0xA3) bit = kInjectedModCtrl;
        if (vk == 0x12 || vk == 0xA4 || vk == 0xA5) bit = kInjectedModAlt;
        modifiers_ = down ? (modifiers_ | bit) : (modifiers_ & ~bit);
        ev.kind = InjectedEvent::Kind::Key;
        ev.key = InjectedKey{.vk = vk, .down = down};
        events_.push_back(ev);
        return true;
    } else {
        return false;
    }
    events_.push_back(ev);
    mouse_ticks_ = now_ms;
    mouse_seen_ = true;
    return true;
}

void InjectedInputBuffer::poll(InjectedInput& out, u64 now_ms) {
    out = {};
    out.events = std::move(events_);
    events_.clear();
    for (const InjectedEvent& ev : out.events) { // per-kind views of the same ordered stream
        if (ev.kind == InjectedEvent::Kind::Mouse) out.mouse_samples.push_back(ev.mouse);
        if (ev.kind == InjectedEvent::Kind::Key) out.keys.push_back(ev.key);
        if (ev.kind == InjectedEvent::Kind::Text) out.text.push_back(ev.codepoint);
    }
    // Not "now - ticks": the hook can run on a later millisecond than the poll's clock read, and the
    // unsigned wrap would report an active gesture as ended (it released held buttons mid-drag).
    out.mouse_active = mouse_seen_ && (now_ms < mouse_ticks_ || now_ms - mouse_ticks_ < 1500u);
    out.modifiers = modifiers_;
}

void InjectedReplayer::push(InjectedInput input) {
    if (input.events.empty()) { // hand-built input: mouse, then keys, then text
        for (const auto& s : input.mouse_samples) {
            input.events.push_back({.kind = InjectedEvent::Kind::Mouse, .mouse = s});
        }
        for (const auto& k : input.keys) {
            input.events.push_back({.kind = InjectedEvent::Kind::Key, .key = k});
        }
        for (const char32_t cp : input.text) {
            input.events.push_back({.kind = InjectedEvent::Kind::Text, .codepoint = cp});
        }
    }
    for (const InjectedEvent& ev : input.events) {
        if (ev.kind == InjectedEvent::Kind::Mouse) ++pending_mouse_;
        queue_.push_back(ev);
    }
    active_ = input.mouse_active;
}

void InjectedReplayer::step(std::vector<InjectedEvent>& out) {
    out.clear();
    stepped_mouse_ = false;
    while (!queue_.empty()) {
        const InjectedEvent ev = queue_.front();
        queue_.pop_front();
        out.push_back(ev);
        if (ev.kind == InjectedEvent::Kind::Mouse) {
            --pending_mouse_;
            stepped_mouse_ = true;
            current_ = ev.mouse;
            current_.wheel_x = current_.wheel_y = 0.0f;
            break; // at most one mouse state change per frame
        }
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
            set_relative_mouse_mode(false); // never leave the cursor captured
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
        // Minimized: SDL's Windows backend keeps reporting the last size (empty client rect), but
        // nothing is drawable. 0x0 tells every caller (RHI swapchain, player, editor) to skip frames.
        if ((SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0u) {
            return {0u, 0u};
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
                set_relative_mouse_mode(false);
                out_events.push_back(Event{.type = EventType::Quit});
                break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                if (ev.window.windowID == my_window_id) {
                    should_close_ = true;
                    set_relative_mouse_mode(false);
                    out_events.push_back(Event{.type = EventType::Quit});
                }
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                if (ev.window.windowID == my_window_id) {
                    set_relative_mouse_mode(false); // alt-tab must hand the cursor back
                    out_events.push_back(Event{.type = EventType::FocusLost});
                }
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                if (ev.window.windowID == my_window_id) {
                    out_events.push_back(Event{.type = EventType::FocusGained});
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
                        .mouse_dx = ev.motion.xrel,
                        .mouse_dy = ev.motion.yrel,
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
            case SDL_EVENT_MOUSE_WHEEL:
                if (ev.wheel.windowID == 0 || ev.wheel.windowID == my_window_id) {
                    out_events.push_back(Event{
                        .type = EventType::MouseWheel,
                        .mouse_x = ev.wheel.mouse_x,
                        .mouse_y = ev.wheel.mouse_y,
                        .wheel_x = ev.wheel.x,
                        .wheel_y = ev.wheel.y,
                    });
                }
                break;
            default:
                (void)gamepads_.translate(ev, out_events);
                break;
            }
        }
    }

    void rumble(f32 low_freq, f32 high_freq, u32 duration_ms) override {
        gamepads_.rumble(low_freq, high_freq, duration_ms);
    }

    void set_window_mode(WindowMode mode) override {
        if (window_ == nullptr || mode == mode_) {
            return;
        }
        if (mode == WindowMode::Windowed) {
            (void)SDL_SetWindowFullscreen(window_, false);
            (void)SDL_SetWindowSize(window_, static_cast<int>(windowed_w_), static_cast<int>(windowed_h_));
        } else {
            if (mode_ == WindowMode::Windowed) {
                int w = 0;
                int h = 0;
                if (SDL_GetWindowSize(window_, &w, &h) && w > 0 && h > 0) {
                    windowed_w_ = static_cast<u32>(w);
                    windowed_h_ = static_cast<u32>(h);
                }
            }
            // nullptr = borderless desktop fullscreen; a display mode = exclusive fullscreen.
            SDL_DisplayMode closest{};
            const SDL_DisplayMode* exclusive = nullptr;
            if (mode == WindowMode::Fullscreen) {
                const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window_));
                if (desktop != nullptr &&
                    SDL_GetClosestFullscreenDisplayMode(desktop->displayID, desktop->w, desktop->h,
                                                        desktop->refresh_rate, true, &closest)) {
                    exclusive = &closest;
                }
            }
            (void)SDL_SetWindowFullscreenMode(window_, exclusive);
            (void)SDL_SetWindowFullscreen(window_, true);
        }
        (void)SDL_SyncWindow(window_);
        mode_ = mode;
    }

    [[nodiscard]] WindowMode window_mode() const noexcept override {
        return mode_;
    }

    void set_size(u32 width, u32 height) override {
        if (window_ == nullptr || width == 0u || height == 0u) {
            return;
        }
        windowed_w_ = width;
        windowed_h_ = height;
        if (mode_ == WindowMode::Windowed) {
            (void)SDL_SetWindowSize(window_, static_cast<int>(width), static_cast<int>(height));
            (void)SDL_SyncWindow(window_);
        }
    }

    void set_relative_mouse_mode(bool enabled) override {
        if (window_ != nullptr && (!enabled || !should_close_)) {
            (void)SDL_SetWindowRelativeMouseMode(window_, enabled);
        }
    }

    [[nodiscard]] bool relative_mouse_mode() const noexcept override {
        return window_ != nullptr && SDL_GetWindowRelativeMouseMode(window_);
    }

    void poll_injected_input(InjectedInput& out) override {
        injected_.poll(out, SDL_GetTicks());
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
                // Not ours: let SDL process it. Ours: consumed, SDL never sees it.
                return !self->injected_.push_message(static_cast<u32>(msg->message), msg->wParam,
                                                     static_cast<i64>(msg->lParam), SDL_GetTicks());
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
    WindowMode mode_ = WindowMode::Windowed;
    u32 windowed_w_ = desc_.width; // restored when leaving fullscreen
    u32 windowed_h_ = desc_.height;
    InjectedInputBuffer injected_;
    detail::SdlGamepads gamepads_; // SDL_INIT_GAMEPAD; failure only logs a warning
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

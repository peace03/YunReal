#include "yunreal/platform/input_actions.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace yr::platform {

namespace {

constexpr std::array<std::string_view, static_cast<int>(GamepadButton::Count)> kButtonNames{
    "a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick",
    "leftshoulder", "rightshoulder", "dpup", "dpdown", "dpleft", "dpright"};
constexpr std::array<std::string_view, static_cast<int>(GamepadAxis::Count)> kAxisNames{
    "leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger"};
/// Analog sources that also act as buttons (with hysteresis).
constexpr std::array<std::string_view, 10> kAnalogButtons{
    "pad:lefttrigger", "pad:righttrigger", "pad:leftx+", "pad:leftx-", "pad:lefty+",
    "pad:lefty-", "pad:rightx+", "pad:rightx-", "pad:righty+", "pad:righty-"};

/// Splits a binding into (sign, source): "-key:a>y" -> (-1, "key:a"). The swizzle suffix is dropped.
[[nodiscard]] std::pair<f32, std::string_view> split_sign(std::string_view binding) {
    if (binding.ends_with(">y")) binding.remove_suffix(2);
    if (binding.starts_with('-')) return {-1.0f, binding.substr(1)};
    return {1.0f, binding};
}

/// Calls f for each '&'-separated part of a chord; true when all return true.
template <class F> [[nodiscard]] bool all_parts(std::string_view source, F&& f) {
    for (usize at = 0;;) {
        const usize amp = source.find('&', at);
        if (!f(source.substr(at, amp == std::string_view::npos ? amp : amp - at))) return false;
        if (amp == std::string_view::npos) return true;
        at = amp + 1;
    }
}

/// "key:shift" matches raw "key:left shift" / "key:right shift" (same for ctrl, alt, ...).
[[nodiscard]] bool matches(std::string_view binding, std::string_view raw) {
    if (binding == raw) return true;
    if (!binding.starts_with("key:") || !raw.starts_with("key:")) return false;
    const std::string_view name = binding.substr(4);
    const std::string_view r = raw.substr(4);
    return (r.starts_with("left ") && r.substr(5) == name) || (r.starts_with("right ") && r.substr(6) == name);
}

[[nodiscard]] bool is_y_source(std::string_view src) {
    return src == "mouse:y" || src.starts_with("pad:lefty") || src.starts_with("pad:righty");
}

[[nodiscard]] std::string mouse_button_name(i32 button) {
    switch (button) {
    case 1: return "mouse:left";
    case 2: return "mouse:middle";
    case 3: return "mouse:right";
    default: return "mouse:button" + std::to_string(button);
    }
}

/// Value of a pad analog source on one pad; nullopt if `src` is not an analog source.
[[nodiscard]] std::optional<f32> pad_analog(const f32* axes, std::string_view src, const InputSettings& s) {
    if (!src.starts_with("pad:")) return std::nullopt;
    std::string_view name = src.substr(4);
    f32 half = 0.0f;
    if (name.ends_with('+') || name.ends_with('-')) {
        half = name.back() == '+' ? 1.0f : -1.0f;
        name.remove_suffix(1);
    }
    const auto it = std::ranges::find(kAxisNames, name);
    if (it == kAxisNames.end()) return std::nullopt;
    const int axis = static_cast<int>(it - kAxisNames.begin());
    f32 v = 0.0f;
    if (axis >= static_cast<int>(GamepadAxis::LeftTrigger)) {
        v = apply_trigger_deadzone(axes[axis], s);
    } else {
        const int base = axis & ~1; // x of the stick pair
        const Vec2 d = apply_stick_deadzone({axes[base], axes[base + 1]}, s);
        v = (axis & 1) ? d.y : d.x;
    }
    return half == 0.0f ? v : std::max(0.0f, v * half);
}

} // namespace

f32 normalize_gamepad_axis(i16 raw) noexcept {
    return std::clamp(static_cast<f32>(raw) / 32767.0f, -1.0f, 1.0f);
}

Vec2 apply_stick_deadzone(Vec2 raw, const InputSettings& s) noexcept {
    const f32 mag = std::sqrt(raw.x * raw.x + raw.y * raw.y);
    if (mag <= s.stick_inner_deadzone) return {0.0f, 0.0f};
    const f32 range = std::max(s.stick_outer_deadzone - s.stick_inner_deadzone, 1e-4f);
    const f32 t = std::pow(std::clamp((mag - s.stick_inner_deadzone) / range, 0.0f, 1.0f), s.stick_curve);
    return raw * (t / mag);
}

f32 apply_trigger_deadzone(f32 raw, const InputSettings& s) noexcept {
    if (raw <= s.trigger_deadzone) return 0.0f;
    return std::clamp((raw - s.trigger_deadzone) / (1.0f - s.trigger_deadzone), 0.0f, 1.0f);
}

void InputActionSystem::define(std::string_view context, std::vector<ActionDef> actions) {
    contexts_.insert_or_assign(std::string(context), std::move(actions));
    if (context_.empty()) context_ = context;
}

void InputActionSystem::suppress_held() {
    pressed_.clear();
    latched_.clear();
    triggers_.clear();
    mouse_dx_ = mouse_dy_ = 0.0f; // motion made in a menu must not turn the camera behind it
    for (const auto& k : keys_held_) suppressed_.insert(k);
    for (const auto& [id, pad] : pads_) suppressed_.insert(pad.held.begin(), pad.held.end());
}

void InputActionSystem::set_context(std::string_view context) {
    if (context_ == context) return;
    context_ = context;
    suppress_held();
}

void InputActionSystem::push_context(std::string_view context, i32 priority, bool block_lower) {
    std::erase_if(layers_, [&](const ContextLayer& l) { return l.context == context; });
    const auto at = std::ranges::find_if(layers_, [&](const ContextLayer& l) { return l.priority <= priority; });
    layers_.insert(at, ContextLayer{std::string(context), priority, block_lower});
    suppress_held();
}

void InputActionSystem::pop_context(std::string_view context) {
    if (std::erase_if(layers_, [&](const ContextLayer& l) { return l.context == context; }) > 0) suppress_held();
}

void InputActionSystem::restore_contexts(std::string_view base, std::vector<ContextLayer> layers) {
    if (context_ == base && layers_ == layers) return;
    context_ = base;
    layers_ = std::move(layers);
    suppress_held();
}

std::vector<std::string> InputActionSystem::context_stack() const {
    std::vector<std::string> out;
    for (const ContextLayer& l : layers_) out.push_back(l.context);
    out.push_back(context_);
    return out;
}

InputActionSystem::Found InputActionSystem::find(std::string_view name) const {
    for (usize i = 0; i <= layers_.size(); ++i) {
        const std::string& context = i < layers_.size() ? layers_[i].context : context_;
        if (const auto ctx = contexts_.find(context); ctx != contexts_.end()) {
            const auto it = std::ranges::find(ctx->second, name, &ActionDef::name);
            if (it != ctx->second.end()) return {&ctx->first, &*it, i};
        }
        if (i < layers_.size() && layers_[i].block_lower) break;
    }
    return {};
}

bool InputActionSystem::masked(std::string_view source, usize layer) const {
    for (usize i = 0; i < layer && i < layers_.size(); ++i) {
        const auto ctx = contexts_.find(layers_[i].context);
        if (ctx == contexts_.end()) continue;
        for (const ActionDef& def : ctx->second) {
            for (const std::string& b : effective(ctx->first, def)) {
                if (split_sign(b).second == source) return true;
            }
        }
    }
    return false;
}

bool InputActionSystem::binding_held(std::string_view binding, usize layer) const {
    const std::string_view src = split_sign(binding).second;
    return !masked(src, layer) && all_parts(src, [&](std::string_view part) { return held(part); });
}

bool InputActionSystem::binding_pressed(std::string_view binding, usize layer) const {
    const std::string_view src = split_sign(binding).second;
    if (masked(src, layer)) return false;
    bool edge = false;
    const bool complete = all_parts(src, [&](std::string_view part) {
        const bool now = std::ranges::any_of(pressed_, [&](const std::string& raw) { return matches(part, raw); });
        edge = edge || now;
        return now || held(part);
    });
    return edge && complete;
}

f32 InputActionSystem::binding_analog(std::string_view binding, usize layer) const {
    const std::string_view src = split_sign(binding).second;
    if (masked(src, layer)) return 0.0f;
    if (src.find('&') != std::string_view::npos) return binding_held(binding, layer) ? 1.0f : 0.0f;
    return analog(src);
}

const std::vector<std::string>& InputActionSystem::effective(std::string_view context, const ActionDef& def) const {
    if (const auto o = overrides_.find(context); o != overrides_.end()) {
        if (const auto b = o->second.find(def.name); b != o->second.end()) return b->second;
    }
    return def.bindings;
}

bool InputActionSystem::held(std::string_view source) const {
    // Held and not suppressed by a context switch / rebind capture.
    const auto live = [&](const std::string& raw) { return matches(source, raw) && !suppressed_.contains(raw); };
    if (std::ranges::any_of(keys_held_, live)) return true;
    return std::ranges::any_of(pads_, [&](const auto& p) { return std::ranges::any_of(p.second.held, live); });
}

f32 InputActionSystem::analog(std::string_view source) const {
    if (source.starts_with("pad:")) { // sticks/triggers read the active pad only
        static constexpr f32 kZero[static_cast<int>(GamepadAxis::Count)]{};
        const auto pad = active_pad_ ? pads_.find(*active_pad_) : pads_.end();
        const f32* axes = pad != pads_.end() ? pad->second.axes : kZero;
        if (const auto v = pad_analog(axes, source, settings)) return *v;
    }
    return held(source) ? 1.0f : 0.0f;
}

void InputActionSystem::source_down(const std::string& source) {
    if (rebind_) {
        suppressed_.insert(source); // the captured press must not trigger anything
        apply_rebind(source);
        return;
    }
    pressed_.insert(source);
    flip_toggles(source);
}

bool InputActionSystem::is_toggle(std::string_view name) const {
    return std::ranges::find(settings.toggle_actions, name) != settings.toggle_actions.end();
}

void InputActionSystem::flip_toggles(const std::string& source) {
    const auto ctx = contexts_.find(context_);
    if (ctx == contexts_.end() || settings.toggle_actions.empty()) return;
    for (const ActionDef& def : ctx->second) {
        if (def.kind != ActionKind::Button || !is_toggle(def.name)) continue;
        bool hit = false;
        bool other_held = false;
        for (const std::string& b : effective(context_, def)) {
            const std::string_view src = split_sign(b).second;
            if (matches(src, source)) {
                hit = true;
                // Another raw key of the same binding ("key:shift" = left or right shift) held?
                other_held = other_held || std::ranges::any_of(keys_held_, [&](const std::string& raw) {
                                 return raw != source && matches(src, raw) && !suppressed_.contains(raw);
                             });
            } else {
                other_held = other_held || held(src);
            }
        }
        if (!hit || other_held) continue;
        if (!latched_.erase(def.name)) latched_.insert(def.name);
    }
}

void InputActionSystem::set_toggle_actions(std::vector<std::string> names) {
    std::erase_if(latched_, [&](const std::string& n) { return std::ranges::find(names, n) == names.end(); });
    settings.toggle_actions = std::move(names);
}

void InputActionSystem::source_up(const std::string& source) {
    const bool still_held = keys_held_.contains(source) ||
                            std::ranges::any_of(pads_, [&](const auto& p) { return p.second.held.contains(source); });
    if (!still_held) suppressed_.erase(source);
}

void InputActionSystem::update_pad_analog(Pad& pad) {
    for (const std::string_view sv : kAnalogButtons) {
        const std::string src(sv);
        const f32 v = *pad_analog(pad.axes, src, settings);
        const bool was = pad.held.contains(src);
        const bool now = was ? v >= settings.button_release_threshold : v >= settings.button_press_threshold;
        if (now == was) continue;
        const bool any_before = held(src);
        if (now) {
            pad.held.insert(src);
            if (!any_before) source_down(src);
        } else {
            pad.held.erase(src);
            source_up(src);
        }
    }
}

void InputActionSystem::handle_event(const Event& ev) {
    switch (ev.type) {
    case EventType::KeyDown:
    case EventType::MouseButtonDown: {
        last_device_ = InputDevice::KeyboardMouse;
        const std::string raw = ev.type == EventType::KeyDown ? "key:" + ev.key_name : mouse_button_name(ev.key_code);
        if (ev.type == EventType::KeyDown && ev.key_name.empty()) return;
        if (keys_held_.insert(raw).second) source_down(raw); // ignore key repeat
        break;
    }
    case EventType::KeyUp:
    case EventType::MouseButtonUp: {
        const std::string raw = ev.type == EventType::KeyUp ? "key:" + ev.key_name : mouse_button_name(ev.key_code);
        if (keys_held_.erase(raw) > 0) source_up(raw);
        break;
    }
    case EventType::MouseWheel:
        last_device_ = InputDevice::KeyboardMouse;
        break;
    case EventType::MouseMove:
        mouse_dx_ += ev.mouse_dx;
        mouse_dy_ += ev.mouse_dy;
        if (ev.mouse_dx * ev.mouse_dx + ev.mouse_dy * ev.mouse_dy >= 4.0f) last_device_ = InputDevice::KeyboardMouse;
        break;
    case EventType::GamepadConnected:
        pads_.try_emplace(ev.gamepad_id);
        break;
    case EventType::FocusLost:
        latched_.clear(); // a latched sprint/crouch must not survive alt-tab
        break;
    case EventType::GamepadDisconnected: {
        const auto it = pads_.find(ev.gamepad_id);
        if (it == pads_.end()) break;
        // Drop the whole pad (buttons, raw axes, analog-derived buttons) and any edge it produced.
        const std::set<std::string> released = std::move(it->second.held);
        pads_.erase(it);
        for (const auto& raw : released) {
            source_up(raw);
            if (!held(raw)) pressed_.erase(raw);
        }
        if (active_pad_ == ev.gamepad_id) {
            active_pad_.reset();
            last_device_ = InputDevice::KeyboardMouse;
        }
        latched_.clear();
        break;
    }
    case EventType::GamepadButtonDown:
    case EventType::GamepadButtonUp: {
        // Unknown pad = never connected or already removed (late event): ignore, never resurrect.
        const auto it = pads_.find(ev.gamepad_id);
        if (it == pads_.end() || ev.gamepad_button >= kButtonNames.size()) break;
        Pad& pad = it->second;
        const std::string raw = "pad:" + std::string(kButtonNames[ev.gamepad_button]);
        if (ev.type == EventType::GamepadButtonDown) {
            active_pad_ = ev.gamepad_id;
            last_device_ = InputDevice::Gamepad;
            const bool any_before = held(raw);
            if (pad.held.insert(raw).second && !any_before) source_down(raw);
        } else if (pad.held.erase(raw) > 0) {
            source_up(raw);
        }
        break;
    }
    case EventType::GamepadAxis: {
        const auto it = pads_.find(ev.gamepad_id);
        if (it == pads_.end() || ev.gamepad_axis >= kAxisNames.size()) break;
        Pad& pad = it->second;
        pad.axes[ev.gamepad_axis] = ev.gamepad_value;
        // Only input outside the deadzone counts as "using the pad" (stick drift is ignored).
        const std::string src = "pad:" + std::string(kAxisNames[ev.gamepad_axis]);
        if (*pad_analog(pad.axes, src, settings) != 0.0f) {
            active_pad_ = ev.gamepad_id;
            last_device_ = InputDevice::Gamepad;
        }
        update_pad_analog(pad);
        break;
    }
    default:
        break;
    }
}

f32 InputActionSystem::hold_progress(std::string_view name) const {
    const Found f = find(name);
    if (f.def == nullptr || f.def->kind != ActionKind::Button || f.def->trigger != Trigger::Hold) return 0.0f;
    const auto it = triggers_.find(*f.context + "/" + f.def->name);
    if (it == triggers_.end()) return 0.0f;
    if (it->second.held_fired) return 1.0f;
    const f32 limit = f.def->trigger_s > 0.0f ? f.def->trigger_s : 0.5f;
    return std::clamp(it->second.held_s / limit, 0.0f, 1.0f);
}

void InputActionSystem::advance_triggers() {
    const f32 dt = settings.step_dt;
    const auto visit = [&](const std::string& context, usize layer) {
        const auto ctx = contexts_.find(context);
        if (ctx == contexts_.end()) return;
        for (const ActionDef& def : ctx->second) {
            if (def.kind != ActionKind::Button || def.trigger == Trigger::Down) continue;
            const Found f = find(def.name);
            if (f.def != &def) continue;
            TriggerState& st = triggers_[context + "/" + def.name];
            const bool down = std::ranges::any_of(effective(context, def),
                                                  [&](const std::string& b) { return binding_held(b, layer); });
            const bool pressed = std::ranges::any_of(effective(context, def),
                                                     [&](const std::string& b) { return binding_pressed(b, layer); });
            const f32 limit = def.trigger_s > 0.0f ? def.trigger_s
                              : def.trigger == Trigger::Hold ? 0.5f
                              : def.trigger == Trigger::Tap  ? 0.2f
                                                             : 0.3f;
            st.fired = false;
            st.since_tap_s += dt;
            if (down) {
                st.held_s += dt;
                if (def.trigger == Trigger::Hold && !st.held_fired && st.held_s >= limit - 1.0e-4f) {
                    st.fired = st.held_fired = true;
                }
            } else {
                // Released (a press + release inside one step counts as a tap of zero length).
                const bool released = st.down || pressed;
                if (released && def.trigger != Trigger::Hold && st.held_s <= (def.trigger == Trigger::Tap ? limit : 0.2f)) {
                    if (def.trigger == Trigger::Tap) {
                        st.fired = true;
                    } else if (st.since_tap_s <= limit) {
                        st.fired = true;
                        st.since_tap_s = 1.0e9f; // a third tap starts over
                    } else {
                        st.since_tap_s = 0.0f;
                    }
                }
                st.held_s = 0.0f;
                st.held_fired = false;
            }
            st.down = down;
        }
    };
    for (usize i = 0; i <= layers_.size(); ++i) visit(i < layers_.size() ? layers_[i].context : context_, i);
}

void InputActionSystem::end_step() {
    advance_triggers();
    pressed_.clear();
    mouse_dx_ = 0.0f;
    mouse_dy_ = 0.0f;
}

bool InputActionSystem::action(std::string_view name) const {
    const Found f = find(name);
    if (f.def == nullptr) return false;
    if (f.def->kind == ActionKind::Axis2) return action_axis2(name) != Vec2(0.0f);
    if (f.def->kind != ActionKind::Button) return action_axis(name) != 0.0f;
    if (is_toggle(name)) return latched_.contains(name);
    if (f.def->trigger != Trigger::Down) {
        const auto st = triggers_.find(*f.context + "/" + f.def->name);
        if (st == triggers_.end()) return false;
        return f.def->trigger == Trigger::Hold ? st->second.held_fired : st->second.fired;
    }
    return std::ranges::any_of(effective(*f.context, *f.def), [&](const std::string& b) { return binding_held(b, f.layer); });
}

bool InputActionSystem::action_pressed(std::string_view name) const {
    const Found f = find(name);
    if (f.def == nullptr || f.def->kind != ActionKind::Button) return false;
    if (f.def->trigger != Trigger::Down) {
        const auto st = triggers_.find(*f.context + "/" + f.def->name);
        return st != triggers_.end() && st->second.fired;
    }
    return std::ranges::any_of(effective(*f.context, *f.def),
                               [&](const std::string& b) { return binding_pressed(b, f.layer); });
}

Vec2 InputActionSystem::sum_bindings(const Found& f) const {
    Vec2 sum(0.0f);
    for (const std::string& b : effective(*f.context, *f.def)) {
        const auto [sign, src] = split_sign(b);
        f32& out = f.def->kind == ActionKind::Axis2 && b.ends_with(">y") ? sum.y : sum.x;
        if (f.def->kind != ActionKind::Delta) {
            out += sign * binding_analog(b, f.layer);
            continue;
        }
        if (masked(src, f.layer)) continue;
        const f32 inv = (settings.invert_y && is_y_source(src)) ? -1.0f : 1.0f;
        if (src == "mouse:x" || src == "mouse:y") {
            out += sign * inv * settings.mouse_sensitivity * (src == "mouse:x" ? mouse_dx_ : mouse_dy_);
        } else {
            out += sign * inv * settings.gamepad_sensitivity * analog(src) * settings.stick_look_speed * settings.step_dt;
        }
    }
    if (f.def->kind != ActionKind::Delta) {
        const auto shape = [&](f32 v) {
            v = std::clamp(v, -1.0f, 1.0f);
            return std::copysign(std::pow(std::abs(v), f.def->curve), v);
        };
        sum = {shape(sum.x), shape(sum.y)};
    }
    return sum * f.def->scale;
}

f32 InputActionSystem::action_axis(std::string_view name) const {
    const Found f = find(name);
    if (f.def == nullptr) return 0.0f;
    if (f.def->kind == ActionKind::Button) return action(name) ? 1.0f : 0.0f;
    return sum_bindings(f).x;
}

Vec2 InputActionSystem::action_axis2(std::string_view name) const {
    const Found f = find(name);
    if (f.def == nullptr || f.def->kind != ActionKind::Axis2) return Vec2(0.0f);
    return sum_bindings(f);
}

std::vector<std::string> InputActionSystem::bindings_of(std::string_view name) const {
    const Found f = find(name);
    return f.def == nullptr ? std::vector<std::string>{} : effective(*f.context, *f.def);
}

void InputActionSystem::start_rebind(std::string_view context, std::string_view action, std::string_view replace) {
    rebind_ = PendingRebind{std::string(context), std::string(action), std::string(replace)};
    latched_.clear();
    rebind_result_.reset();
}

std::optional<RebindResult> InputActionSystem::take_rebind_result() {
    return std::exchange(rebind_result_, std::nullopt);
}

void InputActionSystem::apply_rebind(const std::string& source) {
    PendingRebind req = std::move(*rebind_);
    rebind_.reset();
    RebindResult result{.context = req.context, .action = req.action};
    const auto ctx = contexts_.find(req.context);
    const ActionDef* def = nullptr;
    if (ctx != contexts_.end()) {
        const auto it = std::ranges::find(ctx->second, req.action, &ActionDef::name);
        if (it != ctx->second.end()) def = &*it;
    }
    if (source == "key:escape" || def == nullptr) {
        result.cancelled = true;
        rebind_result_ = std::move(result);
        return;
    }
    std::vector<std::string> bindings = effective(req.context, *def);
    const auto family = [](std::string_view s) { return split_sign(s).second.starts_with("pad:"); };
    if (!req.replace.empty()) {
        const auto it = std::ranges::find_if(bindings, [&](const std::string& b) {
            return b == req.replace || split_sign(b).second == req.replace;
        });
        if (it != bindings.end()) *it = (it->starts_with('-') ? "-" : "") + source + (it->ends_with(">y") ? ">y" : "");
        else bindings.push_back(source);
    } else {
        std::erase_if(bindings, [&](const std::string& b) { return family(b) == family(source); });
        bindings.push_back(source);
    }
    overrides_[req.context].insert_or_assign(req.action, std::move(bindings));
    for (const ActionDef& other : ctx->second) {
        if (other.name == req.action) continue;
        const auto& eff = effective(req.context, other);
        if (std::ranges::any_of(eff, [&](const std::string& b) { return split_sign(b).second == source; })) {
            result.conflicts.push_back(other.name);
        }
    }
    result.binding = source;
    rebind_result_ = std::move(result);
}

std::string InputActionSystem::overrides_json() const {
    std::string out;
    (void)glz::write_json(overrides_, out);
    return out;
}

Result<void> InputActionSystem::load_overrides_json(std::string_view json) {
    decltype(overrides_) parsed;
    const std::string buffer(json); // glaze expects a null-terminated buffer
    if (const auto ec = glz::read_json(parsed, buffer)) {
        return make_error(ErrorCode::ParseError, "Invalid input binding overrides", glz::format_error(ec, buffer));
    }
    overrides_ = std::move(parsed);
    return {};
}

} // namespace yr::platform

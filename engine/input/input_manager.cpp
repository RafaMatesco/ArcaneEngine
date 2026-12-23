#include "input_manager.h"
#include "raylib.h"
#include <algorithm>

namespace engine {

namespace {

int ToRaylibKey(Key key) {
    switch (key) {
        case Key::A: return KEY_A;
        case Key::B: return KEY_B;
        case Key::C: return KEY_C;
        case Key::D: return KEY_D;
        case Key::E: return KEY_E;
        case Key::F: return KEY_F;
        case Key::G: return KEY_G;
        case Key::H: return KEY_H;
        case Key::I: return KEY_I;
        case Key::J: return KEY_J;
        case Key::K: return KEY_K;
        case Key::L: return KEY_L;
        case Key::M: return KEY_M;
        case Key::N: return KEY_N;
        case Key::O: return KEY_O;
        case Key::P: return KEY_P;
        case Key::Q: return KEY_Q;
        case Key::R: return KEY_R;
        case Key::S: return KEY_S;
        case Key::T: return KEY_T;
        case Key::U: return KEY_U;
        case Key::V: return KEY_V;
        case Key::W: return KEY_W;
        case Key::X: return KEY_X;
        case Key::Y: return KEY_Y;
        case Key::Z: return KEY_Z;
        case Key::Num0: return KEY_ZERO;
        case Key::Num1: return KEY_ONE;
        case Key::Num2: return KEY_TWO;
        case Key::Num3: return KEY_THREE;
        case Key::Num4: return KEY_FOUR;
        case Key::Num5: return KEY_FIVE;
        case Key::Num6: return KEY_SIX;
        case Key::Num7: return KEY_SEVEN;
        case Key::Num8: return KEY_EIGHT;
        case Key::Num9: return KEY_NINE;
        case Key::Space: return KEY_SPACE;
        case Key::Enter: return KEY_ENTER;
        case Key::Escape: return KEY_ESCAPE;
        case Key::Tab: return KEY_TAB;
        case Key::Backspace: return KEY_BACKSPACE;
        case Key::LeftShift: return KEY_LEFT_SHIFT;
        case Key::RightShift: return KEY_RIGHT_SHIFT;
        case Key::LeftCtrl: return KEY_LEFT_CONTROL;
        case Key::RightCtrl: return KEY_RIGHT_CONTROL;
        case Key::LeftAlt: return KEY_LEFT_ALT;
        case Key::RightAlt: return KEY_RIGHT_ALT;
        case Key::F1: return KEY_F1;
        case Key::F2: return KEY_F2;
        case Key::F3: return KEY_F3;
        case Key::F4: return KEY_F4;
        case Key::F5: return KEY_F5;
        case Key::F6: return KEY_F6;
        case Key::F7: return KEY_F7;
        case Key::F8: return KEY_F8;
        case Key::F9: return KEY_F9;
        case Key::F10: return KEY_F10;
        case Key::F11: return KEY_F11;
        case Key::F12: return KEY_F12;
        default: return KEY_NULL;
    }
}

int ToRaylibMouseBtn(MouseBtn btn) {
    switch (btn) {
        case MouseBtn::Left:   return MOUSE_BUTTON_LEFT;
        case MouseBtn::Right:  return MOUSE_BUTTON_RIGHT;
        case MouseBtn::Middle: return MOUSE_BUTTON_MIDDLE;
        default:               return MOUSE_BUTTON_LEFT;
    }
}

} // namespace

void InputManager::ClearBindings() {
    for (auto& a : actions_) {
        a = ActionState{};
    }
    for (auto& ax : axes_) {
        ax = AxisState{};
    }
}

void InputManager::BindKey(ActionId action, Key key, KeyMod mod) {
    if (action >= kMaxActions) return;
    Trigger t{};
    t.isMouse = false;
    t.key = key;
    t.mod = mod;
    actions_[action].triggers.push_back(t);
}

void InputManager::BindMouseButton(ActionId action, MouseBtn button, KeyMod mod) {
    if (action >= kMaxActions) return;
    Trigger t{};
    t.isMouse = true;
    t.mouseBtn = button;
    t.mod = mod;
    actions_[action].triggers.push_back(t);
}

void InputManager::BindAxisKeys(AxisId axis, Key negativeKey, Key positiveKey) {
    if (axis >= kMaxAxes) return;
    axes_[axis].bindings.push_back(AxisBinding{ negativeKey, positiveKey });
}

bool InputManager::MatchMod(KeyMod mod) const {
    if (mod == KeyMod::NoAlt) return !altDown_;
    if (mod == KeyMod::RequireAlt) return altDown_;
    return true;
}

void InputManager::PollHardware() {
    altDown_ = IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT);

    const Vector2 md = GetMouseDelta();
    lookDelta_ = Vec2{ md.x, md.y };

    typedChars_.clear();
    int ch = GetCharPressed();
    while (ch > 0) {
        typedChars_.push_back(static_cast<uint32_t>(ch));
        ch = GetCharPressed();
    }

    for (auto& a : actions_) {
        bool downNow = false;
        bool pressedNow = false;
        bool releasedNow = false;

        for (const auto& t : a.triggers) {
            if (!MatchMod(t.mod)) continue;

            if (t.isMouse) {
                const int mb = ToRaylibMouseBtn(t.mouseBtn);
                downNow     = downNow     || IsMouseButtonDown(mb);
                pressedNow  = pressedNow  || IsMouseButtonPressed(mb);
                releasedNow = releasedNow || IsMouseButtonReleased(mb);
            } else {
                const int rk = ToRaylibKey(t.key);
                if (rk == KEY_NULL) continue;
                downNow     = downNow     || IsKeyDown(rk);
                pressedNow  = pressedNow  || IsKeyPressed(rk);
                releasedNow = releasedNow || IsKeyReleased(rk);
            }
        }

        a.down = downNow;
        a.pressed = pressedNow;
        a.released = releasedNow;
        if (pressedNow) {
            a.fixedPressedLatch = true;
        }
    }

    for (auto& ax : axes_) {
        float val = 0.0f;
        for (const auto& b : ax.bindings) {
            const int neg = ToRaylibKey(b.negative);
            const int pos = ToRaylibKey(b.positive);
            if (neg != KEY_NULL && IsKeyDown(neg)) val -= 1.0f;
            if (pos != KEY_NULL && IsKeyDown(pos)) val += 1.0f;
        }
        ax.value = std::clamp(val, -1.0f, 1.0f);
    }
}

void InputManager::ClearFixedStepLatches() {
    for (auto& a : actions_) {
        a.fixedPressedLatch = false;
    }
}

bool InputManager::IsDown(ActionId action) const {
    return (action < kMaxActions) ? actions_[action].down : false;
}

bool InputManager::IsPressed(ActionId action) const {
    return (action < kMaxActions) ? actions_[action].pressed : false;
}

bool InputManager::IsReleased(ActionId action) const {
    return (action < kMaxActions) ? actions_[action].released : false;
}

bool InputManager::IsFixedPressed(ActionId action) const {
    return (action < kMaxActions) ? actions_[action].fixedPressedLatch : false;
}

float InputManager::GetAxis(AxisId axis) const {
    return (axis < kMaxAxes) ? axes_[axis].value : 0.0f;
}

} // namespace engine

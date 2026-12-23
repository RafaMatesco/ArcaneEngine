#pragma once

#include "../platform/input_codes.h"
#include <cstdint>
#include <vector>

namespace engine {

using ActionId = uint16_t;
using AxisId = uint16_t;

class InputManager {
public:
    static constexpr size_t kMaxActions = 64;
    static constexpr size_t kMaxAxes = 16;

    void ClearBindings();
    void BindKey(ActionId action, Key key, KeyMod mod = KeyMod::Any);
    void BindMouseButton(ActionId action, MouseBtn button, KeyMod mod = KeyMod::Any);
    void BindAxisKeys(AxisId axis, Key negativeKey, Key positiveKey);

    // Coleta o estado bruto do hardware uma única vez no início do frame.
    void PollHardware();

    // Limpa os latches discretos consumidos pelo FixedUpdate após um passo físico.
    void ClearFixedStepLatches();

    // Consultas de frame (Update / UI / Menus)
    bool IsDown(ActionId action) const;
    bool IsPressed(ActionId action) const;
    bool IsReleased(ActionId action) const;

    // Consulta determinística para FixedUpdate: preserva cliques/teclas ocorridos entre ticks de 60Hz!
    bool IsFixedPressed(ActionId action) const;

    float GetAxis(AxisId axis) const;
    Vec2 GetLookDelta() const { return lookDelta_; }
    bool IsAltDown() const { return altDown_; }

    const std::vector<uint32_t>& GetTypedCodepoints() const { return typedChars_; }

private:
    struct Trigger {
        bool isMouse = false;
        Key key = Key::Unknown;
        MouseBtn mouseBtn = MouseBtn::Left;
        KeyMod mod = KeyMod::Any;
    };

    struct AxisBinding {
        Key negative = Key::Unknown;
        Key positive = Key::Unknown;
    };

    struct ActionState {
        std::vector<Trigger> triggers;
        bool down = false;
        bool pressed = false;
        bool released = false;
        bool fixedPressedLatch = false;
    };

    struct AxisState {
        std::vector<AxisBinding> bindings;
        float value = 0.0f;
    };

    bool MatchMod(KeyMod mod) const;

    ActionState actions_[kMaxActions]{};
    AxisState axes_[kMaxAxes]{};
    Vec2 lookDelta_{};
    bool altDown_ = false;
    std::vector<uint32_t> typedChars_;
};

} // namespace engine

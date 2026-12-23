#pragma once

#include <cstdint>

namespace engine {

enum class Key : uint16_t {
    Unknown = 0,
    // Letras
    A, B, C, D, E, F, G, H, I, J, K, L, M,
    N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    // Números de topo
    Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
    // Controle e navegação
    Space,
    Enter,
    Escape,
    Tab,
    Backspace,
    LeftShift,
    RightShift,
    LeftCtrl,
    RightCtrl,
    LeftAlt,
    RightAlt,
    // Teclas de função
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Count
};

enum class MouseBtn : uint8_t {
    Left = 0,
    Right = 1,
    Middle = 2,
    Count
};

enum class KeyMod : uint8_t {
    Any = 0,
    NoAlt = 1,
    RequireAlt = 2
};

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

} // namespace engine

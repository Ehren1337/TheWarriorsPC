// What a console controller button is called on the controller in use. The game's buttons follow the physical
// position (input/sdl_gamepad.cpp): White is the left shoulder, Black the right one, A the lowest face button. A
// controller of unknown type shows the original Xbox buttons.
#pragma once
#include "../input/sdl_gamepad.h"

#include <cstdint>

namespace temp_recomp {

enum class PadButton : uint8_t { A, B, Y, White, Black, Start, DPad };

struct PadIcon {
    enum class Shape : uint8_t { Disc, Shoulder, Pill, Lines, Cross, Circle, Square, Triangle, DPad };
    Shape shape;
    const char* text;  // "" for a drawn symbol or a plain button
    uint32_t colour;   // 0xRRGGBB, bright: the letter or symbol and the ring
    uint32_t face = 0x161616;
};

inline PadIcon IconFor(input::PadStyle style, PadButton button) {
    using Shape = PadIcon::Shape;
    using Style = input::PadStyle;
    constexpr uint32_t kGreen = 0x74e860, kRed = 0xff6f64, kYellow = 0xffd640, kLight = 0xf0f0f0;
    if (button == PadButton::DPad) return {Shape::DPad, "", kLight};
    const bool playstation = style == Style::PS3 || style == Style::PlayStation;
    switch (button) {
    case PadButton::A:
        if (playstation) return {Shape::Cross, "", 0x7cb2e8};
        return style == Style::Nintendo ? PadIcon{Shape::Disc, "B", kLight} : PadIcon{Shape::Disc, "A", kGreen};
    case PadButton::B:
        if (playstation) return {Shape::Circle, "", 0xff6666};
        return style == Style::Nintendo ? PadIcon{Shape::Disc, "A", kLight} : PadIcon{Shape::Disc, "B", kRed};
    case PadButton::Y:
        if (playstation) return {Shape::Triangle, "", 0x40e2a0};
        return style == Style::Nintendo ? PadIcon{Shape::Disc, "X", kLight} : PadIcon{Shape::Disc, "Y", kYellow};
    case PadButton::White:
    case PadButton::Black: {
        const bool left = button == PadButton::White;
        if (playstation) return {Shape::Shoulder, left ? "L1" : "R1", kLight};
        if (style == Style::Nintendo) return {Shape::Shoulder, left ? "L" : "R", kLight};
        if (style == Style::Xbox || style == Style::Xbox360) return {Shape::Shoulder, left ? "LB" : "RB", kLight};
        return {Shape::Disc, "", kLight, left ? kLight : 0x000000u};
    }
    default:
        if (style == Style::Xbox) return {Shape::Lines, "", kLight};  // the menu button
        if (style == Style::PlayStation) return {Shape::Pill, "OPTIONS", kLight};
        if (style == Style::Nintendo) return {Shape::Disc, "+", kLight};
        return {Shape::Pill, "START", kLight};
    }
}

}  // namespace temp_recomp

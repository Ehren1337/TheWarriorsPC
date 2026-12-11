// The pause overlay of capture runs, on ImGui's foreground list so it shows on the very frame it is first drawn (a new
// ImGui window stays hidden for one frame, and that frame may be the one a pause freezes). It is drawn on the swap
// chain after the game's picture, so a capture never contains it. The buttons are the ones of the controller last
// used, or keys when the keyboard was.
#pragma once
#include "../runtime/pad_icons.h"
#include "../runtime/pause_menu.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace temp_recomp {

class PauseOverlay {
    static constexpr ImU32 kRed = IM_COL32(255, 72, 72, 255), kGreen = IM_COL32(120, 255, 140, 255),
                           kYellow = IM_COL32(255, 214, 64, 255), kWhite = IM_COL32(240, 240, 240, 255),
                           kGrey = IM_COL32(150, 150, 150, 255), kBox = IM_COL32(0, 0, 0, 200);

    struct Piece {
        std::string text;
        ImU32 colour = kWhite;
        std::optional<PadIcon> icon = {};
    };
    using Line = std::vector<Piece>;

    ImDrawList* draw_ = ImGui::GetForegroundDrawList();
    ImFont* font_ = ImGui::GetFont();
    ImVec2 display_ = ImGui::GetIO().DisplaySize;
    float scale_ = (std::max)(1.0f, display_.y / 600.0f);
    float size_ = ImGui::GetFontSize() * scale_, pad_ = 8.0f * scale_, gap_ = 8.0f * scale_;

    float TextWidth(const std::string& text, float size) const {
        return font_->CalcTextSizeA(size, FLT_MAX, 0, text.c_str()).x;
    }
    // Letters stay at the text's own size: the bitmap font is sharp only there.
    float IconHeight() const { return size_ * 1.3f; }
    float IconWidth(const PadIcon& icon) const {
        return icon.text[0] && icon.text[1] ? (std::max)(IconHeight(), TextWidth(icon.text, size_) + size_ * 0.7f) : IconHeight();
    }
    float Width(const Line& line) const {
        float width = 0;
        for (const Piece& piece : line) width += piece.icon ? IconWidth(*piece.icon) : TextWidth(piece.text, size_);
        return width;
    }

    // A dark face with a bright ring and letter or symbol, readable on the box and over a bright picture
    void Icon(const PadIcon& icon, float x, float y) const {
        using Shape = PadIcon::Shape;
        const auto solid = [](uint32_t rgb) { return IM_COL32(rgb >> 16 & 255, rgb >> 8 & 255, rgb & 255, 255); };
        const ImU32 colour = solid(icon.colour), face = solid(icon.face);
        const float width = IconWidth(icon), r = IconHeight() / 2, ring = 1.5f * scale_, line = 1.8f * scale_;
        const ImVec2 c{x + width / 2, y + size_ / 2}, at{x + scale_, c.y - r}, end{x + width - scale_, c.y + r};
        if (icon.shape == Shape::DPad) {
            const float arm = r * 0.36f;
            draw_->AddRectFilled({c.x - r, c.y - arm}, {c.x + r, c.y + arm}, colour, scale_);
            draw_->AddRectFilled({c.x - arm, c.y - r}, {c.x + arm, c.y + r}, colour, scale_);
            draw_->AddRectFilled({c.x - r + ring, c.y - arm + ring}, {c.x + r - ring, c.y + arm - ring}, face);
            draw_->AddRectFilled({c.x - arm + ring, c.y - r + ring}, {c.x + arm - ring, c.y + r - ring}, face);
            return;
        }
        if (icon.shape == Shape::Shoulder || icon.shape == Shape::Pill) {
            const float corner = icon.shape == Shape::Pill ? r : r / 2;
            draw_->AddRectFilled(at, end, face, corner);
            draw_->AddRect(at, end, colour, corner, 0, ring);
        } else {
            draw_->AddCircleFilled(c, r, face);
            draw_->AddCircle(c, r - ring / 2, colour, 0, ring);
        }
        const float s = r * 0.45f;
        switch (icon.shape) {
        case Shape::Lines:
            for (int i = -1; i <= 1; ++i)
                draw_->AddLine({c.x - s, c.y + i * r * 0.36f}, {c.x + s, c.y + i * r * 0.36f}, colour, ring);
            break;
        case Shape::Cross:
            draw_->AddLine({c.x - s, c.y - s}, {c.x + s, c.y + s}, colour, line);
            draw_->AddLine({c.x - s, c.y + s}, {c.x + s, c.y - s}, colour, line);
            break;
        case Shape::Circle: draw_->AddCircle(c, s * 1.1f, colour, 0, line); break;
        case Shape::Square: draw_->AddRect({c.x - s, c.y - s}, {c.x + s, c.y + s}, colour, 0, 0, line); break;
        case Shape::Triangle:
            draw_->AddTriangle({c.x, c.y - s * 1.2f}, {c.x + s * 1.1f, c.y + s * 0.7f}, {c.x - s * 1.1f, c.y + s * 0.7f},
                               colour, line);
            break;
        default: break;
        }
        if (!icon.text[0]) return;
        const ImVec2 text = font_->CalcTextSizeA(size_, FLT_MAX, 0, icon.text);
        draw_->AddText(font_, size_, {float(int(c.x - text.x / 2 + 0.5f)), float(int(c.y - text.y / 2))}, colour, icon.text);
    }
    void Draw(const Line& line, float x, float y) const {
        for (const Piece& piece : line) {
            if (piece.icon) {
                Icon(*piece.icon, x, y);
                x += IconWidth(*piece.icon);
            } else {
                draw_->AddText(font_, size_, {x, y}, piece.colour, piece.text.c_str());
                x += TextWidth(piece.text, size_);
            }
        }
    }
    // A dark box with centred lines; returns where it ends.
    float Box(const std::vector<Line>& lines, float top) const {
        float width = 0;
        for (const Line& line : lines) width = (std::max)(width, Width(line));
        const float left = (display_.x - width) * 0.5f - pad_;
        const float bottom = top + 2 * pad_ + lines.size() * size_ + (lines.size() - 1) * gap_;
        draw_->AddRectFilled({left, top}, {left + width + 2 * pad_, bottom}, kBox, 6.0f * scale_);
        float y = top + pad_;
        for (const Line& line : lines) {
            Draw(line, (display_.x - Width(line)) * 0.5f, y);
            y += size_ + gap_;
        }
        return bottom;
    }

    void Crosshair(float x, float y) const {
        const ImVec2 c{x * display_.x, y * display_.y};
        const float arm = (std::max)(12.0f, display_.y / 40.0f), hole = arm / 4, thick = (std::max)(1.0f, display_.y / 480.0f);
        for (const auto [colour, width] : {std::pair{IM_COL32(0, 0, 0, 255), thick * 3}, std::pair{kYellow, thick}}) {
            draw_->AddLine({c.x - arm, c.y}, {c.x - hole, c.y}, colour, width);
            draw_->AddLine({c.x + hole, c.y}, {c.x + arm, c.y}, colour, width);
            draw_->AddLine({c.x, c.y - arm}, {c.x, c.y - hole}, colour, width);
            draw_->AddLine({c.x, c.y + hole}, {c.x, c.y + arm}, colour, width);
        }
    }

    // The switches, one a line with its state at the right, then below a thin line how to work them
    void Menu(const PauseMenu::View& view, float top) const {
        if (view.items.empty()) return;
        const Piece bar{"  |  ", kGrey};
        std::vector<Line> help;
        if (view.keyboard) {
            help.push_back({{"Up/Down to choose", kGrey}, bar, {"Left/Right or Enter to change", kGrey}});
        } else {
            const auto icon = [&](PadButton button) { return Piece{{}, kWhite, IconFor(view.style, button)}; };
            help.push_back({icon(PadButton::DPad), {" up/down to choose", kGrey}, bar, {"left/right or ", kGrey},
                            icon(PadButton::A), {" to change", kGrey}});
        }
        float width = 0;
        for (const Line& line : help) width = (std::max)(width, Width(line));
        for (const auto& [label, state] : view.items)  // room for the longest state, so a change moves nothing
            width = (std::max)(width, TextWidth("> " + label + "    Auto (2.25x)", size_));
        const float left = (display_.x - width) * 0.5f, row = size_ + gap_, split = 12.0f * scale_;
        draw_->AddRectFilled({left - pad_, top},
                             {left + width + pad_, top + 2 * pad_ + (view.items.size() + help.size()) * row - gap_ + split},
                             kBox, 6.0f * scale_);
        float y = top + pad_;
        for (size_t i = 0; i < view.items.size(); ++i, y += row) {
            const auto& [label, state] = view.items[i];
            const bool selected = i == view.selected;
            draw_->AddText(font_, size_, {left, y}, selected ? kYellow : kWhite, ((selected ? "> " : "  ") + label).c_str());
            draw_->AddText(font_, size_, {left + width - TextWidth(state, size_), y}, state == "Off" ? kGrey : kGreen,
                           state.c_str());
        }
        const float between = y + (split - gap_) * 0.5f;  // halfway from the last switch to the first help line
        draw_->AddLine({left, between}, {left + width, between}, IM_COL32(110, 110, 110, 255), scale_);
        y += split;
        for (const Line& line : help) {
            Draw(line, left, y);
            y += row;
        }
    }

public:
    // saved: the frame's folder name, HHMMSS as a number, while its notice shows
    // starting: how visible the line on how to pause is, 0 to 1; above 0 only when the game just started
    void Show(const PauseMenu::View& view, bool paused, std::optional<uint32_t> saved, float starting) const {
        if (view.restarting) {
            Box({{{"Restarting", kYellow}}}, 12.0f * scale_);
            return;
        }
        if (paused && view.picking) return Crosshair(view.x, view.y);  // nothing else, so the whole picture shows
        const Piece bar{"  |  ", kGrey};
        std::vector<Line> lines;
        if (paused && view.keyboard) {
            lines.push_back({{"PAUSED", kRed}, bar, {"Esc to resume", kYellow}, bar, {"Insert to save this frame", kYellow}});
        } else if (paused) {
            lines.push_back({{"PAUSED", kRed}, bar, {{}, kWhite, IconFor(view.style, PadButton::Start)},
                             {" to resume", kYellow}, bar, {{}, kWhite, IconFor(view.style, PadButton::Y)},
                             {" to save this frame", kYellow}});
        }
        if (!paused && starting > 0) {
            Line line;
            if (view.pad) {
                const auto icon = [&](PadButton button) { return Piece{{}, kWhite, IconFor(*view.pad, button)}; };
                line = {icon(PadButton::White), {" + ", kGrey}, icon(PadButton::Black), {" + ", kGrey},
                        icon(PadButton::Start), {"  or  ", kGrey}};
            }
            line.push_back({"Esc", kYellow});
            line.push_back({" for the pause menu", kYellow});
            lines.push_back(std::move(line));
        }
        if (saved) {
            char stamp[16];
            std::snprintf(stamp, sizeof(stamp), "%06u", *saved);
            lines.push_back({{"Frame saved", kGreen}, bar, {stamp, kWhite}});
        }
        if (lines.empty()) return;
        const int first = draw_->VtxBuffer.Size;
        const float bottom = Box(lines, 12.0f * scale_);
        if (!paused && !saved)  // the start line is alone in the box, which fades as a whole
            for (int i = first; i < draw_->VtxBuffer.Size; ++i) {
                ImU32& colour = draw_->VtxBuffer[i].col;
                const ImU32 alpha = ImU32(float(colour >> IM_COL32_A_SHIFT & 255) * starting + 0.5f);
                colour = (colour & ~IM_COL32_A_MASK) | alpha << IM_COL32_A_SHIFT;
            }
        if (paused) Menu(view, bottom + 8.0f * scale_);
    }
};

}  // namespace temp_recomp

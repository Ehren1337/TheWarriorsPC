// The pause overlay's controls (capture runs only). Controller: White and Black held hide Start and Back from the
// game, and Start then pauses; while paused the game sees nothing pressed, D-pad and A work the menu, Y clears the
// overlay for picking the spot of a frame to save, Start resumes. White, Black, Back and Start held together for a
// second restart the game, paused or not. A button still held when the game resumes stays hidden from it until
// released, and so do these four when they are held at the first poll (a restart, the player still holding them).
// PausePad is one controller; PauseMenu is the state the window thread changes and the renderer draws.
#pragma once
#include "../input/sdl_gamepad.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace temp_recomp {

enum class PauseAction : uint8_t { None, Toggle, Up, Down, Left, Right, Accept, Pick, Cancel, Restart };

class PausePad {
public:
    // Pad::buttons in bits 0-7, Pad::analog (A B X Y black white triggers) in bits 8-15
    static constexpr uint32_t kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kStart = 16, kBack = 32, kA = 0x100,
                              kB = 0x200, kY = 0x800, kBlack = 0x1000, kWhite = 0x2000;
    static constexpr uint32_t kRestart = kWhite | kBlack | kBack | kStart;
    using Clock = std::chrono::steady_clock;
    static constexpr auto kRestartHold = std::chrono::seconds(1);

    // A button or a stick well off its centre: the player is using this controller.
    static bool InUse(const input::Pad& pad) {
        constexpr int kStick = 12000;
        return Pressed(pad) || std::abs(int(pad.lx)) > kStick || std::abs(int(pad.ly)) > kStick ||
               std::abs(int(pad.rx)) > kStick || std::abs(int(pad.ry)) > kStick;
    }
    static uint32_t Pressed(const input::Pad& pad) {
        uint32_t held = pad.buttons & 0xffu;
        for (unsigned i = 0; i < 8; ++i)
            if (pad.analog[i] > kAnalogThreshold) held |= 0x100u << i;
        return held;
    }

    // The game is running: hides what it must not see; Toggle when White, Black and Start ask for a pause (not
    // with Back held: that is the way to a restart).
    PauseAction Play(input::Pad& pad, Clock::time_point now = Clock::now()) {
        const uint32_t held = Pressed(pad), fresh = held & ~last_;
        last_ = held;
        hidden_ &= held;
        const bool combo = (held & (kWhite | kBlack)) == (kWhite | kBlack);
        if (combo) hidden_ |= held & (kStart | kBack);
        pad.buttons &= uint16_t(~(hidden_ & 0xffu));
        for (unsigned i = 0; i < 8; ++i)
            if (hidden_ >> (8 + i) & 1) pad.analog[i] = 0;
        if (Restart(held, now)) return PauseAction::Restart;
        return combo && (fresh & kStart) && !(held & kBack) ? PauseAction::Toggle : PauseAction::None;
    }

    // Paused: one newly pressed button, and everything held now stays hidden after the game resumes.
    PauseAction Paused(const input::Pad& pad, Clock::time_point now = Clock::now()) {
        const uint32_t held = Pressed(pad), fresh = held & ~last_;
        last_ = hidden_ = held;
        if (Restart(held, now)) return PauseAction::Restart;
        if ((held & kRestart) == kRestart) return PauseAction::None;
        if (fresh & kStart) return PauseAction::Toggle;
        if (fresh & kB) return PauseAction::Cancel;
        if (fresh & kA) return PauseAction::Accept;
        if (fresh & kY) return PauseAction::Pick;
        if (fresh & kUp) return PauseAction::Up;
        if (fresh & kDown) return PauseAction::Down;
        if (fresh & kLeft) return PauseAction::Left;
        if (fresh & kRight) return PauseAction::Right;
        return PauseAction::None;
    }

private:
    // True once when the restart buttons have been held together for kRestartHold. They count only after a poll that
    // saw them not all held, so buttons still held when the game starts again do not restart it once more.
    bool Restart(uint32_t held, Clock::time_point now) {
        if ((held & kRestart) != kRestart) {
            restart_armed_ = true;
            restart_from_.reset();
            return false;
        }
        if (!restart_armed_) return false;
        if (!restart_from_) restart_from_ = now;
        if (now - *restart_from_ < kRestartHold) return false;
        restart_armed_ = false;
        restart_from_.reset();
        return true;
    }

    static constexpr uint8_t kAnalogThreshold = 30;  // XINPUT_GAMEPAD_MAX_CROSSTALK
    // Nothing held at the first poll is a new press: Start there must not pause a game before its first frame (a
    // restarted one never shows its window then).
    uint32_t last_ = ~0u, hidden_ = kRestart;
    bool restart_armed_ = false;
    std::optional<Clock::time_point> restart_from_;
};

class PauseMenu {
public:
    struct Item {
        std::string label;
        std::string (*state)();  // as shown; "Off" is greyed
        void (*change)(int step);  // 1: the next choice, -1: the one before; a switch has the same one both ways
    };
    struct View {
        bool picking = false;
        float x = 0.5f, y = 0.5f;  // the crosshair, fractions of the window's picture
        unsigned selected = 0;
        bool keyboard = true;  // last used: the keyboard, else a controller marked like style
        input::PadStyle style = input::PadStyle::Unknown;
        unsigned announce = 0;               // seconds this start tells how to pause
        bool restarting = false;             // the game is starting over: the overlay says only that
        std::optional<input::PadStyle> pad;  // the first connected controller
        std::vector<std::pair<std::string, std::string>> items;  // label, state
    };
    // What the caller has to do for an action.
    enum class Request : uint8_t { None, Toggle, Save };

    void Add(Item item) {
        std::lock_guard lock(mutex_);
        items_.push_back(std::move(item));
        ++revision_;
    }
    Request Handle(PauseAction action) {
        std::lock_guard lock(mutex_);
        if (action == PauseAction::None) return Request::None;
        ++revision_;
        if (picking_) {
            if (action == PauseAction::Cancel) picking_ = false;
            if (action != PauseAction::Accept && action != PauseAction::Toggle) return Request::None;
            picking_ = false;
            return action == PauseAction::Accept ? Request::Save : Request::Toggle;
        }
        const unsigned count = unsigned(items_.size());
        switch (action) {
        case PauseAction::Toggle: return Request::Toggle;
        case PauseAction::Pick: picking_ = true; break;
        case PauseAction::Up: if (count) selected_ = (selected_ + count - 1) % count; break;
        case PauseAction::Down: if (count) selected_ = (selected_ + 1) % count; break;
        case PauseAction::Accept:
        case PauseAction::Right:
            if (count) items_[selected_].change(1);
            break;
        case PauseAction::Left:
            if (count) items_[selected_].change(-1);
            break;
        default: break;
        }
        return Request::None;
    }
    // Left stick and D-pad while picking; seconds since the last call. True when the crosshair moved.
    bool Steer(const input::Pad& pad, float seconds) {
        std::lock_guard lock(mutex_);
        if (!picking_) return false;
        constexpr float kDeadZone = 0.24f, kSpeed = 0.6f, kStep = 0.05f;  // of the picture a second
        const auto axis = [](int16_t value) {
            const float v = float(value) / 32767.0f, size = std::abs(v);
            return size <= kDeadZone ? 0.0f : std::copysign((size - kDeadZone) / (1 - kDeadZone), v);
        };
        const float dx = axis(pad.lx) * kSpeed + float((pad.buttons >> 3 & 1) - (pad.buttons >> 2 & 1)) * kStep;
        const float dy = -axis(pad.ly) * kSpeed + float((pad.buttons >> 1 & 1) - (pad.buttons & 1)) * kStep;
        if (dx == 0 && dy == 0) return false;
        x_ = std::clamp(x_ + dx * seconds, 0.0f, 1.0f);
        y_ = std::clamp(y_ + dy * seconds, 0.0f, 1.0f);
        ++revision_;
        return true;
    }
    // The mouse, while picking.
    void Point(float x, float y) {
        std::lock_guard lock(mutex_);
        if (!picking_ || !(x >= 0 && x <= 1 && y >= 0 && y <= 1)) return;
        x_ = x;
        y_ = y;
        ++revision_;
    }
    // The game was started by the player, not by another of its programs: the first seconds tell how to pause.
    void AnnounceAtStart(unsigned seconds) {
        std::lock_guard lock(mutex_);
        announce_ = seconds;
    }
    // 0 (off, automatic), then the ascending choices, and round again; a hand-written value goes to its neighbour
    template<size_t Count>
    static constexpr unsigned StepChoice(const unsigned (&choices)[Count], unsigned value, int step) {
        if (step >= 0) {
            for (const unsigned choice : choices)
                if (choice > value) return choice;
            return 0;
        }
        if (!value) return choices[Count - 1];
        unsigned before = 0;
        for (const unsigned choice : choices)
            if (choice < value) before = choice;
        return before;
    }
    // The title's frame rates in their order and round again; a hand-written one goes to the first
    static uint32_t StepRate(std::span<const uint32_t> rates, uint32_t value, int step) {
        const auto found = std::find(rates.begin(), rates.end(), value);
        if (found == rates.end()) return rates.empty() ? value : rates.front();
        return rates[(size_t(found - rates.begin()) + (step >= 0 ? 1 : rates.size() - 1)) % rates.size()];
    }
    static std::string RateText(uint32_t rate) { return rate ? std::to_string(rate) + " FPS" : "Uncapped"; }
    static constexpr unsigned kAnnounceSeconds[] = {3, 5, 8, 15};  // 0 off
    // Percent of the console's own width and height; 0 follows the window. Eight times is where others stop too,
    // and 2048 wide targets still fit a D3D12 texture there.
    static constexpr unsigned kRenderScales[] = {25, 50, 75, 100, 150, 200, 300, 400, 500, 600, 700, 800};
    // How visible it is: half a second to fade in and as long to fade out
    static float AnnounceOpacity(float shown_seconds, float seconds_left) {
        return std::clamp((std::min)(shown_seconds, seconds_left) / 0.5f, 0.0f, 1.0f);
    }
    void Connected(std::optional<input::PadStyle> pad) {
        std::lock_guard lock(mutex_);
        pad_ = pad;
        ++revision_;
    }
    // The restart buttons were held: from now on the overlay says the game is starting over.
    void Restarting() {
        std::lock_guard lock(mutex_);
        restarting_ = true;
        ++revision_;
    }
    // What the player is using now: the overlay names its buttons.
    void UseKeyboard() {
        std::lock_guard lock(mutex_);
        if (!keyboard_) ++revision_;
        keyboard_ = true;
    }
    void UsePad(input::PadStyle style) {
        std::lock_guard lock(mutex_);
        if (keyboard_ || style_ != style) ++revision_;
        keyboard_ = false;
        style_ = style;
    }
    bool Picking() const {
        std::lock_guard lock(mutex_);
        return picking_;
    }
    View Read() const {
        std::lock_guard lock(mutex_);
        View view{picking_, x_, y_, selected_, keyboard_, style_, announce_, restarting_, pad_, {}};
        for (const Item& item : items_) view.items.emplace_back(item.label, item.state());
        return view;
    }
    uint32_t Revision() const noexcept { return revision_.load(std::memory_order_acquire); }

private:
    mutable std::mutex mutex_;
    std::vector<Item> items_;
    unsigned selected_ = 0;
    unsigned announce_ = 0;
    bool picking_ = false, keyboard_ = true, restarting_ = false;
    input::PadStyle style_ = input::PadStyle::Unknown;
    std::optional<input::PadStyle> pad_;
    float x_ = 0.5f, y_ = 0.5f;
    std::atomic<uint32_t> revision_{0};
};

inline PauseMenu& TitlePauseMenu() {
    static PauseMenu menu;
    return menu;
}

}  // namespace temp_recomp

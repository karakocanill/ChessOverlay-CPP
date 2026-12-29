#pragma once

#include "analysis/trap_book.h"

#include <windows.h>

#include <array>
#include <string>
#include <vector>

namespace overlay {

// Pure picking helper (covered by self-test).
// Slice 0 is centred at the top (dx=0, dy<0), proceeding clockwise.
// Returns -1 when inside or on deadZone or when count <= 0.
int pickSlice(float dx, float dy, int count, float deadZone);

struct TrapWheelOutput {
    bool open = false;          // True while the wheel is actively open (overlay should capture clicks)
    bool visible = false;       // True while open or playing close animation
    bool cancelled = false;     // True on the frame Esc or right-click cancelled the wheel
    bool committed = false;     // True on the frame release chose a reachable/active slice
    std::string selectedId;     // Non-empty when committed
};

class TrapWheel {
public:
    TrapWheel() = default;
    ~TrapWheel();

    TrapWheel(const TrapWheel&) = delete;
    TrapWheel& operator=(const TrapWheel&) = delete;

    // Updates state & draws on ImGui::GetForegroundDrawList().
    TrapWheelOutput updateAndDraw(
        bool triggerHeld,
        bool canOpen,
        char userSide,
        const trap::TrapSession& session,
        HWND overlayHwnd,
        float dpiScale,
        const std::array<void*, 12>& pieceTextures
    );

    void forceClose();
    bool isOpen() const { return open_; }
    bool isVisible() const { return open_ || anim_ > 0.0f; }

private:
    void saveAndCenterCursor(HWND overlayHwnd, float centerX, float centerY);
    void restoreCursor();

    bool open_ = false;
    bool cursorSaved_ = false;
    POINT savedCursor_{0, 0};

    float anim_ = 0.0f; // 0..1 (open 0.14 s, close 0.10 s)
    std::array<float, 6> hoverAnim_{};
    int lastHovered_ = -1;
    bool swallowRight_ = false; // Right click cancelled: keep the click until the button is up
    char openSide_ = 'w';
};

} // namespace overlay

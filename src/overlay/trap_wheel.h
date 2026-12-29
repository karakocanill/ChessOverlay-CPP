#pragma once

#include "analysis/trap_book.h"

#include "imgui.h"

#include <windows.h>

#include <array>
#include <string>
#include <vector>

namespace overlay {

// Pure picking helper (covered by self-test).
// Slice 0 is centred at the top (dx=0, dy<0), proceeding clockwise.
// Returns -1 when inside or on deadZone or when count <= 0.
int pickSlice(float dx, float dy, int count, float deadZone);

// Small still picture of the wheel for the menu
void drawWheelPreview(ImDrawList* dl, ImVec2 center, float radius, const std::vector<const trap::Trap*>& traps,
                      const std::string& selectedId, int hovered, const std::array<void*, 12>& pieceTextures);

struct TrapWheelLook {
    float size = 1.0f;
    float dim = 0.36f;
    bool tags = true;
};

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

    TrapWheel(const TrapWheel&) = delete;
    TrapWheel& operator=(const TrapWheel&) = delete;

    // Updates state & draws on ImGui::GetForegroundDrawList(). Opens around the mouse cursor, which is never moved.
    TrapWheelOutput updateAndDraw(
        bool triggerHeld,
        bool canOpen,
        const std::vector<const trap::Trap*>& traps, // Slices, clockwise from the top
        const trap::TrapSession& session,
        HWND overlayHwnd,
        float dpiScale,
        const std::array<void*, 12>& pieceTextures,
        const TrapWheelLook& look = {}
    );

    void forceClose();
    bool isOpen() const { return open_; }
    bool isVisible() const { return open_ || anim_ > 0.0f; }

private:
    bool open_ = false;
    bool moved_ = false;  // Nothing is chosen until the cursor really moved (the wheel shifts at a screen edge)
    ImVec2 center_{0.0f, 0.0f};
    ImVec2 openedAt_{0.0f, 0.0f};

    float anim_ = 0.0f; // 0..1 (open 0.14 s, close 0.10 s)
    std::array<float, trap::kMaxWheelSlices> hoverAnim_{};
    int lastHovered_ = -1;
    bool swallowRight_ = false; // Right click cancelled: keep the click until the button is up
};

} // namespace overlay

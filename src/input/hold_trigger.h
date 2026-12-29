#pragma once

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace input {

struct HoldActions {
    bool swallow = false;
    bool replayClick = false;
    bool replayDown = false;
    bool replayUp = false;
    bool opened = false;
    bool closed = false;
};

// Pure state machine for mouse hold-vs-click-vs-drag disambiguation (covered by self-test).
class HoldGesture {
public:
    static constexpr uint64_t kHoldMs = 180; // Default
    static constexpr int kDragPx = 12;

    enum class State {
        Idle,
        Pending,
        Active,
        PassedThrough,
        Replayed, // The press was replayed late, so its release must be replayed after it
        SwallowUp
    };

    HoldActions onDown(int x, int y, uint64_t nowMs, bool armed);
    HoldActions onMove(int x, int y, uint64_t nowMs);
    HoldActions onTick(uint64_t nowMs);
    HoldActions onUp(uint64_t nowMs);
    HoldActions onDisarm();

    void setHoldMs(uint64_t ms) { holdMs_ = ms; }
    State state() const { return state_; }
    bool isOpen() const { return state_ == State::Active; }

private:
    State state_ = State::Idle;
    int downX_ = 0;
    int downY_ = 0;
    uint64_t downMs_ = 0;
    uint64_t holdMs_ = kHoldMs;
};

bool isMouseTriggerVk(int vk);
bool isAllowedTriggerVk(int vk);
int sanitizeTriggerVk(int vk);
std::string triggerVkName(int vk);

class HoldTrigger {
public:
    HoldTrigger() = default;
    ~HoldTrigger();

    HoldTrigger(const HoldTrigger&) = delete;
    HoldTrigger& operator=(const HoldTrigger&) = delete;

    void configure(bool enabled, int triggerVk);
    void setArmed(bool armed);
    void setHoldMs(int ms) { holdMs_.store(static_cast<uint64_t>(ms), std::memory_order_release); }
    void shutdown();

    // Polls current held state (for keyboard triggers, checks GetAsyncKeyState;
    // for mouse triggers, reads the atomic state published by the hook thread).
    bool isHeld();

    // Cancels the current hold (e.g. when wheel was cancelled by Esc or right-click)
    // so the wheel stays closed until the button/key is released and pressed again.
    void cancelCurrentHold();

private:
    void startHookThread();
    void stopHookThread();
    void hookThreadMain();
    void senderMain();
    void queueReplay(int bits, int vk); // Bits: 1=down, 2=up (sent in that order)

    static LRESULT CALLBACK mouseHookProc(int nCode, WPARAM wParam, LPARAM lParam);

    bool enabled_ = false;
    int configuredVk_ = 0x04; // VK_MBUTTON
    std::atomic<int> triggerVk_{0x04};
    std::atomic<int> activeHookVk_{0x04};
    std::atomic<bool> armed_{false};
    std::atomic<uint64_t> holdMs_{HoldGesture::kHoldMs};
    std::atomic<bool> mouseOpen_{false};
    std::atomic<bool> cancelRequested_{false};
    std::atomic<uint32_t> hookThreadId_{0};

    // Owned exclusively by the hook thread
    HoldGesture gesture_;
    std::thread hookThread_;

    // Replayed clicks are sent from a thread of their own. SendInput on the hook thread keeps that thread from
    // answering the hook call for the very same click, and Windows then holds the click back for 300 ms.
    std::thread senderThread_;
    std::mutex replayMutex_;
    std::condition_variable replayCv_;
    std::deque<std::pair<int, int>> replays_; // bits, button
    bool senderStop_ = false;

    // Owned exclusively by the UI thread (keyboard trigger mode)
    bool keyOpen_ = false;
    bool keyCancelled_ = false;
    uint64_t keyDownMs_ = 0;
};

} // namespace input

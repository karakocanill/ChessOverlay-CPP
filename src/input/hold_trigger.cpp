#include "input/hold_trigger.h"

#include <cstdio>

namespace input {
namespace {

constexpr ULONG_PTR kInjectedTag = static_cast<ULONG_PTR>(0x43485452u);
constexpr UINT kMsgWake = WM_APP + 1;
constexpr UINT kMsgConfigChanged = WM_APP + 2;

std::atomic<HoldTrigger*> g_hookInstance{nullptr};

void sendMouseButton(int vk, bool down, bool up) {
    INPUT inputs[2]{};
    int count = 0;

    auto flagFor = [&](bool isDown) -> DWORD {
        if (vk == VK_MBUTTON) return isDown ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
        return isDown ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
    };
    const DWORD mouseData = (vk == VK_XBUTTON1) ? XBUTTON1 : (vk == VK_XBUTTON2) ? XBUTTON2 : 0;

    if (down) {
        inputs[count].type = INPUT_MOUSE;
        inputs[count].mi.dwFlags = flagFor(true);
        inputs[count].mi.mouseData = mouseData;
        inputs[count].mi.dwExtraInfo = kInjectedTag;
        ++count;
    }
    if (up) {
        inputs[count].type = INPUT_MOUSE;
        inputs[count].mi.dwFlags = flagFor(false);
        inputs[count].mi.mouseData = mouseData;
        inputs[count].mi.dwExtraInfo = kInjectedTag;
        ++count;
    }
    if (count > 0) {
        SendInput(static_cast<UINT>(count), inputs, sizeof(INPUT));
    }
}

bool matchesMouseEvent(int vk, WPARAM wParam, DWORD mouseData, bool& isDown) {
    if (vk == VK_MBUTTON) {
        if (wParam == WM_MBUTTONDOWN) { isDown = true; return true; }
        if (wParam == WM_MBUTTONUP) { isDown = false; return true; }
        return false;
    }
    if (vk == VK_XBUTTON1 || vk == VK_XBUTTON2) {
        const WORD expected = (vk == VK_XBUTTON1) ? XBUTTON1 : XBUTTON2;
        if (HIWORD(mouseData) != expected) return false;
        if (wParam == WM_XBUTTONDOWN) { isDown = true; return true; }
        if (wParam == WM_XBUTTONUP) { isDown = false; return true; }
        return false;
    }
    return false;
}

} // namespace

// ================================================================ HoldGesture

HoldActions HoldGesture::onDown(int x, int y, uint64_t nowMs, bool armed) {
    HoldActions act;
    if (!armed) {
        state_ = State::PassedThrough;
        return act;
    }
    state_ = State::Pending;
    downX_ = x;
    downY_ = y;
    downMs_ = nowMs;
    act.swallow = true;
    return act;
}

HoldActions HoldGesture::onMove(int x, int y, uint64_t nowMs) {
    HoldActions act;
    if (state_ != State::Pending) return act;

    if (nowMs >= downMs_ && (nowMs - downMs_) >= holdMs_) {
        state_ = State::Active;
        act.opened = true;
        return act;
    }

    const int64_t dx = static_cast<int64_t>(x) - static_cast<int64_t>(downX_);
    const int64_t dy = static_cast<int64_t>(y) - static_cast<int64_t>(downY_);
    if (dx * dx + dy * dy > static_cast<int64_t>(kDragPx) * kDragPx) {
        state_ = State::Replayed;
        act.replayDown = true;
    }
    return act;
}

HoldActions HoldGesture::onTick(uint64_t nowMs) {
    HoldActions act;
    if (state_ == State::Pending && nowMs >= downMs_ && (nowMs - downMs_) >= holdMs_) {
        state_ = State::Active;
        act.opened = true;
    }
    return act;
}

HoldActions HoldGesture::onUp(uint64_t nowMs) {
    HoldActions act;
    switch (state_) {
        case State::Pending:
            state_ = State::Idle;
            act.swallow = true;
            if (nowMs < downMs_ || (nowMs - downMs_) < holdMs_) {
                act.replayClick = true;
            }
            return act;
        case State::Replayed:
            // Letting the real release through could deliver it before the replayed press
            // and leave the button stuck down in the program below.
            state_ = State::Idle;
            act.swallow = true;
            act.replayUp = true;
            return act;
        case State::Active:
            state_ = State::Idle;
            act.swallow = true;
            act.closed = true;
            return act;
        case State::SwallowUp:
            state_ = State::Idle;
            act.swallow = true;
            return act;
        case State::PassedThrough:
            state_ = State::Idle;
            act.swallow = false;
            return act;
        case State::Idle:
            return act;
    }
    return act;
}

HoldActions HoldGesture::onDisarm() {
    HoldActions act;
    switch (state_) {
        case State::Pending:
            state_ = State::Replayed;
            act.replayDown = true;
            return act;
        case State::Active:
            state_ = State::SwallowUp;
            act.closed = true;
            return act;
        case State::PassedThrough:
        case State::Replayed:
        case State::SwallowUp:
        case State::Idle:
            return act;
    }
    return act;
}

// ================================================================ VK helpers

bool isMouseTriggerVk(int vk) {
    return vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
}

bool isAllowedTriggerVk(int vk) {
    if (vk <= 0 || vk >= 256) return false;
    if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_CANCEL) return false;
    if (vk == VK_ESCAPE || vk == VK_RETURN || vk == VK_SPACE) return false;
    if (vk == VK_LWIN || vk == VK_RWIN) return false;
    if (vk == VK_INSERT) return false;
    if (vk >= VK_F3 && vk <= VK_F11) return false;
    if (vk >= 'A' && vk <= 'Z') return false;
    if (vk >= '0' && vk <= '9') return false;
    return true;
}

int sanitizeTriggerVk(int vk) {
    return isAllowedTriggerVk(vk) ? vk : VK_MBUTTON;
}

std::string triggerVkName(int vk) {
    switch (vk) {
        case VK_MBUTTON:  return "Orta fare tuşu";
        case VK_XBUTTON1: return "Yan fare 1 (Geri)";
        case VK_XBUTTON2: return "Yan fare 2 (İleri)";
        case VK_TAB:      return "Tab";
        case VK_CAPITAL:  return "Caps Lock";
        case VK_SHIFT:    return "Shift";
        case VK_LSHIFT:   return "Sol Shift";
        case VK_RSHIFT:   return "Sağ Shift";
        case VK_CONTROL:  return "Ctrl";
        case VK_LCONTROL: return "Sol Ctrl";
        case VK_RCONTROL: return "Sağ Ctrl";
        case VK_MENU:     return "Alt";
        case VK_LMENU:    return "Sol Alt";
        case VK_RMENU:    return "Sağ Alt";
        case VK_BACK:     return "Backspace";
        case VK_DELETE:   return "Delete";
        case VK_HOME:     return "Home";
        case VK_END:      return "End";
        case VK_PRIOR:    return "Page Up";
        case VK_NEXT:     return "Page Down";
        case VK_F1:       return "F1";
        case VK_F2:       return "F2";
        case VK_F12:      return "F12";
        default: break;
    }
    const UINT scan = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    if (scan != 0) {
        wchar_t wbuf[64]{};
        if (GetKeyNameTextW(static_cast<LONG>(scan << 16), wbuf, 64) > 0) {
            char u8[128]{};
            int n = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, u8, sizeof(u8), nullptr, nullptr);
            if (n > 1) return std::string(u8);
        }
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "Tuş 0x%02X", vk);
    return buf;
}

// ================================================================ HoldTrigger

HoldTrigger::~HoldTrigger() {
    shutdown();
}

void HoldTrigger::configure(bool enabled, int triggerVk) {
    triggerVk = sanitizeTriggerVk(triggerVk);
    const bool wantHook = enabled && isMouseTriggerVk(triggerVk);
    const bool hadHook = hookThread_.joinable();

    enabled_ = enabled;
    configuredVk_ = triggerVk;
    triggerVk_.store(triggerVk, std::memory_order_release);

    if (!enabled) {
        keyOpen_ = false;
        keyCancelled_ = false;
        mouseOpen_.store(false, std::memory_order_release);
        if (hadHook) stopHookThread();
        return;
    }

    if (wantHook) {
        keyOpen_ = false;
        keyCancelled_ = false;
        if (!hadHook) {
            startHookThread();
        } else {
            const DWORD tid = hookThreadId_.load(std::memory_order_acquire);
            if (tid != 0) {
                PostThreadMessageW(tid, kMsgConfigChanged, 0, 0);
            }
        }
    } else {
        mouseOpen_.store(false, std::memory_order_release);
        if (hadHook) stopHookThread();
    }
}

void HoldTrigger::setArmed(bool armed) {
    const bool prev = armed_.exchange(armed, std::memory_order_acq_rel);
    if (prev && !armed) {
        keyOpen_ = false;
        const DWORD tid = hookThreadId_.load(std::memory_order_acquire);
        if (tid != 0) {
            PostThreadMessageW(tid, kMsgWake, 0, 0);
        }
    }
}

void HoldTrigger::shutdown() {
    enabled_ = false;
    armed_.store(false, std::memory_order_release);
    mouseOpen_.store(false, std::memory_order_release);
    keyOpen_ = false;
    keyCancelled_ = false;
    stopHookThread();
}

bool HoldTrigger::isHeld() {
    if (!enabled_) return false;
    if (isMouseTriggerVk(configuredVk_)) {
        return mouseOpen_.load(std::memory_order_acquire);
    }

    const bool down = (GetAsyncKeyState(configuredVk_) & 0x8000) != 0;
    if (!down) {
        keyOpen_ = false;
        keyCancelled_ = false;
        keyDownMs_ = 0;
        return false;
    }
    if (keyCancelled_) {
        keyOpen_ = false;
        return false;
    }
    if (!keyOpen_) {
        const uint64_t nowMs = GetTickCount64();
        if (keyDownMs_ == 0) keyDownMs_ = nowMs;
        const bool ldown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        // A short tap keeps its normal meaning, like the mouse button
        if (armed_.load(std::memory_order_acquire) && !ldown && nowMs - keyDownMs_ >= holdMs_.load(std::memory_order_acquire)) {
            keyOpen_ = true;
        }
    } else if (!armed_.load(std::memory_order_acquire)) {
        keyOpen_ = false;
    }
    return keyOpen_;
}

void HoldTrigger::cancelCurrentHold() {
    if (isMouseTriggerVk(configuredVk_)) {
        cancelRequested_.store(true, std::memory_order_release);
        mouseOpen_.store(false, std::memory_order_release);
        const DWORD tid = hookThreadId_.load(std::memory_order_acquire);
        if (tid != 0) {
            PostThreadMessageW(tid, kMsgWake, 0, 0);
        }
    } else {
        keyOpen_ = false;
        keyCancelled_ = true;
    }
}

void HoldTrigger::startHookThread() {
    if (hookThread_.joinable()) return;
    hookThreadId_.store(0, std::memory_order_release);
    cancelRequested_.store(false, std::memory_order_release);
    mouseOpen_.store(false, std::memory_order_release);
    activeHookVk_.store(triggerVk_.load(std::memory_order_acquire), std::memory_order_release);

    senderStop_ = false;
    senderThread_ = std::thread(&HoldTrigger::senderMain, this);
    hookThread_ = std::thread(&HoldTrigger::hookThreadMain, this);
}

void HoldTrigger::stopHookThread() {
    if (!hookThread_.joinable()) return;
    // Wait briefly for hook thread to publish its thread id before posting WM_QUIT
    for (int i = 0; i < 100 && hookThreadId_.load(std::memory_order_acquire) == 0; ++i) {
        Sleep(2);
    }
    const DWORD tid = hookThreadId_.load(std::memory_order_acquire);
    if (tid != 0) {
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    }
    hookThread_.join();
    {
        std::lock_guard<std::mutex> lock(replayMutex_);
        senderStop_ = true;
    }
    replayCv_.notify_one();
    senderThread_.join();
    hookThreadId_.store(0, std::memory_order_release);
    mouseOpen_.store(false, std::memory_order_release);
}

void HoldTrigger::queueReplay(int bits, int vk) {
    {
        std::lock_guard<std::mutex> lock(replayMutex_);
        replays_.emplace_back(bits, vk);
    }
    replayCv_.notify_one();
}

void HoldTrigger::senderMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    std::unique_lock<std::mutex> lock(replayMutex_);
    while (true) {
        replayCv_.wait(lock, [this] { return senderStop_ || !replays_.empty(); });
        if (replays_.empty()) return; // Stopping, and nothing is held back any more
        const auto [bits, vk] = replays_.front();
        replays_.pop_front();
        lock.unlock();
        sendMouseButton(vk, (bits & 1) != 0, (bits & 2) != 0);
        lock.lock();
    }
}

void HoldTrigger::hookThreadMain() {
    MSG msg{};
    // Force creation of the thread message queue before publishing thread id
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    gesture_ = HoldGesture{};
    activeHookVk_.store(triggerVk_.load(std::memory_order_acquire), std::memory_order_release);
    g_hookInstance.store(this, std::memory_order_release);

    HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, &HoldTrigger::mouseHookProc, GetModuleHandleW(nullptr), 0);
    hookThreadId_.store(GetCurrentThreadId(), std::memory_order_release);

    if (!hook) {
        g_hookInstance.store(nullptr, std::memory_order_release);
        return;
    }

    // Every mouse move of the whole computer waits for this thread, so it must never queue behind the engine.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    UINT_PTR timerId = 0; // Runs only while a press is undecided
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        const bool undecided = gesture_.state() == HoldGesture::State::Pending;
        if (undecided && timerId == 0) {
            timerId = SetTimer(nullptr, 0, 15, nullptr);
        } else if (!undecided && timerId != 0) {
            KillTimer(nullptr, timerId);
            timerId = 0;
        }

        if (msg.message == kMsgConfigChanged) {
            const int newVk = triggerVk_.load(std::memory_order_acquire);
            const int oldVk = activeHookVk_.load(std::memory_order_acquire);
            if (newVk != oldVk) {
                const HoldActions act = gesture_.onDisarm();
                if (act.replayDown) {
                    queueReplay(1, oldVk);
                }
                if (act.closed) {
                    mouseOpen_.store(false, std::memory_order_release);
                }
                gesture_ = HoldGesture{};
                activeHookVk_.store(newVk, std::memory_order_release);
            }
            continue;
        }

        if (cancelRequested_.exchange(false, std::memory_order_acq_rel)) {
            const HoldActions act = gesture_.onDisarm();
            if (act.replayDown) {
                queueReplay(1, activeHookVk_.load(std::memory_order_acquire));
            }
            if (act.closed) {
                mouseOpen_.store(false, std::memory_order_release);
            }
        }

        if (!armed_.load(std::memory_order_acquire)) {
            const HoldActions act = gesture_.onDisarm();
            if (act.replayDown) {
                queueReplay(1, activeHookVk_.load(std::memory_order_acquire));
            }
            if (act.closed) {
                mouseOpen_.store(false, std::memory_order_release);
            }
        } else if (msg.message == WM_TIMER) {
            const HoldActions act = gesture_.onTick(GetTickCount64());
            if (act.opened) {
                mouseOpen_.store(true, std::memory_order_release);
            }
        }
    }

    // On shutdown, balance any held-back down before removing the hook.
    const HoldActions shutdownAct = gesture_.onDisarm();
    if (shutdownAct.replayDown) {
        queueReplay(1, activeHookVk_.load(std::memory_order_acquire));
    }
    mouseOpen_.store(false, std::memory_order_release);

    if (timerId != 0) KillTimer(nullptr, timerId);
    UnhookWindowsHookEx(hook);
    g_hookInstance.store(nullptr, std::memory_order_release);
}

LRESULT CALLBACK HoldTrigger::mouseHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    HoldTrigger* self = g_hookInstance.load(std::memory_order_acquire);
    if (nCode != HC_ACTION || !self || !lParam) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
    if (info->dwExtraInfo == kInjectedTag) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    const int vk = self->activeHookVk_.load(std::memory_order_relaxed);
    const uint64_t nowMs = GetTickCount64();

    if (wParam == WM_MOUSEMOVE) {
        if (self->gesture_.state() == HoldGesture::State::Pending) {
            const HoldActions act = self->gesture_.onMove(info->pt.x, info->pt.y, nowMs);
            if (act.opened) {
                self->mouseOpen_.store(true, std::memory_order_release);
            } else if (act.replayDown) {
                self->queueReplay(1, vk);
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    bool isDown = false;
    if (!matchesMouseEvent(vk, wParam, info->mouseData, isDown)) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (isDown) {
        const bool ldown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        const bool canArm = self->armed_.load(std::memory_order_acquire) && !ldown;
        self->gesture_.setHoldMs(self->holdMs_.load(std::memory_order_acquire));
        const HoldActions act = self->gesture_.onDown(info->pt.x, info->pt.y, nowMs, canArm);
        if (act.swallow) {
            PostThreadMessageW(GetCurrentThreadId(), kMsgWake, 0, 0); // Starts the hold timer
            return 1;
        }
    } else {
        const HoldActions act = self->gesture_.onUp(nowMs);
        if (act.closed) {
            self->mouseOpen_.store(false, std::memory_order_release);
        }
        if (act.replayClick) self->queueReplay(3, vk);
        if (act.replayUp) self->queueReplay(2, vk);
        if (act.swallow) {
            return 1;
        }
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

} // namespace input

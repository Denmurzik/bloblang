#include "hooks.hpp"

#include <cwchar>

namespace bloblang {

namespace {

constexpr uint64_t kKeyCaretThrottleMs        = 35;
constexpr uint64_t kSwitcherKeyDownThrottleMs = 40;
constexpr uint64_t kCaretEventThrottleMs      = 25;
constexpr uint64_t kNameChangeThrottleMs      = 50;

inline bool IsKeyDownAsync(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

inline bool IsShiftVk(DWORD vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
}

inline bool IsAltVk(DWORD vk) {
    return vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
}

inline bool IsCtrlVk(DWORD vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL;
}

inline bool IsWinVk(DWORD vk) {
    return vk == VK_LWIN || vk == VK_RWIN;
}

inline bool IsSingleKeySwitcherVk(DWORD vk) {
    return IsCtrlVk(vk) || IsShiftVk(vk) || IsAltVk(vk) || IsWinVk(vk) ||
           vk == VK_PAUSE || vk == VK_SCROLL;
}

inline bool IsPureModifierOrLockVk(DWORD vk) {
    return IsShiftVk(vk) || IsAltVk(vk) || IsCtrlVk(vk) || IsWinVk(vk) ||
           vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL ||
           vk == VK_PAUSE || vk == VK_APPS;
}

struct UwpCoreSearch {
    DWORD frame_tid = 0;
    DWORD frame_pid = 0;
    HWND visible_core = nullptr;
    HWND fallback_core = nullptr;
};

BOOL CALLBACK EnumUwpCoreWindowProc(HWND child, LPARAM lParam) {
    auto* ctx = reinterpret_cast<UwpCoreSearch*>(lParam);
    wchar_t cls[64] = {};
    if (GetClassNameW(child, cls, static_cast<int>(sizeof(cls) / sizeof(cls[0]))) <= 0) {
        return TRUE;
    }
    if (std::wcscmp(cls, L"Windows.UI.Core.CoreWindow") != 0) {
        return TRUE;
    }

    DWORD child_pid = 0;
    DWORD child_tid = GetWindowThreadProcessId(child, &child_pid);
    if (child_tid == 0) {
        return TRUE;
    }

    if (child_pid != ctx->frame_pid || child_tid != ctx->frame_tid) {
        if (IsWindowVisible(child)) {
            ctx->visible_core = child;
            return FALSE;
        }
        if (ctx->fallback_core == nullptr) {
            ctx->fallback_core = child;
        }
    }
    return TRUE;
}

HKL QueryForegroundHklInternal(HWND* out_hwnd) {
    HWND fg = GetForegroundWindow();
    if (fg == nullptr) {
        GUITHREADINFO gui{};
        gui.cbSize = sizeof(gui);
        if (GetGUIThreadInfo(0, &gui)) {
            HWND target = gui.hwndFocus ? gui.hwndFocus : gui.hwndActive;
            if (out_hwnd) {
                *out_hwnd = target;
            }
            if (target != nullptr) {
                DWORD tid = GetWindowThreadProcessId(target, nullptr);
                if (tid != 0) {
                    if (HKL hkl = GetKeyboardLayout(tid)) {
                        return hkl;
                    }
                }
            }
        } else if (out_hwnd) {
            *out_hwnd = nullptr;
        }
        return GetKeyboardLayout(0);
    }

    DWORD fg_pid = 0;
    DWORD fg_tid = GetWindowThreadProcessId(fg, &fg_pid);

    wchar_t cls[64] = {};
    if (GetClassNameW(fg, cls, static_cast<int>(sizeof(cls) / sizeof(cls[0]))) > 0 &&
        std::wcscmp(cls, L"ApplicationFrameWindow") == 0) {
        UwpCoreSearch search{};
        search.frame_tid = fg_tid;
        search.frame_pid = fg_pid;
        EnumChildWindows(fg, EnumUwpCoreWindowProc, reinterpret_cast<LPARAM>(&search));

        HWND core_hwnd = search.visible_core ? search.visible_core : search.fallback_core;
        if (core_hwnd != nullptr) {
            if (out_hwnd) {
                *out_hwnd = core_hwnd;
            }
            DWORD core_tid = GetWindowThreadProcessId(core_hwnd, nullptr);
            if (core_tid != 0) {
                if (HKL hkl = GetKeyboardLayout(core_tid)) {
                    return hkl;
                }
            }
        }
    }

    HWND effective_hwnd = fg;
    DWORD effective_tid = fg_tid;

    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    if (fg_tid != 0 && GetGUIThreadInfo(fg_tid, &gui) && gui.hwndFocus != nullptr) {
        effective_hwnd = gui.hwndFocus;
        DWORD focus_tid = GetWindowThreadProcessId(gui.hwndFocus, nullptr);
        if (focus_tid != 0) {
            effective_tid = focus_tid;
        }
    }

    if (out_hwnd) {
        *out_hwnd = effective_hwnd;
    }

    if (effective_tid != 0) {
        if (HKL hkl = GetKeyboardLayout(effective_tid)) {
            return hkl;
        }
    }
    if (fg_tid != 0 && fg_tid != effective_tid) {
        if (HKL hkl = GetKeyboardLayout(fg_tid)) {
            return hkl;
        }
    }
    return GetKeyboardLayout(0);
}

bool IsTaskbarInputIndicatorWindow(HWND hwnd) {
    if (hwnd == nullptr) {
        return false;
    }
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, static_cast<int>(sizeof(cls) / sizeof(cls[0]))) <= 0) {
        return false;
    }
    return std::wcsstr(cls, L"InputIndicator") != nullptr ||
           std::wcscmp(cls, L"TrayInputIndicatorWClass") == 0 ||
           std::wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           std::wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           std::wcscmp(cls, L"Windows.UI.Input.InputSite.WindowClass") == 0;
}

}  // namespace

struct InputHooks::Impl {
    HWND target_hwnd = nullptr;
    HHOOK kbd_hook = nullptr;
    HWINEVENTHOOK hook_foreground = nullptr;
    HWINEVENTHOOK hook_focus = nullptr;
    HWINEVENTHOOK hook_destroy = nullptr;
    HWINEVENTHOOK hook_hide = nullptr;
    HWINEVENTHOOK hook_object = nullptr;

    bool win_space_chord = false;
    uint64_t last_key_caret_ms = 0;
    uint64_t last_switcher_keydown_ms = 0;
    DWORD last_switcher_keydown_vk = 0;
    uint64_t last_caret_event_ms = 0;
    uint64_t last_name_change_ms = 0;

    static Impl* active;

    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook,
                                      DWORD event,
                                      HWND hwnd,
                                      LONG idObject,
                                      LONG idChild,
                                      DWORD eventThread,
                                      DWORD eventTime);
};

InputHooks::Impl* InputHooks::Impl::active = nullptr;

LRESULT CALLBACK InputHooks::Impl::LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    Impl* self = active;
    if (nCode == HC_ACTION && self != nullptr && self->target_hwnd != nullptr && lParam != 0) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        const DWORD vk = kb->vkCode;
        const bool is_keydown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const bool is_keyup   = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);

        if (is_keydown && vk == VK_CAPITAL) {
            PostMessageW(self->target_hwnd, WM_APP_CAPSLOCK, 0, 0);
        } else {
            bool layout_chord = false;

            const bool win_held   = IsKeyDownAsync(VK_LWIN) || IsKeyDownAsync(VK_RWIN);
            const bool shift_held = IsKeyDownAsync(VK_SHIFT) || IsKeyDownAsync(VK_LSHIFT) || IsKeyDownAsync(VK_RSHIFT);
            const bool alt_held   = IsKeyDownAsync(VK_MENU) || IsKeyDownAsync(VK_LMENU) || IsKeyDownAsync(VK_RMENU);
            const bool ctrl_held  = IsKeyDownAsync(VK_CONTROL) || IsKeyDownAsync(VK_LCONTROL) || IsKeyDownAsync(VK_RCONTROL);

            if (is_keydown && vk == VK_SPACE && win_held) {
                self->win_space_chord = true;
                layout_chord = true;
            } else if (is_keyup && IsWinVk(vk) && self->win_space_chord) {
                self->win_space_chord = false;
                layout_chord = true;
            } else if ((is_keydown || is_keyup) && IsShiftVk(vk) && (alt_held || ctrl_held)) {
                layout_chord = true;
            } else if ((is_keydown || is_keyup) && IsAltVk(vk) && shift_held) {
                layout_chord = true;
            } else if ((is_keydown || is_keyup) && IsCtrlVk(vk) && shift_held) {
                layout_chord = true;
            } else if (is_keydown && vk == VK_OEM_3 && (ctrl_held || alt_held || win_held)) {
                layout_chord = true;
            }

            if (layout_chord) {
                PostMessageW(self->target_hwnd, WM_APP_LAYOUT_CHANGE, 1, 0);
            } else if (IsSingleKeySwitcherVk(vk) && (is_keydown || is_keyup)) {
                // Single-key switchers (Punto Switcher on Left/Right Ctrl, Shift,
                // Alt, Win, Pause, Scroll Lock): fire immediately on keyup for
                // tap-on-release switchers, and throttle keydown auto-repeat.
                if (is_keyup) {
                    if (vk == self->last_switcher_keydown_vk) {
                        self->last_switcher_keydown_vk = 0;
                    }
                    PostMessageW(self->target_hwnd, WM_APP_LAYOUT_CHANGE, 1, 0);
                } else {
                    const uint64_t now = GetTickCount64();
                    if (vk != self->last_switcher_keydown_vk ||
                        now - self->last_switcher_keydown_ms >= kSwitcherKeyDownThrottleMs) {
                        self->last_switcher_keydown_vk = vk;
                        self->last_switcher_keydown_ms = now;
                        PostMessageW(self->target_hwnd, WM_APP_LAYOUT_CHANGE, 1, 0);
                    }
                }
            } else if ((is_keydown || is_keyup) && !IsPureModifierOrLockVk(vk)) {
                const uint64_t now = GetTickCount64();
                if (now - self->last_key_caret_ms >= kKeyCaretThrottleMs) {
                    self->last_key_caret_ms = now;
                    PostMessageW(self->target_hwnd, WM_APP_CARET_MOVED, 1, 0);
                }
            }
        }
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

void CALLBACK InputHooks::Impl::WinEventProc(HWINEVENTHOOK /*hook*/,
                                             DWORD event,
                                             HWND hwnd,
                                             LONG idObject,
                                             LONG idChild,
                                             DWORD /*eventThread*/,
                                             DWORD /*eventTime*/) {
    Impl* self = active;
    if (self == nullptr || self->target_hwnd == nullptr) {
        return;
    }

    switch (event) {
        case EVENT_SYSTEM_FOREGROUND:
        case EVENT_OBJECT_FOCUS: {
            PostMessageW(self->target_hwnd,
                         WM_APP_FOCUS_CHANGE,
                         reinterpret_cast<WPARAM>(hwnd),
                         static_cast<LPARAM>(event));
            break;
        }
        case EVENT_OBJECT_HIDE:
        case EVENT_OBJECT_DESTROY: {
            if (idObject == OBJID_WINDOW && idChild == CHILDID_SELF && hwnd != nullptr) {
                PostMessageW(self->target_hwnd,
                             WM_APP_FOCUS_CHANGE,
                             reinterpret_cast<WPARAM>(hwnd),
                             static_cast<LPARAM>(event));
            }
            break;
        }
        case EVENT_OBJECT_LOCATIONCHANGE: {
            if (idObject == OBJID_CARET) {
                const uint64_t now = GetTickCount64();
                if (now - self->last_caret_event_ms >= kCaretEventThrottleMs) {
                    self->last_caret_event_ms = now;
                    PostMessageW(self->target_hwnd,
                                 WM_APP_CARET_MOVED,
                                 0,
                                 reinterpret_cast<LPARAM>(hwnd));
                }
            }
            break;
        }
        case EVENT_OBJECT_NAMECHANGE: {
            if (IsTaskbarInputIndicatorWindow(hwnd)) {
                const uint64_t now = GetTickCount64();
                if (now - self->last_name_change_ms >= kNameChangeThrottleMs) {
                    self->last_name_change_ms = now;
                    PostMessageW(self->target_hwnd, WM_APP_LAYOUT_CHANGE, 0, 0);
                }
            }
            break;
        }
        default:
            break;
    }
}

InputHooks::InputHooks() : impl_(new Impl()) {}

InputHooks::~InputHooks() {
    Stop();
    delete impl_;
    impl_ = nullptr;
}

bool InputHooks::Start(HWND target_hwnd) {
    Stop();
    if (target_hwnd == nullptr || impl_ == nullptr) {
        return false;
    }

    impl_->target_hwnd              = target_hwnd;
    impl_->win_space_chord          = false;
    impl_->last_key_caret_ms        = 0;
    impl_->last_switcher_keydown_ms = 0;
    impl_->last_switcher_keydown_vk = 0;
    impl_->last_caret_event_ms      = 0;
    impl_->last_name_change_ms      = 0;
    Impl::active                    = impl_;

    impl_->kbd_hook = SetWindowsHookExW(
        WH_KEYBOARD_LL,
        &Impl::LowLevelKeyboardProc,
        GetModuleHandleW(nullptr),
        0);

    constexpr DWORD kFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    impl_->hook_foreground = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, &Impl::WinEventProc, 0, 0, kFlags);
    impl_->hook_focus = SetWinEventHook(
        EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS,
        nullptr, &Impl::WinEventProc, 0, 0, kFlags);
    impl_->hook_destroy = SetWinEventHook(
        EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY,
        nullptr, &Impl::WinEventProc, 0, 0, kFlags);
    impl_->hook_hide = SetWinEventHook(
        EVENT_OBJECT_HIDE, EVENT_OBJECT_HIDE,
        nullptr, &Impl::WinEventProc, 0, 0, kFlags);
    impl_->hook_object = SetWinEventHook(
        EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_NAMECHANGE,
        nullptr, &Impl::WinEventProc, 0, 0, kFlags);

    if (impl_->kbd_hook == nullptr ||
        impl_->hook_foreground == nullptr ||
        impl_->hook_focus == nullptr ||
        impl_->hook_destroy == nullptr ||
        impl_->hook_hide == nullptr ||
        impl_->hook_object == nullptr) {
        Stop();
        return false;
    }

    return true;
}

void InputHooks::Stop() {
    if (impl_ == nullptr) {
        return;
    }
    if (impl_->kbd_hook != nullptr) {
        UnhookWindowsHookEx(impl_->kbd_hook);
        impl_->kbd_hook = nullptr;
    }
    if (impl_->hook_foreground != nullptr) {
        UnhookWinEvent(impl_->hook_foreground);
        impl_->hook_foreground = nullptr;
    }
    if (impl_->hook_focus != nullptr) {
        UnhookWinEvent(impl_->hook_focus);
        impl_->hook_focus = nullptr;
    }
    if (impl_->hook_destroy != nullptr) {
        UnhookWinEvent(impl_->hook_destroy);
        impl_->hook_destroy = nullptr;
    }
    if (impl_->hook_hide != nullptr) {
        UnhookWinEvent(impl_->hook_hide);
        impl_->hook_hide = nullptr;
    }
    if (impl_->hook_object != nullptr) {
        UnhookWinEvent(impl_->hook_object);
        impl_->hook_object = nullptr;
    }
    if (Impl::active == impl_) {
        Impl::active = nullptr;
    }
    impl_->target_hwnd              = nullptr;
    impl_->win_space_chord          = false;
    impl_->last_switcher_keydown_ms = 0;
    impl_->last_switcher_keydown_vk = 0;
}

HKL InputHooks::GetCurrentForegroundHkl(HWND* out_hwnd) const {
    return QueryForegroundHklInternal(out_hwnd);
}

bool InputHooks::IsCapsLockOn() const {
    return (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
}

}  // namespace bloblang

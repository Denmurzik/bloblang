#include "caret.hpp"
#include "common.hpp"
#include "config.hpp"
#include "hooks.hpp"
#include "renderer.hpp"
#include "theme.hpp"
#include "tray.hpp"

#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace bloblang {
namespace {

enum TimerId : UINT_PTR {
    IDT_ANIM           = 1,
    IDT_LAYOUT_POLL    = 2,
    IDT_CAPS_CHECK     = 3,
    IDT_CAPS_RETURN    = 4,
    IDT_FOCUS_DEBOUNCE = 5,
    IDT_LAYOUT_WATCH   = 6,
};

// Delayed checks at 30ms, 100ms (30+70), 220ms (100+120) after a layout trigger.
inline constexpr UINT kLayoutPollStepsMs[]      = {30, 70, 120};
inline constexpr int kLayoutPollStepCount       = 3;
inline constexpr UINT kLayoutWatchIntervalMs    = 150;
inline constexpr DWORD kLayoutWatchIdleTimeoutMs = 5000;
inline constexpr int kFocusMoveThresholdPx      = 40;

class BlobLangApp {
public:
    bool Init(HINSTANCE hinst) {
        hinst_       = hinst;
        config_path_ = GetConfigPath();
        cfg_         = LoadConfig(config_path_);
        theme_       = LoadThemeColors(cfg_);

        caret_.Init();
        if (!renderer_.Init(hinst_)) {
            return false;
        }
        renderer_.SetConfig(cfg_);
        renderer_.SetTheme(theme_);

        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = StaticWndProc;
        wc.hInstance     = hinst_;
        wc.lpszClassName = kOwnerWindowClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        // Top-level hidden WS_OVERLAPPED window (never HWND_MESSAGE) so it receives
        // WM_DWMCOLORIZATIONCOLORCHANGED, WM_SETTINGCHANGE, and TaskbarCreated.
        hwnd_ = CreateWindowExW(
            0,
            kOwnerWindowClass,
            kAppName,
            WS_OVERLAPPED,
            0, 0, 0, 0,
            nullptr,
            nullptr,
            hinst_,
            this);
        if (!hwnd_) {
            return false;
        }

        msg_taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
        msg_restore_tray_    = RegisterWindowMessageW(kRestoreTrayMsgName);

        hooks_.Start(hwnd_);

        HWND fg           = nullptr;
        current_hkl_      = hooks_.GetCurrentForegroundHkl(&fg);
        current_hkl_hwnd_ = fg;
        current_label_    = ResolveLayoutLabel(current_hkl_, cfg_);

        if (cfg_.show_tray_icon) {
            tray_.Init(hwnd_, theme_, current_label_, paused_);
        }
        return true;
    }

    int RunMessageLoop() {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

    void Shutdown() {
        if (hwnd_) {
            StopAllTimers();
        }
        hooks_.Stop();
        tray_.Shutdown();
        renderer_.Shutdown();
        caret_.Shutdown();
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        if (hinst_) {
            UnregisterClassW(kOwnerWindowClass, hinst_);
        }
    }

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        BlobLangApp* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self     = static_cast<BlobLangApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            if (self) {
                self->hwnd_ = hwnd;
            }
        } else {
            self = reinterpret_cast<BlobLangApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (self) {
            return self->WndProc(hwnd, msg, wParam, lParam);
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg_taskbar_created_ != 0 && msg == msg_taskbar_created_) {
            if (cfg_.show_tray_icon) {
                tray_.OnTaskbarCreated(theme_, current_label_, paused_);
            }
            return 0;
        }
        if (msg_restore_tray_ != 0 && msg == msg_restore_tray_) {
            if (!cfg_.show_tray_icon) {
                cfg_.show_tray_icon = true;
                SaveConfig(config_path_, cfg_);
                tray_.Init(hwnd_, theme_, current_label_, paused_);
            }
            return 0;
        }

        switch (msg) {
            case WM_TIMER:
                OnTimer(static_cast<UINT_PTR>(wParam));
                return 0;

            case WM_APP_LAYOUT_CHANGE:
                ArmLayoutWatch();
                OnLayoutChangeMsg(wParam);
                return 0;

            case WM_APP_CAPSLOCK:
                SetTimer(hwnd_, IDT_CAPS_CHECK, 20, nullptr);
                return 0;

            case WM_APP_FOCUS_CHANGE:
                OnFocusChangeMsg(wParam, lParam);
                return 0;

            case WM_APP_CARET_MOVED:
                ArmLayoutWatch();
                OnCaretMoved();
                return 0;

            case WM_APP_CONFIG_RELOAD:
                ReloadConfig();
                return 0;

            case WM_APP_THEME_CHANGE:
            case WM_DWMCOLORIZATIONCOLORCHANGED:
                RefreshTheme();
                return 0;

            case WM_SETTINGCHANGE:
                if (lParam == 0 ||
                    lstrcmpiW(reinterpret_cast<LPCWSTR>(lParam), L"ImmersiveColorSet") == 0) {
                    RefreshTheme();
                }
                return 0;

            case WM_APP_TRAY:
                OnTrayMessage(lParam);
                return 0;

            case WM_COMMAND:
                OnCommand(LOWORD(wParam));
                return 0;

            case WM_DESTROY:
                StopAllTimers();
                hwnd_ = nullptr;
                PostQuitMessage(0);
                return 0;

            default:
                break;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void EnsureAnimTimer() {
        if (hwnd_ && !anim_timer_active_ && renderer_.IsAnimating()) {
            if (SetTimer(hwnd_, IDT_ANIM, 16, nullptr) != 0) {
                anim_timer_active_ = true;
            }
        }
    }

    void StopAnimTimer() {
        if (hwnd_ && anim_timer_active_) {
            KillTimer(hwnd_, IDT_ANIM);
            anim_timer_active_ = false;
        }
    }

    void StopLayoutPollTimer() {
        if (hwnd_) {
            KillTimer(hwnd_, IDT_LAYOUT_POLL);
        }
        layout_poll_step_ = 0;
    }

    void ArmLayoutWatch() {
        if (hwnd_ && !layout_watch_active_) {
            if (SetTimer(hwnd_, IDT_LAYOUT_WATCH, kLayoutWatchIntervalMs, nullptr) != 0) {
                layout_watch_active_ = true;
            }
        }
    }

    void StopLayoutWatch() {
        if (hwnd_ && layout_watch_active_) {
            KillTimer(hwnd_, IDT_LAYOUT_WATCH);
            layout_watch_active_ = false;
        }
    }

    void StopAllTimers() {
        if (!hwnd_) return;
        StopAnimTimer();
        StopLayoutPollTimer();
        StopLayoutWatch();
        KillTimer(hwnd_, IDT_CAPS_CHECK);
        KillTimer(hwnd_, IDT_CAPS_RETURN);
        KillTimer(hwnd_, IDT_FOCUS_DEBOUNCE);
    }

    void ArmCapsReturnTimer(bool was_visible) {
        if (!hwnd_) return;
        const int total_ms =
            std::max(100, cfg_.display_duration_ms + (was_visible ? 0 : cfg_.fade_in_ms));
        SetTimer(hwnd_, IDT_CAPS_RETURN, static_cast<UINT>(total_ms), nullptr);
    }

    static HWND ResolveRootWindow(HWND hwnd) {
        if (hwnd != nullptr) {
            if (HWND root = GetAncestor(hwnd, GA_ROOT)) {
                return root;
            }
            return hwnd;
        }
        return GetForegroundWindow();
    }

    void ClearPillAnchor() {
        pill_anchor_hwnd_       = nullptr;
        pill_anchor_root_hwnd_  = nullptr;
        pill_anchored_to_caret_ = false;
    }

    void SetPillAnchor(const CaretResult& res) {
        pill_anchor_hwnd_       = res.hwnd;
        pill_anchor_root_hwnd_  = ResolveRootWindow(res.hwnd);
        pill_anchored_to_caret_ = (res.source != CaretSource::MouseFallback);
    }

    void ShowPill(const PillContent& content, const CaretResult& res, bool persistent) {
        renderer_.ShowAt(content, res.rect, persistent);
        SetPillAnchor(res);
        EnsureAnimTimer();
    }

    void HidePillSoft() {
        renderer_.Hide(false);
        if (!renderer_.IsVisible()) {
            StopAnimTimer();
            ClearPillAnchor();
        } else {
            EnsureAnimTimer();
        }
    }

    void HidePillImmediate() {
        if (hwnd_) {
            KillTimer(hwnd_, IDT_CAPS_RETURN);
        }
        persistent_caps_active_ = false;
        renderer_.Hide(true);
        StopAnimTimer();
        ClearPillAnchor();
        last_editable_hwnd_  = nullptr;
        has_last_focus_rect_ = false;
    }

    void OnFocusChangeMsg(WPARAM wParam, LPARAM lParam) {
        const HWND event_hwnd = reinterpret_cast<HWND>(wParam);
        const DWORD event     = static_cast<DWORD>(lParam);

        if (event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_DESTROY) {
            if (renderer_.IsVisible() && pill_anchored_to_caret_) {
                const bool anchor_gone =
                    (event_hwnd != nullptr &&
                     (event_hwnd == pill_anchor_hwnd_ || event_hwnd == pill_anchor_root_hwnd_)) ||
                    (pill_anchor_root_hwnd_ != nullptr &&
                     (!IsWindow(pill_anchor_root_hwnd_) || !IsWindowVisible(pill_anchor_root_hwnd_)));
                if (anchor_gone) {
                    HidePillImmediate();
                }
            }
            return;
        }

        if (event == EVENT_SYSTEM_FOREGROUND) {
            if (renderer_.IsVisible() && pill_anchored_to_caret_) {
                const HWND new_root = ResolveRootWindow(event_hwnd);
                const bool old_gone = pill_anchor_root_hwnd_ != nullptr &&
                                      (!IsWindow(pill_anchor_root_hwnd_) ||
                                       !IsWindowVisible(pill_anchor_root_hwnd_));
                if (old_gone) {
                    HidePillImmediate();
                } else if (pill_anchor_root_hwnd_ != nullptr && new_root != pill_anchor_root_hwnd_) {
                    if (hwnd_) {
                        KillTimer(hwnd_, IDT_CAPS_RETURN);
                    }
                    persistent_caps_active_ = false;
                    ClearPillAnchor();
                    HidePillSoft();
                }
            }
        }

        ArmLayoutWatch();
        SetTimer(hwnd_, IDT_FOCUS_DEBOUNCE, 45, nullptr);
    }

    void OnAnimTick() {
        if (renderer_.IsVisible() && pill_anchored_to_caret_ && pill_anchor_root_hwnd_ != nullptr) {
            if (!IsWindow(pill_anchor_root_hwnd_) ||
                !IsWindowVisible(pill_anchor_root_hwnd_) ||
                GetForegroundWindow() != pill_anchor_root_hwnd_) {
                HidePillImmediate();
                return;
            }
        }
        if (!renderer_.TickAnimation(GetTickCount64())) {
            StopAnimTimer();
            if (!renderer_.IsVisible()) {
                ClearPillAnchor();
            }
        }
    }

    void OnTimer(UINT_PTR timer_id) {
        switch (timer_id) {
            case IDT_ANIM:
                OnAnimTick();
                break;

            case IDT_LAYOUT_POLL:
                KillTimer(hwnd_, IDT_LAYOUT_POLL);
                if (CheckAndHandleLayoutChange()) {
                    layout_poll_step_ = 0;
                } else {
                    ++layout_poll_step_;
                    if (layout_poll_step_ < kLayoutPollStepCount) {
                        SetTimer(hwnd_, IDT_LAYOUT_POLL,
                                 kLayoutPollStepsMs[layout_poll_step_], nullptr);
                    } else {
                        layout_poll_step_ = 0;
                    }
                }
                break;

            case IDT_CAPS_CHECK:
                KillTimer(hwnd_, IDT_CAPS_CHECK);
                OnCapsCheck();
                break;

            case IDT_CAPS_RETURN:
                KillTimer(hwnd_, IDT_CAPS_RETURN);
                OnCapsReturn();
                break;

            case IDT_FOCUS_DEBOUNCE:
                KillTimer(hwnd_, IDT_FOCUS_DEBOUNCE);
                OnFocusDebounced();
                break;

            case IDT_LAYOUT_WATCH:
                OnLayoutWatchTick();
                break;

            default:
                break;
        }
    }

    void OnLayoutWatchTick() {
        LASTINPUTINFO lii{};
        lii.cbSize = sizeof(lii);
        if (GetLastInputInfo(&lii) &&
            (GetTickCount() - lii.dwTime) > kLayoutWatchIdleTimeoutMs) {
            StopLayoutWatch();
            return;
        }

        HWND fg       = nullptr;
        const HKL hkl = hooks_.GetCurrentForegroundHkl(&fg);
        if (hkl != nullptr && hkl != current_hkl_ &&
            fg != nullptr && fg == current_hkl_hwnd_) {
            CheckAndHandleLayoutChange();
        }
    }

    void OnLayoutChangeMsg(WPARAM wParam) {
        if (CheckAndHandleLayoutChange()) {
            StopLayoutPollTimer();
            return;
        }
        if (wParam == 1) {
            layout_poll_step_ = 0;
            SetTimer(hwnd_, IDT_LAYOUT_POLL, kLayoutPollStepsMs[0], nullptr);
        }
    }

    bool CheckAndHandleLayoutChange() {
        HWND fg       = nullptr;
        const HKL hkl = hooks_.GetCurrentForegroundHkl(&fg);
        if (!hkl || hkl == current_hkl_) {
            return false;
        }
        if (current_hkl_hwnd_ != nullptr && fg != current_hkl_hwnd_) {
            return false;
        }

        current_hkl_      = hkl;
        current_hkl_hwnd_ = fg;
        current_label_    = ResolveLayoutLabel(hkl, cfg_);
        if (cfg_.show_tray_icon) {
            tray_.UpdateVisual(theme_, current_label_, paused_);
        }

        if (paused_) {
            return true;
        }

        const CaretResult res = caret_.Resolve(cfg_.mouse_fallback);
        if (res.valid) {
            KillTimer(hwnd_, IDT_CAPS_RETURN);
            persistent_caps_active_ = false;
            const bool was_visible  = renderer_.IsVisible();
            ShowPill(PillContent{PillKind::Layout, current_label_}, res, false);

            if (res.is_editable) {
                last_editable_hwnd_  = res.hwnd ? res.hwnd : fg;
                last_focus_rect_     = res.rect;
                has_last_focus_rect_ = true;

                if (cfg_.show_caps_lock && hooks_.IsCapsLockOn()) {
                    ArmCapsReturnTimer(was_visible);
                }
            }
        }
        return true;
    }

    void OnCapsCheck() {
        KillTimer(hwnd_, IDT_CAPS_RETURN);

        if (hooks_.IsCapsLockOn()) {
            if (!cfg_.show_caps_lock || paused_) {
                return;
            }
            const CaretResult res = caret_.Resolve(cfg_.mouse_fallback);
            if (res.valid && res.is_editable) {
                persistent_caps_active_ = true;
                last_editable_hwnd_     = res.hwnd;
                last_focus_rect_        = res.rect;
                has_last_focus_rect_    = true;
                ShowPill(PillContent{PillKind::CapsLock, L""}, res, true);
            } else if (res.valid) {
                persistent_caps_active_ = false;
                ShowPill(PillContent{PillKind::CapsLock, L""}, res, false);
            }
        } else {
            persistent_caps_active_ = false;
            if (renderer_.IsVisible() && renderer_.CurrentContent().kind == PillKind::CapsLock) {
                HidePillSoft();
            }
        }
    }

    void OnCapsReturn() {
        if (paused_ || !cfg_.show_caps_lock || !hooks_.IsCapsLockOn()) {
            return;
        }
        const CaretResult res = caret_.Resolve(false);
        if (res.valid && res.is_editable) {
            persistent_caps_active_ = true;
            last_editable_hwnd_     = res.hwnd;
            last_focus_rect_        = res.rect;
            has_last_focus_rect_    = true;
            ShowPill(PillContent{PillKind::CapsLock, L""}, res, true);
        }
    }

    void OnFocusDebounced() {
        HWND fg           = nullptr;
        const HKL hkl     = hooks_.GetCurrentForegroundHkl(&fg);
        current_hkl_hwnd_ = fg;
        bool hkl_changed  = false;
        if (hkl && hkl != current_hkl_) {
            current_hkl_   = hkl;
            current_label_ = ResolveLayoutLabel(hkl, cfg_);
            if (cfg_.show_tray_icon) {
                tray_.UpdateVisual(theme_, current_label_, paused_);
            }
            hkl_changed = true;
        }

        if (paused_) {
            return;
        }

        // Never use mouse fallback on focus changes.
        const CaretResult res = caret_.Resolve(false);
        if (res.valid && res.is_editable) {
            HWND target_hwnd   = res.hwnd ? res.hwnd : fg;
            const bool caps_on = cfg_.show_caps_lock && hooks_.IsCapsLockOn();

            if (hkl_changed) {
                KillTimer(hwnd_, IDT_CAPS_RETURN);
                persistent_caps_active_ = false;
                last_editable_hwnd_     = target_hwnd;
                last_focus_rect_        = res.rect;
                has_last_focus_rect_    = true;
                const bool was_visible  = renderer_.IsVisible();
                ShowPill(PillContent{PillKind::Layout, current_label_}, res, false);
                if (caps_on) {
                    ArmCapsReturnTimer(was_visible);
                }
            } else if (caps_on) {
                KillTimer(hwnd_, IDT_CAPS_RETURN);
                persistent_caps_active_ = true;
                last_editable_hwnd_     = target_hwnd;
                last_focus_rect_        = res.rect;
                has_last_focus_rect_    = true;
                ShowPill(PillContent{PillKind::CapsLock, L""}, res, true);
            } else if (cfg_.show_on_focus) {
                const bool moved_far = !has_last_focus_rect_ ||
                    std::abs(res.rect.left - last_focus_rect_.left) > kFocusMoveThresholdPx ||
                    std::abs(res.rect.top - last_focus_rect_.top) > kFocusMoveThresholdPx;
                if (target_hwnd != last_editable_hwnd_ || moved_far) {
                    last_editable_hwnd_  = target_hwnd;
                    last_focus_rect_     = res.rect;
                    has_last_focus_rect_ = true;
                    ShowPill(PillContent{PillKind::Layout, current_label_}, res, false);
                }
            }
        } else {
            KillTimer(hwnd_, IDT_CAPS_RETURN);
            if (pill_anchored_to_caret_ || persistent_caps_active_) {
                persistent_caps_active_ = false;
                ClearPillAnchor();
                if (renderer_.IsVisible()) {
                    HidePillSoft();
                }
            }
            last_editable_hwnd_  = nullptr;
            has_last_focus_rect_ = false;
        }
    }

    void OnCaretMoved() {
        // Zero work when hidden.
        if (!renderer_.IsVisible()) {
            return;
        }

        const CaretResult res = caret_.Resolve(false);
        if (res.valid && res.is_editable) {
            renderer_.MoveTo(res.rect);
            last_focus_rect_     = res.rect;
            has_last_focus_rect_ = true;
        } else if (persistent_caps_active_ && !caret_.IsForegroundEditable()) {
            persistent_caps_active_ = false;
            ClearPillAnchor();
            HidePillSoft();
        }
    }

    void RefreshTheme() {
        theme_ = LoadThemeColors(cfg_);
        renderer_.SetTheme(theme_);
        if (cfg_.show_tray_icon) {
            tray_.UpdateVisual(theme_, current_label_, paused_);
        }
    }

    void ReloadConfig() {
        const bool prev_show_tray = cfg_.show_tray_icon;
        cfg_                      = LoadConfig(config_path_);
        theme_                    = LoadThemeColors(cfg_);
        renderer_.SetConfig(cfg_);
        renderer_.SetTheme(theme_);
        current_label_ = ResolveLayoutLabel(current_hkl_, cfg_);

        if (cfg_.show_tray_icon && !prev_show_tray) {
            tray_.Init(hwnd_, theme_, current_label_, paused_);
        } else if (!cfg_.show_tray_icon && prev_show_tray) {
            tray_.Shutdown();
        } else if (cfg_.show_tray_icon) {
            tray_.UpdateVisual(theme_, current_label_, paused_);
        }

        if (!cfg_.show_caps_lock && persistent_caps_active_) {
            KillTimer(hwnd_, IDT_CAPS_RETURN);
            persistent_caps_active_ = false;
            if (renderer_.IsVisible() && renderer_.CurrentContent().kind == PillKind::CapsLock) {
                HidePillSoft();
            }
        }
    }

    void OnTrayMessage(LPARAM lParam) {
        const UINT tray_msg = LOWORD(lParam);
        if (tray_msg == WM_RBUTTONUP || tray_msg == WM_CONTEXTMENU || tray_msg == WM_LBUTTONUP) {
            tray_.ShowContextMenu(hwnd_,
                                  paused_,
                                  IsAutostartEnabled(),
                                  cfg_.show_caps_lock,
                                  cfg_.mouse_fallback);
        }
    }

    void OnCommand(UINT cmd_id) {
        switch (cmd_id) {
            case IDM_PAUSE:
                paused_ = !paused_;
                if (paused_) {
                    HidePillImmediate();
                }
                if (cfg_.show_tray_icon) {
                    tray_.UpdateVisual(theme_, current_label_, paused_);
                }
                break;

            case IDM_AUTOSTART:
                SetAutostartEnabled(!IsAutostartEnabled());
                break;

            case IDM_CAPSLOCK:
                cfg_.show_caps_lock = !cfg_.show_caps_lock;
                SaveConfig(config_path_, cfg_);
                renderer_.SetConfig(cfg_);
                if (!cfg_.show_caps_lock) {
                    KillTimer(hwnd_, IDT_CAPS_RETURN);
                    persistent_caps_active_ = false;
                    if (renderer_.IsVisible() &&
                        renderer_.CurrentContent().kind == PillKind::CapsLock) {
                        HidePillSoft();
                    }
                } else if (!paused_ && hooks_.IsCapsLockOn()) {
                    SetTimer(hwnd_, IDT_CAPS_CHECK, 20, nullptr);
                }
                break;

            case IDM_MOUSE_FALLBACK:
                cfg_.mouse_fallback = !cfg_.mouse_fallback;
                SaveConfig(config_path_, cfg_);
                renderer_.SetConfig(cfg_);
                break;

            case IDM_OPEN_CONFIG:
                EnsureConfigFileExists(config_path_, cfg_);
                ShellExecuteW(nullptr, L"open", config_path_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                break;

            case IDM_RELOAD_CONFIG:
                ReloadConfig();
                break;

            case IDM_HIDE_TRAY:
                cfg_.show_tray_icon = false;
                SaveConfig(config_path_, cfg_);
                tray_.Shutdown();
                break;

            case IDM_EXIT:
                if (hwnd_) {
                    DestroyWindow(hwnd_);
                }
                break;

            default:
                break;
        }
    }

    HINSTANCE hinst_          = nullptr;
    HWND hwnd_                = nullptr;
    UINT msg_taskbar_created_ = 0;
    UINT msg_restore_tray_    = 0;

    std::wstring config_path_;
    Config cfg_{};
    ThemeColors theme_{};

    CaretResolver caret_;
    PillRenderer renderer_;
    InputHooks hooks_;
    TrayIcon tray_;

    HKL current_hkl_       = nullptr;
    HWND current_hkl_hwnd_ = nullptr;
    std::wstring current_label_;
    bool paused_                 = false;
    bool anim_timer_active_      = false;
    bool layout_watch_active_    = false;
    bool persistent_caps_active_ = false;
    int layout_poll_step_        = 0;

    HWND last_editable_hwnd_  = nullptr;
    RECT last_focus_rect_{};
    bool has_last_focus_rect_ = false;

    HWND pill_anchor_hwnd_      = nullptr;
    HWND pill_anchor_root_hwnd_ = nullptr;
    bool pill_anchored_to_caret_ = false;
};

}  // namespace
}  // namespace bloblang

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HANDLE single_mutex = CreateMutexW(nullptr, FALSE, bloblang::kSingleInstanceMutex);
    if (!single_mutex) {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(bloblang::kOwnerWindowClass, nullptr)) {
            const UINT restore_msg = RegisterWindowMessageW(bloblang::kRestoreTrayMsgName);
            if (restore_msg != 0) {
                PostMessageW(existing, restore_msg, 0, 0);
            }
        }
        CloseHandle(single_mutex);
        return 0;
    }

    const HRESULT hr_com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int exit_code = 0;
    {
        bloblang::BlobLangApp app;
        if (app.Init(hInstance)) {
            exit_code = app.RunMessageLoop();
        } else {
            exit_code = 1;
        }
        app.Shutdown();
    }

    if (SUCCEEDED(hr_com)) {
        CoUninitialize();
    }
    CloseHandle(single_mutex);
    return exit_code;
}

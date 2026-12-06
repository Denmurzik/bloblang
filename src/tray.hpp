#pragma once
#include "common.hpp"
#include <string>

namespace bloblang {

class TrayIcon {
public:
    TrayIcon();
    ~TrayIcon();
    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    bool Init(HWND owner_hwnd, const ThemeColors& theme, const std::wstring& label, bool paused);
    void Shutdown();
    void UpdateVisual(const ThemeColors& theme, const std::wstring& label, bool paused);
    void ShowContextMenu(HWND owner_hwnd, bool paused, bool autostart, bool caps_lock, bool mouse_fallback);
    void OnTaskbarCreated(const ThemeColors& theme, const std::wstring& label, bool paused);

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace bloblang

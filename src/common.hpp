#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cstdint>
#include <string>
#include <unordered_map>

namespace bloblang {

inline constexpr wchar_t kAppName[]             = L"BlobLang";
inline constexpr wchar_t kSingleInstanceMutex[] = L"Local\\BlobLang_SingleInstance_Mutex";
inline constexpr wchar_t kAutostartRegValue[]   = L"BlobLang";
inline constexpr wchar_t kConfigFileName[]      = L"config.toml";
inline constexpr wchar_t kOwnerWindowClass[]    = L"BlobLangOwnerWindow";
inline constexpr wchar_t kRestoreTrayMsgName[]  = L"BlobLang_RestoreTray";

struct ColorRgba {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;

    bool operator==(const ColorRgba&) const = default;
};

struct ThemeColors {
    ColorRgba background{};
    ColorRgba foreground{};
    ColorRgba shadow{};
    bool apps_use_light_theme = false;

    bool operator==(const ThemeColors&) const = default;
};

struct Config {
    int display_duration_ms = 1500;
    int fade_in_ms          = 90;
    int fade_out_ms         = 180;
    float pill_height_dip   = 23.0f;
    float font_size_dip     = 12.5f;
    float offset_x_dip      = 0.0f;
    float offset_y_dip      = 4.0f;
    bool show_on_focus      = true;
    bool show_caps_lock     = true;
    bool mouse_fallback     = true;
    bool show_tray_icon     = true;
    bool use_theme_accent   = true;
    std::wstring custom_accent_hex;
    std::unordered_map<uint16_t, std::wstring> custom_labels;
};

enum class CaretSource {
    None,
    Win32,
    Msaa,
    Uia,
    MouseFallback,
};

struct CaretResult {
    RECT rect{};
    bool valid         = false;
    bool is_editable   = false;
    CaretSource source = CaretSource::None;
    HWND hwnd          = nullptr;
};

enum class PillKind {
    Layout,
    CapsLock,
};

struct PillContent {
    PillKind kind = PillKind::Layout;
    std::wstring text;

    bool operator==(const PillContent&) const = default;
};

enum AppMessage : UINT {
    WM_APP_TRAY          = WM_APP + 1,
    WM_APP_LAYOUT_CHANGE = WM_APP + 2,
    WM_APP_CAPSLOCK      = WM_APP + 3,
    WM_APP_FOCUS_CHANGE  = WM_APP + 4,
    WM_APP_CARET_MOVED   = WM_APP + 5,
    WM_APP_CONFIG_RELOAD = WM_APP + 6,
    WM_APP_THEME_CHANGE  = WM_APP + 7,
};

enum TrayCommand : UINT {
    IDM_PAUSE          = 1001,
    IDM_AUTOSTART      = 1002,
    IDM_CAPSLOCK       = 1003,
    IDM_MOUSE_FALLBACK = 1004,
    IDM_OPEN_CONFIG    = 1005,
    IDM_RELOAD_CONFIG  = 1006,
    IDM_EXIT           = 1007,
    IDM_HIDE_TRAY      = 1008,
};

}  // namespace bloblang

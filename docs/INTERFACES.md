# BlobLang Module Interface Contract (C++20 / MinGW UCRT64)

All modules include `"common.hpp"` (`namespace bloblang`) and compile with:
`g++ -std=c++20 -O2 -Wall -Wextra -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DUNICODE -D_UNICODE`

**Binary-size & static-link rules (from MinGW UCRT64 recon):**
- NEVER use `<thread>`, `<mutex>`, `<iostream>`, or `<fstream>` in `src/` (keeps stripped `BlobLang.exe` ~200–350 KB with 0 MSYS DLLs). Use Win32 APIs (`CreateFileW`/`ReadFile`/`WriteFile`, `SRWLOCK`, `PostMessageW`, `SetTimer`).
- When linking `oleacc` + `uuid`, `-luuid` MUST appear BEFORE `-loleacc`.

---

## 1. `src/config.hpp` / `src/config.cpp`
```cpp
#pragma once
#include "common.hpp"
#include <string>
#include <string_view>

namespace bloblang {

std::wstring GetConfigPath();
Config ParseConfigToml(std::string_view utf8_toml);
std::string SerializeConfigToml(const Config& cfg);
Config LoadConfig(const std::wstring& path);
bool SaveConfig(const std::wstring& path, const Config& cfg);
bool EnsureConfigFileExists(const std::wstring& path, const Config& cfg);
bool IsAutostartEnabled();
bool SetAutostartEnabled(bool enable);

}  // namespace bloblang
```

## 2. `src/theme.hpp` / `src/theme.cpp`
```cpp
#pragma once
#include "common.hpp"
#include <cstdint>
#include <string>
#include <string_view>

namespace bloblang {

bool ParseHexColor(std::wstring_view hex, ColorRgba& out);
ColorRgba DecodeDwmAbgr(uint32_t abgr);
double RelativeLuminance(ColorRgba c);
ColorRgba PickContrastForeground(ColorRgba bg);
ThemeColors LoadThemeColors(const Config& cfg);
std::wstring ResolveLangIdLabel(uint16_t lang_id, const Config& cfg);
std::wstring ResolveLayoutLabel(HKL hkl, const Config& cfg);

}  // namespace bloblang
```

## 3. `src/caret.hpp` / `src/caret.cpp`
```cpp
#pragma once
#include "common.hpp"

namespace bloblang {

POINT ComputePillPlacement(const RECT& caret_rect,
                           const RECT& monitor_work_area,
                           int pill_w,
                           int pill_h,
                           int offset_x,
                           int offset_y,
                           int shadow_pad);

class CaretResolver {
public:
    CaretResolver();
    ~CaretResolver();
    CaretResolver(const CaretResolver&) = delete;
    CaretResolver& operator=(const CaretResolver&) = delete;

    bool Init();
    void Shutdown();
    CaretResult Resolve(bool allow_mouse_fallback);
    bool IsForegroundEditable();

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace bloblang
```

## 4. `src/renderer.hpp` / `src/renderer.cpp`
```cpp
#pragma once
#include "common.hpp"
#include <cstdint>

namespace bloblang {

class PillRenderer {
public:
    PillRenderer();
    ~PillRenderer();
    PillRenderer(const PillRenderer&) = delete;
    PillRenderer& operator=(const PillRenderer&) = delete;

    bool Init(HINSTANCE hinst);
    void Shutdown();
    void SetTheme(const ThemeColors& theme);
    void SetConfig(const Config& cfg);

    void ShowAt(const PillContent& content, const RECT& anchor_rect, bool persistent);
    void MoveTo(const RECT& anchor_rect);
    void Hide(bool immediate = false);

    bool IsVisible() const;
    bool IsAnimating() const;
    PillContent CurrentContent() const;
    bool TickAnimation(uint64_t now_ms);
    HWND WindowHandle() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace bloblang
```

## 5. `src/hooks.hpp` / `src/hooks.cpp`
```cpp
#pragma once
#include "common.hpp"

namespace bloblang {

class InputHooks {
public:
    InputHooks();
    ~InputHooks();
    InputHooks(const InputHooks&) = delete;
    InputHooks& operator=(const InputHooks&) = delete;

    bool Start(HWND target_hwnd);
    void Stop();

    HKL GetCurrentForegroundHkl(HWND* out_hwnd = nullptr) const;
    bool IsCapsLockOn() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace bloblang
```

## 6. `src/tray.hpp` / `src/tray.cpp`
```cpp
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
```

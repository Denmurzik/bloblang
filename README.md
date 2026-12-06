# BlobLang

**Native macOS Sonoma–style floating keyboard layout & Caps Lock (`⇪`) pill for Windows 11.**

BlobLang displays a crisp, non-intrusive rounded capsule right beside the active text caret whenever you switch keyboard layouts or focus an editable text field — automatically tinted with your live Windows 11 theme accent color.

![BlobLang preview](assets/preview.png)

[Русский обзор](#русский-краткий-обзор) • [Features](#features) • [Usage & System Tray](#usage--system-tray) • [Configuration](#configuration) • [Build from Source](#build-from-source)

---

## Features

- **macOS Sonoma Caret Pill:** Displays uppercase native-script 2-letter layout labels (`EN`, `РУ`, `УК`, `DE`, `FR`, `ES`, etc.) right beneath the active text caret, flipping cleanly above the caret near screen edges.
- **Standard & Third-Party Layout Switchers:** Instantaneous detection across Windows built-in shortcuts (`Win+Space`, `Alt+Shift`, `Ctrl+Shift`), the Windows taskbar language switcher, and third-party switchers including **Punto Switcher** (Left Ctrl / Right Ctrl / Shift tap, Pause / Scroll Lock, and automatic word-switch), **AutoHotkey**, and Caramba Switcher — while maintaining 0% idle CPU.
- **Persistent Caps Lock (`⇪`) Indicator:** While Caps Lock is active inside an editable text field, a crisp GDI+ vector `⇪` pill stays anchored beside the caret and smoothly tracks typing; switching layouts temporarily shows the layout code before returning to `⇪`.
- **Universal Caret Tracking:** Multi-layer caret resolution across classic and modern Windows apps without stealing focus or blocking mouse/keyboard input:
  1. **Win32 `GetGUIThreadInfo`** (Notepad, Explorer rename, classic Win32 / RichEdit controls)
  2. **MSAA (`OBJID_CARET`)** (Qt, legacy Win32, Chromium fast path)
  3. **UI Automation (`TextPattern2` / `TextPattern`)** (Edge, Chrome, VS Code, Electron apps, Discord, Telegram Desktop, WinUI 3 / UWP, Windows 11 Notepad)
  4. **Optional Mouse Cursor Fallback** (on explicit layout switch or Caps Lock toggle when no text caret exists)
- **Live Windows 11 Fluent Theme & WCAG Contrast:** Reads the active DWM / Explorer accent palette (`WM_DWMCOLORIZATIONCOLORCHANGED` & `WM_SETTINGCHANGE`) and computes WCAG relative luminance to pick crisp `#FFFFFF` or `#111111` text automatically.
- **Tiny, Zero-Dependency Native Binary:** Written in C++20 on pure Win32, GDI+ (`gdiplus.dll` premultiplied `PixelFormat32bppPARGB` + `UpdateLayeredWindow`), MSAA, and UI Automation. Compiles to a single ~390 KB portable `BlobLang.exe` with **zero external runtime DLLs** and ultra-low RAM overhead (no GPU/Direct3D/WARP swapchains).
- **0% Idle CPU & Ultra-Low RAM:** Strictly event-driven (~6.5 MB private RAM). Zero background polling timers while idle; the 60 FPS animation timer runs only during the brief ~90–180 ms fade transition.
- **Per-Monitor DPI Aware v2:** Razor-sharp GDI+ high-quality antialiased vector geometry, multi-pass premultiplied-alpha drop shadow, and `Segoe UI Variable` typography across mixed-DPI multi-monitor setups (100%–300%+ scaling).

---

## Русский (Краткий обзор)

**BlobLang** — сверхлёгкая нативная утилита для Windows 11, отображающая плавающую капсулу текущей раскладки клавиатуры (`EN`, `РУ`, `УК` и др.) и индикатор Caps Lock (`⇪`) прямо под текстовой кареткой ввода в стиле macOS Sonoma, окрашенную в системный акцентный цвет Windows 11.

- **Мгновенный отклик, минимум ОЗУ (`~6.5 МБ` Private) и 0% CPU в простое:** чистый C++20 + Win32 + нативный GDI+ (`PixelFormat32bppPARGB` + `UpdateLayeredWindow`) + UI Automation, без тяжёлого стека Direct2D/D3D11 и без фонового поллинга.
- **Один портативный файл (`~390 КБ`):** `BlobLang.exe` не требует установки, сторонних рантаймов или внешних DLL.
- **Работает везде:** поддержка классических Win32-окон, браузеров (Chrome, Edge), Electron-приложений (VS Code, Telegram, Discord), WinUI 3 и нового Блокнота Windows 11.
- **Полная совместимость с Punto Switcher и сторонними переключателями:** мгновенно реагирует как на стандартные хоткеи Windows (`Win+Space`, `Alt+Shift`, `Ctrl+Shift`) и клик по языковой панели, так и на **Punto Switcher** (переключение по Left Ctrl / Right Ctrl / Shift, автопереключение слов на лету), **AutoHotkey** и аналоги.
- **Умный режим Caps Lock (`⇪`):** пока включён Caps Lock в поле ввода текста, векторная пилюля `⇪` плавно следует за кареткой и скрывается при выходе из текстового поля или выключении Caps Lock.
- **Меню в системном трее и `config.toml`:** быстрое управление паузой, автозапуском с Windows, скрытием иконки в трее (повторный запуск `BlobLang.exe` мгновенно возвращает скрытую иконку), индикатором Caps Lock, показом у курсора мыши и гибкой настройкой внешнего вида и подписей раскладок.

---

## Usage & System Tray

Download or build `BlobLang.exe` and run it directly — no installer or administrator privileges required.

BlobLang runs quietly in the Windows notification area (system tray) with a dynamic accent-colored pill icon (`BlobLang — EN`):

- **Pause (`Пауза`):** Temporarily suspend all floating indicators.
- **Start with Windows (`Автозапуск с Windows`):** Toggle per-user startup (`HKCU\Software\Microsoft\Windows\CurrentVersion\Run\BlobLang`).
- **Caps Lock Indicator (`Индикатор Caps Lock (⇪)`):** Enable or disable the `⇪` indicator.
- **Mouse Cursor Fallback (`Показывать у курсора мыши`):** Show the pill near the mouse pointer when switching layouts or toggling Caps Lock outside an editable text field.
- **Hide Tray Icon (`Скрыть иконку в трее`):** Hide the notification area icon (`show_tray_icon = false` in `config.toml`) for a completely invisible background setup. Launching `BlobLang.exe` again while it is already running with a hidden tray icon automatically restores the tray icon and saves `show_tray_icon = true`.
- **Open / Reload `config.toml`:** Generate (if missing), edit, and hot-reload settings without restarting.

---

## Configuration

BlobLang reads `config.toml` (UTF-8) from the same directory as `BlobLang.exe`. If the executable directory is read-only, it automatically falls back to `%APPDATA%\BlobLang\config.toml`.

```toml
# BlobLang configuration (UTF-8)
# Timing (milliseconds)
display_duration_ms = 1500   # Hold duration before fade-out (100..30000)
fade_in_ms = 90              # Fade-in animation duration (0..2000)
fade_out_ms = 180            # Fade-out animation duration (0..2000)

# Appearance (device-independent pixels, scaled by monitor DPI)
pill_height_dip = 23.0       # Capsule height in DIP (14.0..64.0)
font_size_dip = 12.5         # Label font size in DIP (8.0..36.0)
offset_x_dip = 0.0           # Horizontal offset from caret (-200.0..200.0)
offset_y_dip = 4.0           # Vertical gap from caret (-200.0..200.0)

# Behavior
show_on_focus = true         # Show layout pill when focusing a new editable text field
show_caps_lock = true        # Show persistent ⇪ pill while Caps Lock is ON in text fields
mouse_fallback = true        # Fall back to mouse cursor on explicit toggle when no caret exists
# Set to false to hide the tray icon (re-launch BlobLang.exe to restore it)
show_tray_icon = true        # Show icon in Windows notification area (system tray)

# Theme
use_theme_accent = true      # Use live Windows 11 system accent color
custom_accent_hex = ""       # Custom hex color (e.g. "#0078D4") when use_theme_accent = false

# Custom layout labels mapped by hex LANGID (overrides automatic native locale codes)
[labels]
0409 = "EN"
0419 = "РУ"
0422 = "УК"
0407 = "DE"
```

---

## Build from Source

### Prerequisites

- **Windows 10 / 11 (x64)**
- **PowerShell 7 (`pwsh`)** or Windows PowerShell 5.1
- **[MSYS2](https://www.msys2.org/) MinGW-w64 UCRT64** toolchain (`mingw-w64-ucrt-x86_64-gcc` and `mingw-w64-ucrt-x86_64-binutils` providing `g++`, `windres`, and `objdump` in `PATH`)

### Build & Verify Commands

```powershell
# Build release binary -> build/BlobLang.exe
.\build.ps1

# Build and verify zero external runtime DLL dependencies (only Windows system DLLs)
.\build.ps1 -CheckDeps

# Build and run the C++20 unit test suite (config, theme/WCAG math, caret placement)
.\build.ps1 -Test
```

---

## Project Layout

```text
bloblang/
├── assets/              # Live Windows 11 preview screenshot
├── build.ps1            # Build, dependency verification, and test runner script
├── docs/                # Architecture & module interface specifications
├── res/                 # Win11 Per-Monitor DPI v2 manifest & version resources
├── src/
│   ├── common.hpp       # Shared POD types, constants, and message IDs
│   ├── config.*         # Zero-dependency UTF-8 TOML parser/serializer & autostart
│   ├── theme.*          # Live Win11 accent reader, WCAG contrast & HKL label resolver
│   ├── caret.*          # Win32 + MSAA + UI Automation caret locator & screen clamping
│   ├── renderer.*       # Layered click-through GDI+ premultiplied PARGB capsule & ⇪ renderer
│   ├── hooks.*          # Event-driven keyboard & WinEvent focus/caret hooks
│   ├── tray.*           # Dynamic accent tray icon & native Win32 context menu
│   └── main.cpp         # Single-instance entry point & zero-idle-CPU state machine
└── tests/
    └── unit_tests.cpp   # Standalone C++20 unit tests
```

## License

Licensed under the [MIT License](LICENSE).

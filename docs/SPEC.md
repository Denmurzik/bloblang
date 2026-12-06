# BlobLang — Native Windows 11 Caret Layout & Caps Lock Indicator

## 1. Goal & Non-Negotiable Constraints
Build a super-fast, minimal-resource native Windows 11 utility (`BlobLang.exe`) that displays a small floating pill right next to the active text caret — matching the macOS Sonoma input source & Caps Lock pill design, tinted with the active Windows 11 theme accent color.

- **Stack:** C++20, pure Win32 + GDI+ (`PixelFormat32bppPARGB`) + MSAA + UI Automation, compiled with MinGW UCRT64 (`g++`).
- **Zero external dependencies:** single portable `BlobLang.exe` (~200–500 KB), statically linked against GCC/C++ runtimes (only standard Windows system DLLs: `kernel32`, `user32`, `gdi32`, `gdiplus`, `dwmapi`, `ole32`, `oleaut32`, `oleacc`, `shell32`, `advapi32`, `shlwapi`, `ucrtbase`, etc.).
- **Resources:** ~6.5 MB private RAM, **0% idle CPU** (strictly event-driven; zero active polling timers while hidden and idle; 60fps timer active ONLY during the ~90–180ms fade animation).
- **Per-Monitor DPI Aware v2** (`app.manifest` + `SetProcessDpiAwarenessContext`).
- **Never steals focus or blocks input:** `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST`.

## 2. Behavior Specification (Locked User Decisions)

### 2.1 Triggers & Visibility
1. **Keyboard layout pill** (e.g. `EN`, `РУ`, `УК`, `DE`):
   - Shows immediately when the keyboard layout changes (`HKL` changes on foreground thread) — covering standard Windows shortcuts (`Win+Space`, `Alt+Shift`, `Ctrl+Shift`), taskbar switcher clicks, and third-party layout switchers (Punto Switcher on Left/Right Ctrl, Shift, Pause/Scroll Lock, and mid-typing auto-switch; AutoHotkey; etc.) with 0% idle CPU.
   - Shows when focusing a **new editable text field** (when focus moves to a different editable control / window with an active text caret; does NOT spam on clicking buttons/links/non-text UI).
   - Smooth fade-in (`fade_in_ms = 90`), holds for `display_duration_ms = 1500`, smooth fade-out (`fade_out_ms = 180`).
2. **Caps Lock pill** (`⇪` crisp GDI+ vector icon):
   - **macOS Sonoma style:** While Caps Lock is ON (`(GetKeyState(VK_CAPITAL) & 1) != 0`) and an editable text field with a caret is focused, the `⇪` pill stays **persistently visible** near the caret (smoothly tracking caret movement on `EVENT_OBJECT_LOCATIONCHANGE` / typing) until Caps Lock is turned OFF or focus leaves the editable field.
   - If the user switches keyboard layout while Caps Lock is ON: show the layout pill (`EN`/`РУ`) for `display_duration_ms`, then seamlessly transition back to the persistent `⇪` pill (if Caps Lock is still ON and still in an editable text field).
   - If Caps Lock is toggled ON outside an editable text field (and `mouse_fallback = true`): briefly show `⇪` near the mouse cursor for `display_duration_ms` and fade out (never stick permanently on the desktop).
   - If `show_caps_lock = false`, Caps Lock state is ignored.

### 2.2 Caret Position & Fallback
Multi-layer caret resolver (in priority order, returning screen-space caret rect `RECT` + `bool is_editable`):
1. **Win32 `GetGUIThreadInfo`**: check `hwndCaret` and `rcCaret` -> `ClientToScreen`. Fast path for Notepad, Explorer rename, classic Win32 Edit/RichEdit dialogs.
2. **MSAA (`AccessibleObjectFromWindow` with `OBJID_CARET`)**: call `accLocation` on returned `IAccessible`. Fast path for many Win32/Qt/legacy/Chromium fields.
3. **UI Automation (`IUIAutomation`)**: on `GetFocusedElement`:
   - Check if element is editable text (`TextPattern2::GetCaretRange` -> `GetBoundingRectangles`; fallback `TextPattern::GetSelection` -> `GetBoundingRectangles`; validate editability via `ValuePattern::IsReadOnly == FALSE`, `ControlType == Edit/Document`, or `IsKeyboardFocusable` + `TextPattern2` active caret).
   - Crucial for Edge/Chrome, Electron (VS Code, Discord, Slack, Telegram Desktop), modern Win11 Notepad, WinUI 3 / UWP apps, Search bar.
   - Guard against COM hangs: never block UI hooks; run UIA queries cleanly with `CoInitializeEx(COINIT_APARTMENTTHREADED)` on the dedicated STA thread (or message thread) and filter out self (`GetCurrentProcessId()`).
4. **Mouse Cursor Fallback (`GetCursorPos`)**:
   - Used ONLY on explicit keyboard layout change or Caps Lock toggle when no caret rect is available and `mouse_fallback == true`.
   - Never used on ordinary focus changes to non-text controls.

### 2.3 Visual Design & Windows 11 Theme Integration
Matches the macOS Sonoma pill screenshot (`EN` / `РУ` bold white text inside a vibrant rounded capsule right below the caret):
- **Shape:** Full capsule (pill, corner radius = `pill_height / 2`), height `pill_height_dip = 23.0f` (configurable), horizontal padding `~9.5` DIP, min width `~36.0` DIP, height & padding scaled by monitor DPI.
- **Positioning:** Directly below the caret (`x = caret.left - pill_width * 0.25f + offset_x`, `y = caret.bottom + offset_y_dip` scaled by DPI) so the pill sits snugly under the caret just like the macOS screenshot without covering typed text. Clamps inside the active monitor's work area (`MonitorFromPoint` -> `GetMonitorInfoW`), and flips **above** the caret (`caret.top - pill_height - offset_y`) if placing below would clip past the bottom edge.
- **Windows 11 Accent Color:**
  - Read from Registry `HKCU\Software\Microsoft\Windows\DWM\AccentColor` (ABGR DWORD) / fallback `ColorizationColor`, plus `HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize\AppsUseLightTheme` and `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent\AccentPalette` (8 RGBA entries: Light3, Light2, Light1, Accent, Dark1, Dark2, Dark3, ...).
  - Select vibrant Fluent accent color (standard `Accent` or `AccentLight1`/`AccentLight2` on dark theme for optimal vibrancy, matching Windows 11 controls) — unless `use_theme_accent = false` and `custom_accent_hex` is set.
  - **Auto-contrast text:** Compute WCAG relative luminance; use `#FFFFFF` when contrast with white is better (most accents), `#111111` on very bright/pastel accents.
  - **Live theme refresh:** Handle `WM_DWMCOLORIZATIONCOLORCHANGED` and `WM_SETTINGCHANGE` (`"ImmersiveColorSet"`) to immediately re-read theme color and repaint pill + tray icon.
- **Typography & Icons:**
  - Font: `Segoe UI Variable Text` (Bold) -> fallback `Segoe UI Variable Small` (Bold) -> fallback `Segoe UI` (Bold), size `font_size_dip = 12.5f`, crisp GDI+ grid-fitted antialiasing (`TextRenderingHintAntiAliasGridFit`) on premultiplied PARGB surface.
  - **2-letter native script uppercase layout codes:** e.g., Russian `0x0419` -> `РУ`, English `0x0409`/`0x0809` -> `EN`, Ukrainian `0x0422` -> `УК`, Belarusian `0x0423` -> `БЕ`, Kazakh `0x043F` -> `ҚА`, German `0x0407` -> `DE`, French `0x040C` -> `FR`, Spanish `0x040A` -> `ES`, Polish `0x0415` -> `PL`, Japanese `0x0411` -> `あ`/`JA` (2-letter native or clean short label), etc., with automatic `GetLocaleInfoW(lcid, LOCALE_SNATIVELANGUAGENAME)` extraction + uppercase + `[labels]` override table in `config.toml`.
  - **Caps Lock vector glyph (`⇪`):** Drawn directly with GDI+ vector geometry (`SmoothingModeAntiAlias` + `PixelOffsetModeHighQuality`, crisp upward arrow + bottom bar) so it never depends on symbol fonts and scales cleanly at 100%–300% DPI.
- **Drop Shadow:** Soft, subtle premultiplied alpha drop shadow underneath the pill (e.g., 4–6 DIP spread, ~28% black opacity, offset +1.5 DIP Y) drawn via multi-pass concentric rounded rects on the 32-bit `PixelFormat32bppPARGB` DIBSection so the pill pops on both dark and light backgrounds without pulling in heavy Direct2D/D3D11/WARP memory overhead.

### 2.4 System Tray & Configuration
- **Single-instance guard:** Named mutex `Global\BlobLang_SingleInstance_Mutex` (or `Local\BlobLang_SingleInstance_Mutex`).
- **Tray icon (`Shell_NotifyIconW`, `NOTIFYICON_VERSION_4`):**
  - Crisp dynamically generated 32x32 RGBA `HICON` (mini rounded pill in current Win11 accent color, updated on theme change; dimmed/hollow when paused).
  - Tooltip: `BlobLang — EN` (or `BlobLang (Пауза)`).
  - Native Win32 right-click (and left-click) context menu:
    1. `Пауза` (checked toggle)
    2. `Автозапуск с Windows` (checked toggle — `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\BlobLang`)
    3. Separator
    4. `Индикатор Caps Lock (⇪)` (checked toggle, saves to `config.toml`)
    5. `Показывать у курсора мыши` (checked toggle, saves to `config.toml`)
    6. Separator
    7. `Открыть config.toml` (creates default if missing, opens via `ShellExecuteW`)
    8. `Перезагрузить config.toml`
    9. `Скрыть иконку в трее` (hides tray icon and saves `show_tray_icon = false`; re-launching `BlobLang.exe` while already running signals the running instance via `BlobLang_RestoreTray` to restore the tray icon and save `show_tray_icon = true`)
    10. Separator
    11. `Выход`
- **Config file (`config.toml`):**
  - Located beside `BlobLang.exe` (falls back to `%APPDATA%\BlobLang\config.toml` if exe directory is not writable).
  - Keys:
    - `display_duration_ms = 1500`
    - `fade_in_ms = 90`
    - `fade_out_ms = 180`
    - `pill_height_dip = 23.0`
    - `font_size_dip = 12.5`
    - `offset_x_dip = 0.0`
    - `offset_y_dip = 4.0`
    - `show_on_focus = true`
    - `show_caps_lock = true`
    - `mouse_fallback = true`
    - `show_tray_icon = true`
    - `use_theme_accent = true`
    - `custom_accent_hex = ""`
    - `[labels]` section mapping hex LANGID/HKL (e.g., `0419 = "РУ"`, `0409 = "EN"`).

## 3. Module Layout & Ownership Contracts
Shared contract header: `src/common.hpp` (namespace `bloblang`).

| Module | Files | Responsibility |
|---|---|---|
| Core types & resources | `src/common.hpp`, `res/app.manifest`, `res/app.rc`, `build.ps1` | Shared POD structs (`ColorRgba`, `ThemeColors`, `Config`, `CaretResult`, `PillContent`, `AppMessage`), Win11 manifest, build & test script |
| Config & Autostart | `src/config.hpp`, `src/config.cpp` | Zero-dep TOML parser/writer, path lookup, `HKCU\...\Run` autostart helper |
| Theme & Layout Labels | `src/theme.hpp`, `src/theme.cpp` | Win11 accent/theme registry reader, WCAG auto-contrast, HKL -> 2-letter native script label resolver |
| Caret Resolver | `src/caret.hpp`, `src/caret.cpp` | Multi-layer caret locator (Win32 `GetGUIThreadInfo` -> MSAA `OBJID_CARET` -> UIA `TextPattern2`/`TextPattern`) + editability check + monitor clamping helper |
| GDI+ Pill Renderer | `src/renderer.hpp`, `src/renderer.cpp` | Layered click-through window, native GDI+ premultiplied PARGB (`PixelFormat32bppPARGB`) DIBSection, pill + multi-pass soft shadow + vector `⇪`, fade animation via `UpdateLayeredWindow` |
| Event Hooks & State | `src/hooks.hpp`, `src/hooks.cpp` | `WH_KEYBOARD_LL` + `SetWinEventHook` (`FOREGROUND`, `FOCUS`, `LOCATIONCHANGE`) + foreground `HKL`/CapsLock detection posted to app window |
| System Tray | `src/tray.hpp`, `src/tray.cpp` | `Shell_NotifyIconW`, dynamic accent pill `HICON`, native Win32 popup menu |
| App Entry & Wiring | `src/main.cpp` | `wWinMain`, single-instance mutex, DPI init, hidden message window, state machine wiring all modules |
| Unit Tests | `tests/unit_tests.cpp` | Fast unit tests for config TOML, theme/WCAG math, HKL labels, monitor clamping/flipping, visibility state machine |

#include "tray.hpp"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>

namespace bloblang {

namespace {

constexpr UINT kTrayIconId = 1;
constexpr int kIconSize    = 32;

inline uint8_t ClampByte(float v) {
    long rounded = std::lround(v);
    if (rounded < 0L) return 0;
    if (rounded > 255L) return 255;
    return static_cast<uint8_t>(rounded);
}

inline uint32_t PackPremulBgra(float r, float g, float b, float a) {
    float alpha = std::clamp(a, 0.0f, 1.0f);
    uint8_t a8  = ClampByte(alpha * 255.0f);
    uint8_t r8  = ClampByte(r * alpha);
    uint8_t g8  = ClampByte(g * alpha);
    uint8_t b8  = ClampByte(b * alpha);
    return (static_cast<uint32_t>(a8) << 24) |
           (static_cast<uint32_t>(r8) << 16) |
           (static_cast<uint32_t>(g8) << 8) |
           static_cast<uint32_t>(b8);
}

// Signed distance to a horizontal capsule centered at (cx, cy).
inline float CapsuleSdf(float px, float py, float cx, float cy, float half_seg, float radius) {
    float dx = std::max(0.0f, std::fabs(px - cx) - half_seg);
    float dy = py - cy;
    return std::sqrt(dx * dx + dy * dy) - radius;
}

// Signed distance to an axis-aligned box centered at (cx, cy) with half-extents (hx, hy).
inline float BoxSdf(float px, float py, float cx, float cy, float hx, float hy) {
    float dx = std::fabs(px - cx) - hx;
    float dy = std::fabs(py - cy) - hy;
    float ox = std::max(dx, 0.0f);
    float oy = std::max(dy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0f);
}

HBITMAP CreateTopDown32Dib(HDC dc, int w, int h, uint32_t** out_pixels) {
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = w;
    bmi.bmiHeader.biHeight      = -h;  // top-down
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits  = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        *out_pixels = nullptr;
        return nullptr;
    }
    std::memset(bits, 0, static_cast<size_t>(w) * static_cast<size_t>(h) * sizeof(uint32_t));
    *out_pixels = static_cast<uint32_t*>(bits);
    return bmp;
}

std::wstring TruncateBadgeLabel(const std::wstring& label) {
    if (label.empty()) return {};
    if (label.size() <= 2) return label;
    return label.substr(0, 2);
}

HICON CreatePillIcon(const ThemeColors& theme, const std::wstring& label, bool paused) {
    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc    = CreateCompatibleDC(screen_dc);
    if (screen_dc) ReleaseDC(nullptr, screen_dc);
    if (!mem_dc) return nullptr;

    uint32_t* color_pixels = nullptr;
    HBITMAP color_bmp      = CreateTopDown32Dib(mem_dc, kIconSize, kIconSize, &color_pixels);
    if (!color_bmp || !color_pixels) {
        DeleteDC(mem_dc);
        return nullptr;
    }

    constexpr float kCenterX  = 16.0f;
    constexpr float kCenterY  = 16.0f;
    constexpr float kHalfSeg  = 4.0f;   // total width = 2 * (4 + 11) = 30px
    constexpr float kRadius   = 11.0f;  // total height = 22px

    if (paused) {
        // Muted gray hollow rounded pill ring + centered pause bars.
        constexpr float kRingWidth = 2.5f;
        for (int y = 0; y < kIconSize; ++y) {
            float py = static_cast<float>(y) + 0.5f;
            for (int x = 0; x < kIconSize; ++x) {
                float px         = static_cast<float>(x) + 0.5f;
                float dist       = CapsuleSdf(px, py, kCenterX, kCenterY, kHalfSeg, kRadius);
                float cov_outer  = std::clamp(0.5f - dist, 0.0f, 1.0f);
                if (cov_outer <= 0.0f) continue;

                float cov_inner = std::clamp(0.5f - (dist + kRingWidth), 0.0f, 1.0f);
                float cov_ring  = std::clamp(cov_outer - cov_inner, 0.0f, 1.0f);

                float bar_l    = std::clamp(0.5f - BoxSdf(px, py, 13.25f, kCenterY, 1.25f, 4.5f), 0.0f, 1.0f);
                float bar_r    = std::clamp(0.5f - BoxSdf(px, py, 18.75f, kCenterY, 1.25f, 4.5f), 0.0f, 1.0f);
                float cov_fg   = std::clamp(std::max(cov_ring, std::max(bar_l, bar_r)), 0.0f, 1.0f);

                // Subtle translucent interior behind ring and pause bars.
                float bg_a = cov_inner * 0.28f;
                float fg_a = cov_fg * 0.94f;
                float out_a = fg_a + bg_a * (1.0f - fg_a);
                if (out_a <= 0.0f) continue;

                constexpr float kBgRgb = 100.0f;
                constexpr float kFgRgb = 172.0f;
                float rgb = (kFgRgb * fg_a + kBgRgb * bg_a * (1.0f - fg_a)) / out_a;
                color_pixels[y * kIconSize + x] = PackPremulBgra(rgb, rgb, rgb, out_a);
            }
        }
    } else {
        ColorRgba bg = theme.background;
        ColorRgba fg = theme.foreground;
        if (bg.a == 0) {
            bg = {0, 120, 212, 255};
            fg = {255, 255, 255, 255};
        }

        // Render grayscale antialiased text into a scratch DIB so GDI cannot zero our alpha channel.
        std::wstring badge    = TruncateBadgeLabel(label);
        uint32_t* text_pixels = nullptr;
        HBITMAP text_bmp      = nullptr;

        if (!badge.empty()) {
            text_bmp = CreateTopDown32Dib(mem_dc, kIconSize, kIconSize, &text_pixels);
            if (text_bmp && text_pixels) {
                HGDIOBJ old_bmp = SelectObject(mem_dc, text_bmp);

                LOGFONTW lf{};
                lf.lfHeight         = -15;
                lf.lfWeight         = FW_BOLD;
                lf.lfCharSet        = DEFAULT_CHARSET;
                lf.lfOutPrecision   = OUT_TT_PRECIS;
                lf.lfClipPrecision  = CLIP_DEFAULT_PRECIS;
                lf.lfQuality        = ANTIALIASED_QUALITY;
                lf.lfPitchAndFamily = DEFAULT_PITCH | FF_SWISS;
                std::wcsncpy(lf.lfFaceName, L"Segoe UI", LF_FACESIZE - 1);

                HFONT font = CreateFontIndirectW(&lf);
                HGDIOBJ old_font = font ? SelectObject(mem_dc, font) : nullptr;

                SetBkMode(mem_dc, TRANSPARENT);
                SetTextColor(mem_dc, RGB(255, 255, 255));
                RECT rc{1, 4, kIconSize - 1, kIconSize - 5};
                DrawTextW(mem_dc, badge.c_str(), static_cast<int>(badge.size()), &rc,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                GdiFlush();

                if (old_font) SelectObject(mem_dc, old_font);
                if (font) DeleteObject(font);
                SelectObject(mem_dc, old_bmp);
            }
        }

        for (int y = 0; y < kIconSize; ++y) {
            float py = static_cast<float>(y) + 0.5f;
            for (int x = 0; x < kIconSize; ++x) {
                float px       = static_cast<float>(x) + 0.5f;
                float dist     = CapsuleSdf(px, py, kCenterX, kCenterY, kHalfSeg, kRadius);
                float pill_cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
                if (pill_cov <= 0.0f) continue;

                float glyph_cov = 0.0f;
                if (text_pixels) {
                    uint8_t lum = static_cast<uint8_t>((text_pixels[y * kIconSize + x] >> 16) & 0xFF);
                    glyph_cov   = static_cast<float>(lum) / 255.0f;
                } else {
                    // Clean center accent bar fallback when label is empty.
                    glyph_cov = std::clamp(0.5f - CapsuleSdf(px, py, kCenterX, kCenterY, 3.0f, 2.2f), 0.0f, 1.0f);
                }

                float r = static_cast<float>(bg.r) * (1.0f - glyph_cov) + static_cast<float>(fg.r) * glyph_cov;
                float g = static_cast<float>(bg.g) * (1.0f - glyph_cov) + static_cast<float>(fg.g) * glyph_cov;
                float b = static_cast<float>(bg.b) * (1.0f - glyph_cov) + static_cast<float>(fg.b) * glyph_cov;
                color_pixels[y * kIconSize + x] = PackPremulBgra(r, g, b, pill_cov);
            }
        }

        if (text_bmp) DeleteObject(text_bmp);
    }

    uint8_t mask_bits[(kIconSize / 8) * kIconSize]{};
    HBITMAP mask_bmp = CreateBitmap(kIconSize, kIconSize, 1, 1, mask_bits);
    HICON result     = nullptr;
    if (mask_bmp) {
        ICONINFO ii{};
        ii.fIcon    = TRUE;
        ii.hbmColor = color_bmp;
        ii.hbmMask  = mask_bmp;
        result      = CreateIconIndirect(&ii);
        DeleteObject(mask_bmp);
    }

    DeleteObject(color_bmp);
    DeleteDC(mem_dc);
    return result;
}

void FillTooltip(NOTIFYICONDATAW& nid, const std::wstring& label, bool paused) {
    std::wstring tip;
    if (paused) {
        tip = L"BlobLang (Пауза)";
    } else if (!label.empty()) {
        tip = L"BlobLang \u2014 " + label;
    } else {
        tip = L"BlobLang";
    }
    constexpr size_t kMaxChars = (sizeof(nid.szTip) / sizeof(nid.szTip[0])) - 1;
    std::wcsncpy(nid.szTip, tip.c_str(), kMaxChars);
    nid.szTip[kMaxChars] = L'\0';
}

NOTIFYICONDATAW MakeNotifyIconData(HWND owner_hwnd, HICON icon, const std::wstring& label, bool paused) {
    NOTIFYICONDATAW nid{};
    nid.cbSize           = sizeof(NOTIFYICONDATAW);
    nid.hWnd             = owner_hwnd;
    nid.uID              = kTrayIconId;
    nid.uFlags           = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon            = icon;
    FillTooltip(nid, label, paused);
    return nid;
}

}  // namespace

struct TrayIcon::Impl {
    HWND owner_hwnd = nullptr;
    HICON icon      = nullptr;
    bool added      = false;
};

TrayIcon::TrayIcon() : impl_(new Impl()) {}

TrayIcon::~TrayIcon() {
    Shutdown();
    delete impl_;
    impl_ = nullptr;
}

bool TrayIcon::Init(HWND owner_hwnd, const ThemeColors& theme, const std::wstring& label, bool paused) {
    if (!impl_ || !owner_hwnd) return false;
    Shutdown();

    impl_->owner_hwnd = owner_hwnd;

    HICON new_icon = CreatePillIcon(theme, label, paused);
    if (!new_icon) return false;

    NOTIFYICONDATAW nid = MakeNotifyIconData(owner_hwnd, new_icon, label, paused);
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        DestroyIcon(new_icon);
        return false;
    }

    impl_->icon  = new_icon;
    impl_->added = true;
    return true;
}

void TrayIcon::Shutdown() {
    if (!impl_) return;

    if (impl_->added && impl_->owner_hwnd) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(NOTIFYICONDATAW);
        nid.hWnd   = impl_->owner_hwnd;
        nid.uID    = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }
    impl_->added = false;

    if (impl_->icon) {
        DestroyIcon(impl_->icon);
        impl_->icon = nullptr;
    }

    impl_->owner_hwnd = nullptr;
}

void TrayIcon::UpdateVisual(const ThemeColors& theme, const std::wstring& label, bool paused) {
    if (!impl_ || !impl_->owner_hwnd) return;

    HICON new_icon = CreatePillIcon(theme, label, paused);
    if (!new_icon) return;

    NOTIFYICONDATAW nid = MakeNotifyIconData(impl_->owner_hwnd, new_icon, label, paused);
    if (impl_->added) {
        if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) {
            if (Shell_NotifyIconW(NIM_ADD, &nid)) {
                impl_->added = true;
            }
        }
    } else {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            impl_->added = true;
        }
    }

    if (impl_->icon) {
        DestroyIcon(impl_->icon);
    }
    impl_->icon = new_icon;
}

void TrayIcon::ShowContextMenu(HWND owner_hwnd, bool paused, bool autostart, bool caps_lock, bool mouse_fallback) {
    if (!owner_hwnd) return;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING | (paused ? MF_CHECKED : MF_UNCHECKED), IDM_PAUSE, L"Пауза");
    AppendMenuW(menu, MF_STRING | (autostart ? MF_CHECKED : MF_UNCHECKED), IDM_AUTOSTART, L"Автозапуск с Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (caps_lock ? MF_CHECKED : MF_UNCHECKED), IDM_CAPSLOCK,
                L"Индикатор Caps Lock (\u21EA)");
    AppendMenuW(menu, MF_STRING | (mouse_fallback ? MF_CHECKED : MF_UNCHECKED), IDM_MOUSE_FALLBACK,
                L"Показывать у курсора мыши");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_OPEN_CONFIG, L"Открыть config.toml");
    AppendMenuW(menu, MF_STRING, IDM_RELOAD_CONFIG, L"Перезагрузить настройки");
    AppendMenuW(menu, MF_STRING, IDM_HIDE_TRAY, L"Скрыть иконку в трее");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Выход");

    POINT pt{};
    GetCursorPos(&pt);

    SetForegroundWindow(owner_hwnd);
    TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, owner_hwnd, nullptr);
    PostMessageW(owner_hwnd, WM_NULL, 0, 0);

    DestroyMenu(menu);
}

void TrayIcon::OnTaskbarCreated(const ThemeColors& theme, const std::wstring& label, bool paused) {
    if (!impl_ || !impl_->owner_hwnd) return;

    impl_->added = false;

    HICON new_icon = CreatePillIcon(theme, label, paused);
    if (new_icon) {
        if (impl_->icon) {
            DestroyIcon(impl_->icon);
        }
        impl_->icon = new_icon;
    }

    NOTIFYICONDATAW nid = MakeNotifyIconData(impl_->owner_hwnd, impl_->icon, label, paused);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        impl_->added = true;
    }
}

}  // namespace bloblang

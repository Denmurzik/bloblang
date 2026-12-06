#include "renderer.hpp"
#include "caret.hpp"

#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace bloblang {

namespace {

constexpr wchar_t kPillWindowClass[] = L"BlobLangPillWindow";
constexpr float kShadowPadDip        = 8.0f;
constexpr float kHorizontalPadDip    = 9.5f;
constexpr float kMinWidthTextDip     = 36.0f;
constexpr float kMinWidthCapsDip     = 30.0f;
constexpr int kMdtEffectiveDpi       = 0;

using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

Gdiplus::Color ToGdipColor(ColorRgba c, int alpha_override = -1) {
    const BYTE a = (alpha_override >= 0)
                       ? static_cast<BYTE>(std::clamp(alpha_override, 0, 255))
                       : c.a;
    return Gdiplus::Color(a, c.r, c.g, c.b);
}

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius) {
    const float d = std::min(radius * 2.0f, std::min(r.Width, r.Height));
    if (d <= 0.01f) {
        path.AddRectangle(r);
        return;
    }
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

enum class AnimState {
    Hidden,
    FadingIn,
    Holding,
    FadingOut,
};

}  // namespace

struct PillRenderer::Impl {
    HINSTANCE hinst = nullptr;
    HWND hwnd       = nullptr;
    bool class_reg  = false;

    HMODULE shcore_mod                 = nullptr;
    GetDpiForMonitorFn get_dpi_for_mon = nullptr;

    ULONG_PTR gdiplus_token = 0;
    bool gdiplus_started    = false;
    std::wstring font_family = L"Segoe UI";

    HDC mem_dc        = nullptr;
    HBITMAP dib_bitmap = nullptr;
    HGDIOBJ old_bitmap = nullptr;
    void* dib_bits     = nullptr;
    int dib_width_px   = 0;
    int dib_height_px  = 0;

    ThemeColors theme{
        ColorRgba{0, 120, 212, 255},
        ColorRgba{255, 255, 255, 255},
        ColorRgba{0, 0, 0, 72},
        false,
    };
    Config cfg{};

    PillContent content{};
    RECT anchor_rect{};
    POINT window_pos{0, 0};
    bool persistent = false;

    AnimState anim_state     = AnimState::Hidden;
    uint8_t alpha            = 0;
    uint8_t anim_start_alpha = 0;
    uint64_t anim_start_ms   = 0;
    uint64_t hold_start_ms   = 0;

    // Render cache metadata
    bool rendered_valid          = false;
    PillContent rendered_content{};
    ThemeColors rendered_theme{};
    UINT rendered_dpi            = 96;
    float rendered_pill_h_dip    = 0.0f;
    float rendered_font_size_dip = 0.0f;
    int pill_w_px                = 0;
    int pill_h_px                = 0;
    int shadow_pad_px            = 0;

    static LRESULT CALLBACK WndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case WM_NCHITTEST:
                return HTTRANSPARENT;
            case WM_ERASEBKGND:
                return 1;
            case WM_SETFOCUS:
                return 0;
            default:
                return DefWindowProcW(wnd, msg, wp, lp);
        }
    }

    bool Init(HINSTANCE instance) {
        hinst = instance ? instance : GetModuleHandleW(nullptr);

        shcore_mod = LoadLibraryW(L"shcore.dll");
        if (shcore_mod) {
            get_dpi_for_mon = reinterpret_cast<GetDpiForMonitorFn>(
                reinterpret_cast<void*>(GetProcAddress(shcore_mod, "GetDpiForMonitor")));
        }

        Gdiplus::GdiplusStartupInput gdip_input{};
        if (Gdiplus::GdiplusStartup(&gdiplus_token, &gdip_input, nullptr) != Gdiplus::Ok) {
            Shutdown();
            return false;
        }
        gdiplus_started = true;

        ResolveFontFamily();

        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = &Impl::WndProc;
        wc.hInstance     = hinst;
        wc.lpszClassName = kPillWindowClass;

        if (!RegisterClassExW(&wc)) {
            if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
                Shutdown();
                return false;
            }
        } else {
            class_reg = true;
        }

        const DWORD ex_style = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
                               WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        hwnd = CreateWindowExW(ex_style,
                               kPillWindowClass,
                               L"",
                               WS_POPUP,
                               0,
                               0,
                               1,
                               1,
                               nullptr,
                               nullptr,
                               hinst,
                               nullptr);
        if (!hwnd) {
            Shutdown();
            return false;
        }

        HDC screen_dc = GetDC(nullptr);
        mem_dc        = CreateCompatibleDC(screen_dc);
        if (screen_dc) {
            ReleaseDC(nullptr, screen_dc);
        }
        if (!mem_dc) {
            Shutdown();
            return false;
        }

        return true;
    }

    void Shutdown() {
        DestroyDib();
        if (mem_dc) {
            DeleteDC(mem_dc);
            mem_dc = nullptr;
        }

        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        if (class_reg && hinst) {
            UnregisterClassW(kPillWindowClass, hinst);
            class_reg = false;
        }
        if (gdiplus_started) {
            Gdiplus::GdiplusShutdown(gdiplus_token);
            gdiplus_token   = 0;
            gdiplus_started = false;
        }
        if (shcore_mod) {
            FreeLibrary(shcore_mod);
            shcore_mod      = nullptr;
            get_dpi_for_mon = nullptr;
        }

        anim_state     = AnimState::Hidden;
        alpha          = 0;
        rendered_valid = false;
    }

    void ResolveFontFamily() {
        font_family = L"Segoe UI";
        constexpr const wchar_t* kCandidates[] = {
            L"Segoe UI Variable Text",
            L"Segoe UI Variable Small",
            L"Segoe UI",
        };
        for (const wchar_t* candidate : kCandidates) {
            Gdiplus::FontFamily fam(candidate);
            if (fam.GetLastStatus() == Gdiplus::Ok) {
                font_family = candidate;
                return;
            }
        }
    }

    void DestroyDib() {
        if (mem_dc && old_bitmap) {
            SelectObject(mem_dc, old_bitmap);
            old_bitmap = nullptr;
        }
        if (dib_bitmap) {
            DeleteObject(dib_bitmap);
            dib_bitmap = nullptr;
        }
        dib_bits      = nullptr;
        dib_width_px  = 0;
        dib_height_px = 0;
    }

    bool EnsureDib(int width_px, int height_px) {
        if (width_px <= 0 || height_px <= 0 || !mem_dc) {
            return false;
        }
        if (dib_bitmap && dib_width_px == width_px && dib_height_px == height_px) {
            return true;
        }

        DestroyDib();

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth       = width_px;
        bmi.bmiHeader.biHeight      = -height_px;  // Top-down 32-bit BGRA
        bmi.bmiHeader.biPlanes      = 1;
        bmi.bmiHeader.biBitCount    = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        HDC screen_dc = GetDC(nullptr);
        dib_bitmap    = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &dib_bits, nullptr, 0);
        if (screen_dc) {
            ReleaseDC(nullptr, screen_dc);
        }
        if (!dib_bitmap || !dib_bits) {
            DestroyDib();
            return false;
        }

        old_bitmap    = SelectObject(mem_dc, dib_bitmap);
        dib_width_px  = width_px;
        dib_height_px = height_px;
        return true;
    }

    void QueryMonitorMetrics(const RECT& anchor, RECT& out_work_area, UINT& out_dpi) const {
        POINT pt{anchor.left, anchor.bottom};
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);

        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (mon && GetMonitorInfoW(mon, &mi)) {
            out_work_area = mi.rcWork;
        } else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &out_work_area, 0)) {
            out_work_area = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }

        UINT dpi_x = 96;
        UINT dpi_y = 96;
        if (mon && get_dpi_for_mon &&
            SUCCEEDED(get_dpi_for_mon(mon, kMdtEffectiveDpi, &dpi_x, &dpi_y)) && dpi_x > 0) {
            out_dpi = std::clamp(dpi_x, 96u, 480u);
            return;
        }

        HDC screen_dc = GetDC(nullptr);
        if (screen_dc) {
            int log_dpi = GetDeviceCaps(screen_dc, LOGPIXELSX);
            ReleaseDC(nullptr, screen_dc);
            if (log_dpi > 0) {
                out_dpi = std::clamp(static_cast<UINT>(log_dpi), 96u, 480u);
                return;
            }
        }
        out_dpi = 96;
    }

    bool NeedsRender(const PillContent& next_content, UINT dpi) const {
        return !rendered_valid || !(rendered_content == next_content) ||
               !(rendered_theme == theme) || rendered_dpi != dpi ||
               rendered_pill_h_dip != cfg.pill_height_dip ||
               rendered_font_size_dip != cfg.font_size_dip;
    }

    float MeasureTextWidthPx(const std::wstring& label, const Gdiplus::Font& font) const {
        if (label.empty()) {
            return 0.0f;
        }
        Gdiplus::Bitmap scratch(1, 1, PixelFormat32bppPARGB);
        Gdiplus::Graphics g(&scratch);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
        fmt.SetFormatFlags(fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces |
                           Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::RectF bounds{};
        if (g.MeasureString(label.c_str(),
                            static_cast<INT>(label.size()),
                            &font,
                            Gdiplus::PointF(0.0f, 0.0f),
                            &fmt,
                            &bounds) == Gdiplus::Ok) {
            return std::ceil(bounds.Width);
        }
        return 0.0f;
    }

    bool RenderSurface(const PillContent& next_content, UINT dpi) {
        if (!gdiplus_started || !mem_dc) {
            return false;
        }

        const float scale         = static_cast<float>(dpi) / 96.0f;
        const float pill_h_dip    = std::clamp(cfg.pill_height_dip, 14.0f, 64.0f);
        const float font_size_dip = std::clamp(cfg.font_size_dip, 8.0f, 48.0f);

        Gdiplus::FontFamily fam(font_family.c_str());
        const Gdiplus::FontFamily* active_fam =
            (fam.GetLastStatus() == Gdiplus::Ok) ? &fam : Gdiplus::FontFamily::GenericSansSerif();
        Gdiplus::Font font(active_fam,
                           font_size_dip * scale,
                           Gdiplus::FontStyleBold,
                           Gdiplus::UnitPixel);

        int new_pill_w_px = 0;
        if (next_content.kind == PillKind::CapsLock) {
            const float w_dip = std::max(kMinWidthCapsDip, pill_h_dip * 1.30f);
            new_pill_w_px     = std::max(16, static_cast<int>(std::lround(w_dip * scale)));
        } else {
            const float text_w_px = MeasureTextWidthPx(next_content.text, font);
            const float min_w_px  = kMinWidthTextDip * scale;
            const float padded_px = text_w_px + 2.0f * kHorizontalPadDip * scale;
            new_pill_w_px = std::max(16, static_cast<int>(std::lround(std::max(min_w_px, padded_px))));
        }

        const int new_pill_h_px     = std::max(16, static_cast<int>(std::lround(pill_h_dip * scale)));
        const int new_shadow_pad_px = std::max(4, static_cast<int>(std::lround(kShadowPadDip * scale)));
        const int surface_w_px      = new_pill_w_px + 2 * new_shadow_pad_px;
        const int surface_h_px      = new_pill_h_px + 2 * new_shadow_pad_px;

        if (!EnsureDib(surface_w_px, surface_h_px)) {
            return false;
        }

        std::memset(dib_bits,
                    0,
                    static_cast<size_t>(surface_w_px) * static_cast<size_t>(surface_h_px) * 4u);

        Gdiplus::Bitmap surface(surface_w_px,
                                surface_h_px,
                                surface_w_px * 4,
                                PixelFormat32bppPARGB,
                                static_cast<BYTE*>(dib_bits));
        if (surface.GetLastStatus() != Gdiplus::Ok) {
            return false;
        }

        Gdiplus::Graphics g(&surface);
        if (g.GetLastStatus() != Gdiplus::Ok) {
            return false;
        }

        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
        g.SetCompositingMode(Gdiplus::CompositingModeSourceOver);

        const Gdiplus::RectF pill_rect(static_cast<float>(new_shadow_pad_px),
                                       static_cast<float>(new_shadow_pad_px),
                                       static_cast<float>(new_pill_w_px),
                                       static_cast<float>(new_pill_h_px));
        const float radius = pill_rect.Height * 0.5f;

        DrawShadow(g, pill_rect, radius, scale);
        DrawPillBody(g, pill_rect, radius, scale);

        if (next_content.kind == PillKind::CapsLock) {
            DrawCapsLockIcon(g, pill_rect);
        } else if (!next_content.text.empty()) {
            DrawPillText(g, pill_rect, next_content.text, font, scale);
        }

        pill_w_px              = new_pill_w_px;
        pill_h_px              = new_pill_h_px;
        shadow_pad_px          = new_shadow_pad_px;
        rendered_content       = next_content;
        rendered_theme         = theme;
        rendered_dpi           = dpi;
        rendered_pill_h_dip    = cfg.pill_height_dip;
        rendered_font_size_dip = cfg.font_size_dip;
        rendered_valid         = true;
        return true;
    }

    void DrawShadow(Gdiplus::Graphics& g,
                    const Gdiplus::RectF& pill_rect,
                    float radius,
                    float scale) const {
        const float base_alpha =
            (theme.shadow.a > 0) ? (static_cast<float>(theme.shadow.a) / 255.0f) : 0.28f;
        constexpr int kPasses      = 6;
        const float offset_y       = 1.5f * scale;
        constexpr float kWeightSum = 91.0f / 36.0f;

        for (int i = kPasses - 1; i >= 0; --i) {
            const float spread  = (0.8f + static_cast<float>(i) * 0.95f) * scale;
            const float t       = 1.0f - (static_cast<float>(i) / static_cast<float>(kPasses));
            const float layer_a = std::clamp(base_alpha * (t * t) / kWeightSum, 0.0f, 1.0f);
            const int alpha_u8  = static_cast<int>(std::lround(layer_a * 255.0f));
            if (alpha_u8 <= 0) {
                continue;
            }

            const Gdiplus::RectF r(pill_rect.X - spread,
                                   pill_rect.Y - spread + offset_y,
                                   pill_rect.Width + 2.0f * spread,
                                   pill_rect.Height + 2.0f * spread);
            Gdiplus::GraphicsPath path;
            AddRoundedRectPath(path, r, radius + spread * 0.75f);

            Gdiplus::SolidBrush brush(ToGdipColor(theme.shadow, alpha_u8));
            g.FillPath(&brush, &path);
        }
    }

    void DrawPillBody(Gdiplus::Graphics& g,
                      const Gdiplus::RectF& pill_rect,
                      float radius,
                      float scale) const {
        Gdiplus::GraphicsPath pill_path;
        AddRoundedRectPath(pill_path, pill_rect, radius);

        Gdiplus::SolidBrush bg_brush(ToGdipColor(theme.background));
        g.FillPath(&bg_brush, &pill_path);

        const float stroke = 0.75f * scale;
        const float inset  = stroke * 0.5f;
        const Gdiplus::RectF inner(pill_rect.X + inset,
                                   pill_rect.Y + inset,
                                   std::max(0.0f, pill_rect.Width - 2.0f * inset),
                                   std::max(0.0f, pill_rect.Height - 2.0f * inset));
        Gdiplus::GraphicsPath hi_path;
        AddRoundedRectPath(hi_path, inner, std::max(0.0f, radius - inset));

        // Subtle 0.75 DIP inner highlight (rgba(255,255,255,0.14))
        Gdiplus::Pen hi_pen(Gdiplus::Color(36, 255, 255, 255), stroke);
        g.DrawPath(&hi_pen, &hi_path);
    }

    void DrawPillText(Gdiplus::Graphics& g,
                      const Gdiplus::RectF& pill_rect,
                      const std::wstring& label,
                      const Gdiplus::Font& font,
                      float scale) const {
        Gdiplus::SolidBrush fg_brush(ToGdipColor(theme.foreground));

        Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
        fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetFormatFlags(fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsNoWrap);

        // Slight upward optical shift (-0.25 DIP) so uppercase glyphs sit dead-center.
        const Gdiplus::RectF text_rect(pill_rect.X,
                                       pill_rect.Y - 0.25f * scale,
                                       pill_rect.Width,
                                       pill_rect.Height);
        g.DrawString(label.c_str(),
                     static_cast<INT>(label.size()),
                     &font,
                     text_rect,
                     &fmt,
                     &fg_brush);
    }

    void DrawCapsLockIcon(Gdiplus::Graphics& g, const Gdiplus::RectF& pill_rect) const {
        const float icon_scale = pill_rect.Height / 23.0f;
        const float stroke_w   = 1.6f * icon_scale;
        const float cx         = pill_rect.X + pill_rect.Width * 0.5f;
        const float cy         = pill_rect.Y + pill_rect.Height * 0.5f;

        auto pt = [cx, cy, icon_scale](float x, float y) -> Gdiplus::PointF {
            return Gdiplus::PointF(cx + x * icon_scale, cy + y * icon_scale);
        };

        Gdiplus::Pen pen(ToGdipColor(theme.foreground), stroke_w);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);

        const Gdiplus::PointF arrow_pts[] = {
            pt(0.0f, -5.6f),
            pt(4.5f, -0.9f),
            pt(2.2f, -0.9f),
            pt(2.2f, 2.3f),
            pt(-2.2f, 2.3f),
            pt(-2.2f, -0.9f),
            pt(-4.5f, -0.9f),
        };
        Gdiplus::GraphicsPath arrow_path;
        arrow_path.AddPolygon(arrow_pts, static_cast<INT>(sizeof(arrow_pts) / sizeof(arrow_pts[0])));
        g.DrawPath(&pen, &arrow_path);

        g.DrawLine(&pen, pt(-2.35f, 5.05f), pt(2.35f, 5.05f));
    }

    POINT ComputeWindowPos(const RECT& anchor, const RECT& work_area, UINT dpi) const {
        const float scale  = static_cast<float>(dpi) / 96.0f;
        const int offset_x = static_cast<int>(std::lround(cfg.offset_x_dip * scale));
        const int offset_y = static_cast<int>(std::lround(cfg.offset_y_dip * scale));
        return ComputePillPlacement(anchor,
                                    work_area,
                                    pill_w_px,
                                    pill_h_px,
                                    offset_x,
                                    offset_y,
                                    shadow_pad_px);
    }

    void PresentFull() {
        if (!hwnd || !mem_dc || dib_width_px <= 0 || dib_height_px <= 0) {
            return;
        }

        POINT pt_src{0, 0};
        SIZE sz{dib_width_px, dib_height_px};
        BLENDFUNCTION blend{};
        blend.BlendOp             = AC_SRC_OVER;
        blend.BlendFlags          = 0;
        blend.SourceConstantAlpha = alpha;
        blend.AlphaFormat         = AC_SRC_ALPHA;

        UpdateLayeredWindow(hwnd,
                            nullptr,
                            &window_pos,
                            &sz,
                            mem_dc,
                            &pt_src,
                            0,
                            &blend,
                            ULW_ALPHA);
    }

    void PresentPositionOrAlphaOnly() {
        if (!hwnd) {
            return;
        }

        BLENDFUNCTION blend{};
        blend.BlendOp             = AC_SRC_OVER;
        blend.BlendFlags          = 0;
        blend.SourceConstantAlpha = alpha;
        blend.AlphaFormat         = AC_SRC_ALPHA;

        UpdateLayeredWindow(hwnd,
                            nullptr,
                            &window_pos,
                            nullptr,
                            nullptr,
                            nullptr,
                            0,
                            &blend,
                            ULW_ALPHA);
    }

    void ShowWindowNoActivate() {
        if (!hwnd) {
            return;
        }
        SetWindowPos(hwnd,
                     HWND_TOPMOST,
                     0,
                     0,
                     0,
                     0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void HideWindow() {
        anim_state = AnimState::Hidden;
        alpha      = 0;
        if (hwnd) {
            ShowWindow(hwnd, SW_HIDE);
        }
    }
};

PillRenderer::PillRenderer() : impl_(new Impl()) {}

PillRenderer::~PillRenderer() {
    Shutdown();
    delete impl_;
    impl_ = nullptr;
}

bool PillRenderer::Init(HINSTANCE hinst) {
    return impl_ && impl_->Init(hinst);
}

void PillRenderer::Shutdown() {
    if (impl_) {
        impl_->Shutdown();
    }
}

void PillRenderer::SetTheme(const ThemeColors& theme) {
    if (!impl_ || impl_->theme == theme) {
        return;
    }
    impl_->theme          = theme;
    impl_->rendered_valid = false;

    if (impl_->anim_state != AnimState::Hidden) {
        RECT work_area{};
        UINT dpi = 96;
        impl_->QueryMonitorMetrics(impl_->anchor_rect, work_area, dpi);
        if (impl_->RenderSurface(impl_->content, dpi)) {
            impl_->window_pos = impl_->ComputeWindowPos(impl_->anchor_rect, work_area, dpi);
            impl_->PresentFull();
        }
    }
}

void PillRenderer::SetConfig(const Config& cfg) {
    if (!impl_) {
        return;
    }
    const bool visual_changed = (impl_->cfg.pill_height_dip != cfg.pill_height_dip) ||
                                (impl_->cfg.font_size_dip != cfg.font_size_dip);
    impl_->cfg = cfg;
    if (visual_changed) {
        impl_->rendered_valid = false;
    }

    if (impl_->anim_state != AnimState::Hidden) {
        RECT work_area{};
        UINT dpi = 96;
        impl_->QueryMonitorMetrics(impl_->anchor_rect, work_area, dpi);
        if (impl_->NeedsRender(impl_->content, dpi)) {
            if (impl_->RenderSurface(impl_->content, dpi)) {
                impl_->window_pos = impl_->ComputeWindowPos(impl_->anchor_rect, work_area, dpi);
                impl_->PresentFull();
            }
        } else {
            impl_->window_pos = impl_->ComputeWindowPos(impl_->anchor_rect, work_area, dpi);
            impl_->PresentPositionOrAlphaOnly();
        }
    }
}

void PillRenderer::ShowAt(const PillContent& content, const RECT& anchor_rect, bool persistent) {
    if (!impl_ || !impl_->hwnd) {
        return;
    }

    RECT work_area{};
    UINT dpi = 96;
    impl_->QueryMonitorMetrics(anchor_rect, work_area, dpi);

    if (impl_->NeedsRender(content, dpi)) {
        if (!impl_->RenderSurface(content, dpi)) {
            return;
        }
    }

    impl_->content     = content;
    impl_->anchor_rect = anchor_rect;
    impl_->persistent  = persistent;
    impl_->window_pos  = impl_->ComputeWindowPos(anchor_rect, work_area, dpi);

    const uint64_t now = GetTickCount64();
    if (impl_->anim_state == AnimState::Hidden) {
        if (impl_->cfg.fade_in_ms <= 0) {
            impl_->alpha         = 255;
            impl_->anim_state    = AnimState::Holding;
            impl_->hold_start_ms = now;
        } else {
            impl_->alpha            = 0;
            impl_->anim_start_alpha = 0;
            impl_->anim_start_ms    = now;
            impl_->anim_state       = AnimState::FadingIn;
        }
    } else if (impl_->alpha >= 254 || impl_->cfg.fade_in_ms <= 0) {
        impl_->alpha         = 255;
        impl_->anim_state    = AnimState::Holding;
        impl_->hold_start_ms = now;
    } else {
        impl_->anim_start_alpha = impl_->alpha;
        impl_->anim_start_ms    = now;
        impl_->anim_state       = AnimState::FadingIn;
    }

    impl_->PresentFull();
    impl_->ShowWindowNoActivate();
}

void PillRenderer::MoveTo(const RECT& anchor_rect) {
    if (!impl_ || !impl_->hwnd) {
        return;
    }
    impl_->anchor_rect = anchor_rect;
    if (impl_->anim_state == AnimState::Hidden) {
        return;
    }

    RECT work_area{};
    UINT dpi = 96;
    impl_->QueryMonitorMetrics(anchor_rect, work_area, dpi);

    if (dpi != impl_->rendered_dpi || !impl_->rendered_valid) {
        if (!impl_->RenderSurface(impl_->content, dpi)) {
            return;
        }
        impl_->window_pos = impl_->ComputeWindowPos(anchor_rect, work_area, dpi);
        impl_->PresentFull();
        return;
    }

    const POINT next_pos = impl_->ComputeWindowPos(anchor_rect, work_area, dpi);
    if (next_pos.x == impl_->window_pos.x && next_pos.y == impl_->window_pos.y) {
        return;
    }
    impl_->window_pos = next_pos;
    impl_->PresentPositionOrAlphaOnly();
}

void PillRenderer::Hide(bool immediate) {
    if (!impl_ || impl_->anim_state == AnimState::Hidden) {
        return;
    }

    if (immediate || impl_->cfg.fade_out_ms <= 0 || impl_->alpha == 0) {
        impl_->HideWindow();
        return;
    }

    if (impl_->anim_state != AnimState::FadingOut) {
        impl_->anim_state       = AnimState::FadingOut;
        impl_->anim_start_alpha = impl_->alpha;
        impl_->anim_start_ms    = GetTickCount64();
    }
}

bool PillRenderer::IsVisible() const {
    return impl_ && impl_->anim_state != AnimState::Hidden;
}

bool PillRenderer::IsAnimating() const {
    if (!impl_) {
        return false;
    }
    if (impl_->anim_state == AnimState::FadingIn || impl_->anim_state == AnimState::FadingOut) {
        return true;
    }
    if (impl_->anim_state == AnimState::Holding && !impl_->persistent) {
        return true;
    }
    return false;
}

PillContent PillRenderer::CurrentContent() const {
    return impl_ ? impl_->content : PillContent{};
}

bool PillRenderer::TickAnimation(uint64_t now_ms) {
    if (!impl_) {
        return false;
    }

    switch (impl_->anim_state) {
        case AnimState::Hidden:
            return false;

        case AnimState::FadingIn: {
            const uint64_t elapsed =
                (now_ms >= impl_->anim_start_ms) ? (now_ms - impl_->anim_start_ms) : 0;
            const int dur = std::max(1, impl_->cfg.fade_in_ms);
            const float t = std::min(1.0f, static_cast<float>(elapsed) / static_cast<float>(dur));
            const float inv  = 1.0f - t;
            const float ease = 1.0f - (inv * inv * inv);  // Cubic ease-out

            const float start_a  = static_cast<float>(impl_->anim_start_alpha);
            const uint8_t next_a = static_cast<uint8_t>(
                std::clamp(static_cast<int>(std::lround(start_a + (255.0f - start_a) * ease)), 0, 255));

            if (next_a != impl_->alpha) {
                impl_->alpha = next_a;
                impl_->PresentPositionOrAlphaOnly();
            }

            if (t >= 1.0f) {
                if (impl_->alpha != 255) {
                    impl_->alpha = 255;
                    impl_->PresentPositionOrAlphaOnly();
                }
                impl_->anim_state    = AnimState::Holding;
                impl_->hold_start_ms = now_ms;
                return !impl_->persistent;
            }
            return true;
        }

        case AnimState::Holding: {
            if (impl_->persistent) {
                return false;
            }
            const uint64_t elapsed =
                (now_ms >= impl_->hold_start_ms) ? (now_ms - impl_->hold_start_ms) : 0;
            const uint64_t hold_dur =
                static_cast<uint64_t>(std::max(0, impl_->cfg.display_duration_ms));
            if (elapsed >= hold_dur) {
                if (impl_->cfg.fade_out_ms <= 0) {
                    impl_->HideWindow();
                    return false;
                }
                impl_->anim_state       = AnimState::FadingOut;
                impl_->anim_start_alpha = impl_->alpha;
                impl_->anim_start_ms    = now_ms;
            }
            return true;
        }

        case AnimState::FadingOut: {
            const uint64_t elapsed =
                (now_ms >= impl_->anim_start_ms) ? (now_ms - impl_->anim_start_ms) : 0;
            const int dur    = std::max(1, impl_->cfg.fade_out_ms);
            const float t    = std::min(1.0f, static_cast<float>(elapsed) / static_cast<float>(dur));
            const float ease = t * t * t;  // Cubic ease-in

            const float start_a  = static_cast<float>(impl_->anim_start_alpha);
            const uint8_t next_a = static_cast<uint8_t>(
                std::clamp(static_cast<int>(std::lround(start_a * (1.0f - ease))), 0, 255));

            if (next_a != impl_->alpha) {
                impl_->alpha = next_a;
                impl_->PresentPositionOrAlphaOnly();
            }

            if (t >= 1.0f) {
                impl_->HideWindow();
                return false;
            }
            return true;
        }
    }

    return false;
}

HWND PillRenderer::WindowHandle() const {
    return impl_ ? impl_->hwnd : nullptr;
}

}  // namespace bloblang

#include "../src/caret.hpp"
#include "../src/common.hpp"
#include "../src/config.hpp"
#include "../src/theme.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

int g_total = 0;
int g_failed = 0;

struct TestContext {
    const char* name = nullptr;
    int failures = 0;
};

TestContext* g_ctx = nullptr;

void Fail(const char* expr, int line) {
    if (g_ctx != nullptr) {
        ++g_ctx->failures;
        std::printf("  [FAIL] %s (line %d): %s\n", g_ctx->name, line, expr);
    } else {
        std::printf("  [FAIL] (line %d): %s\n", line, expr);
    }
}

#define CHECK(expr)               \
    do {                          \
        if (!(expr)) {            \
            Fail(#expr, __LINE__);\
        }                         \
    } while (false)

#define CHECK_NEAR(a, b, eps)                                             \
    do {                                                                  \
        const double _va = static_cast<double>(a);                        \
        const double _vb = static_cast<double>(b);                        \
        if (std::fabs(_va - _vb) > static_cast<double>(eps)) {            \
            Fail(#a " ~= " #b, __LINE__);                                 \
        }                                                                 \
    } while (false)

void RunTest(const char* name, void (*fn)()) {
    ++g_total;
    TestContext ctx{name, 0};
    g_ctx = &ctx;
    fn();
    g_ctx = nullptr;
    if (ctx.failures > 0) {
        ++g_failed;
    }
}

using namespace bloblang;

// ============================================================================
// 1. config tests
// ============================================================================

void TestConfigDefaults() {
    const Config def{};
    CHECK(def.display_duration_ms == 1500);
    CHECK(def.fade_in_ms == 90);
    CHECK(def.fade_out_ms == 180);
    CHECK_NEAR(def.pill_height_dip, 23.0f, 1e-4);
    CHECK_NEAR(def.font_size_dip, 12.5f, 1e-4);
    CHECK_NEAR(def.offset_x_dip, 0.0f, 1e-4);
    CHECK_NEAR(def.offset_y_dip, 4.0f, 1e-4);
    CHECK(def.show_on_focus == true);
    CHECK(def.show_caps_lock == true);
    CHECK(def.mouse_fallback == true);
    CHECK(def.show_tray_icon == true);
    CHECK(def.use_theme_accent == true);
    CHECK(def.custom_accent_hex.empty());
    CHECK(def.custom_labels.empty());

    const Config parsed = ParseConfigToml("");
    CHECK(parsed.display_duration_ms == def.display_duration_ms);
    CHECK(parsed.fade_in_ms == def.fade_in_ms);
    CHECK(parsed.fade_out_ms == def.fade_out_ms);
    CHECK_NEAR(parsed.pill_height_dip, def.pill_height_dip, 1e-4);
    CHECK_NEAR(parsed.font_size_dip, def.font_size_dip, 1e-4);
    CHECK_NEAR(parsed.offset_x_dip, def.offset_x_dip, 1e-4);
    CHECK_NEAR(parsed.offset_y_dip, def.offset_y_dip, 1e-4);
    CHECK(parsed.show_on_focus == def.show_on_focus);
    CHECK(parsed.show_caps_lock == def.show_caps_lock);
    CHECK(parsed.mouse_fallback == def.mouse_fallback);
    CHECK(parsed.show_tray_icon == def.show_tray_icon);
    CHECK(parsed.use_theme_accent == def.use_theme_accent);
    CHECK(parsed.custom_accent_hex.empty());
    CHECK(parsed.custom_labels.empty());
}

void TestConfigParseTomlFull() {
    // Include UTF-8 BOM, comments, inline comments, ints, floats, bools,
    // quoted strings containing '#', and [labels] with bare & quoted keys.
    const std::string toml =
        "\xEF\xBB\xBF"
        "# Full-line comment\n"
        "display_duration_ms = 2400 # inline comment\n"
        "fade_in_ms = 50\n"
        "fade_out_ms = 320\n"
        "pill_height_dip = 28.5\n"
        "font_size_dip = 14.25\n"
        "offset_x_dip = -12.5\n"
        "offset_y_dip = 8.0\n"
        "show_on_focus = false # comment\n"
        "show_caps_lock = false\n"
        "mouse_fallback = true\n"
        "show_tray_icon = false\n"
        "use_theme_accent = false\n"
        "custom_accent_hex = \"#0078D4\" # hash inside quotes must stay\n"
        "\n"
        "[labels] # section comment\n"
        "0419 = \"\xD0\xA0\xD0\xA3\" # Russian\n"
        "\"0409\" = \"EN\"\n"
        "0x0422 = '\xD0\xA3\xD0\x9A'\n";

    const Config cfg = ParseConfigToml(toml);
    CHECK(cfg.display_duration_ms == 2400);
    CHECK(cfg.fade_in_ms == 50);
    CHECK(cfg.fade_out_ms == 320);
    CHECK_NEAR(cfg.pill_height_dip, 28.5f, 1e-4);
    CHECK_NEAR(cfg.font_size_dip, 14.25f, 1e-4);
    CHECK_NEAR(cfg.offset_x_dip, -12.5f, 1e-4);
    CHECK_NEAR(cfg.offset_y_dip, 8.0f, 1e-4);
    CHECK(cfg.show_on_focus == false);
    CHECK(cfg.show_caps_lock == false);
    CHECK(cfg.mouse_fallback == true);
    CHECK(cfg.show_tray_icon == false);
    CHECK(cfg.use_theme_accent == false);
    CHECK(cfg.custom_accent_hex == L"#0078D4");

    CHECK(cfg.custom_labels.size() == 3);
    CHECK(cfg.custom_labels.at(0x0419) == L"\u0420\u0423");
    CHECK(cfg.custom_labels.at(0x0409) == L"EN");
    CHECK(cfg.custom_labels.at(0x0422) == L"\u0423\u041A");
}

void TestConfigInvalidLinesIgnored() {
    const std::string toml =
        "this is not valid toml\n"
        "= missing_key\n"
        "display_duration_ms = not_an_int\n"
        "pill_height_dip = NaN\n"
        "show_on_focus = maybe\n"
        "custom_accent_hex = unquoted_string\n"
        "unknown_key = 123\n"
        "fade_in_ms = 120\n"
        "[unknown_section]\n"
        "fade_in_ms = 999\n"
        "[labels]\n"
        "not_hex = \"XX\"\n"
        "0000 = \"ZERO\"\n"
        "0407 = unquoted\n"
        "040C = \"FR\"\n";

    const Config cfg = ParseConfigToml(toml);
    CHECK(cfg.display_duration_ms == 1500);
    CHECK_NEAR(cfg.pill_height_dip, 23.0f, 1e-4);
    CHECK(cfg.show_on_focus == true);
    CHECK(cfg.custom_accent_hex.empty());
    CHECK(cfg.fade_in_ms == 120);
    CHECK(cfg.custom_labels.size() == 1);
    CHECK(cfg.custom_labels.at(0x040C) == L"FR");
}

void TestConfigOutOfRangeClamping() {
    const std::string low_toml =
        "display_duration_ms = -500\n"
        "fade_in_ms = -10\n"
        "fade_out_ms = -1\n"
        "pill_height_dip = 2.0\n"
        "font_size_dip = 1.0\n"
        "offset_x_dip = -999.5\n"
        "offset_y_dip = -500.0\n";

    const Config low = ParseConfigToml(low_toml);
    CHECK(low.display_duration_ms == 100);
    CHECK(low.fade_in_ms == 0);
    CHECK(low.fade_out_ms == 0);
    CHECK_NEAR(low.pill_height_dip, 14.0f, 1e-4);
    CHECK_NEAR(low.font_size_dip, 8.0f, 1e-4);
    CHECK_NEAR(low.offset_x_dip, -200.0f, 1e-4);
    CHECK_NEAR(low.offset_y_dip, -200.0f, 1e-4);

    const std::string high_toml =
        "display_duration_ms = 999999\n"
        "fade_in_ms = 50000\n"
        "fade_out_ms = 9999\n"
        "pill_height_dip = 128.0\n"
        "font_size_dip = 72.0\n"
        "offset_x_dip = 999.5\n"
        "offset_y_dip = 500.0\n";

    const Config high = ParseConfigToml(high_toml);
    CHECK(high.display_duration_ms == 30000);
    CHECK(high.fade_in_ms == 2000);
    CHECK(high.fade_out_ms == 2000);
    CHECK_NEAR(high.pill_height_dip, 64.0f, 1e-4);
    CHECK_NEAR(high.font_size_dip, 36.0f, 1e-4);
    CHECK_NEAR(high.offset_x_dip, 200.0f, 1e-4);
    CHECK_NEAR(high.offset_y_dip, 200.0f, 1e-4);
}

void TestConfigSerializeRoundTrip() {
    Config orig{};
    orig.display_duration_ms = 1850;
    orig.fade_in_ms = 75;
    orig.fade_out_ms = 210;
    orig.pill_height_dip = 26.5f;
    orig.font_size_dip = 13.25f;
    orig.offset_x_dip = -6.5f;
    orig.offset_y_dip = 9.0f;
    orig.show_on_focus = false;
    orig.show_caps_lock = true;
    orig.mouse_fallback = false;
    orig.show_tray_icon = false;
    orig.use_theme_accent = false;
    orig.custom_accent_hex = L"#107C10";
    orig.custom_labels[0x0409] = L"US";
    orig.custom_labels[0x0419] = L"\u0420\u0423";
    orig.custom_labels[0x0422] = L"\u0423\u041A";

    const std::string serialized = SerializeConfigToml(orig);
    CHECK(!serialized.empty());

    const Config rt = ParseConfigToml(serialized);
    CHECK(rt.display_duration_ms == orig.display_duration_ms);
    CHECK(rt.fade_in_ms == orig.fade_in_ms);
    CHECK(rt.fade_out_ms == orig.fade_out_ms);
    CHECK_NEAR(rt.pill_height_dip, orig.pill_height_dip, 1e-2);
    CHECK_NEAR(rt.font_size_dip, orig.font_size_dip, 1e-2);
    CHECK_NEAR(rt.offset_x_dip, orig.offset_x_dip, 1e-2);
    CHECK_NEAR(rt.offset_y_dip, orig.offset_y_dip, 1e-2);
    CHECK(rt.show_on_focus == orig.show_on_focus);
    CHECK(rt.show_caps_lock == orig.show_caps_lock);
    CHECK(rt.mouse_fallback == orig.mouse_fallback);
    CHECK(rt.show_tray_icon == orig.show_tray_icon);
    CHECK(rt.use_theme_accent == orig.use_theme_accent);
    CHECK(rt.custom_accent_hex == orig.custom_accent_hex);
    CHECK(rt.custom_labels == orig.custom_labels);
}

// ============================================================================
// 2. theme tests
// ============================================================================

void TestThemeParseHexColor() {
    ColorRgba c{};
    CHECK(ParseHexColor(L"#0078D4", c));
    CHECK((c == ColorRgba{0x00, 0x78, 0xD4, 0xFF}));

    CHECK(ParseHexColor(L"0078d4", c));
    CHECK((c == ColorRgba{0x00, 0x78, 0xD4, 0xFF}));

    CHECK(ParseHexColor(L"  #107C10  ", c));
    CHECK((c == ColorRgba{0x10, 0x7C, 0x10, 0xFF}));

    CHECK(ParseHexColor(L"#FFD93D80", c));
    CHECK((c == ColorRgba{0xFF, 0xD9, 0x3D, 0x80}));

    const ColorRgba sentinel{1, 2, 3, 4};
    c = sentinel;
    CHECK(!ParseHexColor(L"", c));
    CHECK(!ParseHexColor(L"#", c));
    CHECK(!ParseHexColor(L"#12345", c));
    CHECK(!ParseHexColor(L"#1234567", c));
    CHECK(!ParseHexColor(L"#123456789", c));
    CHECK(!ParseHexColor(L"#GGGGGG", c));
    CHECK(!ParseHexColor(L"not-a-color", c));
    CHECK(c == sentinel);
}

void TestThemeDecodeDwmAbgr() {
    // DWM AccentColor DWORD is 0xAABBGGRR; DecodeDwmAbgr extracts R, G, B and forces A=255.
    const ColorRgba blue = DecodeDwmAbgr(0xFFD47800u);
    CHECK((blue == ColorRgba{0x00, 0x78, 0xD4, 0xFF}));

    const ColorRgba alpha_zero = DecodeDwmAbgr(0x00332211u);
    CHECK((alpha_zero == ColorRgba{0x11, 0x22, 0x33, 0xFF}));

    const ColorRgba mixed = DecodeDwmAbgr(0xAA123456u);
    CHECK((mixed == ColorRgba{0x56, 0x34, 0x12, 0xFF}));
}

void TestThemeRelativeLuminance() {
    CHECK_NEAR(RelativeLuminance(ColorRgba{0, 0, 0, 255}), 0.0, 1e-9);
    CHECK_NEAR(RelativeLuminance(ColorRgba{255, 255, 255, 255}), 1.0, 1e-9);
    CHECK_NEAR(RelativeLuminance(ColorRgba{255, 0, 0, 255}), 0.2126, 1e-6);
    CHECK_NEAR(RelativeLuminance(ColorRgba{0, 255, 0, 255}), 0.7152, 1e-6);
    CHECK_NEAR(RelativeLuminance(ColorRgba{0, 0, 255, 255}), 0.0722, 1e-6);

    const double low_lum = RelativeLuminance(ColorRgba{10, 10, 10, 255});
    const double mid_lum = RelativeLuminance(ColorRgba{128, 128, 128, 255});
    CHECK(low_lum > 0.0 && low_lum < mid_lum && mid_lum < 1.0);
}

void TestThemePickContrastForeground() {
    const ColorRgba kWhite{255, 255, 255, 255};
    const ColorRgba kDark{17, 17, 17, 255};

    ColorRgba bg{};
    CHECK(ParseHexColor(L"#0078D4", bg));
    CHECK(PickContrastForeground(bg) == kWhite);

    CHECK(ParseHexColor(L"#107C10", bg));
    CHECK(PickContrastForeground(bg) == kWhite);

    CHECK(ParseHexColor(L"#FFD93D", bg));
    CHECK(PickContrastForeground(bg) == kDark);

    CHECK(ParseHexColor(L"#D0F0FD", bg));
    CHECK(PickContrastForeground(bg) == kDark);

    CHECK(PickContrastForeground(ColorRgba{0, 0, 0, 255}) == kWhite);
    CHECK(PickContrastForeground(ColorRgba{255, 255, 255, 255}) == kDark);
}

void TestThemeResolveLangIdLabel() {
    Config cfg{};
    CHECK(ResolveLangIdLabel(0x0409, cfg) == L"EN");
    CHECK(ResolveLangIdLabel(0x0419, cfg) == L"\u0420\u0423");
    CHECK(ResolveLangIdLabel(0x0422, cfg) == L"\u0423\u041A");
    CHECK(ResolveLangIdLabel(0x0407, cfg) == L"DE");
    CHECK(ResolveLangIdLabel(0x0000, cfg) == L"??");

    // Primary language ID fallback (e.g., 0x1409 = English New Zealand, primary 0x09).
    CHECK(ResolveLangIdLabel(0x1409, cfg) == L"EN");

    // Custom override wins over curated table.
    cfg.custom_labels[0x0409] = L"US";
    cfg.custom_labels[0x0419] = L"RU";
    CHECK(ResolveLangIdLabel(0x0409, cfg) == L"US");
    CHECK(ResolveLangIdLabel(0x0419, cfg) == L"RU");
    CHECK(ResolveLangIdLabel(0x0422, cfg) == L"\u0423\u041A");

    // ResolveLayoutLabel extracts low 16 bits of HKL.
    const HKL hkl_en = reinterpret_cast<HKL>(static_cast<uintptr_t>(0x04090409u));
    const HKL hkl_de = reinterpret_cast<HKL>(static_cast<uintptr_t>(0xF0010407u));
    CHECK(ResolveLayoutLabel(hkl_en, cfg) == L"US");
    CHECK(ResolveLayoutLabel(hkl_de, cfg) == L"DE");
}

// ============================================================================
// 3. caret placement math tests
// ============================================================================

void TestCaretNormalBelowPlacement() {
    const RECT work{0, 0, 1920, 1040};
    const RECT caret{500, 300, 502, 320};
    // visual_x = 500 - 40/4 + 0 = 490
    // visual_y = 320 + 4 = 324
    const POINT pt = ComputePillPlacement(caret, work, 40, 24, 0, 4, 0);
    CHECK(pt.x == 490);
    CHECK(pt.y == 324);

    // With non-zero offset_x and offset_y
    const POINT pt_off = ComputePillPlacement(caret, work, 40, 24, 6, 8, 0);
    CHECK(pt_off.x == 496);
    CHECK(pt_off.y == 328);
}

void TestCaretBottomEdgeFlipAbove() {
    const RECT work{0, 0, 1920, 1040};
    // Caret near bottom: below_y = 1030 + 4 = 1034, 1034 + 24 = 1058 > 1040 -> flips above.
    // above_y = 1010 - 24 - 4 = 982.
    const RECT caret{500, 1010, 502, 1030};
    const POINT pt = ComputePillPlacement(caret, work, 40, 24, 0, 4, 0);
    CHECK(pt.x == 490);
    CHECK(pt.y == 982);
}

void TestCaretLeftEdgeClamp() {
    const RECT work{0, 0, 1920, 1040};
    // Caret at x=4: visual_x = 4 - 40/4 = -6 -> clamped to work.left (0).
    const RECT caret{4, 300, 6, 320};
    const POINT pt = ComputePillPlacement(caret, work, 40, 24, 0, 4, 0);
    CHECK(pt.x == 0);
    CHECK(pt.y == 324);
}

void TestCaretRightEdgeClamp() {
    const RECT work{0, 0, 1920, 1040};
    // Caret at x=1915: visual_x = 1915 - 10 = 1905; max_x = 1920 - 40 = 1880.
    const RECT caret{1915, 300, 1917, 320};
    const POINT pt = ComputePillPlacement(caret, work, 40, 24, 0, 4, 0);
    CHECK(pt.x == 1880);
    CHECK(pt.y == 324);
}

void TestCaretTopEdgeClamp() {
    const RECT work{0, 100, 1920, 1040};
    // Caret above/near top edge with negative offset_y: visual_y = 95 + (-20) = 75 -> clamped to 100.
    const RECT caret{500, 80, 502, 95};
    const POINT pt = ComputePillPlacement(caret, work, 40, 24, 0, -20, 0);
    CHECK(pt.x == 490);
    CHECK(pt.y == 100);
}

void TestCaretShadowPadOffset() {
    const RECT work{0, 0, 1920, 1040};
    const RECT caret{500, 300, 502, 320};
    const int shadow_pad = 10;
    const POINT pt = ComputePillPlacement(caret, work, 40, 24, 0, 4, shadow_pad);
    CHECK(pt.x == 490 - shadow_pad);
    CHECK(pt.y == 324 - shadow_pad);

    // Shadow pad is subtracted AFTER clamping to work area.
    const RECT left_caret{2, 300, 4, 320};
    const POINT pt_left = ComputePillPlacement(left_caret, work, 40, 24, 0, 4, shadow_pad);
    CHECK(pt_left.x == 0 - shadow_pad);
    CHECK(pt_left.y == 324 - shadow_pad);
}

void TestCaretNegativeMultiMonitorCoords() {
    // Secondary monitor positioned to the left and slightly above primary monitor.
    const RECT work{-1920, -200, 0, 880};
    const int shadow_pad = 8;

    // Normal below-caret placement
    const RECT mid_caret{-1000, -50, -998, -30};
    const POINT pt_mid = ComputePillPlacement(mid_caret, work, 40, 24, 0, 4, shadow_pad);
    // visual_x = -1000 - 10 = -1010; visual_y = -30 + 4 = -26
    CHECK(pt_mid.x == -1010 - shadow_pad);
    CHECK(pt_mid.y == -26 - shadow_pad);

    // Left-edge clamp on negative monitor
    const RECT left_caret{-1918, 100, -1916, 120};
    const POINT pt_left = ComputePillPlacement(left_caret, work, 40, 24, 0, 4, shadow_pad);
    CHECK(pt_left.x == -1920 - shadow_pad);
    CHECK(pt_left.y == 124 - shadow_pad);

    // Right-edge clamp on negative monitor (right = 0 -> max_x = -40)
    const RECT right_caret{-5, 100, -3, 120};
    const POINT pt_right = ComputePillPlacement(right_caret, work, 40, 24, 0, 4, shadow_pad);
    CHECK(pt_right.x == -40 - shadow_pad);
    CHECK(pt_right.y == 124 - shadow_pad);

    // Bottom-edge flip on negative monitor (bottom = 880)
    const RECT bottom_caret{-500, 855, -498, 875};
    const POINT pt_bottom = ComputePillPlacement(bottom_caret, work, 40, 24, 0, 4, shadow_pad);
    // above_y = 855 - 24 - 4 = 827
    CHECK(pt_bottom.x == -510 - shadow_pad);
    CHECK(pt_bottom.y == 827 - shadow_pad);
}

}  // namespace

int main() {
    RunTest("config::Defaults", TestConfigDefaults);
    RunTest("config::ParseTomlFull", TestConfigParseTomlFull);
    RunTest("config::InvalidLinesIgnored", TestConfigInvalidLinesIgnored);
    RunTest("config::OutOfRangeClamping", TestConfigOutOfRangeClamping);
    RunTest("config::SerializeRoundTrip", TestConfigSerializeRoundTrip);

    RunTest("theme::ParseHexColor", TestThemeParseHexColor);
    RunTest("theme::DecodeDwmAbgr", TestThemeDecodeDwmAbgr);
    RunTest("theme::RelativeLuminance", TestThemeRelativeLuminance);
    RunTest("theme::PickContrastForeground", TestThemePickContrastForeground);
    RunTest("theme::ResolveLangIdLabel", TestThemeResolveLangIdLabel);

    RunTest("caret::NormalBelowPlacement", TestCaretNormalBelowPlacement);
    RunTest("caret::BottomEdgeFlipAbove", TestCaretBottomEdgeFlipAbove);
    RunTest("caret::LeftEdgeClamp", TestCaretLeftEdgeClamp);
    RunTest("caret::RightEdgeClamp", TestCaretRightEdgeClamp);
    RunTest("caret::TopEdgeClamp", TestCaretTopEdgeClamp);
    RunTest("caret::ShadowPadOffset", TestCaretShadowPadOffset);
    RunTest("caret::NegativeMultiMonitorCoords", TestCaretNegativeMultiMonitorCoords);

    std::printf("Unit tests: %d passed, %d failed, %d total\n",
                g_total - g_failed, g_failed, g_total);
    return (g_failed == 0) ? 0 : 1;
}

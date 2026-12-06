#include "theme.hpp"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace bloblang {
namespace {

constexpr ColorRgba kDefaultAccentBlue{0, 120, 212, 255};
constexpr ColorRgba kContrastWhite{255, 255, 255, 255};
constexpr ColorRgba kContrastDark{17, 17, 17, 255};

int HexDigitValue(wchar_t ch) {
    if (ch >= L'0' && ch <= L'9') return ch - L'0';
    if (ch >= L'a' && ch <= L'f') return 10 + (ch - L'a');
    if (ch >= L'A' && ch <= L'F') return 10 + (ch - L'A');
    return -1;
}

bool ParseHexByte(wchar_t hi, wchar_t lo, uint8_t& out) {
    const int h = HexDigitValue(hi);
    const int l = HexDigitValue(lo);
    if (h < 0 || l < 0) return false;
    out = static_cast<uint8_t>((h << 4) | l);
    return true;
}

bool ReadRegDword(HKEY root, const wchar_t* subkey, const wchar_t* value_name, DWORD& out) {
    DWORD data = 0;
    DWORD size = sizeof(data);
    const LSTATUS status = RegGetValueW(
        root,
        subkey,
        value_name,
        RRF_RT_REG_DWORD,
        nullptr,
        &data,
        &size);
    if (status != ERROR_SUCCESS || size != sizeof(data)) {
        return false;
    }
    out = data;
    return true;
}

bool ReadAccentPalette(bool apps_use_light_theme, ColorRgba& out) {
    uint8_t palette[32]{};
    DWORD size = sizeof(palette);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
        L"AccentPalette",
        RRF_RT_REG_BINARY,
        nullptr,
        palette,
        &size);
    if (status != ERROR_SUCCESS || size < 16) {
        return false;
    }

    auto read_entry = [&palette](size_t index) -> ColorRgba {
        const size_t off = index * 4;
        return ColorRgba{palette[off + 0], palette[off + 1], palette[off + 2], 255};
    };

    // Palette indices: 0=Light3, 1=Light2, 2=Light1, 3=Accent, 4=Dark1, 5=Dark2, 6=Dark3
    ColorRgba accent = read_entry(3);
    if (!apps_use_light_theme && RelativeLuminance(accent) < 0.12) {
        accent = read_entry(2);  // AccentLight1 for vibrancy on dark theme
    }
    out = accent;
    return true;
}

bool ReadDwmAccentColor(ColorRgba& out) {
    DWORD abgr = 0;
    if (ReadRegDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", abgr)) {
        out = DecodeDwmAbgr(abgr);
        return true;
    }

    DWORD argb = 0;
    BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque))) {
        out = ColorRgba{
            static_cast<uint8_t>((argb >> 16) & 0xFFu),
            static_cast<uint8_t>((argb >> 8) & 0xFFu),
            static_cast<uint8_t>(argb & 0xFFu),
            255,
        };
        return true;
    }
    return false;
}

const wchar_t* LookupCuratedExact(uint16_t lang_id) {
    switch (lang_id) {
        case 0x0409: case 0x0809: case 0x0C09: case 0x1009: return L"EN";
        case 0x0419: return L"\u0420\u0423";  // РУ
        case 0x0422: return L"\u0423\u041A";  // УК
        case 0x0423: return L"\u0411\u0415";  // БЕ
        case 0x043F: return L"\u049A\u0410";  // ҚА
        case 0x0407: case 0x0807: case 0x0C07: return L"DE";
        case 0x040C: case 0x080C: case 0x0C0C: return L"FR";
        case 0x040A: case 0x080A: return L"ES";
        case 0x0410: return L"IT";
        case 0x0415: return L"PL";
        case 0x0416: case 0x0816: return L"PT";
        case 0x041F: return L"TR";
        case 0x0411: return L"JA";
        case 0x0804: case 0x0404: return L"ZH";
        case 0x0412: return L"KO";
        case 0x0401: return L"AR";
        case 0x040D: return L"HE";
        case 0x0405: return L"CS";
        case 0x040E: return L"HU";
        case 0x0413: return L"NL";
        case 0x041D: return L"SV";
        case 0x040B: return L"FI";
        case 0x0414: return L"NO";
        case 0x0406: return L"DA";
        case 0x0408: return L"EL";
        case 0x0418: return L"RO";
        case 0x0402: return L"\u0411\u0413";  // БГ
        case 0x081A: case 0x0C1A: return L"\u0421\u0420";  // СР
        case 0x0437: return L"\u10E5\u10D0";  // ქა
        case 0x042B: return L"\u0540\u0531";  // ՀԱ
        default: return nullptr;
    }
}

const wchar_t* LookupCuratedPrimary(uint16_t primary_id) {
    switch (primary_id) {
        case 0x09: return L"EN";              // English
        case 0x19: return L"\u0420\u0423";    // Russian (РУ)
        case 0x22: return L"\u0423\u041A";    // Ukrainian (УК)
        case 0x23: return L"\u0411\u0415";    // Belarusian (БЕ)
        case 0x3F: return L"\u049A\u0410";    // Kazakh (ҚА)
        case 0x07: return L"DE";              // German
        case 0x0C: return L"FR";              // French
        case 0x0A: return L"ES";              // Spanish
        case 0x10: return L"IT";              // Italian
        case 0x15: return L"PL";              // Polish
        case 0x16: return L"PT";              // Portuguese
        case 0x1F: return L"TR";              // Turkish
        case 0x11: return L"JA";              // Japanese
        case 0x04: return L"ZH";              // Chinese
        case 0x12: return L"KO";              // Korean
        case 0x01: return L"AR";              // Arabic
        case 0x0D: return L"HE";              // Hebrew
        case 0x05: return L"CS";              // Czech
        case 0x0E: return L"HU";              // Hungarian
        case 0x13: return L"NL";              // Dutch
        case 0x1D: return L"SV";              // Swedish
        case 0x0B: return L"FI";              // Finnish
        case 0x14: return L"NO";              // Norwegian
        case 0x06: return L"DA";              // Danish
        case 0x08: return L"EL";              // Greek
        case 0x18: return L"RO";              // Romanian
        case 0x02: return L"\u0411\u0413";    // Bulgarian (БГ)
        case 0x37: return L"\u10E5\u10D0";    // Georgian (ქა)
        case 0x2B: return L"\u0540\u0531";    // Armenian (ՀԱ)
        default: return nullptr;
    }
}

std::wstring UppercaseUnicode(std::wstring_view src) {
    if (src.empty()) return {};

    const int needed = LCMapStringEx(
        LOCALE_NAME_INVARIANT,
        LCMAP_UPPERCASE,
        src.data(),
        static_cast<int>(src.size()),
        nullptr,
        0,
        nullptr,
        nullptr,
        0);
    if (needed > 0) {
        std::wstring result(static_cast<size_t>(needed), L'\0');
        const int written = LCMapStringEx(
            LOCALE_NAME_INVARIANT,
            LCMAP_UPPERCASE,
            src.data(),
            static_cast<int>(src.size()),
            result.data(),
            needed,
            nullptr,
            nullptr,
            0);
        if (written > 0) {
            result.resize(static_cast<size_t>(written));
            return result;
        }
    }

    std::wstring fallback(src);
    CharUpperBuffW(fallback.data(), static_cast<DWORD>(fallback.size()));
    return fallback;
}

std::wstring ExtractTwoLettersUpper(std::wstring_view text) {
    std::wstring letters;
    letters.reserve(2);
    for (wchar_t ch : text) {
        WORD char_type = 0;
        if (GetStringTypeW(CT_CTYPE1, &ch, 1, &char_type) && (char_type & C1_ALPHA) != 0) {
            letters.push_back(ch);
            if (letters.size() == 2) break;
        }
    }
    if (letters.empty()) return {};
    return UppercaseUnicode(letters);
}

}  // namespace

bool ParseHexColor(std::wstring_view hex, ColorRgba& out) {
    while (!hex.empty() && (hex.front() == L' ' || hex.front() == L'\t' ||
                            hex.front() == L'\r' || hex.front() == L'\n')) {
        hex.remove_prefix(1);
    }
    while (!hex.empty() && (hex.back() == L' ' || hex.back() == L'\t' ||
                            hex.back() == L'\r' || hex.back() == L'\n')) {
        hex.remove_suffix(1);
    }
    if (!hex.empty() && hex.front() == L'#') {
        hex.remove_prefix(1);
    }
    if (hex.size() != 6 && hex.size() != 8) {
        return false;
    }

    ColorRgba parsed{};
    if (!ParseHexByte(hex[0], hex[1], parsed.r) ||
        !ParseHexByte(hex[2], hex[3], parsed.g) ||
        !ParseHexByte(hex[4], hex[5], parsed.b)) {
        return false;
    }
    if (hex.size() == 8) {
        if (!ParseHexByte(hex[6], hex[7], parsed.a)) {
            return false;
        }
    } else {
        parsed.a = 255;
    }

    out = parsed;
    return true;
}

ColorRgba DecodeDwmAbgr(uint32_t abgr) {
    return ColorRgba{
        static_cast<uint8_t>(abgr & 0xFFu),
        static_cast<uint8_t>((abgr >> 8) & 0xFFu),
        static_cast<uint8_t>((abgr >> 16) & 0xFFu),
        255,
    };
}

double RelativeLuminance(ColorRgba c) {
    auto linearize = [](uint8_t channel) -> double {
        const double s = static_cast<double>(channel) / 255.0;
        if (s <= 0.04045) {
            return s / 12.92;
        }
        return std::pow((s + 0.055) / 1.055, 2.4);
    };

    const double r = linearize(c.r);
    const double g = linearize(c.g);
    const double b = linearize(c.b);
    return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

ColorRgba PickContrastForeground(ColorRgba bg) {
    const double bg_lum = RelativeLuminance(bg);
    const double white_lum = 1.0;
    const double dark_lum = RelativeLuminance(kContrastDark);

    auto contrast_ratio = [](double l1, double l2) -> double {
        const double hi = std::max(l1, l2);
        const double lo = std::min(l1, l2);
        return (hi + 0.05) / (lo + 0.05);
    };

    const double cr_white = contrast_ratio(bg_lum, white_lum);
    const double cr_dark = contrast_ratio(bg_lum, dark_lum);
    return (cr_white >= cr_dark) ? kContrastWhite : kContrastDark;
}

ThemeColors LoadThemeColors(const Config& cfg) {
    bool apps_use_light_theme = false;
    DWORD light_val = 0;
    if (ReadRegDword(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            light_val)) {
        apps_use_light_theme = (light_val != 0);
    }

    ColorRgba bg = kDefaultAccentBlue;
    bool bg_resolved = false;

    if (!cfg.use_theme_accent && !cfg.custom_accent_hex.empty()) {
        if (ParseHexColor(cfg.custom_accent_hex, bg)) {
            bg_resolved = true;
        }
    }

    if (!bg_resolved) {
        if (ReadAccentPalette(apps_use_light_theme, bg)) {
            bg_resolved = true;
        } else if (ReadDwmAccentColor(bg)) {
            bg_resolved = true;
        } else {
            bg = kDefaultAccentBlue;
        }
    }

    ThemeColors theme{};
    theme.background = bg;
    theme.foreground = PickContrastForeground(bg);
    theme.shadow = ColorRgba{0, 0, 0, static_cast<uint8_t>(apps_use_light_theme ? 68 : 96)};
    theme.apps_use_light_theme = apps_use_light_theme;
    return theme;
}

std::wstring ResolveLangIdLabel(uint16_t lang_id, const Config& cfg) {
    if (const auto it = cfg.custom_labels.find(lang_id); it != cfg.custom_labels.end() && !it->second.empty()) {
        return it->second;
    }

    if (lang_id == 0) {
        return L"??";
    }

    if (const wchar_t* exact = LookupCuratedExact(lang_id); exact != nullptr) {
        return exact;
    }

    const uint16_t primary_id = static_cast<uint16_t>(lang_id & 0x03FFu);
    if (const wchar_t* primary = LookupCuratedPrimary(primary_id); primary != nullptr) {
        return primary;
    }

    const LCID lcid = MAKELCID(lang_id, SORT_DEFAULT);
    wchar_t buf[64]{};
    if (const int len = GetLocaleInfoW(lcid, LOCALE_SNATIVELANGUAGENAME, buf, 64); len > 1) {
        std::wstring label = ExtractTwoLettersUpper(std::wstring_view(buf, static_cast<size_t>(len - 1)));
        if (!label.empty()) {
            return label;
        }
    }

    if (const int len = GetLocaleInfoW(lcid, LOCALE_SISO639LANGNAME, buf, 64); len > 1) {
        std::wstring label = ExtractTwoLettersUpper(std::wstring_view(buf, static_cast<size_t>(len - 1)));
        if (!label.empty()) {
            return label;
        }
    }

    return L"??";
}

std::wstring ResolveLayoutLabel(HKL hkl, const Config& cfg) {
    const uint16_t lang_id = static_cast<uint16_t>(reinterpret_cast<uintptr_t>(hkl) & 0xFFFFu);
    return ResolveLangIdLabel(lang_id, cfg);
}

}  // namespace bloblang

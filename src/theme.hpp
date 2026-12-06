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

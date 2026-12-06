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

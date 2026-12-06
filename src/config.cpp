#include "config.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bloblang {
namespace {

constexpr wchar_t kRunRegSubKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr DWORD kMaxConfigFileBytes = 1024u * 1024u;  // 1 MiB safety limit

std::wstring Utf8ToWide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::string WideToUtf8(std::wstring_view s) {
    if (s.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring GetCurrentExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size()) {
            buf.resize(len);
            return buf;
        }
        if (buf.size() >= 32768) {
            return {};
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring GetParentDir(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return {};
    }
    return path.substr(0, pos);
}

bool IsDirectoryWritable(const std::wstring& dir) {
    if (dir.empty()) {
        return false;
    }
    wchar_t probe_name[64];
    std::swprintf(probe_name,
                  sizeof(probe_name) / sizeof(probe_name[0]),
                  L"\\.bloblang_probe_%lu_%llu.tmp",
                  static_cast<unsigned long>(GetCurrentProcessId()),
                  static_cast<unsigned long long>(GetTickCount64()));
    const std::wstring probe_path = dir + probe_name;
    HANDLE h = CreateFileW(
        probe_path.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(h);
    return true;
}

void EnsureParentDirectories(const std::wstring& file_path) {
    const std::wstring dir = GetParentDir(file_path);
    if (dir.empty()) {
        return;
    }
    size_t start = 0;
    // Skip drive letter prefix (e.g. "C:\") or UNC prefix ("\\server\share\")
    if (dir.size() >= 3 && dir[1] == L':' && (dir[2] == L'\\' || dir[2] == L'/')) {
        start = 3;
    } else if (dir.size() >= 2 && dir[0] == L'\\' && dir[1] == L'\\') {
        const size_t server_end = dir.find(L'\\', 2);
        if (server_end != std::wstring::npos) {
            const size_t share_end = dir.find(L'\\', server_end + 1);
            start = (share_end != std::wstring::npos) ? share_end + 1 : dir.size();
        } else {
            return;
        }
    }

    for (size_t i = start; i <= dir.size(); ++i) {
        if (i == dir.size() || dir[i] == L'\\' || dir[i] == L'/') {
            if (i > start) {
                const std::wstring sub = dir.substr(0, i);
                CreateDirectoryW(sub.c_str(), nullptr);
            }
        }
    }
}

std::string_view Trim(std::string_view s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) {
        ++b;
    }
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) {
        --e;
    }
    return s.substr(b, e - b);
}

std::string ToLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string_view StripInlineComment(std::string_view line) {
    bool in_double = false;
    bool in_single = false;
    bool escaped = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (in_double) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_double = false;
            }
        } else if (in_single) {
            if (c == '\'') {
                in_single = false;
            }
        } else {
            if (c == '"') {
                in_double = true;
            } else if (c == '\'') {
                in_single = true;
            } else if (c == '#') {
                return line.substr(0, i);
            }
        }
    }
    return line;
}

void AppendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

bool ParseHexDigits(std::string_view hex, uint32_t& out) {
    if (hex.empty() || hex.size() > 8) {
        return false;
    }
    uint32_t val = 0;
    for (char c : hex) {
        uint32_t digit = 0;
        if (c >= '0' && c <= '9') {
            digit = static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = static_cast<uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            digit = static_cast<uint32_t>(c - 'A' + 10);
        } else {
            return false;
        }
        val = (val << 4) | digit;
    }
    out = val;
    return true;
}

bool ParseTomlString(std::string_view raw, std::string& out) {
    if (raw.size() < 2) {
        return false;
    }
    if (raw.front() == '\'' && raw.back() == '\'') {
        out.assign(raw.substr(1, raw.size() - 2));
        return true;
    }
    if (raw.front() != '"' || raw.back() != '"') {
        return false;
    }
    out.clear();
    out.reserve(raw.size() - 2);
    for (size_t i = 1; i + 1 < raw.size(); ++i) {
        const char c = raw[i];
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (i + 2 >= raw.size()) {
            return false;
        }
        const char esc = raw[++i];
        switch (esc) {
            case '"':  out.push_back('"');  break;
            case '\\': out.push_back('\\'); break;
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            case 'b':  out.push_back('\b'); break;
            case 'f':  out.push_back('\f'); break;
            case 'u': {
                if (i + 4 >= raw.size() - 1) {
                    return false;
                }
                uint32_t cp = 0;
                if (!ParseHexDigits(raw.substr(i + 1, 4), cp)) {
                    return false;
                }
                AppendUtf8Codepoint(out, cp);
                i += 4;
                break;
            }
            case 'U': {
                if (i + 8 >= raw.size() - 1) {
                    return false;
                }
                uint32_t cp = 0;
                if (!ParseHexDigits(raw.substr(i + 1, 8), cp) || cp > 0x10FFFFu) {
                    return false;
                }
                AppendUtf8Codepoint(out, cp);
                i += 8;
                break;
            }
            default:
                out.push_back(esc);
                break;
        }
    }
    return true;
}

bool ParseIntValue(std::string_view raw, int& out) {
    if (raw.empty()) {
        return false;
    }
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (char c : raw) {
        if (c != '_') {
            cleaned.push_back(c);
        }
    }
    if (cleaned.empty()) {
        return false;
    }
    std::string_view sv = cleaned;
    if (sv.front() == '+') {
        sv.remove_prefix(1);
    }
    long long parsed = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), parsed);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return false;
    }
    if (parsed < -2147483648LL) {
        out = -2147483648;
    } else if (parsed > 2147483647LL) {
        out = 2147483647;
    } else {
        out = static_cast<int>(parsed);
    }
    return true;
}

bool ParseFloatValue(std::string_view raw, float& out) {
    if (raw.empty()) {
        return false;
    }
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (char c : raw) {
        if (c != '_') {
            cleaned.push_back(c);
        }
    }
    if (cleaned.empty()) {
        return false;
    }
    std::string_view sv = cleaned;
    if (sv.front() == '+') {
        sv.remove_prefix(1);
    }
    float parsed = 0.0f;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), parsed);
    if (ec != std::errc{} || ptr != sv.data() + sv.size() || !std::isfinite(parsed)) {
        return false;
    }
    out = parsed;
    return true;
}

bool ParseBoolValue(std::string_view raw, bool& out) {
    if (raw == "true") {
        out = true;
        return true;
    }
    if (raw == "false") {
        out = false;
        return true;
    }
    return false;
}

bool SplitKeyValue(std::string_view line, std::string& out_key, std::string_view& out_val) {
    if (line.empty()) {
        return false;
    }
    size_t eq_pos = std::string_view::npos;
    if (line.front() == '"' || line.front() == '\'') {
        const char quote = line.front();
        bool escaped = false;
        size_t close_pos = std::string_view::npos;
        for (size_t i = 1; i < line.size(); ++i) {
            if (quote == '"' && escaped) {
                escaped = false;
            } else if (quote == '"' && line[i] == '\\') {
                escaped = true;
            } else if (line[i] == quote) {
                close_pos = i;
                break;
            }
        }
        if (close_pos == std::string_view::npos) {
            return false;
        }
        if (!ParseTomlString(line.substr(0, close_pos + 1), out_key)) {
            return false;
        }
        size_t pos = close_pos + 1;
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) {
            ++pos;
        }
        if (pos >= line.size() || line[pos] != '=') {
            return false;
        }
        eq_pos = pos;
    } else {
        eq_pos = line.find('=');
        if (eq_pos == std::string_view::npos) {
            return false;
        }
        out_key.assign(Trim(line.substr(0, eq_pos)));
    }
    if (out_key.empty()) {
        return false;
    }
    out_val = Trim(line.substr(eq_pos + 1));
    return !out_val.empty();
}

std::string EscapeTomlString(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size() + 2);
    out.push_back('"');
    for (char c : utf8) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            default:   out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

std::string FormatTomlFloat(float value) {
    if (!std::isfinite(value)) {
        return "0.0";
    }
    if (value == 0.0f) {
        value = 0.0f;  // normalize -0.0
    }
    char buf[64];
    const int n = std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(value));
    if (n <= 0) {
        return "0.0";
    }
    std::string s(buf, static_cast<size_t>(n));
    const size_t dot = s.find('.');
    if (dot != std::string::npos) {
        while (s.size() > dot + 2 && s.back() == '0') {
            s.pop_back();
        }
    }
    if (s == "-0.0") {
        s = "0.0";
    }
    return s;
}

}  // namespace

std::wstring GetConfigPath() {
    const std::wstring exe_path = GetCurrentExePath();
    const std::wstring exe_dir = GetParentDir(exe_path);

    if (!exe_dir.empty()) {
        const std::wstring local_path = exe_dir + L"\\" + kConfigFileName;
        // If config.toml already exists beside the exe and is writable, prefer it.
        HANDLE existing = CreateFileW(
            local_path.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (existing != INVALID_HANDLE_VALUE) {
            CloseHandle(existing);
            return local_path;
        }
        if (IsDirectoryWritable(exe_dir)) {
            return local_path;
        }
    }

    const DWORD needed = GetEnvironmentVariableW(L"APPDATA", nullptr, 0);
    if (needed > 1) {
        std::wstring appdata(static_cast<size_t>(needed - 1), L'\0');
        const DWORD written = GetEnvironmentVariableW(L"APPDATA", appdata.data(), needed);
        if (written > 0 && written < needed) {
            appdata.resize(written);
            while (!appdata.empty() && (appdata.back() == L'\\' || appdata.back() == L'/')) {
                appdata.pop_back();
            }
            if (!appdata.empty()) {
                return appdata + L"\\" + kAppName + L"\\" + kConfigFileName;
            }
        }
    }

    if (!exe_dir.empty()) {
        return exe_dir + L"\\" + kConfigFileName;
    }
    return kConfigFileName;
}

Config ParseConfigToml(std::string_view utf8_toml) {
    Config cfg{};

    // Strip UTF-8 BOM if present.
    if (utf8_toml.size() >= 3 &&
        static_cast<unsigned char>(utf8_toml[0]) == 0xEF &&
        static_cast<unsigned char>(utf8_toml[1]) == 0xBB &&
        static_cast<unsigned char>(utf8_toml[2]) == 0xBF) {
        utf8_toml.remove_prefix(3);
    }

    std::string current_section;
    size_t pos = 0;

    while (pos < utf8_toml.size()) {
        size_t nl = utf8_toml.find('\n', pos);
        if (nl == std::string_view::npos) {
            nl = utf8_toml.size();
        }
        std::string_view raw_line = utf8_toml.substr(pos, nl - pos);
        pos = (nl < utf8_toml.size()) ? nl + 1 : nl;

        std::string_view line = Trim(StripInlineComment(raw_line));
        if (line.empty()) {
            continue;
        }

        if (line.front() == '[' && line.back() == ']') {
            current_section = ToLowerAscii(Trim(line.substr(1, line.size() - 2)));
            continue;
        }

        std::string key;
        std::string_view val;
        if (!SplitKeyValue(line, key, val)) {
            continue;
        }

        if (current_section.empty()) {
            int iv = 0;
            float fv = 0.0f;
            bool bv = false;
            std::string sv;

            if (key == "display_duration_ms" && ParseIntValue(val, iv)) {
                cfg.display_duration_ms = std::clamp(iv, 100, 30000);
            } else if (key == "fade_in_ms" && ParseIntValue(val, iv)) {
                cfg.fade_in_ms = std::clamp(iv, 0, 2000);
            } else if (key == "fade_out_ms" && ParseIntValue(val, iv)) {
                cfg.fade_out_ms = std::clamp(iv, 0, 2000);
            } else if (key == "pill_height_dip" && ParseFloatValue(val, fv)) {
                cfg.pill_height_dip = std::clamp(fv, 14.0f, 64.0f);
            } else if (key == "font_size_dip" && ParseFloatValue(val, fv)) {
                cfg.font_size_dip = std::clamp(fv, 8.0f, 36.0f);
            } else if (key == "offset_x_dip" && ParseFloatValue(val, fv)) {
                cfg.offset_x_dip = std::clamp(fv, -200.0f, 200.0f);
            } else if (key == "offset_y_dip" && ParseFloatValue(val, fv)) {
                cfg.offset_y_dip = std::clamp(fv, -200.0f, 200.0f);
            } else if (key == "show_on_focus" && ParseBoolValue(val, bv)) {
                cfg.show_on_focus = bv;
            } else if (key == "show_caps_lock" && ParseBoolValue(val, bv)) {
                cfg.show_caps_lock = bv;
            } else if (key == "mouse_fallback" && ParseBoolValue(val, bv)) {
                cfg.mouse_fallback = bv;
            } else if (key == "show_tray_icon" && ParseBoolValue(val, bv)) {
                cfg.show_tray_icon = bv;
            } else if (key == "use_theme_accent" && ParseBoolValue(val, bv)) {
                cfg.use_theme_accent = bv;
            } else if (key == "custom_accent_hex" && ParseTomlString(val, sv)) {
                cfg.custom_accent_hex = Utf8ToWide(sv);
            }
        } else if (current_section == "labels") {
            std::string_view hex_key = key;
            if (hex_key.size() > 2 && hex_key[0] == '0' && (hex_key[1] == 'x' || hex_key[1] == 'X')) {
                hex_key.remove_prefix(2);
            }
            uint32_t raw_id = 0;
            std::string label_utf8;
            if (ParseHexDigits(hex_key, raw_id) && ParseTomlString(val, label_utf8)) {
                const uint16_t lang_id = static_cast<uint16_t>(raw_id & 0xFFFFu);
                if (lang_id != 0) {
                    cfg.custom_labels[lang_id] = Utf8ToWide(label_utf8);
                }
            }
        }
    }

    return cfg;
}

std::string SerializeConfigToml(const Config& cfg) {
    std::string out;
    out.reserve(1024);

    out += "# BlobLang configuration (UTF-8)\n";
    out += "# Timing (milliseconds)\n";
    out += "display_duration_ms = " + std::to_string(cfg.display_duration_ms) + "\n";
    out += "fade_in_ms = " + std::to_string(cfg.fade_in_ms) + "\n";
    out += "fade_out_ms = " + std::to_string(cfg.fade_out_ms) + "\n";
    out += "\n# Appearance (DIP)\n";
    out += "pill_height_dip = " + FormatTomlFloat(cfg.pill_height_dip) + "\n";
    out += "font_size_dip = " + FormatTomlFloat(cfg.font_size_dip) + "\n";
    out += "offset_x_dip = " + FormatTomlFloat(cfg.offset_x_dip) + "\n";
    out += "offset_y_dip = " + FormatTomlFloat(cfg.offset_y_dip) + "\n";
    out += "\n# Behavior\n";
    out += std::string("show_on_focus = ") + (cfg.show_on_focus ? "true" : "false") + "\n";
    out += std::string("show_caps_lock = ") + (cfg.show_caps_lock ? "true" : "false") + "\n";
    out += std::string("mouse_fallback = ") + (cfg.mouse_fallback ? "true" : "false") + "\n";
    out += "# Set to false to hide the tray icon (re-launch BlobLang.exe to restore it)\n";
    out += std::string("show_tray_icon = ") + (cfg.show_tray_icon ? "true" : "false") + "\n";
    out += "\n# Theme\n";
    out += std::string("use_theme_accent = ") + (cfg.use_theme_accent ? "true" : "false") + "\n";
    out += "custom_accent_hex = " + EscapeTomlString(WideToUtf8(cfg.custom_accent_hex)) + "\n";

    out += "\n# Custom layout labels mapped by hex LANGID (e.g. 0419 = \"РУ\", 0409 = \"EN\")\n";
    out += "[labels]\n";
    if (!cfg.custom_labels.empty()) {
        std::vector<std::pair<uint16_t, std::wstring>> sorted_labels(
            cfg.custom_labels.begin(), cfg.custom_labels.end());
        std::sort(sorted_labels.begin(), sorted_labels.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        char hex_buf[8];
        for (const auto& [lang_id, label] : sorted_labels) {
            std::snprintf(hex_buf, sizeof(hex_buf), "%04X", static_cast<unsigned int>(lang_id));
            out += hex_buf;
            out += " = ";
            out += EscapeTomlString(WideToUtf8(label));
            out += "\n";
        }
    }

    return out;
}

Config LoadConfig(const std::wstring& path) {
    if (path.empty()) {
        return Config{};
    }
    HANDLE h = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return Config{};
    }

    LARGE_INTEGER file_size{};
    if (!GetFileSizeEx(h, &file_size) || file_size.QuadPart <= 0 ||
        static_cast<unsigned long long>(file_size.QuadPart) > kMaxConfigFileBytes) {
        CloseHandle(h);
        return Config{};
    }

    std::string data(static_cast<size_t>(file_size.QuadPart), '\0');
    DWORD total_read = 0;
    const DWORD to_read = static_cast<DWORD>(file_size.QuadPart);
    while (total_read < to_read) {
        DWORD chunk = 0;
        if (!ReadFile(h, data.data() + total_read, to_read - total_read, &chunk, nullptr)) {
            CloseHandle(h);
            return Config{};
        }
        if (chunk == 0) {
            break;
        }
        total_read += chunk;
    }
    CloseHandle(h);
    data.resize(total_read);
    return ParseConfigToml(data);
}

bool SaveConfig(const std::wstring& path, const Config& cfg) {
    if (path.empty()) {
        return false;
    }
    EnsureParentDirectories(path);

    const std::string content = SerializeConfigToml(cfg);
    HANDLE h = CreateFileW(
        path.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    size_t total_written = 0;
    bool ok = true;
    while (total_written < content.size()) {
        const DWORD remaining = static_cast<DWORD>(content.size() - total_written);
        DWORD written = 0;
        if (!WriteFile(h, content.data() + total_written, remaining, &written, nullptr) || written == 0) {
            ok = false;
            break;
        }
        total_written += written;
    }
    CloseHandle(h);
    return ok;
}

bool EnsureConfigFileExists(const std::wstring& path, const Config& cfg) {
    if (path.empty()) {
        return false;
    }
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return true;
    }
    return SaveConfig(path, cfg);
}

bool IsAutostartEnabled() {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegSubKey, 0, KEY_QUERY_VALUE, &hkey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const LONG res = RegQueryValueExW(hkey, kAutostartRegValue, nullptr, &type, nullptr, &size);
    RegCloseKey(hkey);
    return res == ERROR_SUCCESS &&
           (type == REG_SZ || type == REG_EXPAND_SZ) &&
           size > sizeof(wchar_t);
}

bool SetAutostartEnabled(bool enable) {
    HKEY hkey = nullptr;
    LONG open_res = ERROR_SUCCESS;
    if (enable) {
        open_res = RegCreateKeyExW(
            HKEY_CURRENT_USER, kRunRegSubKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hkey, nullptr);
    } else {
        open_res = RegOpenKeyExW(
            HKEY_CURRENT_USER, kRunRegSubKey, 0, KEY_SET_VALUE, &hkey);
        if (open_res == ERROR_FILE_NOT_FOUND) {
            return true;
        }
    }
    if (open_res != ERROR_SUCCESS) {
        return false;
    }

    LONG op_res = ERROR_SUCCESS;
    if (enable) {
        const std::wstring exe_path = GetCurrentExePath();
        if (exe_path.empty()) {
            RegCloseKey(hkey);
            return false;
        }
        const std::wstring value = L"\"" + exe_path + L"\"";
        const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
        op_res = RegSetValueExW(
            hkey,
            kAutostartRegValue,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(value.c_str()),
            bytes);
    } else {
        op_res = RegDeleteValueW(hkey, kAutostartRegValue);
        if (op_res == ERROR_FILE_NOT_FOUND) {
            op_res = ERROR_SUCCESS;
        }
    }

    RegCloseKey(hkey);
    return op_res == ERROR_SUCCESS;
}

}  // namespace bloblang

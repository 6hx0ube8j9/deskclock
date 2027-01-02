#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#endif

namespace {

// ==================== 1. 常量与菜单 ID ====================

constexpr wchar_t kCtrlClassName[]  = L"DeskClock_CtrlWindow";
constexpr wchar_t kClockClassName[] = L"DeskClock_DisplayWindow";
constexpr wchar_t kMutexName[]      = L"Local\\DeskClock_SingleInstance";
constexpr wchar_t kRunRegPath[]     = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunRegValue[]    = L"DeskClock";

constexpr UINT WM_APP_TRAY      = WM_APP + 1;
constexpr UINT WM_APP_SHOW_TRAY = WM_APP + 2;

constexpr UINT_PTR kTimerTick       = 1;
constexpr UINT_PTR kTimerReattach   = 2;
constexpr UINT_PTR kTimerZOrderSync = 3;
constexpr UINT_PTR kTimerIniReload  = 4;
constexpr UINT_PTR kTimerTrimWs     = 5;

constexpr UINT kAppIconId     = 1;
constexpr UINT kTrayIconId    = 1;
constexpr UINT kMaxColors     = 64;
constexpr int  kMaxCanvasW    = 2560;
constexpr int  kMaxCanvasH    = 1024;
constexpr int  kMinAnchor     = -32768;
constexpr int  kMaxAnchor     = 32767;
constexpr LONGLONG kMaxIniBytes = 128 * 1024;

constexpr UINT IDM_LOCK       = 1001;
constexpr UINT IDM_AUTOSTART  = 1002;
constexpr UINT IDM_OPEN_INI   = 1003;
constexpr UINT IDM_RESET_POS  = 1004;
constexpr UINT IDM_HIDE_TRAY  = 1005;
constexpr UINT IDM_EXIT       = 1006;
constexpr UINT IDM_COLOR_BASE = 2000;

// ==================== 2. 统一 RAII 句柄封装 ====================

template <typename T, auto CloseFn, bool CheckInvalidHandle = false>
class UniqueResource {
public:
    UniqueResource() = default;
    explicit UniqueResource(T handle) noexcept : h_(handle) {}
    ~UniqueResource() { reset(); }

    UniqueResource(const UniqueResource&) = delete;
    UniqueResource& operator=(const UniqueResource&) = delete;

    UniqueResource(UniqueResource&& o) noexcept : h_(std::exchange(o.h_, nullptr)) {}
    UniqueResource& operator=(UniqueResource&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = std::exchange(o.h_, nullptr);
        }
        return *this;
    }

    T get() const noexcept { return h_; }
    template <typename U> U as() const noexcept { return static_cast<U>(h_); }
    explicit operator bool() const noexcept { return valid(h_); }

    T release() noexcept { return std::exchange(h_, nullptr); }
    void reset(T next = nullptr) noexcept {
        if (valid(h_)) CloseFn(h_);
        h_ = next;
    }

private:
    static bool valid(T h) noexcept {
        if constexpr (CheckInvalidHandle) {
            return h != nullptr && h != INVALID_HANDLE_VALUE;
        } else {
            return h != nullptr;
        }
    }

    T h_ = nullptr;
};

using UniqueDC           = UniqueResource<HDC,     &DeleteDC>;
using UniqueGdiObj       = UniqueResource<HGDIOBJ, &DeleteObject>;
using UniqueIcon         = UniqueResource<HICON,   &DestroyIcon>;
using UniqueMenu         = UniqueResource<HMENU,   &DestroyMenu>;
using UniqueKey          = UniqueResource<HKEY,    &RegCloseKey>;
using UniqueHandle       = UniqueResource<HANDLE,  &CloseHandle, true>;
using UniqueChangeNotify = UniqueResource<HANDLE,  &FindCloseChangeNotification, true>;

struct SelectGuard {
    HDC dc = nullptr;
    HGDIOBJ old = nullptr;
    SelectGuard(HDC d, HGDIOBJ obj) noexcept : dc(d), old(d && obj ? SelectObject(d, obj) : nullptr) {}
    ~SelectGuard() { if (dc && old) SelectObject(dc, old); }
    SelectGuard(const SelectGuard&) = delete;
    SelectGuard& operator=(const SelectGuard&) = delete;
};

// ==================== 3. 配置结构与默认预设 ====================

struct ColorPreset {
    std::string name;
    std::wstring wide_name;
    uint32_t rgb = 0xFFFFFF;
};

struct DefaultPresetDef {
    std::string_view name;
    uint32_t rgb;
};

constexpr auto kDefaultPresets = std::to_array<DefaultPresetDef>({
    { "柔白",   0xE5E7EB },
    { "天蓝",   0x3D85FF },
    { "海蓝",   0x2977FF },
    { "晴蓝",   0x4A9CFF },
    { "雾灰",   0xCBD2DC },
    { "云白",   0xF5F7FA },
    { "暖白",   0xF2E8D5 },
    { "墨灰",   0x23272E },
    { "琥珀橙", 0xDB6204 },
});

enum class DesktopMode { Auto, Bottom };

struct Config {
    std::wstring font = L"Segoe UI";
    std::wstring date_font;   // 留空时回退至 font
    std::wstring time_font;   // 留空时回退至 font
    std::string color_value = "#E5E7EB";
    std::string active_color_name = "柔白";
    uint32_t color_rgb = 0xE5E7EB;
    int opacity = 240;
    bool shadow = true;

    int date_size = 26;
    bool date_bold = false;
    std::wstring date_format = L"MM/dd dddd";
    std::wstring date_locale = L"zh-CN";
    int date_offset_x = -8;

    int time_size = 60;
    bool time_bold = false;
    int line_gap = -12;
    bool tabular_digits = true;

    DesktopMode desktop_mode = DesktopMode::Auto;

    bool has_anchor = false;
    int anchor_x = 0;
    int anchor_y = 0;

    bool locked = false;
    bool show_tray = true;

    std::vector<ColorPreset> colors;
};

// ==================== 4. 字符串、编码与配色解析 ====================

std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(std::wstring_view s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring sanitize_font_name(std::string_view s) {
    std::wstring name = utf8_to_wide(s);
    if (name.size() >= LF_FACESIZE) name.resize(LF_FACESIZE - 1);
    return name;
}

std::string_view trim_ascii(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

char to_lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool ascii_iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (to_lower_ascii(a[i]) != to_lower_ascii(b[i])) return false;
    }
    return true;
}

std::optional<int> parse_int(std::string_view s) {
    s = trim_ascii(s);
    if (s.empty()) return std::nullopt;
    int v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) return std::nullopt;
    return v;
}

std::optional<bool> parse_bool(std::string_view s) {
    s = trim_ascii(s);
    if (s == "1" || ascii_iequals(s, "true") || ascii_iequals(s, "yes") || ascii_iequals(s, "on")) return true;
    if (s == "0" || ascii_iequals(s, "false") || ascii_iequals(s, "no") || ascii_iequals(s, "off")) return false;
    return std::nullopt;
}

std::optional<uint32_t> parse_hex_color(std::string_view s) {
    s = trim_ascii(s);
    if (s.starts_with('#')) s.remove_prefix(1);
    if (s.size() != 6) return std::nullopt;
    uint32_t value = 0;
    for (char ch : s) {
        value <<= 4;
        if (ch >= '0' && ch <= '9') value |= static_cast<uint32_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') value |= static_cast<uint32_t>(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') value |= static_cast<uint32_t>(ch - 'A' + 10);
        else return std::nullopt;
    }
    return value;
}

std::string format_hex_color(uint32_t rgb) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "#%06X", rgb & 0xFFFFFFu);
    return buf;
}

void fill_default_colors(std::vector<ColorPreset>& out) {
    out.clear();
    out.reserve(kDefaultPresets.size());
    for (const auto& d : kDefaultPresets) {
        out.push_back({ std::string(d.name), utf8_to_wide(d.name), d.rgb });
    }
}

void resolve_active_color(Config& cfg) {
    if (cfg.colors.empty()) fill_default_colors(cfg.colors);
    if (const auto hex = parse_hex_color(cfg.color_value)) {
        cfg.color_rgb = *hex;
        cfg.active_color_name.clear();
        for (const auto& c : cfg.colors) {
            if (c.rgb == *hex) {
                cfg.active_color_name = c.name;
                break;
            }
        }
        return;
    }
    for (const auto& c : cfg.colors) {
        if (c.name == cfg.color_value) {
            cfg.color_rgb = c.rgb;
            cfg.active_color_name = c.name;
            return;
        }
    }
    cfg.color_rgb = cfg.colors.front().rgb;
    cfg.active_color_name = cfg.colors.front().name;
}

// ==================== 5. 文件读写与 UTF-8 INI ====================

std::wstring get_exe_path() {
    constexpr size_t kMaxPathLen = 32768;
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size() && GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            buf.resize(len);
            return buf;
        }
        if (buf.size() >= kMaxPathLen) return {};
        buf.resize(std::min(buf.size() * 2, kMaxPathLen));
    }
}

std::wstring get_ini_dir(const std::wstring& exe_path) {
    const size_t pos = exe_path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L".";
    return exe_path.substr(0, pos);
}

std::wstring get_ini_path(const std::wstring& exe_path) {
    const size_t pos = exe_path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"clock.ini";
    return exe_path.substr(0, pos + 1) + L"clock.ini";
}

bool get_file_mtime(const std::wstring& path, FILETIME& out) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
    out = data.ftLastWriteTime;
    return true;
}

bool read_file_bytes(const std::wstring& path, std::string& out) {
    UniqueHandle h(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!h) return false;
    if (GetFileType(h.get()) != FILE_TYPE_DISK) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h.get(), &sz) || sz.QuadPart < 0 || sz.QuadPart > kMaxIniBytes) return false;
    out.resize(static_cast<size_t>(sz.QuadPart));
    if (out.empty()) return true;
    DWORD read = 0;
    if (!ReadFile(h.get(), out.data(), static_cast<DWORD>(out.size()), &read, nullptr) ||
        read != out.size()) {
        out.clear();
        return false;
    }
    if (out.find('\0') != std::string::npos) {
        out.clear();
        return false;
    }
    return true;
}

bool write_file_bytes_atomic(const std::wstring& path, std::string_view data) {
    static UINT seq = 0;
    const DWORD pid = GetCurrentProcessId();
    std::wstring tmp;
    UniqueHandle h;
    for (int attempt = 0; attempt < 8; ++attempt) {
        tmp = path + L"." + std::to_wstring(pid) + L"." + std::to_wstring(++seq) + L".tmp";
        HANDLE raw = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (raw != INVALID_HANDLE_VALUE) {
            h.reset(raw);
            break;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) return false;
    }
    if (!h) return false;

    DWORD written = 0;
    const bool ok = data.empty() ||
                    (WriteFile(h.get(), data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                     written == data.size());
    h.reset();  // MoveFileExW 前先关闭句柄
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

std::vector<std::string> split_lines(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t nl = text.find('\n', start);
        std::string_view line = (nl == std::string_view::npos) ? text.substr(start) : text.substr(start, nl - start);
        if (line.ends_with('\r')) line.remove_suffix(1);
        lines.emplace_back(line);
        if (nl == std::string_view::npos) break;
        start = nl + 1;
    }
    return lines;
}

std::string build_default_ini(const Config& cfg) {
    std::string out;
    out.reserve(512);
    out += "[clock]\r\n";
    out += "color=" + format_hex_color(cfg.color_rgb) + "\r\n";
    out += "font=" + wide_to_utf8(cfg.font) + "\r\n";
    out += "; 为空使用 font\r\n";
    out += "date_font=" + wide_to_utf8(cfg.date_font) + "\r\n";
    out += "time_font=" + wide_to_utf8(cfg.time_font) + "\r\n";
    out += "opacity=" + std::to_string(cfg.opacity) + "\r\n";
    out += "shadow=" + std::string(cfg.shadow ? "1" : "0") + "\r\n";
    out += "date_size=" + std::to_string(cfg.date_size) + "\r\n";
    out += "date_bold=" + std::string(cfg.date_bold ? "1" : "0") + "\r\n";
    out += "date_format=" + wide_to_utf8(cfg.date_format) + "\r\n";
    out += "date_locale=" + wide_to_utf8(cfg.date_locale) + "\r\n";
    out += "date_offset_x=" + std::to_string(cfg.date_offset_x) + "\r\n";
    out += "time_size=" + std::to_string(cfg.time_size) + "\r\n";
    out += "time_bold=" + std::string(cfg.time_bold ? "1" : "0") + "\r\n";
    out += "line_gap=" + std::to_string(cfg.line_gap) + "\r\n";
    out += "tabular_digits=" + std::string(cfg.tabular_digits ? "1" : "0") + "\r\n";
    out += "; auto: 自动 / bottom: 置底\r\n";
    out += "desktop_mode=" + std::string(cfg.desktop_mode == DesktopMode::Bottom ? "bottom" : "auto") + "\r\n";
    if (cfg.has_anchor) {
        out += "anchor_x=" + std::to_string(cfg.anchor_x) + "\r\n";
        out += "anchor_y=" + std::to_string(cfg.anchor_y) + "\r\n";
    }
    out += "locked=" + std::string(cfg.locked ? "1" : "0") + "\r\n";
    out += "show_tray=" + std::string(cfg.show_tray ? "1" : "0") + "\r\n";
    out += "\r\n[colors]\r\n";
    out += "; 名称=#RRGGBB\r\n";
    for (const auto& c : kDefaultPresets) {
        out += std::string(c.name) + "=" + format_hex_color(c.rgb) + "\r\n";
    }
    return out;
}

bool update_ini_keys(const std::wstring& path,
                     std::string_view section,
                     std::span<const std::pair<std::string_view, std::string>> updates,
                     const Config& fallback_cfg) {
    std::string raw;
    if (!read_file_bytes(path, raw)) {
        const DWORD attr = GetFileAttributesW(path.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) {
            return false;
        }
        raw = build_default_ini(fallback_cfg);
    }

    std::vector<std::string> lines = split_lines(raw);
    if (!lines.empty() && lines.back().empty()) lines.pop_back();

    constexpr size_t kNpos = static_cast<size_t>(-1);
    std::vector<size_t> last_match(updates.size(), kNpos);
    std::vector<uint8_t> remove_line(lines.size(), 0);

    bool in_section = false;
    bool section_found = false;
    size_t insert_pos = lines.size();

    // 扫描所有目标节：保留并更新最后一个同名键，移除靠前的重复键
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string_view t = trim_ascii(lines[i]);
        if (t.starts_with('[') && t.ends_with(']')) {
            const std::string_view name = trim_ascii(t.substr(1, t.size() - 2));
            in_section = ascii_iequals(name, section);
            if (in_section) {
                section_found = true;
                insert_pos = i + 1;
            }
            continue;
        }
        if (!in_section) continue;
        if (!t.empty()) insert_pos = i + 1;
        if (t.empty() || t.starts_with(';') || t.starts_with('#')) continue;
        const size_t eq = t.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = trim_ascii(t.substr(0, eq));
        for (size_t u = 0; u < updates.size(); ++u) {
            if (ascii_iequals(key, updates[u].first)) {
                if (last_match[u] != kNpos) {
                    remove_line[last_match[u]] = 1;
                }
                last_match[u] = i;
                break;
            }
        }
    }

    bool has_unmatched = false;
    for (size_t u = 0; u < updates.size(); ++u) {
        if (last_match[u] != kNpos) {
            lines[last_match[u]] = std::string(updates[u].first) + "=" + updates[u].second;
        } else {
            has_unmatched = true;
        }
    }

    std::string out;
    out.reserve(raw.size() + 256);
    auto emit_unmatched = [&]() {
        for (size_t u = 0; u < updates.size(); ++u) {
            if (last_match[u] == kNpos) {
                out += updates[u].first;
                out += '=';
                out += updates[u].second;
                out += "\r\n";
            }
        }
    };

    if (section_found) {
        for (size_t i = 0; i <= lines.size(); ++i) {
            if (i == insert_pos && has_unmatched) emit_unmatched();
            if (i < lines.size() && !remove_line[i]) {
                out += lines[i];
                out += "\r\n";
            }
        }
    } else {
        for (size_t i = 0; i < lines.size(); ++i) {
            out += lines[i];
            out += "\r\n";
        }
        if (has_unmatched) {
            if (!lines.empty() && !lines.back().empty()) out += "\r\n";
            out += '[';
            out += section;
            out += "]\r\n";
            emit_unmatched();
        }
    }

    return write_file_bytes_atomic(path, out);
}

void apply_clock_setting(Config& cfg, std::string_view key, std::string_view val,
                         bool& saw_anchor_x, bool& saw_anchor_y) {
    if (ascii_iequals(key, "font") && !val.empty()) {
        if (auto f = sanitize_font_name(val); !f.empty()) cfg.font = std::move(f);
    } else if (ascii_iequals(key, "date_font")) {
        cfg.date_font = sanitize_font_name(val);
    } else if (ascii_iequals(key, "time_font")) {
        cfg.time_font = sanitize_font_name(val);
    } else if (ascii_iequals(key, "color") && !val.empty()) {
        cfg.color_value = std::string(val);
    } else if (ascii_iequals(key, "opacity")) {
        if (auto v = parse_int(val)) cfg.opacity = std::clamp(*v, 16, 255);
    } else if (ascii_iequals(key, "shadow")) {
        if (auto b = parse_bool(val)) cfg.shadow = *b;
    } else if (ascii_iequals(key, "date_size")) {
        if (auto v = parse_int(val)) cfg.date_size = std::clamp(*v, 8, 160);
    } else if (ascii_iequals(key, "date_bold")) {
        if (auto b = parse_bool(val)) cfg.date_bold = *b;
    } else if (ascii_iequals(key, "date_format") && !val.empty()) {
        cfg.date_format = utf8_to_wide(val);
    } else if (ascii_iequals(key, "date_locale") && !val.empty()) {
        cfg.date_locale = utf8_to_wide(val);
    } else if (ascii_iequals(key, "date_offset_x")) {
        if (auto v = parse_int(val)) cfg.date_offset_x = std::clamp(*v, -400, 400);
    } else if (ascii_iequals(key, "time_size")) {
        if (auto v = parse_int(val)) cfg.time_size = std::clamp(*v, 8, 220);
    } else if (ascii_iequals(key, "time_bold")) {
        if (auto b = parse_bool(val)) cfg.time_bold = *b;
    } else if (ascii_iequals(key, "line_gap")) {
        if (auto v = parse_int(val)) cfg.line_gap = std::clamp(*v, -120, 120);
    } else if (ascii_iequals(key, "tabular_digits")) {
        if (auto b = parse_bool(val)) cfg.tabular_digits = *b;
    } else if (ascii_iequals(key, "desktop_mode")) {
        cfg.desktop_mode = ascii_iequals(val, "bottom") ? DesktopMode::Bottom : DesktopMode::Auto;
    } else if (ascii_iequals(key, "anchor_x")) {
        if (auto v = parse_int(val)) { cfg.anchor_x = std::clamp(*v, kMinAnchor, kMaxAnchor); saw_anchor_x = true; }
    } else if (ascii_iequals(key, "anchor_y")) {
        if (auto v = parse_int(val)) { cfg.anchor_y = std::clamp(*v, kMinAnchor, kMaxAnchor); saw_anchor_y = true; }
    } else if (ascii_iequals(key, "locked")) {
        if (auto b = parse_bool(val)) cfg.locked = *b;
    } else if (ascii_iequals(key, "show_tray")) {
        if (auto b = parse_bool(val)) cfg.show_tray = *b;
    }
}

Config parse_ini_content(std::string_view raw) {
    Config cfg{};
    cfg.colors.clear();
    std::string section;
    bool saw_anchor_x = false;
    bool saw_anchor_y = false;

    for (const std::string& line : split_lines(raw)) {
        const std::string_view t = trim_ascii(line);
        if (t.empty() || t.starts_with(';') || t.starts_with('#')) continue;
        if (t.starts_with('[') && t.ends_with(']')) {
            section = std::string(trim_ascii(t.substr(1, t.size() - 2)));
            continue;
        }
        const size_t eq = t.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = trim_ascii(t.substr(0, eq));
        const std::string_view val = trim_ascii(t.substr(eq + 1));

        if (ascii_iequals(section, "colors")) {
            if (cfg.colors.size() < kMaxColors && !key.empty()) {
                if (const auto rgb = parse_hex_color(val)) {
                    cfg.colors.push_back({ std::string(key), utf8_to_wide(key), *rgb });
                }
            }
        } else if (ascii_iequals(section, "clock")) {
            apply_clock_setting(cfg, key, val, saw_anchor_x, saw_anchor_y);
        }
    }

    cfg.has_anchor = saw_anchor_x && saw_anchor_y;
    if (!cfg.show_tray) cfg.locked = true;
    resolve_active_color(cfg);
    return cfg;
}

// ==================== 6. 系统探测与 Win32 辅助 ====================

void trim_working_set() {
    SetProcessWorkingSetSize(GetCurrentProcess(),
                             static_cast<SIZE_T>(-1),
                             static_cast<SIZE_T>(-1));
}

UINT get_window_dpi(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static const auto fn = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (fn && hwnd) {
        const UINT d = fn(hwnd);
        if (d > 0) return d;
    }
    HDC dc = GetDC(hwnd);
    UINT dpi = 96;
    if (dc) {
        dpi = static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSY));
        ReleaseDC(hwnd, dc);
    }
    return dpi > 0 ? dpi : 96;
}

HICON load_tray_icon(HINSTANCE inst, UINT dpi) {
    using GetSystemMetricsForDpiFn = int(WINAPI*)(int, UINT);
    static const auto fn = reinterpret_cast<GetSystemMetricsForDpiFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));

    int size = fn ? fn(SM_CXSMICON, dpi) : 0;
    if (size <= 0) size = MulDiv(16, static_cast<int>(dpi), 96);
    size = std::max(16, size);

    if (HICON h = static_cast<HICON>(LoadImageW(
            inst, MAKEINTRESOURCEW(kAppIconId), IMAGE_ICON, size, size, LR_DEFAULTCOLOR))) {
        return h;
    }
    return static_cast<HICON>(CopyIcon(LoadIconW(nullptr, IDI_APPLICATION)));
}

void compute_default_anchor(UINT dpi, int& out_x, int& out_y) {
    const POINT origin{ 0, 0 };
    HMONITOR mon = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        out_x = mi.rcWork.right - MulDiv(48, static_cast<int>(dpi), 96);
        out_y = mi.rcWork.top + MulDiv(36, static_cast<int>(dpi), 96);
    } else {
        out_x = GetSystemMetrics(SM_CXSCREEN) - 48;
        out_y = 36;
    }
}

bool is_anchor_on_screen(int ax, int ay, int w, int h) {
    ax = std::clamp(ax, kMinAnchor, kMaxAnchor);
    ay = std::clamp(ay, kMinAnchor, kMaxAnchor);
    const POINT probe = (w > 0 && h > 0)
        ? POINT{ ax - w / 2, ay + h / 2 }
        : POINT{ ax - 32, ay + 16 };
    return MonitorFromPoint(probe, MONITOR_DEFAULTTONULL) != nullptr;
}

bool is_autostart_registered(const std::wstring& exe_path) {
    if (exe_path.empty()) return false;

    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunRegPath, kRunRegValue,
                     RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t) || bytes > 65536 || (bytes % sizeof(wchar_t)) != 0) {
        return false;
    }

    std::wstring val(bytes / sizeof(wchar_t), L'\0');
    DWORD buf_bytes = bytes;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunRegPath, kRunRegValue,
                     RRF_RT_REG_SZ, nullptr, val.data(), &buf_bytes) != ERROR_SUCCESS) {
        return false;
    }

    std::wstring_view view(val.c_str());
    while (!view.empty() && (view.front() == L' ' || view.front() == L'\t')) view.remove_prefix(1);
    while (!view.empty() && (view.back() == L' ' || view.back() == L'\t')) view.remove_suffix(1);
    if (view.size() >= 2 && view.front() == L'"' && view.back() == L'"') {
        view.remove_prefix(1);
        view.remove_suffix(1);
    }

    return view.size() == exe_path.size() &&
           CompareStringOrdinal(view.data(), static_cast<int>(view.size()),
                                exe_path.c_str(), static_cast<int>(exe_path.size()),
                                TRUE) == CSTR_EQUAL;
}

void sync_autostart_registry(bool enabled, const std::wstring& exe_path) {
    if (!enabled) {
        HKEY raw = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_SET_VALUE, &raw) == ERROR_SUCCESS) {
            UniqueKey key(raw);
            RegDeleteValueW(key.get(), kRunRegValue);
        }
        return;
    }
    if (exe_path.empty()) return;

    HKEY raw = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &raw, nullptr) != ERROR_SUCCESS) {
        return;
    }
    UniqueKey key(raw);
    const std::wstring target = L"\"" + exe_path + L"\"";
    RegSetValueExW(key.get(), kRunRegValue, 0, REG_SZ,
                   reinterpret_cast<const BYTE*>(target.c_str()),
                   static_cast<DWORD>((target.size() + 1) * sizeof(wchar_t)));
}

BOOL CALLBACK find_shell_view_host_cb(HWND hwnd, LPARAM lparam) {
    if (FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr)) {
        *reinterpret_cast<HWND*>(lparam) = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND find_desktop_owner() {
    if (HWND shell = GetShellWindow()) {
        if (FindWindowExW(shell, nullptr, L"SHELLDLL_DefView", nullptr)) return shell;
    }
    if (HWND progman = FindWindowW(L"Progman", nullptr)) {
        if (FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr)) return progman;
    }
    HWND host = nullptr;
    EnumWindows(find_shell_view_host_cb, reinterpret_cast<LPARAM>(&host));
    if (host) return host;
    if (HWND shell = GetShellWindow()) return shell;
    return FindWindowW(L"Progman", nullptr);
}

bool is_progman_noredirection() {
    HWND progman = GetShellWindow();
    if (!progman) progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return false;
    return (GetWindowLongPtrW(progman, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0;
}

// ==================== 7. 绘制原语与单 DC + 8bpp 遮罩渲染器 ====================

inline uint8_t div255_round(uint32_t x) noexcept {
    const uint32_t t = x + 128u;
    return static_cast<uint8_t>((t + (t >> 8)) >> 8);
}

inline void blend_over(uint8_t* dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
    if (a == 0) return;
    const uint32_t sr = div255_round(static_cast<uint32_t>(r) * a);
    const uint32_t sg = div255_round(static_cast<uint32_t>(g) * a);
    const uint32_t sb = div255_round(static_cast<uint32_t>(b) * a);
    const uint32_t inv = 255u - a;
    dst[0] = static_cast<uint8_t>(std::min<uint32_t>(255u, sb + div255_round(dst[0] * inv)));
    dst[1] = static_cast<uint8_t>(std::min<uint32_t>(255u, sg + div255_round(dst[1] * inv)));
    dst[2] = static_cast<uint8_t>(std::min<uint32_t>(255u, sr + div255_round(dst[2] * inv)));
    dst[3] = static_cast<uint8_t>(std::min<uint32_t>(255u, a  + div255_round(dst[3] * inv)));
}

int measure_time_width(HDC dc, std::wstring_view text, bool tabular) {
    if (!tabular) {
        SIZE sz{};
        GetTextExtentPoint32W(dc, text.data(), static_cast<int>(text.size()), &sz);
        return sz.cx;
    }
    SIZE digit_sz{};
    GetTextExtentPoint32W(dc, L"0", 1, &digit_sz);
    int total = 0;
    for (wchar_t ch : text) {
        if (ch >= L'0' && ch <= L'9') {
            total += digit_sz.cx;
        } else {
            SIZE sz{};
            GetTextExtentPoint32W(dc, &ch, 1, &sz);
            total += sz.cx;
        }
    }
    return total;
}

void draw_time_text(HDC dc, int x, int y, std::wstring_view text, bool tabular) {
    if (!tabular) {
        TextOutW(dc, x, y, text.data(), static_cast<int>(text.size()));
        return;
    }
    SIZE digit_sz{};
    GetTextExtentPoint32W(dc, L"0", 1, &digit_sz);
    int cur_x = x;
    for (wchar_t ch : text) {
        SIZE sz{};
        GetTextExtentPoint32W(dc, &ch, 1, &sz);
        if (ch >= L'0' && ch <= L'9') {
            TextOutW(dc, cur_x + (digit_sz.cx - sz.cx) / 2, y, &ch, 1);
            cur_x += digit_sz.cx;
        } else {
            TextOutW(dc, cur_x, y, &ch, 1);
            cur_x += sz.cx;
        }
    }
}

struct ClockLayout {
    int width = 16;
    int height = 16;
    int date_x = 0;
    int date_y = 0;
    int time_x = 0;
    int time_y = 0;
    bool draw_shadow = false;
    int shadow_off = 0;
    uint8_t cr = 255;
    uint8_t cg = 255;
    uint8_t cb = 255;
};

class ClockRenderer {
public:
    template <typename PresentFn>
    void render_and_present(const Config& cfg, UINT dpi,
                            std::wstring_view date_text,
                            std::wstring_view time_text,
                            PresentFn&& on_present) {
        const int dpi_i = static_cast<int>(dpi);
        if (!ensure_resources(cfg, dpi_i)) return;

        const ClockLayout layout = compute_layout(cfg, dpi_i, date_text, time_text);
        if (!ensure_buffer(layout.width, layout.height)) return;

        // 保持位图选中状态直到 on_present() 完成 UpdateLayeredWindow
        SelectGuard gd(dst_dc_.get(), dst_bmp_.as<HBITMAP>());
        compose_pixels(cfg, layout, date_text, time_text);
        on_present(dst_dc_.get(), layout.width, layout.height);
    }

private:
    // GDI 对象声明在 DC 之前，确保逆序析构时先释放 DC 再释放位图/字体
    UniqueGdiObj date_font_{};
    UniqueGdiObj time_font_{};
    UniqueGdiObj dst_bmp_{};
    UniqueDC     dst_dc_{};

    uint8_t* dst_bits_ = nullptr;
    int cached_w_ = 0;
    int cached_h_ = 0;
    std::vector<uint8_t> mask_buf_;  // 仅开启阴影时使用的 8bpp 覆盖率遮罩

    std::wstring cached_date_font_name_;
    std::wstring cached_time_font_name_;
    int cached_date_px_ = 0;
    int cached_time_px_ = 0;
    bool cached_date_bold_ = false;
    bool cached_time_bold_ = false;

    static bool update_font(UniqueGdiObj& slot, std::wstring& cached_name,
                            int& cached_px, bool& cached_bold,
                            const wchar_t* name, int px, bool bold,
                            int normal_weight = FW_NORMAL,
                            int bold_weight = FW_SEMIBOLD) {
        if (slot && cached_px == px && cached_bold == bold && cached_name == name) {
            return true;
        }
        UniqueGdiObj next(CreateFontW(
            px, 0, 0, 0, bold ? bold_weight : normal_weight,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
            CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            name));
        if (!next) return false;
        slot = std::move(next);
        cached_name = name;
        cached_px = px;
        cached_bold = bold;
        return true;
    }

    bool ensure_resources(const Config& cfg, int dpi) {
        const wchar_t* date_name = cfg.date_font.empty() ? cfg.font.c_str() : cfg.date_font.c_str();
        const wchar_t* time_name = cfg.time_font.empty() ? cfg.font.c_str() : cfg.time_font.c_str();
        const int date_px = -MulDiv(cfg.date_size, dpi, 72);
        const int time_px = -MulDiv(cfg.time_size, dpi, 72);

        if (!update_font(date_font_, cached_date_font_name_, cached_date_px_, cached_date_bold_,
                         date_name, date_px, cfg.date_bold, FW_SEMIBOLD, FW_BOLD)) {
            return false;
        }
        if (!update_font(time_font_, cached_time_font_name_, cached_time_px_, cached_time_bold_,
                         time_name, time_px, cfg.time_bold)) {
            return false;
        }
        if (!dst_dc_) dst_dc_.reset(CreateCompatibleDC(nullptr));
        return static_cast<bool>(dst_dc_);
    }

    ClockLayout compute_layout(const Config& cfg, int dpi,
                               std::wstring_view date_text,
                               std::wstring_view time_text) {
        SIZE date_sz{};
        {
            SelectGuard g(dst_dc_.get(), date_font_.as<HFONT>());
            GetTextExtentPoint32W(dst_dc_.get(), date_text.data(),
                                  static_cast<int>(date_text.size()), &date_sz);
        }

        int time_w = 0;
        int time_h = 0;
        {
            SelectGuard g(dst_dc_.get(), time_font_.as<HFONT>());
            TEXTMETRICW tm{};
            GetTextMetricsW(dst_dc_.get(), &tm);
            time_w = measure_time_width(dst_dc_.get(), time_text, cfg.tabular_digits);
            time_h = tm.tmHeight;
        }

        ClockLayout layout{};
        layout.cr = static_cast<uint8_t>((cfg.color_rgb >> 16) & 0xFF);
        layout.cg = static_cast<uint8_t>((cfg.color_rgb >> 8) & 0xFF);
        layout.cb = static_cast<uint8_t>(cfg.color_rgb & 0xFF);

        const double luma = 0.299 * layout.cr + 0.587 * layout.cg + 0.114 * layout.cb;
        layout.draw_shadow = cfg.shadow && luma >= 128.0;
        const int base_shadow_off = std::max(1, MulDiv(2, dpi, 96));
        layout.shadow_off = layout.draw_shadow ? base_shadow_off : 0;
        const int shadow_pad = cfg.shadow ? (base_shadow_off + 2) : 0;

        const int pad_x = std::max(6, MulDiv(12, dpi, 96));
        const int pad_y = std::max(4, MulDiv(6, dpi, 96));
        const int gap_px = MulDiv(cfg.line_gap, dpi, 96);
        const int date_dx = MulDiv(cfg.date_offset_x, dpi, 96);

        const int min_x = std::min(-time_w, date_dx - static_cast<int>(date_sz.cx));
        const int max_x = std::max(0, date_dx);
        const int origin_x = pad_x - min_x;
        layout.width = std::clamp((max_x - min_x) + pad_x * 2 + shadow_pad, 16, kMaxCanvasW);
        layout.date_x = origin_x + date_dx - static_cast<int>(date_sz.cx);
        layout.time_x = origin_x - time_w;

        const int raw_time_y = pad_y + static_cast<int>(date_sz.cy) + gap_px;
        const int top_shift = (raw_time_y < pad_y) ? (pad_y - raw_time_y) : 0;
        layout.date_y = pad_y + top_shift;
        layout.time_y = raw_time_y + top_shift;
        layout.height = std::clamp(
            std::max(layout.date_y + static_cast<int>(date_sz.cy), layout.time_y + time_h) + pad_y + shadow_pad,
            16, kMaxCanvasH);
        return layout;
    }

    bool ensure_buffer(int width, int height) {
        const bool need_alloc =
            !dst_bmp_ || !dst_bits_ ||
            width > cached_w_ || height > cached_h_ ||
            static_cast<size_t>(cached_w_) * static_cast<size_t>(cached_h_) >
                static_cast<size_t>(width) * static_cast<size_t>(height) * 2u;
        if (!need_alloc) return true;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* raw = nullptr;
        UniqueGdiObj bmp(CreateDIBSection(dst_dc_.get(), &bmi, DIB_RGB_COLORS, &raw, nullptr, 0));
        if (!bmp || !raw) return false;

        dst_bmp_ = std::move(bmp);
        dst_bits_ = static_cast<uint8_t*>(raw);
        cached_w_ = width;
        cached_h_ = height;
        return true;
    }

    void compose_pixels(const Config& cfg, const ClockLayout& layout,
                        std::wstring_view date_text, std::wstring_view time_text) {
        const size_t stride = static_cast<size_t>(cached_w_);
        const int w = layout.width;
        const int h = layout.height;
        std::memset(dst_bits_, 0, stride * static_cast<size_t>(h) * 4u);

        // 先在 32bpp DIB 上通过 GDI 绘制白字获取完整抗锯齿与 CJK 字体回退
        SetBkMode(dst_dc_.get(), TRANSPARENT);
        SetTextColor(dst_dc_.get(), RGB(255, 255, 255));
        {
            SelectGuard gf(dst_dc_.get(), date_font_.as<HFONT>());
            TextOutW(dst_dc_.get(), layout.date_x, layout.date_y,
                     date_text.data(), static_cast<int>(date_text.size()));
        }
        {
            SelectGuard gf(dst_dc_.get(), time_font_.as<HFONT>());
            draw_time_text(dst_dc_.get(), layout.time_x, layout.time_y, time_text, cfg.tabular_digits);
        }
        GdiFlush();

        const uint32_t opacity = static_cast<uint32_t>(std::clamp(cfg.opacity, 16, 255));
        const uint8_t base_a = cfg.locked ? 0u : 1u;

        auto draw_border_if_needed = [&](int x, int y, uint8_t* px) {
            if (!cfg.locked &&
                (x == 0 || x == w - 1 || y == 0 || y == h - 1) &&
                ((x + y) / 5) % 2 == 0) {
                blend_over(px, 255, 255, 255, 115);
            }
        };

        // 无阴影时就地着 alpha 色，无需额外遮罩缓冲
        if (!layout.draw_shadow) {
            if (!mask_buf_.empty()) {
                mask_buf_.clear();
                mask_buf_.shrink_to_fit();
            }
            for (int y = 0; y < h; ++y) {
                const size_t row = static_cast<size_t>(y) * stride;
                for (int x = 0; x < w; ++x) {
                    uint8_t* px = dst_bits_ + (row + static_cast<size_t>(x)) * 4u;
                    const uint32_t cov = px[1];
                    px[0] = 0; px[1] = 0; px[2] = 0; px[3] = base_a;
                    if (cov > 0) {
                        blend_over(px, layout.cr, layout.cg, layout.cb, div255_round(cov * opacity));
                    }
                    draw_border_if_needed(x, y, px);
                }
            }
            return;
        }

        // 开启阴影时提取 8bpp 单字节覆盖率遮罩，同时记录非零包围盒跳过纯透明区域
        const size_t mask_sz = static_cast<size_t>(w) * static_cast<size_t>(h);
        if (mask_buf_.capacity() > mask_sz * 2u) {
            std::vector<uint8_t>(mask_sz).swap(mask_buf_);
        } else {
            mask_buf_.resize(mask_sz);
        }

        int min_x = w, max_x = -1, min_y = h, max_y = -1;
        for (int y = 0; y < h; ++y) {
            const uint8_t* src_row = dst_bits_ + static_cast<size_t>(y) * stride * 4u;
            uint8_t* m_row = mask_buf_.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
            for (int x = 0; x < w; ++x) {
                const uint8_t cov = src_row[static_cast<size_t>(x) * 4u + 1u];
                m_row[x] = cov;
                if (cov != 0) {
                    if (x < min_x) min_x = x;
                    if (x > max_x) max_x = x;
                    if (y < min_y) min_y = y;
                    if (y > max_y) max_y = y;
                }
            }
        }

        const bool has_glyphs = (min_x <= max_x);
        const int sh_min_x = min_x + layout.shadow_off - 1;
        const int sh_max_x = max_x + layout.shadow_off + 1;
        const int sh_min_y = min_y + layout.shadow_off - 1;
        const int sh_max_y = max_y + layout.shadow_off + 1;

        auto sample_mask = [&](int x, int y) noexcept -> uint32_t {
            if (x < 0 || y < 0 || x >= w || y >= h) return 0u;
            return mask_buf_[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        };

        for (int y = 0; y < h; ++y) {
            const size_t row = static_cast<size_t>(y) * stride;
            const uint8_t* m_row = mask_buf_.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
            const bool row_shadow = has_glyphs && y >= sh_min_y && y <= sh_max_y;

            for (int x = 0; x < w; ++x) {
                uint8_t* px = dst_bits_ + (row + static_cast<size_t>(x)) * 4u;
                px[0] = 0; px[1] = 0; px[2] = 0; px[3] = base_a;

                if (row_shadow && x >= sh_min_x && x <= sh_max_x) {
                    const int sx = x - layout.shadow_off;
                    const int sy = y - layout.shadow_off;
                    const uint32_t blurred = (sample_mask(sx, sy) * 4u +
                                              sample_mask(sx - 1, sy) + sample_mask(sx + 1, sy) +
                                              sample_mask(sx, sy - 1) + sample_mask(sx, sy + 1)) >> 3;
                    if (blurred > 0) {
                        const uint8_t sa = div255_round(static_cast<uint32_t>(div255_round(blurred * 95u)) * opacity);
                        blend_over(px, 0, 0, 0, sa);
                    }
                }
                const uint32_t cov = m_row[x];
                if (cov > 0) {
                    blend_over(px, layout.cr, layout.cg, layout.cb, div255_round(cov * opacity));
                }
                draw_border_if_needed(x, y, px);
            }
        }
    }
};

// ==================== 8. 主应用控制器 ====================

class DeskClockApp {
public:
    explicit DeskClockApp(HINSTANCE inst) : inst_(inst) {}
    ~DeskClockApp() { update_win_event_hook(false); }

    int run() {
        exe_path_ = get_exe_path();
        ini_path_ = get_ini_path(exe_path_);
        ini_dir_  = get_ini_dir(exe_path_);
        wm_taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");

        load_initial_config();
        if (!register_classes()) return 1;

        ctrl_hwnd_ = CreateWindowExW(
            WS_EX_TOOLWINDOW, kCtrlClassName, L"DeskClockCtrl", WS_POPUP,
            0, 0, 0, 0, nullptr, nullptr, inst_, this);
        if (!ctrl_hwnd_) return 1;
        
        if (wm_taskbar_created_ != 0) {
            ChangeWindowMessageFilterEx(ctrl_hwnd_, wm_taskbar_created_, MSGFLT_ALLOW, nullptr);
        }
        ChangeWindowMessageFilterEx(ctrl_hwnd_, WM_APP_SHOW_TRAY, MSGFLT_ALLOW, nullptr);

        const bool want_child = (cfg_.locked && cfg_.desktop_mode == DesktopMode::Auto &&
                                 !is_progman_noredirection());
        HWND init_owner = want_child ? resolve_desktop_owner() : nullptr;
        if (!ensure_clock_window(init_owner, init_owner != nullptr)) return 1;

        dpi_ = get_window_dpi(clock_hwnd_);
        if (cfg_.show_tray) {
            tray_icon_.reset(load_tray_icon(inst_, get_window_dpi(ctrl_hwnd_)));
        }
        ensure_anchor_valid();
        apply_window_mode();
        sync_tray_icon();
        render_clock();
        schedule_next_tick();
        setup_ini_watch();
        schedule_working_set_trim();

        MSG msg{};
        for (;;) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) return static_cast<int>(msg.wParam);
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (dir_watch_) {
                HANDLE h = dir_watch_.get();
                const DWORD r = MsgWaitForMultipleObjects(1, &h, FALSE, INFINITE, QS_ALLINPUT);
                if (r == WAIT_OBJECT_0) {
                    if (!FindNextChangeNotification(h)) dir_watch_.reset();
                    if (ctrl_hwnd_ && IsWindow(ctrl_hwnd_)) {
                        SetTimer(ctrl_hwnd_, kTimerIniReload, 100, nullptr);
                    }
                } else if (r == WAIT_FAILED) {
                    dir_watch_.reset();
                }
            } else {
                const BOOL r = GetMessageW(&msg, nullptr, 0, 0);
                if (r <= 0) return (r == 0) ? static_cast<int>(msg.wParam) : 1;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

private:
    static inline DeskClockApp* s_instance_ = nullptr;

    HINSTANCE inst_ = nullptr;
    HWND ctrl_hwnd_ = nullptr;
    HWND clock_hwnd_ = nullptr;
    HWND desktop_owner_ = nullptr;
    HWND cached_desktop_owner_ = nullptr;
    HWINEVENTHOOK fg_event_hook_ = nullptr;
    HWINEVENTHOOK min_event_hook_ = nullptr;

    bool clock_is_child_ = false;
    bool child_mode_failed_ = false;
    int zorder_retries_ = 0;
    bool tray_added_ = false;
    bool has_mtime_ = false;
    bool in_modal_ = false;
    bool is_dragging_ = false;
    bool pending_ini_reload_ = false;

    UINT wm_taskbar_created_ = 0;
    UINT dpi_ = 96;
    WORD last_second_ = 61;
    int last_w_ = 0;
    int last_h_ = 0;
    FILETIME last_mtime_{};

    // 日期文本按天缓存，避免每秒重复调用 GetDateFormatEx
    WORD cached_year_ = 0;
    WORD cached_month_ = 0;
    WORD cached_day_ = 0;
    std::array<wchar_t, 128> cached_date_{};

    std::wstring exe_path_;
    std::wstring ini_path_;
    std::wstring ini_dir_;
    Config cfg_{};
    UniqueIcon tray_icon_{};
    UniqueChangeNotify dir_watch_{};
    ClockRenderer renderer_{};

    // --- 配置、热重载与日期缓存 ---

    void invalidate_date_cache() noexcept {
        cached_year_ = 0;
        cached_month_ = 0;
        cached_day_ = 0;
    }

    void format_clock_text(SYSTEMTIME& out_st, std::array<wchar_t, 32>& time_buf) {
        GetLocalTime(&out_st);
        swprintf_s(time_buf.data(), time_buf.size(), L"%02u:%02u:%02u",
                   out_st.wHour, out_st.wMinute, out_st.wSecond);

        if (out_st.wYear == cached_year_ && out_st.wMonth == cached_month_ && out_st.wDay == cached_day_) {
            return;
        }
        int dlen = GetDateFormatEx(cfg_.date_locale.c_str(), 0, &out_st,
                                   cfg_.date_format.c_str(),
                                   cached_date_.data(), static_cast<int>(cached_date_.size()), nullptr);
        if (dlen <= 0) {
            dlen = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &out_st,
                                   cfg_.date_format.c_str(),
                                   cached_date_.data(), static_cast<int>(cached_date_.size()), nullptr);
        }
        if (dlen <= 0) {
            swprintf_s(cached_date_.data(), cached_date_.size(), L"%02u/%02u", out_st.wMonth, out_st.wDay);
        }
        cached_year_ = out_st.wYear;
        cached_month_ = out_st.wMonth;
        cached_day_ = out_st.wDay;
    }

    void setup_ini_watch() {
        dir_watch_.reset(FindFirstChangeNotificationW(
            ini_dir_.c_str(), FALSE,
            FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME));
    }

    void schedule_working_set_trim(UINT delay_ms = 1500) {
        if (ctrl_hwnd_ && IsWindow(ctrl_hwnd_)) {
            SetTimer(ctrl_hwnd_, kTimerTrimWs, delay_ms, nullptr);
        }
    }

    void refresh_mtime() {
        has_mtime_ = get_file_mtime(ini_path_, last_mtime_);
    }

    void persist_keys(std::span<const std::pair<std::string_view, std::string>> updates) {
        if (update_ini_keys(ini_path_, "clock", updates, cfg_)) {
            refresh_mtime();
        }
    }

    void persist_anchor() {
        const std::array<std::pair<std::string_view, std::string>, 2> kv = {{
            { "anchor_x", std::to_string(cfg_.anchor_x) },
            { "anchor_y", std::to_string(cfg_.anchor_y) },
        }};
        persist_keys(kv);
    }

    void ensure_ini_exists() {
        if (GetFileAttributesW(ini_path_.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetLastError() == ERROR_FILE_NOT_FOUND) {
            write_file_bytes_atomic(ini_path_, build_default_ini(cfg_));
            refresh_mtime();
        }
    }

    void ensure_anchor_valid() {
        if (!cfg_.has_anchor || !is_anchor_on_screen(cfg_.anchor_x, cfg_.anchor_y, last_w_, last_h_)) {
            compute_default_anchor(dpi_, cfg_.anchor_x, cfg_.anchor_y);
            cfg_.has_anchor = true;
        }
    }

    void load_initial_config() {
        std::string raw;
        if (read_file_bytes(ini_path_, raw)) {
            cfg_ = parse_ini_content(raw);
            refresh_mtime();
        } else {
            const DWORD attr = GetFileAttributesW(ini_path_.c_str());
            const bool missing = (attr == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND);
            fill_default_colors(cfg_.colors);
            resolve_active_color(cfg_);
            ensure_anchor_valid();
            if (missing) {
                write_file_bytes_atomic(ini_path_, build_default_ini(cfg_));
                refresh_mtime();
            }
        }
    }

    void check_ini_hot_reload() {
        FILETIME ft{};
        if (!get_file_mtime(ini_path_, ft)) return;
        if (has_mtime_ && CompareFileTime(&ft, &last_mtime_) == 0) return;

        std::string raw;
        if (!read_file_bytes(ini_path_, raw)) return;
        last_mtime_ = ft;
        has_mtime_ = true;

        const bool old_show_tray = cfg_.show_tray;
        const bool old_locked = cfg_.locked;
        const DesktopMode old_mode = cfg_.desktop_mode;
        const bool old_has_anchor = cfg_.has_anchor;
        const int old_anchor_x = cfg_.anchor_x;
        const int old_anchor_y = cfg_.anchor_y;

        Config next = parse_ini_content(raw);
        if (!next.has_anchor) {
            next.anchor_x = old_anchor_x;
            next.anchor_y = old_anchor_y;
            next.has_anchor = old_has_anchor;
        }
        cfg_ = std::move(next);
        invalidate_date_cache();
        ensure_anchor_valid();

        if (cfg_.show_tray != old_show_tray) {
            if (cfg_.show_tray && !tray_icon_) {
                tray_icon_.reset(load_tray_icon(inst_, get_window_dpi(ctrl_hwnd_)));
            }
            sync_tray_icon();
        }
        if (cfg_.locked != old_locked || cfg_.desktop_mode != old_mode) {
            if (cfg_.desktop_mode != old_mode) child_mode_failed_ = false;
            apply_window_mode();
        }
        render_clock();
        schedule_working_set_trim(500);
    }

    // --- 窗口创建、桌面层级与钩子 ---

    HWND resolve_desktop_owner() {
        if (cached_desktop_owner_ && IsWindow(cached_desktop_owner_) &&
            FindWindowExW(cached_desktop_owner_, nullptr, L"SHELLDLL_DefView", nullptr)) {
            return cached_desktop_owner_;
        }
        cached_desktop_owner_ = find_desktop_owner();
        return cached_desktop_owner_;
    }

    bool register_classes() {
        WNDCLASSEXW ctrl{};
        ctrl.cbSize = sizeof(ctrl);
        ctrl.lpfnWndProc = &DeskClockApp::ctrl_wnd_proc;
        ctrl.hInstance = inst_;
        ctrl.lpszClassName = kCtrlClassName;
        if (!RegisterClassExW(&ctrl) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        WNDCLASSEXW disp{};
        disp.cbSize = sizeof(disp);
        disp.lpfnWndProc = &DeskClockApp::clock_wnd_proc;
        disp.hInstance = inst_;
        disp.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        disp.lpszClassName = kClockClassName;
        if (!RegisterClassExW(&disp) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        return true;
    }

    bool create_clock_window(HWND parent, bool as_child) {
        const DWORD style = as_child ? (WS_CHILD | WS_VISIBLE) : WS_POPUP;
        const DWORD ex_style = WS_EX_LAYERED | WS_EX_NOACTIVATE |
                               (as_child ? WS_EX_TRANSPARENT
                                         : (WS_EX_TOOLWINDOW | (cfg_.locked ? WS_EX_TRANSPARENT : 0)));
        clock_hwnd_ = CreateWindowExW(
            ex_style, kClockClassName, L"DeskClock", style,
            0, 0, 100, 50, parent, nullptr, inst_, this);
        if (!clock_hwnd_) return false;
        clock_is_child_ = as_child;
        return true;
    }

    bool ensure_clock_window(HWND target_parent, bool use_child) {
        const bool need_recreate =
            !clock_hwnd_ || !IsWindow(clock_hwnd_) ||
            clock_is_child_ != use_child ||
            (use_child && GetAncestor(clock_hwnd_, GA_PARENT) != target_parent) ||
            (!use_child && !cfg_.locked && GetWindow(clock_hwnd_, GW_OWNER) != nullptr);
        if (!need_recreate) {
            desktop_owner_ = clock_is_child_ ? target_parent : nullptr;
            return true;
        }

        is_dragging_ = false;
        if (clock_hwnd_ && IsWindow(clock_hwnd_)) DestroyWindow(clock_hwnd_);
        clock_hwnd_ = nullptr;
        clock_is_child_ = false;
        if (!create_clock_window(target_parent, use_child)) {
            if (use_child) child_mode_failed_ = true;
            if (!use_child || !create_clock_window(nullptr, false)) {
                desktop_owner_ = nullptr;
                return false;
            }
        }
        desktop_owner_ = clock_is_child_ ? target_parent : nullptr;
        dpi_ = get_window_dpi(clock_hwnd_);
        return true;
    }

    void schedule_zorder_sync() {
        if (!ctrl_hwnd_ || !IsWindow(ctrl_hwnd_) || clock_is_child_ ||
            !cfg_.locked || cfg_.desktop_mode != DesktopMode::Auto) {
            return;
        }
        zorder_retries_ = 3;
        SetTimer(ctrl_hwnd_, kTimerZOrderSync, 40, nullptr);
    }

    void sync_popup_zorder() {
        if (!clock_hwnd_ || !IsWindow(clock_hwnd_) || clock_is_child_ ||
            !cfg_.locked || cfg_.desktop_mode != DesktopMode::Auto) {
            return;
        }

        if (IsIconic(clock_hwnd_) || !IsWindowVisible(clock_hwnd_)) {
            ShowWindow(clock_hwnd_, SW_SHOWNOACTIVATE);
        }

        HWND host = resolve_desktop_owner();
        if (!host || !IsWindow(host)) return;

        const bool host_topmost = (GetWindowLongPtrW(host, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        const bool clock_topmost = (GetWindowLongPtrW(clock_hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        HWND prev = GetWindow(host, GW_HWNDPREV);

        if (prev == clock_hwnd_ && clock_topmost == host_topmost) {
            return;
        }

        constexpr UINT kSwpFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW;

        if (host_topmost) {
            if (!clock_topmost) {
                SetWindowPos(clock_hwnd_, HWND_TOPMOST, 0, 0, 0, 0, kSwpFlags);
                prev = GetWindow(host, GW_HWNDPREV);
            }
            if (!prev) {
                SetWindowPos(clock_hwnd_, HWND_TOPMOST, 0, 0, 0, 0, kSwpFlags);
            } else if (prev != clock_hwnd_) {
                SetWindowPos(clock_hwnd_, prev, 0, 0, 0, 0, kSwpFlags);
            }
            return;
        }

        if (clock_topmost) {
            SetWindowPos(clock_hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, kSwpFlags);
            prev = GetWindow(host, GW_HWNDPREV);
            if (prev == clock_hwnd_) return;
            const bool new_prev_topmost = prev && ((GetWindowLongPtrW(prev, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
            if (prev && !new_prev_topmost) {
                SetWindowPos(clock_hwnd_, prev, 0, 0, 0, 0, kSwpFlags);
            }
            return;
        }

        const bool prev_topmost = prev && ((GetWindowLongPtrW(prev, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
        if (!prev || prev_topmost) {
            SetWindowPos(clock_hwnd_, HWND_TOP, 0, 0, 0, 0, kSwpFlags);
        } else {
            SetWindowPos(clock_hwnd_, prev, 0, 0, 0, 0, kSwpFlags);
        }
    }

    void update_win_event_hook(bool enable) {
        if (enable) {
            if (!fg_event_hook_) {
                s_instance_ = this;
                fg_event_hook_ = SetWinEventHook(
                    EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                    nullptr, &DeskClockApp::win_event_proc,
                    0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            }
            if (!min_event_hook_) {
                s_instance_ = this;
                min_event_hook_ = SetWinEventHook(
                    EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
                    nullptr, &DeskClockApp::win_event_proc,
                    0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            }
        } else {
            if (ctrl_hwnd_ && IsWindow(ctrl_hwnd_)) {
                KillTimer(ctrl_hwnd_, kTimerZOrderSync);
            }
            zorder_retries_ = 0;
            if (fg_event_hook_) {
                UnhookWinEvent(fg_event_hook_);
                fg_event_hook_ = nullptr;
            }
            if (min_event_hook_) {
                UnhookWinEvent(min_event_hook_);
                min_event_hook_ = nullptr;
            }
            if (s_instance_ == this) s_instance_ = nullptr;
        }
    }

    static void CALLBACK win_event_proc(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD, DWORD) {
        if (!s_instance_) return;
        if (event == EVENT_SYSTEM_FOREGROUND ||
            event == EVENT_SYSTEM_MINIMIZESTART ||
            event == EVENT_SYSTEM_MINIMIZEEND) {
            s_instance_->sync_popup_zorder();
            s_instance_->schedule_zorder_sync();
        }
    }

    void apply_window_mode() {
        if (!cfg_.locked) {
            update_win_event_hook(false);
            child_mode_failed_ = false;
            if (!ensure_clock_window(nullptr, false)) return;

            LONG_PTR ex_style = GetWindowLongPtrW(clock_hwnd_, GWL_EXSTYLE);
            ex_style |= (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
            ex_style &= ~WS_EX_TRANSPARENT;
            SetWindowLongPtrW(clock_hwnd_, GWL_EXSTYLE, ex_style);
            SetWindowPos(clock_hwnd_, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            return;
        }

        const bool want_child = (cfg_.desktop_mode == DesktopMode::Auto &&
                                 !child_mode_failed_ &&
                                 !is_progman_noredirection());
        HWND target_parent = want_child ? resolve_desktop_owner() : nullptr;
        if (!ensure_clock_window(target_parent, target_parent != nullptr)) return;

        LONG_PTR ex_style = GetWindowLongPtrW(clock_hwnd_, GWL_EXSTYLE);
        ex_style |= (WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT);
        if (!clock_is_child_) ex_style |= WS_EX_TOOLWINDOW;
        SetWindowLongPtrW(clock_hwnd_, GWL_EXSTYLE, ex_style);

        if (clock_is_child_) {
            update_win_event_hook(false);
            SetWindowPos(clock_hwnd_, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        } else if (cfg_.desktop_mode == DesktopMode::Auto) {
            SetWindowPos(clock_hwnd_, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            update_win_event_hook(true);
            sync_popup_zorder();
            schedule_zorder_sync();
        } else {
            update_win_event_hook(false);
            SetWindowPos(clock_hwnd_, HWND_BOTTOM, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        }
    }

    // --- 渲染提交与定时器 ---

    void present_clock_window(HDC dst_dc, int width, int height) {
        if (!clock_hwnd_ || !IsWindow(clock_hwnd_)) return;
        last_w_ = width;
        last_h_ = height;

        POINT dst_pt{ cfg_.anchor_x - width, cfg_.anchor_y };
        if (clock_is_child_ && desktop_owner_ && IsWindow(desktop_owner_)) {
            ScreenToClient(desktop_owner_, &dst_pt);
        }
        POINT src_pt{ 0, 0 };
        SIZE wnd_sz{ width, height };
        BLENDFUNCTION blend{};
        blend.BlendOp = AC_SRC_OVER;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;

        // 拖拽期间传 nullptr 保持窗口跟随鼠标，避免跨秒回弹
        POINT* ppt_dst = is_dragging_ ? nullptr : &dst_pt;
        const BOOL ok = UpdateLayeredWindow(clock_hwnd_, nullptr, ppt_dst, &wnd_sz,
                                            dst_dc, &src_pt, 0, &blend, ULW_ALPHA);

        if (!ok && clock_is_child_) {
            child_mode_failed_ = true;
            apply_window_mode();
            if (clock_hwnd_ && IsWindow(clock_hwnd_)) {
                POINT pop_pt{ cfg_.anchor_x - width, cfg_.anchor_y };
                UpdateLayeredWindow(clock_hwnd_, nullptr, is_dragging_ ? nullptr : &pop_pt, &wnd_sz,
                                    dst_dc, &src_pt, 0, &blend, ULW_ALPHA);
            }
        }
    }

    void render_clock() {
        if (!clock_hwnd_ || !IsWindow(clock_hwnd_)) {
            apply_window_mode();
            if (!clock_hwnd_ || !IsWindow(clock_hwnd_)) return;
        } else if (cfg_.locked && cfg_.desktop_mode == DesktopMode::Auto &&
                   clock_is_child_ && (!desktop_owner_ || !IsWindow(desktop_owner_))) {
            apply_window_mode();
        }

        SYSTEMTIME st{};
        std::array<wchar_t, 32> time_buf{};
        format_clock_text(st, time_buf);
        last_second_ = st.wSecond;

        renderer_.render_and_present(
            cfg_, dpi_, cached_date_.data(), time_buf.data(),
            [this](HDC dst_dc, int width, int height) {
                present_clock_window(dst_dc, width, height);
            });
    }

    void schedule_next_tick(UINT override_ms = 0) {
        if (!ctrl_hwnd_) return;
        UINT delay = override_ms;
        if (delay == 0) {
            SYSTEMTIME st{};
            GetLocalTime(&st);
            delay = 1000u - static_cast<UINT>(st.wMilliseconds) + 18u;
            if (delay < 20u || delay > 1050u) delay = 1000u;
        }
        SetTimer(ctrl_hwnd_, kTimerTick, delay, nullptr);
    }

    // --- 托盘图标与菜单（延迟加载 shell32.dll） ---

    void sync_tray_icon() {
        // show_tray=false 且从未添加托盘时不触碰 Shell_NotifyIconW，避免加载 shell32.dll
        if (!cfg_.show_tray && !tray_added_) return;

        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = ctrl_hwnd_;
        nid.uID = kTrayIconId;
        if (cfg_.show_tray) {
            if (!tray_icon_) tray_icon_.reset(load_tray_icon(inst_, get_window_dpi(ctrl_hwnd_)));
            nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
            nid.uCallbackMessage = WM_APP_TRAY;
            nid.hIcon = tray_icon_.get();
            wcscpy_s(nid.szTip, L"DeskClock");
            if (tray_added_) {
                Shell_NotifyIconW(NIM_MODIFY, &nid);
            } else {
                tray_added_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
            }
        } else {
            Shell_NotifyIconW(NIM_DELETE, &nid);
            tray_added_ = false;
            tray_icon_.reset();
        }
    }

    void set_tray_visibility(bool visible) {
        cfg_.show_tray = visible;
        if (!cfg_.show_tray) cfg_.locked = true;
        const std::array<std::pair<std::string_view, std::string>, 2> kv = {{
            { "show_tray", cfg_.show_tray ? "1" : "0" },
            { "locked", cfg_.locked ? "1" : "0" },
        }};
        persist_keys(kv);
        sync_tray_icon();
        apply_window_mode();
        render_clock();
        schedule_working_set_trim(500);
    }

    UniqueMenu build_tray_menu() const {
        UniqueMenu menu(CreatePopupMenu());
        UniqueMenu color_menu(CreatePopupMenu());
        UniqueMenu more_menu(CreatePopupMenu());
        if (!menu || !color_menu || !more_menu) return {};

        for (size_t i = 0; i < cfg_.colors.size() && i < kMaxColors; ++i) {
            const auto& c = cfg_.colors[i];
            UINT flags = MF_STRING;
            if (!cfg_.active_color_name.empty() && c.name == cfg_.active_color_name) {
                flags |= MF_CHECKED;
            }
            AppendMenuW(color_menu.get(), flags, IDM_COLOR_BASE + static_cast<UINT>(i), c.wide_name.c_str());
        }
        
        AppendMenuW(more_menu.get(), MF_STRING, IDM_OPEN_INI, L"打开配置.ini");
        AppendMenuW(more_menu.get(), MF_SEPARATOR, 0, nullptr);
        AppendMenuW(more_menu.get(),
            MF_STRING | (is_autostart_registered(exe_path_) ? MF_CHECKED : 0),
            IDM_AUTOSTART, L"开机自启");
        AppendMenuW(more_menu.get(), MF_STRING, IDM_RESET_POS, L"重置位置");
        
        AppendMenuW(menu.get(), MF_STRING | (cfg_.locked ? MF_CHECKED : 0), IDM_LOCK, L"锁定位置");
        AppendMenuW(menu.get(), MF_STRING, IDM_HIDE_TRAY, L"隐藏托盘");
        if (AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(color_menu.get()), L"字体颜色")) {
            color_menu.release();
        } else {
            return {};
        }
        if (AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(more_menu.get()), L"更多设置")) {
            more_menu.release();
        } else {
            return {};
        }
        AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu.get(), MF_STRING, IDM_EXIT, L"退出");
        return menu;
    }

    void execute_tray_command(UINT cmd) {
        if (cmd >= IDM_COLOR_BASE && cmd < IDM_COLOR_BASE + cfg_.colors.size()) {
            const auto& picked = cfg_.colors[cmd - IDM_COLOR_BASE];
            const std::string hex = format_hex_color(picked.rgb);
            cfg_.color_value = hex;
            cfg_.active_color_name = picked.name;
            cfg_.color_rgb = picked.rgb;
            const std::array<std::pair<std::string_view, std::string>, 1> kv = {{
                { "color", hex },
            }};
            persist_keys(kv);
            render_clock();
            return;
        }

        switch (cmd) {
        case IDM_LOCK: {
            cfg_.locked = !cfg_.locked;
            const std::array<std::pair<std::string_view, std::string>, 1> kv = {{
                { "locked", cfg_.locked ? "1" : "0" },
            }};
            persist_keys(kv);
            apply_window_mode();
            render_clock();
            break;
        }
        case IDM_AUTOSTART: {
            const bool next = !is_autostart_registered(exe_path_);
            sync_autostart_registry(next, exe_path_);
            break;
        }
        case IDM_OPEN_INI:
            ensure_ini_exists();
            ShellExecuteW(nullptr, L"open", ini_path_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case IDM_RESET_POS:
            compute_default_anchor(dpi_, cfg_.anchor_x, cfg_.anchor_y);
            cfg_.has_anchor = true;
            persist_anchor();
            render_clock();
            break;
        case IDM_HIDE_TRAY:
            set_tray_visibility(false);
            break;
        case IDM_EXIT:
            DestroyWindow(ctrl_hwnd_);
            break;
        default:
            break;
        }
    }

    void show_tray_menu() {
        UniqueMenu menu = build_tray_menu();
        if (!menu) return;

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(ctrl_hwnd_);
        in_modal_ = true;
        const UINT cmd = static_cast<UINT>(TrackPopupMenu(
            menu.get(), TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_RETURNCMD,
            pt.x, pt.y, 0, ctrl_hwnd_, nullptr));
        in_modal_ = false;
        PostMessageW(ctrl_hwnd_, WM_NULL, 0, 0);

        execute_tray_command(cmd);
        if (!ctrl_hwnd_ || !IsWindow(ctrl_hwnd_)) return;
        if (pending_ini_reload_) {
            pending_ini_reload_ = false;
            check_ini_hot_reload();
        }
        schedule_working_set_trim(800);
    }

    // --- 消息分发 ---

    void handle_tick_timer() {
        // 仅在目录监听不可用时回退至每秒轮询
        if (!dir_watch_ && !in_modal_ && !is_dragging_) {
            check_ini_hot_reload();
        }
        SYSTEMTIME st{};
        GetLocalTime(&st);
        if (st.wSecond == last_second_ && st.wMilliseconds >= 940) {
            schedule_next_tick(20);
            return;
        }
        render_clock();
        if (fg_event_hook_ || min_event_hook_) sync_popup_zorder();
        schedule_next_tick();
    }

    void handle_display_change(HWND ctrl_hwnd) {
        child_mode_failed_ = false;
        cached_desktop_owner_ = nullptr;
        ensure_anchor_valid();
        if (!clock_hwnd_ || !IsWindow(clock_hwnd_)) apply_window_mode();
        if (clock_hwnd_ && IsWindow(clock_hwnd_)) dpi_ = get_window_dpi(clock_hwnd_);
        if (cfg_.locked) apply_window_mode();
        render_clock();

        const UINT settled_dpi = (clock_hwnd_ && IsWindow(clock_hwnd_))
            ? get_window_dpi(clock_hwnd_) : dpi_;
        if (settled_dpi != dpi_) {
            dpi_ = settled_dpi;
            render_clock();
        }

        if (tray_added_) {
            tray_icon_.reset(load_tray_icon(inst_, get_window_dpi(ctrl_hwnd)));
            sync_tray_icon();
        }
    }

    LRESULT handle_ctrl_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (wm_taskbar_created_ != 0 && msg == wm_taskbar_created_) {
            tray_added_ = false;
            child_mode_failed_ = false;
            cached_desktop_owner_ = nullptr;
            if (cfg_.show_tray) {
                tray_icon_.reset(load_tray_icon(inst_, get_window_dpi(hwnd)));
                sync_tray_icon();
            }
            SetTimer(hwnd, kTimerReattach, 250, nullptr);
            return 0;
        }

        switch (msg) {
        case WM_TIMER:
            if (wp == kTimerTick) {
                handle_tick_timer();
                return 0;
            }
            if (wp == kTimerReattach) {
                KillTimer(hwnd, kTimerReattach);
                apply_window_mode();
                render_clock();
                return 0;
            }
            if (wp == kTimerZOrderSync) {
                sync_popup_zorder();
                if (--zorder_retries_ <= 0) {
                    zorder_retries_ = 0;
                    KillTimer(hwnd, kTimerZOrderSync);
                } else {
                    SetTimer(hwnd, kTimerZOrderSync, zorder_retries_ == 2 ? 120 : 250, nullptr);
                }
                return 0;
            }
            if (wp == kTimerIniReload) {
                KillTimer(hwnd, kTimerIniReload);
                if (in_modal_ || is_dragging_) {
                    pending_ini_reload_ = true;
                } else {
                    check_ini_hot_reload();
                }
                return 0;
            }
            if (wp == kTimerTrimWs) {
                KillTimer(hwnd, kTimerTrimWs);
                trim_working_set();
                return 0;
            }
            break;

        case WM_APP_TRAY:
            // 左键单击、双击刻意留空不响应，仅右键弹菜单
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) show_tray_menu();
            return 0;

        case WM_APP_SHOW_TRAY:
            if (!cfg_.show_tray) {
                set_tray_visibility(true);
            }
            return 0;

        case WM_TIMECHANGE:
            invalidate_date_cache();
            render_clock();
            schedule_next_tick();
            return 0;

        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
                invalidate_date_cache();
                render_clock();
                schedule_next_tick();
            }
            return TRUE;

        case WM_SETTINGCHANGE:
            if (wp == SPI_SETDESKWALLPAPER && cfg_.locked) {
                cached_desktop_owner_ = nullptr;
                SetTimer(hwnd, kTimerReattach, 200, nullptr);
            } else if (lp != 0 && _wcsicmp(reinterpret_cast<const wchar_t*>(lp), L"intl") == 0) {
                invalidate_date_cache();
                render_clock();
            }
            return 0;

        case WM_DISPLAYCHANGE:
            handle_display_change(hwnd);
            return 0;

        case WM_DESTROY:
            update_win_event_hook(false);
            KillTimer(hwnd, kTimerTick);
            KillTimer(hwnd, kTimerReattach);
            KillTimer(hwnd, kTimerZOrderSync);
            KillTimer(hwnd, kTimerIniReload);
            KillTimer(hwnd, kTimerTrimWs);
            dir_watch_.reset();
            if (tray_added_) {
                NOTIFYICONDATAW nid{};
                nid.cbSize = sizeof(nid);
                nid.hWnd = hwnd;
                nid.uID = kTrayIconId;
                Shell_NotifyIconW(NIM_DELETE, &nid);
                tray_added_ = false;
            }
            if (clock_hwnd_) {
                if (IsWindow(clock_hwnd_)) DestroyWindow(clock_hwnd_);
                clock_hwnd_ = nullptr;
            }
            ctrl_hwnd_ = nullptr;
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    LRESULT handle_clock_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_NCHITTEST:
            return cfg_.locked ? HTTRANSPARENT : HTCAPTION;

        case WM_NCLBUTTONDBLCLK:
        case WM_NCRBUTTONUP:
            return 0;

        case WM_ENTERSIZEMOVE:
            is_dragging_ = true;
            return 0;

        case WM_EXITSIZEMOVE: {
            is_dragging_ = false;
            RECT rc{};
            if (IsWindow(hwnd) && !cfg_.locked && GetWindowRect(hwnd, &rc)) {
                const int nx = std::clamp(static_cast<int>(rc.right), kMinAnchor, kMaxAnchor);
                const int ny = std::clamp(static_cast<int>(rc.top), kMinAnchor, kMaxAnchor);
                if (!cfg_.has_anchor || nx != cfg_.anchor_x || ny != cfg_.anchor_y) {
                    cfg_.anchor_x = nx;
                    cfg_.anchor_y = ny;
                    cfg_.has_anchor = true;
                    persist_anchor();
                }
            }
            if (pending_ini_reload_) {
                pending_ini_reload_ = false;
                check_ini_hot_reload();
            }
            return 0;
        }

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            if (!is_dragging_ && lp != 0) {
                const auto* suggested = reinterpret_cast<const RECT*>(lp);
                cfg_.anchor_x = std::clamp(static_cast<int>(suggested->right), kMinAnchor, kMaxAnchor);
                cfg_.anchor_y = std::clamp(static_cast<int>(suggested->top), kMinAnchor, kMaxAnchor);
            }
            render_clock();
            return 0;
        }

        case WM_CLOSE:
            if (ctrl_hwnd_ && IsWindow(ctrl_hwnd_)) DestroyWindow(ctrl_hwnd_);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK ctrl_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        DeskClockApp* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = static_cast<DeskClockApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<DeskClockApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->handle_ctrl_msg(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK clock_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        DeskClockApp* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = static_cast<DeskClockApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<DeskClockApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->handle_clock_msg(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
    }
};

} // namespace

// ==================== 9. 程序入口 ====================

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    HANDLE raw_mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    const DWORD mutex_err = GetLastError();
    UniqueHandle mutex(raw_mutex);

    if ((raw_mutex && mutex_err == ERROR_ALREADY_EXISTS) ||
        (!raw_mutex && mutex_err == ERROR_ACCESS_DENIED)) {
        if (HWND existing = FindWindowW(kCtrlClassName, nullptr)) {
            PostMessageW(existing, WM_APP_SHOW_TRAY, 0, 0);
        }
        return 0;
    }
    if (!raw_mutex) return 1;

    DeskClockApp app(inst);
    return app.run();
}

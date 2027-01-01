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

constexpr UINT WM_APP_TRAY        = WM_APP + 1;
constexpr UINT WM_APP_TOGGLE_TRAY = WM_APP + 2;

constexpr UINT_PTR kTimerTick       = 1;
constexpr UINT_PTR kTimerReattach   = 2;
constexpr UINT_PTR kTimerZOrderSync = 3;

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

// ==================== 2. RAII 句柄封装 ====================

struct UniqueDC {
    HDC h = nullptr;
    explicit UniqueDC(HDC dc = nullptr) : h(dc) {}
    ~UniqueDC() { if (h) DeleteDC(h); }
    UniqueDC(const UniqueDC&) = delete;
    UniqueDC& operator=(const UniqueDC&) = delete;
    UniqueDC(UniqueDC&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    UniqueDC& operator=(UniqueDC&& o) noexcept {
        if (this != &o) { if (h) DeleteDC(h); h = std::exchange(o.h, nullptr); }
        return *this;
    }
    HDC get() const { return h; }
};

struct UniqueGdiObj {
    HGDIOBJ h = nullptr;
    explicit UniqueGdiObj(HGDIOBJ obj = nullptr) : h(obj) {}
    ~UniqueGdiObj() { if (h) DeleteObject(h); }
    UniqueGdiObj(const UniqueGdiObj&) = delete;
    UniqueGdiObj& operator=(const UniqueGdiObj&) = delete;
    UniqueGdiObj(UniqueGdiObj&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    UniqueGdiObj& operator=(UniqueGdiObj&& o) noexcept {
        if (this != &o) { if (h) DeleteObject(h); h = std::exchange(o.h, nullptr); }
        return *this;
    }
    template <typename T> T as() const { return static_cast<T>(h); }
};

struct SelectGuard {
    HDC dc = nullptr;
    HGDIOBJ old = nullptr;
    SelectGuard(HDC d, HGDIOBJ obj) : dc(d), old(d && obj ? SelectObject(d, obj) : nullptr) {}
    ~SelectGuard() { if (dc && old) SelectObject(dc, old); }
    SelectGuard(const SelectGuard&) = delete;
    SelectGuard& operator=(const SelectGuard&) = delete;
};

struct UniqueIcon {
    HICON h = nullptr;
    explicit UniqueIcon(HICON icon = nullptr) : h(icon) {}
    ~UniqueIcon() { if (h) DestroyIcon(h); }
    UniqueIcon(const UniqueIcon&) = delete;
    UniqueIcon& operator=(const UniqueIcon&) = delete;
    UniqueIcon(UniqueIcon&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    UniqueIcon& operator=(UniqueIcon&& o) noexcept {
        if (this != &o) { if (h) DestroyIcon(h); h = std::exchange(o.h, nullptr); }
        return *this;
    }
    HICON get() const { return h; }
};

struct UniqueMenu {
    HMENU h = nullptr;
    UniqueMenu() = default;
    explicit UniqueMenu(HMENU m) : h(m) {}
    ~UniqueMenu() { if (h) DestroyMenu(h); }
    UniqueMenu(const UniqueMenu&) = delete;
    UniqueMenu& operator=(const UniqueMenu&) = delete;
    UniqueMenu(UniqueMenu&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    UniqueMenu& operator=(UniqueMenu&& o) noexcept {
        if (this != &o) { if (h) DestroyMenu(h); h = std::exchange(o.h, nullptr); }
        return *this;
    }
    HMENU get() const { return h; }
    HMENU release() noexcept { return std::exchange(h, nullptr); }
};

struct UniqueKey {
    HKEY h = nullptr;
    explicit UniqueKey(HKEY k = nullptr) : h(k) {}
    ~UniqueKey() { if (h) RegCloseKey(h); }
    UniqueKey(const UniqueKey&) = delete;
    UniqueKey& operator=(const UniqueKey&) = delete;
    UniqueKey(UniqueKey&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    UniqueKey& operator=(UniqueKey&& o) noexcept {
        if (this != &o) { if (h) RegCloseKey(h); h = std::exchange(o.h, nullptr); }
        return *this;
    }
    HKEY get() const { return h; }
};

struct UniqueHandle {
    HANDLE h = nullptr;
    explicit UniqueHandle(HANDLE handle = nullptr) : h(handle) {}
    ~UniqueHandle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    UniqueHandle& operator=(UniqueHandle&& o) noexcept {
        if (this != &o) {
            if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
            h = std::exchange(o.h, nullptr);
        }
        return *this;
    }
    HANDLE get() const { return h; }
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

constexpr std::array<DefaultPresetDef, 7> kDefaultPresets = {{
    { "柔白",   0xE5E7EB },
    { "晴蓝",   0x4A9CFF },
    { "雾灰",   0xCBD2DC },
    { "云白",   0xF5F7FA },
    { "暖白",   0xF2E8D5 },
    { "墨灰",   0x23272E },
    { "琥珀橙", 0xDB6204 },
}};

enum class DesktopMode { Auto, Bottom };

struct Config {
    std::wstring font = L"Segoe UI";
    std::wstring date_font;   // 留空时回退至 font
    std::wstring time_font;   // 留空时回退至 font
    std::string color_value = "柔白";
    std::string active_color_name = "柔白";
    uint32_t color_rgb = 0xE5E7EB;
    int opacity = 240;
    bool shadow = true;

    int date_size = 26;
    bool date_bold = false;
    std::wstring date_format = L"MM/dd dddd";
    std::wstring date_locale = L"zh-CN";
    int date_offset_x = -8;

    int time_size = 58;
    bool time_bold = false;
    int line_gap = -10;
    bool tabular_digits = true;

    DesktopMode desktop_mode = DesktopMode::Auto;

    bool has_anchor = false;
    int anchor_x = 0;
    int anchor_y = 0;

    bool locked = false;
    bool show_tray = true;
    bool autostart = false;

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
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        if (buf.size() >= kMaxPathLen) return {};
        buf.resize(std::min(buf.size() * 2, kMaxPathLen));
    }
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
    if (h.get() == INVALID_HANDLE_VALUE) return false;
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
            h = UniqueHandle(raw);
            break;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) return false;
    }
    if (!h.get() || h.get() == INVALID_HANDLE_VALUE) return false;

    DWORD written = 0;
    const bool ok = data.empty() ||
                    (WriteFile(h.get(), data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                     written == data.size());
    h = UniqueHandle{};  // MoveFileExW 前先关闭句柄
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
    out += "[clock]\r\n";
    out += "; [colors] 预设名称或 #RRGGBB\r\n";
    out += "color=" + cfg.color_value + "\r\n";
    out += "font=" + wide_to_utf8(cfg.font) + "\r\n";
    out += "; 留空时回退至 font\r\n";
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
    out += "; auto: 自动适配桌面层级，bottom: 仅置底\r\n";
    out += "desktop_mode=" + std::string(cfg.desktop_mode == DesktopMode::Bottom ? "bottom" : "auto") + "\r\n";
    if (cfg.has_anchor) {
        out += "anchor_x=" + std::to_string(cfg.anchor_x) + "\r\n";
        out += "anchor_y=" + std::to_string(cfg.anchor_y) + "\r\n";
    }
    out += "locked=" + std::string(cfg.locked ? "1" : "0") + "\r\n";
    out += "show_tray=" + std::string(cfg.show_tray ? "1" : "0") + "\r\n";
    out += "autostart=" + std::string(cfg.autostart ? "1" : "0") + "\r\n";
    out += "\r\n[colors]\r\n";
    out += "; 格式：名称=#RRGGBB\r\n";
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

    std::vector<bool> applied(updates.size(), false);
    bool in_section = false;
    bool section_found = false;
    size_t insert_pos = lines.size();

    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string_view t = trim_ascii(lines[i]);
        if (t.starts_with('[') && t.ends_with(']')) {
            if (in_section) {
                insert_pos = i;
                break;
            }
            const std::string_view name = trim_ascii(t.substr(1, t.size() - 2));
            if (ascii_iequals(name, section)) {
                in_section = true;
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
            if (!applied[u] && ascii_iequals(key, updates[u].first)) {
                lines[i] = std::string(updates[u].first) + "=" + updates[u].second;
                applied[u] = true;
                break;
            }
        }
    }

    if (!section_found) {
        if (!lines.empty() && !lines.back().empty()) lines.emplace_back();
        lines.push_back("[" + std::string(section) + "]");
        insert_pos = lines.size();
    }
    for (size_t u = 0; u < updates.size(); ++u) {
        if (!applied[u]) {
            lines.insert(lines.begin() + static_cast<ptrdiff_t>(insert_pos),
                         std::string(updates[u].first) + "=" + updates[u].second);
            ++insert_pos;
        }
    }

    std::string out;
    out.reserve(raw.size() + 256);
    for (const auto& line : lines) {
        out += line;
        out += "\r\n";
    }
    return write_file_bytes_atomic(path, out);
}

void apply_clock_setting(Config& cfg, std::string_view key, std::string_view val,
                         bool& saw_anchor_x, bool& saw_anchor_y) {
    if (ascii_iequals(key, "font") && !val.empty()) cfg.font = utf8_to_wide(val);
    else if (ascii_iequals(key, "date_font")) cfg.date_font = utf8_to_wide(val);
    else if (ascii_iequals(key, "time_font")) cfg.time_font = utf8_to_wide(val);
    else if (ascii_iequals(key, "color") && !val.empty()) cfg.color_value = std::string(val);
    else if (ascii_iequals(key, "opacity")) {
        if (auto v = parse_int(val)) cfg.opacity = std::clamp(*v, 16, 255);
    } else if (ascii_iequals(key, "shadow")) {
        if (auto b = parse_bool(val)) cfg.shadow = *b;
    } else if (ascii_iequals(key, "date_size")) {
        if (auto v = parse_int(val)) cfg.date_size = std::clamp(*v, 8, 160);
    } else if (ascii_iequals(key, "date_bold")) {
        if (auto b = parse_bool(val)) cfg.date_bold = *b;
    } else if (ascii_iequals(key, "date_format") && !val.empty()) cfg.date_format = utf8_to_wide(val);
    else if (ascii_iequals(key, "date_locale") && !val.empty()) cfg.date_locale = utf8_to_wide(val);
    else if (ascii_iequals(key, "date_offset_x")) {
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
    } else if (ascii_iequals(key, "autostart")) {
        if (auto b = parse_bool(val)) cfg.autostart = *b;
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

bool is_anchor_on_screen(int ax, int ay) {
    ax = std::clamp(ax, kMinAnchor, kMaxAnchor);
    ay = std::clamp(ay, kMinAnchor, kMaxAnchor);
    const POINT p{ ax - 16, ay + 16 };
    return MonitorFromPoint(p, MONITOR_DEFAULTTONULL) != nullptr;
}

void sync_autostart_registry(bool enabled, const std::wstring& exe_path) {
    if (enabled && exe_path.empty()) return;

    HKEY raw = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, nullptr, 0,
                        KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &raw, nullptr) != ERROR_SUCCESS) {
        return;
    }
    UniqueKey key(raw);
    if (!enabled) {
        RegDeleteValueW(key.get(), kRunRegValue);
        return;
    }

    const std::wstring target = L"\"" + exe_path + L"\"";
    std::wstring cur(target.size() + 2, L'\0');
    DWORD size = static_cast<DWORD>((cur.size() - 1) * sizeof(wchar_t));
    DWORD type = 0;
    const LSTATUS st = RegQueryValueExW(
        key.get(), kRunRegValue, nullptr, &type,
        reinterpret_cast<LPBYTE>(cur.data()), &size);

    bool same = false;
    if (st == ERROR_SUCCESS && type == REG_SZ && (size % sizeof(wchar_t)) == 0) {
        size_t chars = size / sizeof(wchar_t);
        if (chars > 0 && cur[chars - 1] == L'\0') --chars;
        same = (std::wstring_view(cur.data(), chars) == target);
    }
    if (!same) {
        RegSetValueExW(key.get(), kRunRegValue, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(target.c_str()),
                       static_cast<DWORD>((target.size() + 1) * sizeof(wchar_t)));
    }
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

void format_clock_text(const Config& cfg,
                       SYSTEMTIME& out_st,
                       std::array<wchar_t, 128>& date_buf,
                       std::array<wchar_t, 32>& time_buf) {
    GetLocalTime(&out_st);
    swprintf_s(time_buf.data(), time_buf.size(), L"%02u:%02u:%02u",
               out_st.wHour, out_st.wMinute, out_st.wSecond);

    int dlen = GetDateFormatEx(cfg.date_locale.c_str(), 0, &out_st,
                               cfg.date_format.c_str(),
                               date_buf.data(), static_cast<int>(date_buf.size()), nullptr);
    if (dlen <= 0) {
        dlen = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &out_st,
                               cfg.date_format.c_str(),
                               date_buf.data(), static_cast<int>(date_buf.size()), nullptr);
    }
    if (dlen <= 0) {
        swprintf_s(date_buf.data(), date_buf.size(), L"%02u/%02u", out_st.wMonth, out_st.wDay);
    }
}

// ==================== 7. 绘制原语与渲染缓存 ====================

inline void blend_over(uint8_t* dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (a == 0) return;
    const uint32_t sr = (static_cast<uint32_t>(r) * a + 127u) / 255u;
    const uint32_t sg = (static_cast<uint32_t>(g) * a + 127u) / 255u;
    const uint32_t sb = (static_cast<uint32_t>(b) * a + 127u) / 255u;
    const uint32_t inv = 255u - a;
    dst[0] = static_cast<uint8_t>(std::min<uint32_t>(255u, sb + (dst[0] * inv + 127u) / 255u));
    dst[1] = static_cast<uint8_t>(std::min<uint32_t>(255u, sg + (dst[1] * inv + 127u) / 255u));
    dst[2] = static_cast<uint8_t>(std::min<uint32_t>(255u, sr + (dst[2] * inv + 127u) / 255u));
    dst[3] = static_cast<uint8_t>(std::min<uint32_t>(255u, a  + (dst[3] * inv + 127u) / 255u));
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
        if (!ensure_buffers(layout.width, layout.height)) return;

        // 保持位图选中状态直到 on_present() 完成 UpdateLayeredWindow
        SelectGuard gm(mask_dc_.get(), mask_bmp_.as<HBITMAP>());
        SelectGuard gd(dst_dc_.get(), dst_bmp_.as<HBITMAP>());
        compose_pixels(cfg, layout, date_text, time_text);
        on_present(dst_dc_.get(), layout.width, layout.height);
    }

private:
    // 成员按 DC → 位图/字体顺序声明，确保逆序析构时先释放 GDI 对象
    UniqueDC measure_dc_{};
    UniqueDC mask_dc_{};
    UniqueDC dst_dc_{};

    UniqueGdiObj mask_bmp_{};
    UniqueGdiObj dst_bmp_{};
    uint8_t* mask_bits_ = nullptr;
    uint8_t* dst_bits_ = nullptr;
    int cached_w_ = 0;
    int cached_h_ = 0;

    UniqueGdiObj date_font_{};
    UniqueGdiObj time_font_{};
    std::wstring cached_date_font_name_;
    std::wstring cached_time_font_name_;
    int cached_date_px_ = 0;
    int cached_time_px_ = 0;
    bool cached_date_bold_ = false;
    bool cached_time_bold_ = false;

    static bool update_font(UniqueGdiObj& slot, std::wstring& cached_name,
                            int& cached_px, bool& cached_bold,
                            const wchar_t* name, int px, bool bold) {
        if (slot.as<HFONT>() && cached_px == px && cached_bold == bold && cached_name == name) {
            return true;
        }
        UniqueGdiObj next(CreateFontW(
            px, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
            CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            name));
        if (!next.as<HFONT>()) return false;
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
                         date_name, date_px, cfg.date_bold)) {
            return false;
        }
        if (!update_font(time_font_, cached_time_font_name_, cached_time_px_, cached_time_bold_,
                         time_name, time_px, cfg.time_bold)) {
            return false;
        }

        if (!measure_dc_.get()) measure_dc_ = UniqueDC(CreateCompatibleDC(nullptr));
        if (!mask_dc_.get()) mask_dc_ = UniqueDC(CreateCompatibleDC(nullptr));
        if (!dst_dc_.get()) dst_dc_ = UniqueDC(CreateCompatibleDC(nullptr));
        return measure_dc_.get() && mask_dc_.get() && dst_dc_.get();
    }

    ClockLayout compute_layout(const Config& cfg, int dpi,
                               std::wstring_view date_text,
                               std::wstring_view time_text) {
        SIZE date_sz{};
        {
            SelectGuard g(measure_dc_.get(), date_font_.as<HFONT>());
            GetTextExtentPoint32W(measure_dc_.get(), date_text.data(),
                                  static_cast<int>(date_text.size()), &date_sz);
        }

        int time_w = 0;
        int time_h = 0;
        {
            SelectGuard g(measure_dc_.get(), time_font_.as<HFONT>());
            TEXTMETRICW tm{};
            GetTextMetricsW(measure_dc_.get(), &tm);
            time_w = measure_time_width(measure_dc_.get(), time_text, cfg.tabular_digits);
            time_h = tm.tmHeight;
        }

        ClockLayout layout{};
        layout.cr = static_cast<uint8_t>((cfg.color_rgb >> 16) & 0xFF);
        layout.cg = static_cast<uint8_t>((cfg.color_rgb >> 8) & 0xFF);
        layout.cb = static_cast<uint8_t>(cfg.color_rgb & 0xFF);

        const double luma = 0.299 * layout.cr + 0.587 * layout.cg + 0.114 * layout.cb;
        layout.draw_shadow = cfg.shadow && luma >= 128.0;
        layout.shadow_off = layout.draw_shadow ? std::max(1, MulDiv(2, dpi, 96)) : 0;
        const int shadow_pad = layout.draw_shadow ? (layout.shadow_off + 2) : 0;

        const int pad_x = std::max(4, MulDiv(10, dpi, 96));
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

    bool ensure_buffers(int width, int height) {
        const bool need_alloc =
            !mask_bmp_.as<HBITMAP>() || !dst_bmp_.as<HBITMAP>() || !mask_bits_ || !dst_bits_ ||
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

        void* m_raw = nullptr;
        void* d_raw = nullptr;
        UniqueGdiObj m_bmp(CreateDIBSection(mask_dc_.get(), &bmi, DIB_RGB_COLORS, &m_raw, nullptr, 0));
        UniqueGdiObj d_bmp(CreateDIBSection(dst_dc_.get(), &bmi, DIB_RGB_COLORS, &d_raw, nullptr, 0));
        if (!m_bmp.as<HBITMAP>() || !d_bmp.as<HBITMAP>() || !m_raw || !d_raw) return false;

        mask_bmp_ = std::move(m_bmp);
        dst_bmp_ = std::move(d_bmp);
        mask_bits_ = static_cast<uint8_t*>(m_raw);
        dst_bits_ = static_cast<uint8_t*>(d_raw);
        cached_w_ = width;
        cached_h_ = height;
        return true;
    }

    void compose_pixels(const Config& cfg, const ClockLayout& layout,
                        std::wstring_view date_text, std::wstring_view time_text) {
        const size_t stride = static_cast<size_t>(cached_w_);
        const size_t active_bytes = stride * static_cast<size_t>(layout.height) * 4u;
        std::memset(mask_bits_, 0, active_bytes);
        std::memset(dst_bits_, 0, active_bytes);

        SetBkMode(mask_dc_.get(), TRANSPARENT);
        SetTextColor(mask_dc_.get(), RGB(255, 255, 255));
        {
            SelectGuard gf(mask_dc_.get(), date_font_.as<HFONT>());
            TextOutW(mask_dc_.get(), layout.date_x, layout.date_y,
                     date_text.data(), static_cast<int>(date_text.size()));
        }
        {
            SelectGuard gf(mask_dc_.get(), time_font_.as<HFONT>());
            draw_time_text(mask_dc_.get(), layout.time_x, layout.time_y, time_text, cfg.tabular_digits);
        }
        GdiFlush();

        const uint32_t opacity = static_cast<uint32_t>(std::clamp(cfg.opacity, 16, 255));
        auto sample_mask = [&](int x, int y) -> uint32_t {
            if (x < 0 || y < 0 || x >= layout.width || y >= layout.height) return 0;
            return mask_bits_[(static_cast<size_t>(y) * stride + static_cast<size_t>(x)) * 4u + 1u];
        };

        for (int y = 0; y < layout.height; ++y) {
            const size_t row = static_cast<size_t>(y) * stride;
            for (int x = 0; x < layout.width; ++x) {
                const size_t off = (row + static_cast<size_t>(x)) * 4u;
                uint8_t* out_px = dst_bits_ + off;
                if (!cfg.locked) out_px[3] = 1;

                if (layout.draw_shadow) {
                    const int sx = x - layout.shadow_off;
                    const int sy = y - layout.shadow_off;
                    const uint32_t blurred = (sample_mask(sx, sy) * 4u +
                                              sample_mask(sx - 1, sy) + sample_mask(sx + 1, sy) +
                                              sample_mask(sx, sy - 1) + sample_mask(sx, sy + 1)) / 8u;
                    if (blurred > 0) {
                        const uint8_t sa = static_cast<uint8_t>((blurred * 95u * opacity) / (255u * 255u));
                        blend_over(out_px, 0, 0, 0, sa);
                    }
                }
                const uint32_t cov = mask_bits_[off + 1u];
                if (cov > 0) {
                    const uint8_t fa = static_cast<uint8_t>((cov * opacity + 127u) / 255u);
                    blend_over(out_px, layout.cr, layout.cg, layout.cb, fa);
                }
                if (!cfg.locked &&
                    (x == 0 || x == layout.width - 1 || y == 0 || y == layout.height - 1) &&
                    ((x + y) / 5) % 2 == 0) {
                    blend_over(out_px, 255, 255, 255, 115);
                }
            }
        }
    }
};

// ==================== 8. 主应用控制器 ====================

class DeskClockApp {
public:
    explicit DeskClockApp(HINSTANCE inst) : inst_(inst) {}
    ~DeskClockApp() { update_win_event_hook(false); }

    int run(bool shift_held) {
        exe_path_ = get_exe_path();
        ini_path_ = get_ini_path(exe_path_);
        wm_taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");

        load_initial_config(shift_held);
        if (!register_classes()) return 1;

        ctrl_hwnd_ = CreateWindowExW(
            WS_EX_TOOLWINDOW, kCtrlClassName, L"DeskClockCtrl", WS_POPUP,
            0, 0, 0, 0, nullptr, nullptr, inst_, this);
        if (!ctrl_hwnd_) return 1;

        const bool want_child = (cfg_.locked && cfg_.desktop_mode == DesktopMode::Auto &&
                                 !is_progman_noredirection());
        HWND init_owner = want_child ? find_desktop_owner() : nullptr;
        if (!ensure_clock_window(init_owner, init_owner != nullptr)) return 1;

        dpi_ = get_window_dpi(clock_hwnd_);
        tray_icon_ = UniqueIcon(load_tray_icon(inst_, get_window_dpi(ctrl_hwnd_)));
        ensure_anchor_valid();
        apply_window_mode();
        sync_tray_icon();
        render_clock();
        schedule_next_tick();

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

private:
    static inline DeskClockApp* s_instance_ = nullptr;

    HINSTANCE inst_ = nullptr;
    HWND ctrl_hwnd_ = nullptr;
    HWND clock_hwnd_ = nullptr;
    HWND desktop_owner_ = nullptr;
    HWINEVENTHOOK fg_event_hook_ = nullptr;
    HWINEVENTHOOK min_event_hook_ = nullptr;

    bool clock_is_child_ = false;
    bool child_mode_failed_ = false;
    int zorder_retries_ = 0;
    bool tray_added_ = false;
    bool has_mtime_ = false;
    bool in_modal_ = false;

    UINT wm_taskbar_created_ = 0;
    UINT dpi_ = 96;
    WORD last_second_ = 61;
    FILETIME last_mtime_{};

    std::wstring exe_path_;
    std::wstring ini_path_;
    Config cfg_{};
    UniqueIcon tray_icon_{};
    ClockRenderer renderer_{};

    // --- 配置与持久化 ---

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
        if (!cfg_.has_anchor || !is_anchor_on_screen(cfg_.anchor_x, cfg_.anchor_y)) {
            compute_default_anchor(dpi_, cfg_.anchor_x, cfg_.anchor_y);
            cfg_.has_anchor = true;
        }
    }

    void load_initial_config(bool shift_held) {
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

        if (shift_held) {
            cfg_.show_tray = !cfg_.show_tray;
            if (!cfg_.show_tray) cfg_.locked = true;
            const std::array<std::pair<std::string_view, std::string>, 2> kv = {{
                { "show_tray", cfg_.show_tray ? "1" : "0" },
                { "locked", cfg_.locked ? "1" : "0" },
            }};
            persist_keys(kv);
        }

        sync_autostart_registry(cfg_.autostart, exe_path_);
    }

    void check_ini_hot_reload() {
        FILETIME ft{};
        if (!get_file_mtime(ini_path_, ft)) return;
        if (has_mtime_ && CompareFileTime(&ft, &last_mtime_) == 0) return;

        std::string raw;
        if (!read_file_bytes(ini_path_, raw)) return;
        last_mtime_ = ft;
        has_mtime_ = true;

        const bool old_autostart = cfg_.autostart;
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
        ensure_anchor_valid();

        if (cfg_.autostart != old_autostart) sync_autostart_registry(cfg_.autostart, exe_path_);
        if (cfg_.show_tray != old_show_tray) sync_tray_icon();
        if (cfg_.locked != old_locked || cfg_.desktop_mode != old_mode) {
            if (cfg_.desktop_mode != old_mode) child_mode_failed_ = false;
            apply_window_mode();
        }
        render_clock();
    }

    // --- 窗口创建、桌面层级与钩子 ---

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
            (use_child && GetParent(clock_hwnd_) != target_parent) ||
            (!use_child && !cfg_.locked && GetWindow(clock_hwnd_, GW_OWNER) != nullptr);
        if (!need_recreate) {
            desktop_owner_ = clock_is_child_ ? target_parent : nullptr;
            return true;
        }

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

        HWND host = find_desktop_owner();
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
        HWND target_parent = want_child ? find_desktop_owner() : nullptr;
        if (!ensure_clock_window(target_parent, target_parent != nullptr)) return;

        LONG_PTR ex_style = GetWindowLongPtrW(clock_hwnd_, GWL_EXSTYLE);
        ex_style |= (WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT);
        if (!clock_is_child_) ex_style |= WS_EX_TOOLWINDOW;
        SetWindowLongPtrW(clock_hwnd_, GWL_EXSTYLE, ex_style);

        if (clock_is_child_) {
            update_win_event_hook(false);
            // WS_CHILD 下的 HWND_TOP 仅在桌面宿主内部置顶（位于 SHELLDLL_DefView 上方）
            SetWindowPos(clock_hwnd_, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        } else if (cfg_.desktop_mode == DesktopMode::Auto) {
            // Win11 24H2+（Progman 带 WS_EX_NOREDIRECTIONBITMAP）或回退时保持顶层 WS_POPUP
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

        HDC screen_dc = GetDC(nullptr);
        const BOOL ok = UpdateLayeredWindow(clock_hwnd_, screen_dc, &dst_pt, &wnd_sz,
                                            dst_dc, &src_pt, 0, &blend, ULW_ALPHA);
        if (screen_dc) ReleaseDC(nullptr, screen_dc);

        if (!ok && clock_is_child_) {
            child_mode_failed_ = true;
            apply_window_mode();
            if (clock_hwnd_ && IsWindow(clock_hwnd_)) {
                POINT pop_pt{ cfg_.anchor_x - width, cfg_.anchor_y };
                HDC sdc = GetDC(nullptr);
                UpdateLayeredWindow(clock_hwnd_, sdc, &pop_pt, &wnd_sz,
                                    dst_dc, &src_pt, 0, &blend, ULW_ALPHA);
                if (sdc) ReleaseDC(nullptr, sdc);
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
        std::array<wchar_t, 128> date_buf{};
        std::array<wchar_t, 32> time_buf{};
        format_clock_text(cfg_, st, date_buf, time_buf);
        last_second_ = st.wSecond;

        renderer_.render_and_present(
            cfg_, dpi_, date_buf.data(), time_buf.data(),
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

    // --- 托盘图标与菜单 ---

    void sync_tray_icon() {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = ctrl_hwnd_;
        nid.uID = kTrayIconId;
        if (cfg_.show_tray) {
            nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
            nid.uCallbackMessage = WM_APP_TRAY;
            nid.hIcon = tray_icon_.get();
            wcscpy_s(nid.szTip, L"DeskClock");
            if (tray_added_) {
                Shell_NotifyIconW(NIM_MODIFY, &nid);
            } else {
                tray_added_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
            }
        } else if (tray_added_) {
            Shell_NotifyIconW(NIM_DELETE, &nid);
            tray_added_ = false;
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
    }

    UniqueMenu build_tray_menu() const {
        UniqueMenu menu(CreatePopupMenu());
        UniqueMenu color_menu(CreatePopupMenu());
        UniqueMenu more_menu(CreatePopupMenu());
        if (!menu.get() || !color_menu.get() || !more_menu.get()) return {};

        for (size_t i = 0; i < cfg_.colors.size() && i < kMaxColors; ++i) {
            const auto& c = cfg_.colors[i];
            UINT flags = MF_STRING;
            if (!cfg_.active_color_name.empty() && c.name == cfg_.active_color_name) {
                flags |= MF_CHECKED;
            }
            AppendMenuW(color_menu.get(), flags, IDM_COLOR_BASE + static_cast<UINT>(i), c.wide_name.c_str());
        }

        AppendMenuW(more_menu.get(), MF_STRING | (cfg_.autostart ? MF_CHECKED : 0), IDM_AUTOSTART, L"开机启动");
        AppendMenuW(more_menu.get(), MF_STRING, IDM_RESET_POS, L"重置位置");
        AppendMenuW(more_menu.get(), MF_STRING, IDM_HIDE_TRAY, L"隐藏托盘");

        AppendMenuW(menu.get(), MF_STRING | (cfg_.locked ? MF_CHECKED : 0), IDM_LOCK, L"锁定位置");
        if (AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(color_menu.get()), L"字体颜色")) {
            color_menu.release();  // 所有权已交给父菜单
        } else {
            return {};
        }
        AppendMenuW(menu.get(), MF_STRING, IDM_OPEN_INI, L"打开配置");
        if (AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(more_menu.get()), L"更多设置")) {
            more_menu.release();   // 所有权已交给父菜单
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
            cfg_.color_value = picked.name;
            cfg_.active_color_name = picked.name;
            cfg_.color_rgb = picked.rgb;
            const std::array<std::pair<std::string_view, std::string>, 1> kv = {{
                { "color", picked.name },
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
            cfg_.autostart = !cfg_.autostart;
            sync_autostart_registry(cfg_.autostart, exe_path_);
            const std::array<std::pair<std::string_view, std::string>, 1> kv = {{
                { "autostart", cfg_.autostart ? "1" : "0" },
            }};
            persist_keys(kv);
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
        if (!menu.get()) return;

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
    }

    // --- 消息分发 ---

    void handle_tick_timer() {
        if (!in_modal_) check_ini_hot_reload();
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

        tray_icon_ = UniqueIcon(load_tray_icon(inst_, get_window_dpi(ctrl_hwnd)));
        if (tray_added_) sync_tray_icon();
    }

    LRESULT handle_ctrl_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (wm_taskbar_created_ != 0 && msg == wm_taskbar_created_) {
            tray_added_ = false;
            child_mode_failed_ = false;
            tray_icon_ = UniqueIcon(load_tray_icon(inst_, get_window_dpi(hwnd)));
            sync_tray_icon();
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
            break;

        case WM_APP_TRAY:
            // 左键单击、双击刻意留空不响应，仅右键弹菜单
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) show_tray_menu();
            return 0;

        case WM_APP_TOGGLE_TRAY:
            set_tray_visibility(!cfg_.show_tray);
            return 0;

        case WM_TIMECHANGE:
            render_clock();
            schedule_next_tick();
            return 0;

        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
                render_clock();
                schedule_next_tick();
            }
            return TRUE;

        case WM_SETTINGCHANGE:
            if (wp == SPI_SETDESKWALLPAPER && cfg_.locked) {
                SetTimer(hwnd, kTimerReattach, 200, nullptr);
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
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    LRESULT handle_clock_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_LBUTTONDOWN:
            if (!cfg_.locked) {
                ReleaseCapture();
                POINT cur{};
                GetCursorPos(&cur);
                in_modal_ = true;
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(cur.x, cur.y));
                in_modal_ = false;
                RECT rc{};
                if (IsWindow(hwnd) && !cfg_.locked && GetWindowRect(hwnd, &rc)) {
                    cfg_.anchor_x = std::clamp(static_cast<int>(rc.right), kMinAnchor, kMaxAnchor);
                    cfg_.anchor_y = std::clamp(static_cast<int>(rc.top), kMinAnchor, kMaxAnchor);
                    cfg_.has_anchor = true;
                    persist_anchor();
                }
            }
            return 0;

        case WM_DPICHANGED:
            dpi_ = HIWORD(wp);
            render_clock();
            return 0;

        case WM_CLOSE:
            DestroyWindow(ctrl_hwnd_);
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
    const bool shift_held = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, kMutexName));
    if (!mutex.get()) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (shift_held) {
            if (HWND existing = FindWindowW(kCtrlClassName, nullptr)) {
                PostMessageW(existing, WM_APP_TOGGLE_TRAY, 0, 0);
            }
        }
        return 0;
    }

    DeskClockApp app(inst);
    return app.run(shift_held);
}

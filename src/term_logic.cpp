#include "term_logic.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwctype>

namespace term {

namespace {

std::wstring lowerW(std::wstring s)
{
    for (auto& c : s) c = (wchar_t)std::towlower(c);
    return s;
}

bool isBlankW(wchar_t c) { return c == L' ' || c == L'\t'; }

std::wstring trimW(const std::wstring& s)
{
    size_t b = 0, e = s.size();
    while (b < e && isBlankW(s[b])) ++b;
    while (e > b && isBlankW(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::wstring extOf(const std::wstring& name)
{
    size_t slash = name.find_last_of(L"\\/");
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return {};
    return lowerW(name.substr(dot));
}

bool startable(const std::wstring& ext) { return ext == L".exe" || ext == L".com" || ext == L".bat" || ext == L".cmd"; }

bool hasFolder(const std::wstring& p) { return p.find_first_of(L"\\/:") != std::wstring::npos; }

bool isSlash(wchar_t c) { return c == L'\\' || c == L'/'; }

// "C:\..." or "\\server\..." : the same file whatever the current folder is.
bool isAbsolute(const std::wstring& p)
{
    if (p.size() >= 3 && std::iswalpha(p[0]) && p[1] == L':' && isSlash(p[2])) return true;
    return p.size() >= 2 && isSlash(p[0]) && isSlash(p[1]);
}

std::wstring joinPath(const std::wstring& dir, const std::wstring& name)
{
    if (dir.empty()) return name;
    wchar_t last = dir.back();
    return (last == L'\\' || last == L'/') ? dir + name : dir + L"\\" + name;
}

} // namespace

// UTF-8 decoded leniently: a broken byte becomes U+FFFD.
std::wstring widen(const std::string& s)
{
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0xFFFD;
        size_t len = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
        if (len == 1) {
            cp = c;
        } else if (len && i + len <= s.size()) {
            cp = len == 4 ? c & 0x07 : len == 3 ? c & 0x0F : c & 0x1F;
            for (size_t k = 1; k < len; ++k) {
                unsigned char t = (unsigned char)s[i + k];
                if ((t & 0xC0) != 0x80) { cp = 0xFFFD; len = k; break; }
                cp = (cp << 6) | (t & 0x3F);
            }
        } else {
            len = 1;
        }
        i += len;
        if (cp >= 0x10000 && cp <= 0x10FFFF) {
            cp -= 0x10000;
            out.push_back((wchar_t)(0xD800 + (cp >> 10)));
            out.push_back((wchar_t)(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back((wchar_t)cp);
        }
    }
    return out;
}

std::string narrow(const std::wstring& w)
{
    std::string out;
    out.reserve(w.size());
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t cp = (uint16_t)w[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < w.size() && (uint16_t)w[i + 1] >= 0xDC00 && (uint16_t)w[i + 1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + ((uint16_t)w[i + 1] - 0xDC00);
            ++i;
        } else if (cp >= 0xD800 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        if (cp < 0x80) {
            out.push_back((char)cp);
        } else if (cp < 0x800) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::vector<std::wstring> splitPath(const std::wstring& path)
{
    std::vector<std::wstring> out, seen;
    size_t i = 0;
    while (i <= path.size()) {
        size_t e = path.find(L';', i);
        if (e == std::wstring::npos) e = path.size();
        std::wstring d = trimW(path.substr(i, e - i));
        if (d.size() >= 2 && d.front() == L'"' && d.back() == L'"') d = trimW(d.substr(1, d.size() - 2));
        while (d.size() > 3 && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();   // keep "C:\"
        if (!d.empty()) {
            std::wstring key = lowerW(d);
            if (std::find(seen.begin(), seen.end(), key) == seen.end()) {
                seen.push_back(key);
                out.push_back(d);
            }
        }
        i = e + 1;
    }
    return out;
}

std::wstring mergePath(const std::wstring& machine, const std::wstring& user, const std::wstring& inherited,
                       const std::vector<std::wstring>& extra)
{
    std::wstring all = machine + L";" + user + L";" + inherited;
    for (auto& x : extra) all += L";" + x;
    std::wstring out;
    for (auto& d : splitPath(all)) {
        if (!isAbsolute(d)) continue;          // ".", "bin", "%X%": would name a folder relative to the current one
        if (!out.empty()) out += L';';
        out += d;
    }
    return out;
}

Command parseCommand(const std::wstring& text)
{
    Command c;
    std::wstring t = trimW(text);
    if (t.empty()) return c;
    size_t end;
    if (t[0] == L'"') {
        size_t q = t.find(L'"', 1);
        if (q == std::wstring::npos) { c.program = trimW(t.substr(1)); return c; }
        c.program = t.substr(1, q - 1);
        end = q + 1;
    } else {
        end = 0;
        while (end < t.size() && !isBlankW(t[end])) ++end;
        c.program = t.substr(0, end);
    }
    c.args = trimW(t.substr(end));
    return c;
}

std::wstring startCommandText(const std::string& settingUtf8)
{
    return trimW(widen(settingUtf8));
}

Shell defaultShell(const std::vector<std::wstring>& pathDirs, const std::wstring& pathext,
                   const std::wstring& windowsPowerShell, const std::function<bool(const std::wstring&)>& isFile)
{
    Shell s;
    s.args = L"-NoLogo";
    s.path = findProgram(L"pwsh", pathDirs, pathext, L"", isFile);
    if (!s.path.empty()) {
        s.shown = L"pwsh";
    } else {
        s.path = windowsPowerShell;
        s.shown = L"PowerShell";
    }
    return s;
}

FolderMode folderModeOf(const std::string& settingUtf8)
{
    return lowerW(trimW(widen(settingUtf8))) == L"custom" ? FolderMode::Custom : FolderMode::Project;
}

std::wstring customFolderOf(const std::string& settingUtf8)
{
    std::wstring t = trimW(widen(settingUtf8));
    if (t.size() >= 2 && t.front() == L'"' && t.back() == L'"') t = trimW(t.substr(1, t.size() - 2));
    return t;
}

StartFolder chooseStartFolder(FolderMode mode, const std::wstring& custom, const std::wstring& project,
                              const std::wstring& home, const std::function<bool(const std::wstring&)>& isDir)
{
    StartFolder f;
    if (mode == FolderMode::Custom) {
        if (!custom.empty() && isAbsolute(custom) && isDir && isDir(custom)) {
            f.path = custom;
            return f;
        }
        f.note = FolderNote::CustomUnusable;
    }
    if (isDir && !project.empty() && isDir(project)) f.path = project;
    else if (isDir && !home.empty() && isDir(home)) f.path = home;
    return f;
}

int fontSizeOf(const std::string& s)
{
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    if (i >= s.size() || s[i] < '0' || s[i] > '9') return kDefaultFontSize;
    long v = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9' && v < 1000) v = v * 10 + (s[i++] - '0');
    return (int)std::clamp<long>(v, kMinFontSize, kMaxFontSize);
}

std::wstring findProgram(const std::wstring& given, const std::vector<std::wstring>& pathDirs,
                         const std::wstring& pathext, const std::wstring& baseDir,
                         const std::function<bool(const std::wstring&)>& isFile)
{
    if (given.empty() || !isFile) return {};
    std::wstring program = given;
    if (hasFolder(program) && !isAbsolute(program) && program.find(L':') == std::wstring::npos && !isSlash(program[0]) &&
        !baseDir.empty()) {
        if (program.size() > 2 && program[0] == L'.' && isSlash(program[1])) program.erase(0, 2);
        program = joinPath(baseDir, program);    // ".\x.cmd", "tools\x.exe": in the session's folder
    }
    std::vector<std::wstring> names;
    if (startable(extOf(program))) names.push_back(program);
    std::vector<std::wstring> exts = splitPath(pathext.empty() ? L".COM;.EXE;.BAT;.CMD" : pathext);
    for (auto& e : exts) {
        std::wstring le = lowerW(e);
        if (!le.empty() && le[0] == L'.' && startable(le)) names.push_back(program + le);
    }
    if (hasFolder(program)) {
        for (auto& n : names)
            if (isFile(n)) return n;
        return {};
    }
    for (auto& d : pathDirs)
        for (auto& n : names) {
            std::wstring p = joinPath(d, n);
            if (isFile(p)) return p;
        }
    return {};
}

std::wstring quoteArg(const std::wstring& a)
{
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring o = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'"') o.append(slashes * 2 + 1, L'\\');
        else o.append(slashes, L'\\');
        slashes = 0;
        o.push_back(c);
    }
    o.append(slashes * 2, L'\\');
    o.push_back(L'"');
    return o;
}

std::wstring commandLine(const std::wstring& resolved, const std::wstring& args, const std::wstring& comspec)
{
    std::wstring ext = extOf(resolved);
    std::wstring prog = L"\"" + resolved + L"\"";
    std::wstring tail = args.empty() ? L"" : L" " + args;
    if (ext == L".bat" || ext == L".cmd")
        return quoteArg(comspec.empty() ? L"cmd.exe" : comspec) + L" /d /s /c \"" + prog + tail + L"\"";
    return prog + tail;
}

std::wstring fallbackScript(const std::wstring& missingCommand)
{
    std::wstring name;
    for (wchar_t c : missingCommand) {          // inside a PowerShell single-quoted string only ' needs doubling
        if (c < 0x20) continue;
        name.push_back(c);
        if (c == L'\'' || c == 0x2018 || c == 0x2019 || c == 0x201A || c == 0x201B) name.push_back(c);
    }
    return L"[Console]::OutputEncoding = [Text.Encoding]::UTF8; "
           L"Write-Host ('''" + name + L"'' was not found. Check the Start command in Settings > Mods > Terminal.') "
           L"-ForegroundColor Yellow";
}

std::wstring fallbackCommandLine(const std::wstring& powershellExe, const std::wstring& missingCommand)
{
    return quoteArg(powershellExe) + L" -NoLogo -NoExit -EncodedCommand " + base64Utf16(fallbackScript(missingCommand));
}

std::wstring base64Utf16(const std::wstring& s)
{
    std::string bytes;
    bytes.reserve(s.size() * 2);
    for (wchar_t c : s) {
        bytes.push_back((char)(c & 0xFF));
        bytes.push_back((char)((c >> 8) & 0xFF));
    }
    return widen(base64(bytes.data(), bytes.size()));
}

std::vector<std::wstring> sessionEnvironment(const std::vector<std::wstring>& inherited, const std::wstring& path)
{
    std::vector<std::wstring> out;
    for (auto& e : inherited) {
        size_t eq = e.find(L'=', 1);                            // "=C:=C:\x" entries start with '='
        if (eq == std::wstring::npos) continue;
        std::wstring key = lowerW(e.substr(0, eq));
        if (key == L"path" || key == L"term" || key == L"colorterm" || key == L"cubays_terminal_debug_port" ||
            key == L"nodefaultcurrentdirectoryinexepath")
            continue;
        out.push_back(e);
    }
    out.push_back(L"NoDefaultCurrentDirectoryInExePath=1");
    out.push_back(L"PATH=" + path);
    out.push_back(L"TERM=xterm-256color");
    out.push_back(L"COLORTERM=truecolor");
    std::stable_sort(out.begin(), out.end(), [](const std::wstring& a, const std::wstring& b) {
        std::wstring ka = lowerW(a.substr(0, a.find(L'=', 1))), kb = lowerW(b.substr(0, b.find(L'=', 1)));
        return ka < kb;
    });
    return out;
}

std::string base64(const char* data, size_t len)
{
    static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    const auto* d = reinterpret_cast<const unsigned char*>(data);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16;
        if (i + 1 < len) v |= (uint32_t)d[i + 1] << 8;
        if (i + 2 < len) v |= (uint32_t)d[i + 2];
        out.push_back(kTab[(v >> 18) & 0x3F]);
        out.push_back(kTab[(v >> 12) & 0x3F]);
        out.push_back(i + 1 < len ? kTab[(v >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < len ? kTab[v & 0x3F] : '=');
    }
    return out;
}

namespace {

void skipWs(const std::string& j, size_t& p)
{
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) ++p;
}

void putUtf8(std::string& o, uint32_t cp)
{
    if (cp < 0x80) {
        o.push_back((char)cp);
    } else if (cp < 0x800) {
        o.push_back((char)(0xC0 | (cp >> 6)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        o.push_back((char)(0xE0 | (cp >> 12)));
        o.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        o.push_back((char)(0xF0 | (cp >> 18)));
        o.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        o.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        o.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

bool hex4(const std::string& j, size_t p, uint32_t& v)
{
    if (p + 4 > j.size()) return false;
    v = 0;
    for (size_t k = 0; k < 4; ++k) {
        char c = j[p + k];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (uint32_t)(c - 'A' + 10);
        else return false;
    }
    return true;
}

// String at j[p] == '"'; p ends after the closing quote.
bool parseStr(const std::string& j, size_t& p, std::string* out)
{
    if (p >= j.size() || j[p] != '"') return false;
    ++p;
    while (p < j.size()) {
        char c = j[p++];
        if (c == '"') return true;
        if (c != '\\') { if (out) out->push_back(c); continue; }
        if (p >= j.size()) return false;
        char e = j[p++];
        uint32_t cp = 0;
        switch (e) {
        case 'n': cp = '\n'; break;
        case 'r': cp = '\r'; break;
        case 't': cp = '\t'; break;
        case 'b': cp = '\b'; break;
        case 'f': cp = '\f'; break;
        case 'u':
            if (!hex4(j, p, cp)) return false;
            p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= j.size() && j[p] == '\\' && j[p + 1] == 'u') {
                uint32_t lo = 0;
                if (hex4(j, p + 2, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    p += 6;
                }
            }
            if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
            break;
        default: cp = (unsigned char)e; break;   // \" \\ \/
        }
        if (out) putUtf8(*out, cp);
    }
    return false;
}

// Skips any value at j[p].
bool skipValue(const std::string& j, size_t& p)
{
    skipWs(j, p);
    if (p >= j.size()) return false;
    if (j[p] == '"') return parseStr(j, p, nullptr);
    if (j[p] == '{' || j[p] == '[') {
        int depth = 0;
        while (p < j.size()) {
            char c = j[p];
            if (c == '"') { if (!parseStr(j, p, nullptr)) return false; continue; }
            if (c == '{' || c == '[') ++depth;
            if (c == '}' || c == ']') { if (--depth == 0) { ++p; return true; } }
            ++p;
        }
        return false;
    }
    while (p < j.size() && j[p] != ',' && j[p] != '}' && j[p] != ']') ++p;
    return true;
}

// Position of the value of top-level `key`, or npos.
size_t findValue(const std::string& j, const char* key)
{
    size_t p = 0;
    skipWs(j, p);
    if (p >= j.size() || j[p] != '{') return std::string::npos;
    ++p;
    for (;;) {
        skipWs(j, p);
        if (p >= j.size() || j[p] == '}') return std::string::npos;
        std::string k;
        if (!parseStr(j, p, &k)) return std::string::npos;
        skipWs(j, p);
        if (p >= j.size() || j[p] != ':') return std::string::npos;
        ++p;
        skipWs(j, p);
        if (k == key) return p;
        if (!skipValue(j, p)) return std::string::npos;
        skipWs(j, p);
        if (p < j.size() && j[p] == ',') ++p;
    }
}

} // namespace

bool jsonString(const std::string& json, const char* key, std::string& out)
{
    size_t p = findValue(json, key);
    if (p == std::string::npos) return false;
    std::string s;
    if (!parseStr(json, p, &s)) return false;
    out = std::move(s);
    return true;
}

bool jsonInt(const std::string& json, const char* key, long long& out)
{
    size_t p = findValue(json, key);
    if (p == std::string::npos || p >= json.size()) return false;
    bool neg = json[p] == '-';
    if (neg) ++p;
    if (p >= json.size() || json[p] < '0' || json[p] > '9') return false;
    long long v = 0;
    while (p < json.size() && json[p] >= '0' && json[p] <= '9' && v < 1000000000000LL) v = v * 10 + (json[p++] - '0');
    out = neg ? -v : v;
    return true;
}

std::string jsonEscape(const std::string& s)
{
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                snprintf(b, sizeof b, "\\u%04x", c);
                o += b;
            } else {
                o.push_back((char)c);
            }
        }
    }
    return o;
}

std::wstring clipboardText(const wchar_t* p, size_t bytes)
{
    if (!p) return {};
    size_t n = bytes / sizeof(wchar_t), len = 0;
    while (len < n && p[len]) ++len;
    return std::wstring(p, len);
}

namespace {
wchar_t foldAscii(wchar_t c) { return c >= L'a' && c <= L'z' ? (wchar_t)(c - L'a' + L'A') : c; }

bool sameFolded(const wchar_t* a, const wchar_t* b, size_t n)
{
    for (size_t i = 0; i < n; ++i)
        if (foldAscii(a[i]) != foldAscii(b[i])) return false;
    return true;
}
} // namespace

bool systemImagePath(const wchar_t* path, size_t len, const wchar_t* winDir, size_t winLen)
{
    if (!path || !len) return false;
    if (winDir && winLen && len > winLen && sameFolded(path, winDir, winLen)) return true;
    size_t s = len;
    while (s > 0 && path[s - 1] != L'\\' && path[s - 1] != L'/') --s;
    for (const wchar_t* rt : { L"vcruntime140", L"msvcp140", L"concrt140" }) {
        size_t k = std::char_traits<wchar_t>::length(rt);
        if (len - s >= k && sameFolded(path + s, rt, k)) return true;
    }
    return false;
}

bool ImageTable::add(const void* base)
{
    if (!base) return false;
    if (contains(base)) return true;
    for (auto& e : slots_) {
        const void* none = nullptr;
        if (e.compare_exchange_strong(none, base)) return true;
    }
    return false;
}

void ImageTable::remove(const void* base)
{
    if (!base) return;
    for (auto& e : slots_) {
        const void* b = base;
        e.compare_exchange_strong(b, nullptr);
    }
}

bool ImageTable::contains(const void* base) const
{
    if (!base) return false;
    for (auto& e : slots_)
        if (e.load(std::memory_order_relaxed) == base) return true;
    return false;
}

int ImageTable::count() const
{
    int n = 0;
    for (auto& e : slots_)
        if (e.load(std::memory_order_relaxed)) ++n;
    return n;
}

bool stackLeft(uintptr_t sp, uintptr_t low, size_t need) { return sp > low && sp - low >= need; }

void RetryBudget::up(uint64_t nowMs)
{
    up_ = true;
    upAt_ = nowMs;
}

bool RetryBudget::take(uint64_t nowMs)
{
    if (up_ && nowMs - upAt_ >= stableMs_) used_ = 0;   // it ran fine for a while: this failure is a new one
    up_ = false;
    if (used_ >= cap_) return false;
    ++used_;
    return true;
}

int TabList::add(const std::wstring& shown, int forcedId)
{
    TabSpec t;
    t.id = forcedId > 0 ? forcedId : next_++;
    t.serial = ++serial_;
    t.shown = shown;
    tabs_.push_back(std::move(t));
    active_ = tabs_.back().id;
    return active_;
}

int TabList::indexOf(int id) const
{
    for (size_t i = 0; i < tabs_.size(); ++i)
        if (tabs_[i].id == id) return (int)i;
    return -1;
}

TabSpec* TabList::find(int id)
{
    int i = indexOf(id);
    return i < 0 ? nullptr : &tabs_[i];
}

const TabSpec* TabList::find(int id) const
{
    int i = indexOf(id);
    return i < 0 ? nullptr : &tabs_[i];
}

bool TabList::select(int id)
{
    if (indexOf(id) < 0) return false;
    active_ = id;
    return true;
}

int TabList::close(int id)
{
    int i = indexOf(id);
    if (i < 0) return active_;
    tabs_.erase(tabs_.begin() + i);
    if (tabs_.empty()) return active_ = 0;
    if (active_ == id) active_ = tabs_[std::min<size_t>(i, tabs_.size() - 1)].id;
    return active_;
}

std::wstring TabList::titleOf(int id) const
{
    const TabSpec* t = find(id);
    if (!t) return {};
    if (t->shown.empty()) return L"Terminal";
    std::wstring key = lowerW(t->shown);
    for (auto& o : tabs_)
        if (o.id != id && lowerW(o.shown) == key) return t->shown + L" " + std::to_wstring(t->serial);
    return t->shown;
}

std::string writeStoredSet(const StoredSet& s)
{
    std::string o = "{\"v\":1,";
    if (!s.sid.empty()) o += "\"sid\":\"" + jsonEscape(s.sid) + "\",";
    o += "\"active\":" + std::to_string(s.active) + ",\"tabs\":[";
    for (size_t i = 0; i < s.tabs.size(); ++i) {
        if (i) o += ',';
        o += "{\"cmd\":\"" + jsonEscape(narrow(s.tabs[i].command)) + "\",\"dir\":\"" + jsonEscape(narrow(s.tabs[i].folder)) +
             "\",\"name\":\"" + jsonEscape(narrow(s.tabs[i].shown)) + "\"}";
    }
    return o + "]}";
}

bool parseStoredSet(const std::string& json, StoredSet& out)
{
    long long v = 0;
    if (!jsonInt(json, "v", v) || v != 1) return false;
    size_t p = findValue(json, "tabs");
    if (p == std::string::npos || p >= json.size() || json[p] != '[') return false;
    StoredSet s;
    ++p;
    for (;;) {
        skipWs(json, p);
        if (p >= json.size()) return false;                       // the array never ends: damaged
        if (json[p] == ']') break;
        size_t from = p;
        if (!skipValue(json, p)) return false;
        if (json[from] == '{' && (int)s.tabs.size() < kStoredMaxTabs) {
            std::string item = json.substr(from, p - from), cmd, dir, name;
            StoredTab t;
            if (jsonString(item, "cmd", cmd)) t.command = widen(cmd);
            if (jsonString(item, "dir", dir)) t.folder = widen(dir);
            if (jsonString(item, "name", name)) t.shown = widen(name);
            s.tabs.push_back(std::move(t));
        }
        skipWs(json, p);
        if (p < json.size() && json[p] == ',') ++p;
    }
    jsonString(json, "sid", s.sid);
    long long a = 0;
    jsonInt(json, "active", a);
    s.active = s.tabs.empty() ? 0 : (int)std::clamp<long long>(a, 0, (long long)s.tabs.size() - 1);
    out = std::move(s);
    return true;
}

StartFolder chooseRestoredFolder(const std::wstring& saved, const StartFolder& fallback,
                                 const std::function<bool(const std::wstring&)>& isDir)
{
    if (saved.empty()) return fallback;
    if (isDir && isDir(saved)) {
        StartFolder f;
        f.path = saved;
        return f;
    }
    StartFolder f = fallback;
    f.note = FolderNote::SavedMissing;
    return f;
}

bool closeNeedsConfirm(bool running, bool plainShell, int processes)
{
    return running && (!plainShell || processes > 1);
}

float tabWidth(float textW, float padX, float closeW)
{
    return std::clamp(textW + 2 * padX + closeW, kTabMinW, kTabMaxW);
}

float clampScroll(float scroll, float total, float viewW)
{
    return std::clamp(scroll, 0.f, std::max(0.f, total - viewW));
}

bool shrinkTabs(std::vector<float>& w, float room, float minW)
{
    float sum = 0, widest = 0;
    for (float v : w) { sum += v; widest = std::max(widest, v); }
    if (sum + 1 <= room) return true;
    auto at = [&](float cap) {
        float s = 0;
        for (float v : w) s += std::max(minW, std::min(v, cap));
        return s;
    };
    if (at(minW) + 1 > room) {
        for (float& v : w) v = std::min(v, minW);
        return false;
    }
    float lo = minW, hi = widest;                           // at(lo) fits, at(hi) does not
    for (int i = 0; i < 32; ++i) {
        float mid = (lo + hi) / 2;
        if (at(mid) + 1 <= room) lo = mid; else hi = mid;
    }
    for (float& v : w) v = std::floor(std::max(minW, std::min(v, lo + 0.001f)));   // the bisection ends just under the exact cap
    return true;
}

float stepScroll(const std::vector<float>& x, const std::vector<float>& w, float scroll, float viewW, float total, int dir)
{
    if (dir < 0) {
        for (size_t i = x.size(); i-- > 0;)
            if (x[i] < scroll - 0.5f) return clampScroll(x[i], total, viewW);
        return 0;
    }
    for (size_t i = 0; i < x.size(); ++i)
        if (x[i] + w[i] > scroll + viewW + 0.5f) return scrollToShow(scroll, x[i], w[i], viewW, total);
    return clampScroll(scroll, total, viewW);
}

float scrollToShow(float scroll, float x, float w, float viewW, float total)
{
    if (x < scroll) scroll = x;
    else if (x + w > scroll + viewW) scroll = std::min(x, x + w - viewW);
    return clampScroll(scroll, total, viewW);
}

CuCanvasClass windowCanvasClass(const CuCanvasClass& zone, void (*focus)(void* user, CuCanvas c, int focused))
{
    CuCanvasClass w = zone;
    w.key = [](void*, CuCanvas, const CuKeyEvent*) { return 1; };
    w.focus = focus;
    return w;
}

bool dockAfterProjectClose(bool poppedOut, bool shownClosed, bool ownButton)
{
    return poppedOut && shownClosed && ownButton;
}

} // namespace term

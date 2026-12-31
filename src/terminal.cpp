// Terminal - a Cubays mod: real terminals, as tabs, in a Cubays sub-tab of the Lower Zone and of the Right Zone at the
// same time (each zone has its own tabs).
//
// A tab's session is a pseudo console (session.cpp) running the start command from Settings > Mods (empty = the system
// shell; any program with its arguments) in the start folder from Settings > Mods; xterm.js in a WebView2 draws it
// (ui/index.html: one page per zone, one xterm per tab). The tab strip, its "+" and the close crosses are drawn on the
// zone's canvas. The WebView2 lives in a core CuChildView, so it survives sub-tab, zone tab and zone switches (the
// core parks it while no canvas shows it), and the pop-out button moves the same view into a CuFloatWindow and back
// (the window has a canvas of its own with the same strip, and with Cubays 1.3.0 a taskbar button): no program restarts.
// Typed keys go to the WebView2's own process, so Cubase's key commands never see them while a terminal has focus.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <malloc.h>
#include <psapi.h>
#include <wrl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <cubays/cubays.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include "session.h"
#include "term_logic.h"

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Callback;
using Microsoft::WRL::Make;

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace {

const CuHost* H = nullptr;

constexpr char kTabId[] = "CubaysTerminalTab";
constexpr wchar_t kVirtualHost[] = L"terminal.cubays.example";

// ---- layout (DIPs): Cubase zone toolbar ----------------------------------
constexpr float kBarH = 25;          // toolbar row; the pop-out button is a 25 x 25 zone toolbar button at its right
constexpr float kDivY = 29;          // 1 px divider line in the 6 px band under the toolbar (y 25-30)
constexpr float kBodyTop = kDivY + 2;
constexpr float kGlyph = 13;         // arrowTopRightIcon%75: ink 13 x 13 px at 125 %, as in Cubase's Modulators zone
constexpr float kTextX = 6;          // status text lines up with the first sub-tab button

// ---- strings (Cubase's language; English is the source) --------------------------------------------------------
bool zh()
{
    if (!CU_HOST_HAS_FN(H, uiLanguage)) return false;
    const char* l = H->uiLanguage();
    return l && !strcmp(l, "zh");
}
const char* T(const char* en, const char* cn) { return zh() ? cn : en; }

// Cubase's own text where it has one (its translator), else ours.
std::string cubaseText(const char* en, const char* cn)
{
    if (CU_HOST_HAS_FN(H, cubaseTranslate)) {
        char b[256];
        int n = H->cubaseTranslate(en, b, sizeof b);
        if (n > 0 && strcmp(b, en) != 0) return b;
    }
    return T(en, cn);
}

#define LOGI(...) H->log(H, CU_LOG_INFO, __VA_ARGS__)
#define LOGW(...) H->log(H, CU_LOG_WARN, __VA_ARGS__)
#define LOGE(...) H->log(H, CU_LOG_ERROR, __VA_ARGS__)

// ---- colours (roles follow Settings > Appearance; read them at every paint) ------------------------------------
constexpr CuColor kMissing = 0xFFFF00FFu;
CuColor col(CuColorRole r) { return H->styleColor(r); }
CuColor colOr(CuColorRole r, CuColor fallback)
{
    CuColor c = H->styleColor(r);
    return c == kMissing ? fallback : c;
}
bool isLightTheme() { return ((col(CU_COL_TEXT) >> 8) & 255u) < ((col(CU_COL_BACKGROUND) >> 8) & 255u); }
CuColor fg() { return isLightTheme() ? CU_BLACK : CU_WHITE; }
CuColor buttonZone() { return colOr(CU_COL_BUTTON_ZONE, cuOverlay(col(CU_COL_BACKGROUND), fg(), .15f)); }
CuColor divider() { return colOr(CU_COL_DIVIDER, cuOverlay(col(CU_COL_BACKGROUND), fg(), .25f)); }
CuColor selection() { return colOr(CU_COL_SELECTION, cuOverlay(col(CU_COL_BACKGROUND), fg(), .30f)); }
// The terminal is a large sunken text field on the zone: FIELD behind TEXT.
CuColor termBg() { return col(CU_COL_FIELD); }
CuColor termFg() { return col(CU_COL_TEXT); }

std::string hexColor(CuColor c)
{
    char b[8];
    snprintf(b, sizeof b, "#%02X%02X%02X", (c >> 16) & 255u, (c >> 8) & 255u, c & 255u);
    return b;
}

bool inside(const CuRect& r, CuPoint p) { return p.x >= r.x && p.y >= r.y && p.x < r.x + r.w && p.y < r.y + r.h; }

// ---- state ------------------------------------------------------------------------------------------------------
// The mod registers two zone tabs, one for the Lower Zone and one for the Right Zone (the core puts a tab that allows
// several zones into one of them at a time, two tabs are shown at once). Each zone has its own tabs, its own page
// and its own pop-out window.
constexpr int kZones = 2;
const char* const kTabIds[kZones] = { "CubaysTerminalTab", "CubaysTerminalTabRight" };
const uint32_t kZoneBits[kZones] = { CU_ZONE_LOWER, CU_ZONE_RIGHT };
const char* const kZoneNames[kZones] = { "lower", "right" };

struct Zone;

// One project's tabs in one zone. A zone has one set per project window (per zone canvas); the view shows the set of the
// canvas it docks into (Zone::cur). What a restore needs (start command, folder, program name) is kept in `list`.
struct TabSet {
    CuCanvas canvas = nullptr;         // the zone canvas of its project window
    term::TabList list;
    float scroll = 0;                  // the strip's scroll (the tab group's offset)
    bool revealActive = false;         // scroll the active tab into view at the next layout
    int armed = 0;                     // tab whose close cross was clicked once (it asks before ending a running program)
    bool loaded = false;               // the stored set was read (or the default made): a zone emptied by the user stays empty
    bool dirty = false;                // a change is waiting to be written (no saved project yet, or Cubase was writing it)
    std::string dir;                   // the project folder this set was bound to (see inActiveProject); empty until bound
    std::string sid;                   // names this set in the data it writes (see storedOwner)
    int lastRc = 0;                    // the last write's result (a failure is logged once)
};

// What runs in one tab and what the page shows of it. What a restore needs (start command, folder, program name) is
// kept in Zone::list (a TabSpec), nowhere else.
struct Tab {
    int id = 0;
    TabSet* set = nullptr;             // the project's tab set it belongs to
    bool useSpec = false;              // restored from a stored set: starts with its own command and folder (not the settings')
    std::unique_ptr<term::Session> session;
    int gen = 0;                       // session generation: callbacks of an older session are dropped
    bool wantStart = true;             // no session yet: it starts with the grid the page measures once shown
    bool waitingRestart = false;       // program exited: Enter starts it again
    bool plainShell = false;           // the default shell (closing it asks nothing while it is idle)
    bool inPage = false;               // the page has an xterm for it
    std::wstring cmdShown;             // what the header names (program or the missing command)
    std::wstring cwd;
    std::string folderNote;            // custom start folder not usable: said in the tab's tooltip
    int cols = 0, rows = 0;            // the page's grid for this tab (the console's size while the page shows it)
    bool repaintPending = false;       // a reloaded page: the console gets a one-row nudge with its next size
    bool gridDeferred = false;         // the page measured while hidden: the console's size waits until it shows
};

enum class Part { None, Tab, Close, Plus, Prev, Next, Pop };
struct Hit {
    Part part = Part::None;
    int tab = 0;
    bool operator==(const Hit& o) const { return part == o.part && tab == o.tab; }
    bool operator!=(const Hit& o) const { return !(*this == o); }
};

// The strip's last laid-out geometry (from paint; the mouse handler uses it). Tab x / w are in the group's own
// coordinates (before the scroll); `view` is where the group shows.
struct StripBox {
    int id = 0;
    float x = 0, w = 0;
    std::string title;
};
struct Strip {
    std::vector<StripBox> tabs;
    float total = 0;
    bool overflow = false;             // the tabs do not fit even squeezed: the step arrows show and the strip scrolls
    CuRect view{}, plus{}, plusHit{}, prev{}, next{}, pop{}, info{};
};

struct CanvasState {
    Zone* zone = nullptr;
    bool window = false;               // the canvas of the pop-out window
    Hit hot, down;
    Strip strip;
};

struct Zone {
    explicit Zone(int i) : index(i) {}
    int index = 0;
    CuCanvasClass cls{};
    CuCanvasClass winCls{};            // the pop-out window's canvas (term::windowCanvasClass)
    CuChildViewDesc viewDesc{};
    std::set<CuCanvas> canvases;       // every canvas of this zone: the zone's own and the pop-out window's
    CuCanvas canvas = nullptr;         // zone canvas the view docks into (the last one shown)
    CuCanvas winCanvas = nullptr;      // canvas of the pop-out window
    CuChildView view = nullptr;
    CuFloatWindow win = nullptr;
    bool poppedOut = false;
    bool viewVisible = false;

    HWND hostHwnd = nullptr;           // the view's current host (canvas host, floating window host or park)
    bool parked = true;
    int wPx = 0, hPx = 0;

    ComPtr<ICoreWebView2Environment> env;
    ComPtr<ICoreWebView2Controller> ctrl;
    ComPtr<ICoreWebView2> wv;
    bool creating = false;
    int webGen = 0;                    // WebView2 generation: completions and reports of a closed one are dropped
    int rebuildFor = -1;               // the generation a browser rebuild is already posted for
    bool viewDead = false;             // WebView2 kept failing: closed until the mod is reloaded (the tab says so)
    bool jsReady = false;
    std::string themeKey;              // last theme sent to the page
    int fontSent = 0;
    // Page reloads after its render process died, WebView2 rebuilds after its browser process died: three in a row at
    // most; a page that stayed up 30 s starts the count again.
    term::RetryBudget reloads{ 3, 30000 }, rebuilds{ 3, 30000 };
    // WebView2 event registrations, each removed by its own token before the controller closes.
    EventRegistrationToken tokMessage{}, tokFocus{}, tokNavigation{}, tokNewWindow{}, tokFailed{};

    std::map<CuCanvas, std::unique_ptr<TabSet>> sets;   // one per project window's zone canvas
    TabSet none;                       // the set the view shows while no canvas exists
    TabSet* cur = &none;               // the set the view shows (the one of the canvas it docks into)
    std::map<int, std::unique_ptr<Tab>> rt;             // every tab of every set, by id (unique within the zone)
    int nextId = 0;
    int tick = 0;
};

struct Globals {
    std::wstring dataDir;
    bool triedFallbackFolder = false;
    int settingTok = 0, eventTok = 0;
    bool shuttingDown = false;
    bool faulted = false;              // a page message faulted: stopped until the mod is reloaded
} S;

std::unique_ptr<Zone> Z[kZones];

// Static destruction (Cubase ending without CubaysModExit, e.g. after a fault the core caught): no thread joins and
// no COM calls under the loader lock. The process end closes the job handles, and the jobs end the sessions' trees.
struct ExitGuard {
    ~ExitGuard()
    {
        for (auto& z : Z) {
            if (!z) continue;
            for (auto& [id, t] : z->rt) (void)t->session.release();
            (void)z->wv.Detach();
            (void)z->ctrl.Detach();
            (void)z->env.Detach();
        }
    }
} g_exitGuard;

// A call posted to the UI thread about one tab (a worker thread, or a WebView2 event).
struct Posted { int zone; int tab; int gen; };

CanvasState* stateOf(CuCanvas c) { return static_cast<CanvasState*>(H->canvasData(c)); }

// The tab set a canvas draws and acts on: its project window's (a zone canvas), or what the view shows (the pop-out window's).
TabSet* setOf(Zone& z, CuCanvas c)
{
    CanvasState* cs = stateOf(c);
    if (!cs || cs->window) return z.cur;
    auto it = z.sets.find(c);
    return it == z.sets.end() ? z.cur : it->second.get();
}

void saveSet(Zone& z, TabSet& s);
void loadSet(Zone& z, TabSet& s);

Tab* tabOf(Zone& z, int id)
{
    auto it = z.rt.find(id);
    return it == z.rt.end() ? nullptr : it->second.get();
}

Tab* activeTab(Zone& z) { return tabOf(z, z.cur->list.active()); }

// What the controller shows: docked in a shown canvas or in the shown floating window, with a tab to show.
bool pageShown(const Zone& z) { return !z.parked && z.viewVisible && z.wPx > 0 && z.hPx > 0 && !z.cur->list.empty(); }

void invalidateZone(Zone& z)
{
    for (CuCanvas c : z.canvases) H->canvasInvalidate(c);
}

void invalidateAll()
{
    for (auto& z : Z)
        if (z) invalidateZone(*z);
}

void sendJson(Zone& z, const std::string& json)
{
    if (!z.wv || !z.jsReady) return;
    std::wstring w = term::widen(json);
    z.wv->PostWebMessageAsString(w.c_str());
}

std::string tabJson(const char* type, int tab, const std::string& more = {})
{
    return std::string("{\"type\":\"") + type + "\",\"t\":" + std::to_string(tab) + more + "}";
}

// ---- settings ---------------------------------------------------------------------------------------------------
std::string settingText(const char* key)
{
    char b[2048];
    int n = H->settingGet(H, key, b, sizeof b);
    return n >= 0 ? std::string(b) : std::string();
}

int fontSize()
{
    if (CU_HOST_HAS_FN(H, settingGetInt)) return std::clamp<int>(H->settingGetInt(H, "fontSize", term::kDefaultFontSize),
                                                                 term::kMinFontSize, term::kMaxFontSize);
    return term::fontSizeOf(settingText("fontSize"));
}

void pushFont(Zone& z)
{
    int f = fontSize();
    if (f == z.fontSent || !z.jsReady) return;
    z.fontSent = f;
    sendJson(z, "{\"type\":\"font\",\"size\":" + std::to_string(f) + "}");
}

void pushTheme(Zone& z)
{
    std::string key = hexColor(termBg()) + hexColor(termFg()) + hexColor(selection());
    if (key == z.themeKey || !z.jsReady) return;
    z.themeKey = key;
    sendJson(z, "{\"type\":\"theme\",\"bg\":\"" + hexColor(termBg()) + "\",\"fg\":\"" + hexColor(termFg()) +
                "\",\"selection\":\"" + hexColor(selection()) + "\"}");
    ComPtr<ICoreWebView2Controller2> c2;
    if (z.ctrl && SUCCEEDED(z.ctrl.As(&c2))) {
        CuColor b = termBg();
        c2->put_DefaultBackgroundColor({ 255, (BYTE)((b >> 16) & 255), (BYTE)((b >> 8) & 255), (BYTE)(b & 255) });
    }
}


// ---- environment of a session ------------------------------------------------------------------------------------
std::wstring regString(HKEY root, const wchar_t* sub, const wchar_t* name)
{
    HKEY k = nullptr;
    if (RegOpenKeyExW(root, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) return {};
    DWORD type = 0, bytes = 0;
    std::wstring v;
    if (RegQueryValueExW(k, name, nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        v.resize(bytes / sizeof(wchar_t) + 1);
        if (RegQueryValueExW(k, name, nullptr, &type, (BYTE*)v.data(), &bytes) == ERROR_SUCCESS) {
            v.resize(wcsnlen(v.c_str(), v.size()));
            if (type == REG_EXPAND_SZ) {
                DWORD need = ExpandEnvironmentStringsW(v.c_str(), nullptr, 0);
                std::wstring e(need, L'\0');
                if (need && ExpandEnvironmentStringsW(v.c_str(), e.data(), need)) {
                    e.resize(wcsnlen(e.c_str(), e.size()));
                    v = e;
                }
            }
        } else {
            v.clear();
        }
    }
    RegCloseKey(k);
    return v;
}

std::wstring envVar(const wchar_t* name)
{
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n) return {};
    std::wstring v(n, L'\0');
    v.resize(GetEnvironmentVariableW(name, v.data(), n));
    return v;
}

bool isFile(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool isDir(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// Cubase may have been started before a program was installed: PATH is read fresh from the registry.
std::wstring freshPath()
{
    std::wstring machine = regString(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", L"Path");
    std::wstring user = regString(HKEY_CURRENT_USER, L"Environment", L"Path");
    std::vector<std::wstring> extra;
    std::wstring profile = envVar(L"USERPROFILE");
    if (!profile.empty()) extra.push_back(profile + L"\\.local\\bin");
    return term::mergePath(machine, user, envVar(L"PATH"), extra);
}

std::vector<std::wstring> inheritedEnvironment()
{
    std::vector<std::wstring> v;
    LPWCH raw = GetEnvironmentStringsW();
    if (!raw) return v;
    for (const wchar_t* p = raw; *p; p += wcslen(p) + 1) v.emplace_back(p);
    FreeEnvironmentStringsW(raw);
    return v;
}

// Where a session starts: the Start folder setting (the project's folder, or the custom one when it exists), see
// term::chooseStartFolder. `note` says when the custom folder could not be used.
term::StartFolder startFolder()
{
    std::wstring project;
    if (CU_HOST_HAS_FN(H, projectDir)) {
        char b[2048];
        int n = H->projectDir(b, sizeof b);
        if (n > 0 && n < (int)sizeof b) project = term::widen(b);
    }
    return term::chooseStartFolder(term::folderModeOf(settingText("startFolder")),
                                   term::customFolderOf(settingText("customFolder")), project, envVar(L"USERPROFILE"),
                                   isDir);
}

std::wstring systemExe(const wchar_t* rel)
{
    wchar_t sys[MAX_PATH]{};
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    return n ? std::wstring(sys) + L"\\" + rel : std::wstring(rel);
}

DWORD windowsBuild()
{
    using RtlGetVersionFn = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    auto fn = (RtlGetVersionFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    RTL_OSVERSIONINFOW v{ sizeof v };
    return (fn && fn(&v) == 0) ? v.dwBuildNumber : 0;
}

// ---- session ----------------------------------------------------------------------------------------------------
void setBodyBounds(Zone& z);

// What a tab starts: the Start command and Start folder settings as they are now.
struct StartPlan {
    std::wstring command;                         // the Start command as typed (trimmed); "" = the default shell
    std::wstring line;                            // CreateProcess command line
    std::wstring shown;                           // the program's name on the strip and the toolbar
    bool plainShell = false;                      // the default shell
    std::wstring missing;                         // a program that was not found: a PowerShell starts and says so
    term::StartFolder folder;
    std::wstring pathVar;
};

StartPlan planStart(const term::TabSpec* spec = nullptr)
{
    StartPlan p;
    p.folder = startFolder();
    p.command = term::startCommandText(settingText("startCommand"));
    if (spec) {                                   // a tab restored from a stored set: its own command and folder
        p.folder = term::chooseRestoredFolder(spec->folder, p.folder, isDir);
        p.command = spec->command;
    }
    p.pathVar = freshPath();
    std::vector<std::wstring> pathDirs = term::splitPath(p.pathVar);
    std::wstring comspec = envVar(L"ComSpec");
    if (comspec.empty()) comspec = systemExe(L"cmd.exe");
    if (p.command.empty()) {                      // the default: the system shell
        term::Shell sh = term::defaultShell(pathDirs, envVar(L"PATHEXT"),
                                            systemExe(L"WindowsPowerShell\\v1.0\\powershell.exe"), isFile);
        p.line = term::commandLine(sh.path, sh.args, comspec);
        p.shown = sh.shown;
        p.plainShell = true;
    } else {
        term::Command cmd = term::parseCommand(p.command);
        std::wstring found = term::findProgram(cmd.program, pathDirs, envVar(L"PATHEXT"), p.folder.path, isFile);
        if (!found.empty()) {
            p.line = term::commandLine(found, cmd.args, comspec);
            p.shown = cmd.program;
        } else {
            p.line = term::fallbackCommandLine(systemExe(L"WindowsPowerShell\\v1.0\\powershell.exe"), cmd.program);
            p.shown = L"PowerShell";
            p.missing = cmd.program;
        }
    }
    return p;
}

void flushOutput(Zone& z, Tab& t)
{
    if (!t.session || !z.jsReady || !t.inPage) return;   // kept in the session until the page can take it
    std::string out = t.session->takeOutput();
    if (!out.empty()) sendJson(z, tabJson("output", t.id, ",\"b64\":\"" + term::base64(out.data(), out.size()) + "\""));
}

void onSessionOutput(int zi, int ti, int gen)
{
    if (!Z[zi]) return;
    Tab* t = tabOf(*Z[zi], ti);
    if (t && gen == t->gen) flushOutput(*Z[zi], *t);
}

void onSessionExit(int zi, int ti, int gen)
{
    if (!Z[zi]) return;
    Zone& z = *Z[zi];
    Tab* t = tabOf(z, ti);
    if (!t || gen != t->gen || !t->session) return;
    DWORD code = t->session->exitCode();
    DWORD pid = t->session->pid();
    t->session->stop();
    flushOutput(z, *t);                           // after stop: the console's last frame is read while it closes
    LOGI("session ended (%s zone, tab %d): pid %lu exited with code %lu", kZoneNames[zi], ti, (unsigned long)pid,
         (unsigned long)code);
    t->waitingRestart = true;
    char b[64];
    snprintf(b, sizeof b, "%lu", (unsigned long)code);
    std::string text = term::narrow(t->cmdShown) + " " + T("exited with code ", "已退出，退出码 ") + b + T(". ", "。") +
                       T("Press Enter to start it again.", "按 Enter 重新启动。");
    sendJson(z, tabJson("notice", t->id, ",\"text\":\"" + term::jsonEscape(text) + "\""));
    invalidateZone(z);
}

void startSession(Zone& z, Tab& t)
{
    if (S.shuttingDown || S.faulted || !z.jsReady || !t.inPage || (t.session && t.session->running())) return;
    t.wantStart = false;
    t.waitingRestart = false;
    t.folderNote.clear();
    StartPlan p = planStart(t.useSpec && t.set ? t.set->list.find(t.id) : nullptr);
    t.cwd = p.folder.path;
    t.cmdShown = p.shown;
    t.plainShell = p.plainShell;
    if (t.set) {
        if (term::TabSpec* spec = t.set->list.find(t.id)) {   // what a restore needs
            bool same = spec->command == p.command && spec->shown == p.shown &&
                        (spec->folder == p.folder.path || p.folder.note == term::FolderNote::SavedMissing);
            spec->command = p.command;
            spec->shown = p.shown;
            if (p.folder.note != term::FolderNote::SavedMissing) spec->folder = p.folder.path;   // a vanished folder is kept: the next restore tries it again
            if (!same) saveSet(z, *t.set);
        }
    }
    if (!p.missing.empty())
        LOGW("start command '%s' not found (PATH read fresh from the registry + %%USERPROFILE%%\\.local\\bin): "
             "starting PowerShell with a hint", term::narrow(p.missing).c_str());

    t.session = std::make_unique<term::Session>();
    Posted at{ z.index, t.id, ++t.gen };
    term::Session::Callbacks cb;
    // Worker threads: hop to Cubase's UI thread (dropped if the mod unloads first).
    cb.onOutput = [at] {
        H->postToUi(H, [](void* p) { auto* g = static_cast<Posted*>(p); onSessionOutput(g->zone, g->tab, g->gen); delete g; },
                    new Posted(at));
    };
    cb.onExit = [at] {
        H->postToUi(H, [](void* p) { auto* g = static_cast<Posted*>(p); onSessionExit(g->zone, g->tab, g->gen); delete g; },
                    new Posted(at));
    };
    std::string err;
    int cols = t.cols > 0 ? t.cols : 80, rows = t.rows > 0 ? t.rows : 24;
    if (!t.session->start(p.line, t.cwd, term::sessionEnvironment(inheritedEnvironment(), p.pathVar), cols, rows, cb, err)) {
        LOGE("session could not start (%s zone, tab %d): %s (command line: %s)", kZoneNames[z.index], t.id, err.c_str(),
             term::narrow(p.line).c_str());
        t.session.reset();
        t.waitingRestart = true;
        std::string text = std::string(T("Could not start: ", "无法启动：")) + err + T(". ", "。") +
                           T("Press Enter to try again.", "按 Enter 重试。");
        sendJson(z, tabJson("notice", t.id, ",\"text\":\"" + term::jsonEscape(text) + "\""));
    } else {
        LOGI("session started (%s zone, tab %d): pid %lu, %dx%d, in '%s': %s", kZoneNames[z.index], t.id,
             (unsigned long)t.session->pid(), cols, rows, term::narrow(t.cwd).c_str(), term::narrow(p.line).c_str());
        if (p.folder.note == term::FolderNote::SavedMissing) {
            LOGW("saved folder of the tab is gone: started in '%s'", term::narrow(t.cwd).c_str());
            t.folderNote = T("Saved folder not found", "找不到保存的文件夹");
        }
        if (p.folder.note == term::FolderNote::CustomUnusable) {
            std::wstring custom = term::customFolderOf(settingText("customFolder"));
            LOGW("custom start folder '%s' is not usable (empty, not absolute or not an existing folder): started in '%s'",
                 term::narrow(custom).c_str(), term::narrow(t.cwd).c_str());
            t.folderNote = custom.empty() ? T("Custom start folder not set", "未填写自定义起始文件夹")
                                          : T("Custom start folder not found", "找不到自定义起始文件夹");
        }
    }
    invalidateZone(z);
}

void stopSession(Zone& z, Tab& t, const char* why)
{
    if (!t.session) return;
    LOGI("session stopped (%s; %s zone, tab %d): pid %lu", why, kZoneNames[z.index], t.id, (unsigned long)t.session->pid());
    ++t.gen;
    t.session->stop();
    t.session.reset();
}

// ---- tabs ---------------------------------------------------------------------------------------------------------
void pageAdd(Zone& z, Tab& t)
{
    if (!z.jsReady) return;
    sendJson(z, tabJson("add", t.id));
    t.inPage = true;
}

// The page shows the active tab. With the size of the shown view, the page measures it and answers with its grid
// (shown:1); hidden (0 x 0) it only switches, and the grid comes when the view shows (onViewVisible).
void pageSelect(Zone& z)
{
    if (!z.jsReady || z.cur->list.empty()) return;
    bool shown = pageShown(z);
    sendJson(z, tabJson("select", z.cur->list.active(),
                        ",\"w\":" + std::to_string(shown ? z.wPx : 0) + ",\"h\":" + std::to_string(shown ? z.hPx : 0)));
}

// A new tab at the end of `s`, active. The program starts once the page has measured its grid while shown (only the shown
// set's active tab is shown). `st`: a tab restored from a stored set (its own command, folder and program name).
int makeTab(Zone& z, TabSet& s, const term::StoredTab* st)
{
    std::wstring shown = st ? st->shown : std::wstring();
    bool plain = st ? st->command.empty() : false;
    if (!st) {
        StartPlan p = planStart();
        shown = p.shown;
        plain = p.plainShell;
        int id = s.list.add(shown, ++z.nextId);
        if (term::TabSpec* spec = s.list.find(id)) {
            spec->command = p.command;
            spec->folder = p.folder.path;
        }
        auto t = std::make_unique<Tab>();
        t->id = id;
        t->set = &s;
        t->cmdShown = shown;
        t->plainShell = plain;
        z.rt[id] = std::move(t);
    } else {
        int id = s.list.add(shown, ++z.nextId);
        if (term::TabSpec* spec = s.list.find(id)) {
            spec->command = st->command;
            spec->folder = st->folder;
        }
        auto t = std::make_unique<Tab>();
        t->id = id;
        t->set = &s;
        t->useSpec = true;
        t->cmdShown = shown;
        t->plainShell = plain;
        z.rt[id] = std::move(t);
    }
    int id = s.list.active();
    Tab& ref = *z.rt[id];
    s.revealActive = true;
    LOGI("tab %d opened (%s zone, %d tab%s%s)", id, kZoneNames[z.index], s.list.size(), s.list.size() == 1 ? "" : "s",
         st ? ", restored" : "");
    pageAdd(z, ref);
    if (&s == z.cur) {
        pageSelect(z);
        setBodyBounds(z);                         // a zone without tabs had its view hidden
    }
    invalidateZone(z);
    return id;
}

int newTab(Zone& z, TabSet& s)
{
    s.loaded = true;
    int id = makeTab(z, s, nullptr);
    saveSet(z, s);
    return id;
}

void selectTab(Zone& z, TabSet& s, int id)
{
    if (id == s.list.active() || !s.list.select(id)) return;
    s.revealActive = true;
    if (&s == z.cur) pageSelect(z);
    invalidateZone(z);
    saveSet(z, s);
}

// Ends the tab's program (the whole tree) and takes the tab away. The tab to its right (else to its left) is shown.
// `save` false: the project is closing, its stored set stays as it was.
void closeTab(Zone& z, TabSet& s, int id, const char* why, bool save = true)
{
    Tab* t = tabOf(z, id);
    if (!t) return;
    stopSession(z, *t, why);
    if (t->inPage) sendJson(z, tabJson("close", id));
    z.rt.erase(id);
    if (s.armed == id) s.armed = 0;
    int now = s.list.close(id);
    LOGI("tab %d closed (%s zone, %s; %d left)", id, kZoneNames[z.index], why, s.list.size());
    if (now) {
        s.revealActive = true;
        if (&s == z.cur) pageSelect(z);
    }
    if (&s == z.cur) setBodyBounds(z);            // the last tab closed: the view is hidden, the zone says so
    invalidateZone(z);
    if (save) saveSet(z, s);
}

// ---- per-project tabs (Cubays 0.9.0 project data, the local place) ---------------------------------------------------
// Each project window has its own tab set per zone. The set is stored under the key "tabs.<zone>" of the project it
// belongs to, written at every change (so a crash or Cubase ending loses nothing), and read when the project becomes the
// active one. The data API answers for the active project only: a set of another project waits (`dirty`) until it is.
bool dataApi()
{
    return CU_HOST_HAS_FN(H, projectDataGet) && CU_HOST_HAS_FN(H, projectDataSet);
}

std::string activeDir()
{
    char b[2048];
    if (!CU_HOST_HAS_FN(H, projectDir)) return {};
    int n = H->projectDir(b, sizeof b);
    return (n > 0 && n < (int)sizeof b) ? std::string(b, (size_t)n) : std::string();
}

int totalSets()
{
    int n = 0;
    for (auto& z : Z)
        if (z) n += (int)z->sets.size();
    return n;
}

// Whether another project window's set of this zone holds the folder (a project window has one set per zone).
bool otherOwns(const Zone& z, const std::string& dir, const TabSet* self)
{
    for (auto& [c, set] : z.sets)
        if (set.get() != self && set->dir == dir) return true;
    return false;
}

std::string g_activeDir;               // the active project's folder as the last project event or bind saw it (a Save As moves the bound sets with it)

std::string newSid()
{
    static unsigned n = 0;
    char b[40];
    snprintf(b, sizeof b, "%llx-%lx-%x", (unsigned long long)GetTickCount64(), (unsigned long)GetCurrentProcessId(), ++n);
    return b;
}

std::string setKey(const Zone& z) { return std::string("tabs.") + kZoneNames[z.index]; }

// What the active project's stored tabs say about this set: 1 they carry its sid, 0 they carry another set's (they are another
// project's tabs), -1 nothing usable is stored (nothing, damaged, or written without a sid).
int storedOwner(const Zone& z, const TabSet& s, term::StoredSet* out = nullptr)
{
    std::string key = setKey(z), buf(2048, '\0');
    int n = H->projectDataGet(H, CU_PROJECT_LOCAL, key.c_str(), buf.data(), (int)buf.size());
    if (n >= (int)buf.size()) {
        buf.assign((size_t)n + 1, '\0');
        n = H->projectDataGet(H, CU_PROJECT_LOCAL, key.c_str(), buf.data(), (int)buf.size());
    }
    term::StoredSet st;
    if (n < 0 || !term::parseStoredSet(buf.substr(0, (size_t)n), st)) return -1;
    if (out) *out = st;
    if (st.sid.empty()) return -1;
    return st.sid == s.sid ? 1 : 0;
}

bool otherHasSid(const std::string& sid, const TabSet* self)
{
    for (auto& z : Z) {
        if (!z) continue;
        for (auto& [c, set] : z->sets)
            if (set.get() != self && set->sid == sid) return true;
    }
    return false;
}

// 1 when the set belongs to the active project (0: another project's). With two projects open the core's canvasInActiveProject can
// name the wrong window (it guesses when Cubase's active window was no project window at the change), so a set is also bound to
// the project folder it first saw as the active one and is the active project's only while that folder is. A set takes a folder
// when no other set owns it and the core does not say it is another project's window. A bound set takes a new folder (Save As, a
// moved project) unless the tabs stored there are another set's. saveSet checks the same stored sid before every write, so a
// wrong answer here cannot put one project's tabs over another's.
int inActiveProject(Zone& z, TabSet& s)
{
    if (!s.canvas) return 0;
    int r = CU_HOST_HAS_FN(H, canvasInActiveProject) ? H->canvasInActiveProject(s.canvas) : 1;
    if (r < 0) r = 1;
    std::string cur = activeDir();
    g_activeDir = cur;
    if (cur.empty()) return totalSets() < 2 ? 1 : r;
    if (s.dir == cur) return 1;
    if (otherOwns(z, cur, &s)) return 0;
    if (r == 0) return 0;
    if (!s.dir.empty() && storedOwner(z, s) == 0) return 0;
    s.dir = cur;
    return 1;
}

void saveSet(Zone& z, TabSet& s)
{
    if (!dataApi() || !s.loaded || S.faulted) return;
    if (inActiveProject(z, s) != 1) {             // another project's: written when it is the active one
        s.dirty = true;
        return;
    }
    if (storedOwner(z, s) == 0) {                 // the active project holds another set's tabs: not written over
        s.dirty = true;
        if (s.lastRc != -100) LOGW("%s zone: the active project's stored tabs are another project's: not overwritten", kZoneNames[z.index]);
        s.lastRc = -100;
        return;
    }
    term::StoredSet st;
    st.sid = s.sid;
    for (auto& spec : s.list.tabs()) st.tabs.push_back({ spec.command, spec.folder, spec.shown });
    int ai = s.list.indexOf(s.list.active());
    st.active = ai < 0 ? 0 : ai;
    int rc = H->projectDataSet(H, CU_PROJECT_LOCAL, setKey(z).c_str(), term::writeStoredSet(st).c_str());
    if (rc == CU_PD_OK) {
        if (s.dirty || s.lastRc != 0) LOGI("%s zone: the tabs are stored for the project again", kZoneNames[z.index]);
        s.dirty = false;
        s.lastRc = 0;
        return;
    }
    s.dirty = true;                               // no saved project yet, or Cubase is writing the project: try again later
    if (rc != s.lastRc) {
        if (rc == CU_PD_NO_PROJECT) LOGI("%s zone: the project is not saved yet: its tabs are stored once it is", kZoneNames[z.index]);
        else if (rc != CU_PD_BUSY) LOGW("%s zone: the tabs could not be stored (result %d)", kZoneNames[z.index], rc);
        s.lastRc = rc;
    }
}

void flushDirty(Zone& z)
{
    for (auto& [c, set] : z.sets)
        if (set->dirty) saveSet(z, *set);
}

// Reads the stored set of the project this canvas belongs to and makes its tabs, or the zone's first terminal when nothing
// is stored (or the project is not saved yet). Waits while the canvas is not of the active project: the data API reads the
// active project's, so loadSet runs again when the project changes.
void loadSet(Zone& z, TabSet& s)
{
    if (s.loaded || S.shuttingDown || S.faulted) return;
    if (!dataApi()) {
        s.loaded = true;
        makeTab(z, s, nullptr);
        return;
    }
    if (inActiveProject(z, s) != 1) return;
    s.loaded = true;
    std::string buf(2048, '\0');
    std::string key = setKey(z);
    int n = H->projectDataGet(H, CU_PROJECT_LOCAL, key.c_str(), buf.data(), (int)buf.size());
    if (n >= (int)buf.size()) {
        buf.assign((size_t)n + 1, '\0');
        n = H->projectDataGet(H, CU_PROJECT_LOCAL, key.c_str(), buf.data(), (int)buf.size());
    }
    if (n >= 0) {
        buf.resize((size_t)n);
        term::StoredSet st;
        if (term::parseStoredSet(buf, st)) {
            if (!st.sid.empty() && !otherHasSid(st.sid, &s)) s.sid = st.sid;   // a copied project's tabs carry a sid a live set has: keep ours
            for (auto& t : st.tabs) makeTab(z, s, &t);
            if (!st.tabs.empty()) {
                const term::TabSpec& pick = s.list.tabs()[(size_t)st.active];
                s.list.select(pick.id);
                if (&s == z.cur) pageSelect(z);
            }
            LOGI("%s zone: %d stored tab%s restored (a program starts when its tab is shown)", kZoneNames[z.index],
                 (int)st.tabs.size(), st.tabs.size() == 1 ? "" : "s");
            return;
        }
        LOGW("%s zone: the stored tabs are damaged: starting with one new terminal (the next change replaces them)",
             kZoneNames[z.index]);
        makeTab(z, s, nullptr);
        s.dirty = true;
        return;
    }
    if (n != CU_PD_NOT_FOUND && n != CU_PD_NO_PROJECT)
        LOGW("%s zone: the stored tabs could not be read (result %d)", kZoneNames[z.index], n);
    makeTab(z, s, nullptr);                       // nothing stored (or no saved project): the zone's first terminal
}

// ---- clipboard (copy and right-click paste ask the native side; Ctrl+V is the browser's own paste) ----------------
// The clipboard is opened for one of our windows: opened for no window, EmptyClipboard leaves no owner and
// SetClipboardData fails. Another program may hold it for a moment: a few tries.
bool openClipboard(HWND owner)
{
    for (int i = 0; i < 5; ++i) {
        if (OpenClipboard(owner)) return true;
        Sleep(10);
    }
    LOGW("clipboard is busy (another program holds it)");
    return false;
}

void setClipboard(HWND owner, const std::string& utf8)
{
    std::wstring w = term::widen(utf8);
    if (!owner || !openClipboard(owner)) return;
    EmptyClipboard();
    if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t))) {
        if (void* p = GlobalLock(g)) {
            memcpy(p, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(g);
            if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
        } else {
            GlobalFree(g);
        }
    }
    CloseClipboard();
}

std::string getClipboard(HWND owner)
{
    std::string out;
    if (!openClipboard(owner)) return out;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
            out = term::narrow(term::clipboardText(w, GlobalSize(h)));   // another program's data: no NUL promised
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

// ---- WebView2 ---------------------------------------------------------------------------------------------------
void focusTerminal(Zone& z)
{
    if (!z.ctrl || z.parked || z.cur->list.empty()) return;
    z.ctrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    sendJson(z, tabJson("focus", z.cur->list.active()));
}

// The page only takes focus on load when focus is already ours: in our host (clicked while the page loaded) or in
// the active floating window. At a Cubase start with the zone restored, or after a renderer reload, Cubase keeps it.
bool focusIsOurs(Zone& z)
{
    if (!z.hostHwnd || z.parked) return false;
    HWND f = GetFocus();
    if (f && (f == z.hostHwnd || IsChild(z.hostHwnd, f))) return true;
    return z.poppedOut && GetActiveWindow() == GetAncestor(z.hostHwnd, GA_ROOT);
}

void applyHost(Zone& z)
{
    if (!z.ctrl || !z.hostHwnd) return;
    HWND cur = nullptr;
    z.ctrl->get_ParentWindow(&cur);
    if (cur != z.hostHwnd) {
        HRESULT hr = z.ctrl->put_ParentWindow(z.hostHwnd);
        if (FAILED(hr)) LOGW("WebView2 put_ParentWindow failed (0x%08lx)", (unsigned long)hr);
    }
    RECT r{ 0, 0, std::max(0, z.wPx), std::max(0, z.hPx) };
    if (!z.parked && z.wPx > 0 && z.hPx > 0) z.ctrl->put_Bounds(r);
    z.ctrl->put_IsVisible(pageShown(z));
    z.ctrl->NotifyParentWindowPositionChanged();
}

// A tab's console takes the page's grid only while the page shows that tab: hidden, xterm measures nothing real (its
// default 80x24 or the fit minimum), and the program would reflow to it. Once shown, the page measures again
// (onViewVisible, pageSelect) and the console gets that size, with the repaint nudge a reloaded page waits for.
void applyGrid(Zone& z, Tab& t)
{
    if (!t.session) return;
    if (!pageShown(z) || z.cur->list.active() != t.id) {
        t.gridDeferred = true;
        return;
    }
    // The new page starts blank: a one-row size change makes the console and the program repaint.
    bool nudge = t.repaintPending && t.session->running() && t.rows > 2;
    if (t.gridDeferred) LOGI("terminal shown (%s zone, tab %d): console %dx%d%s", kZoneNames[z.index], t.id, t.cols, t.rows,
                             nudge ? ", repainted" : "");
    t.gridDeferred = t.repaintPending = false;
    if (nudge) t.session->resize(t.cols, t.rows - 1);
    t.session->resize(t.cols, t.rows);
}

void onPageMessage(Zone& z, const std::string& json)
{
    std::string type;
    if (!term::jsonString(json, "type", type)) return;
    long long tabId = 0;
    term::jsonInt(json, "t", tabId);
    Tab* t = tabOf(z, (int)tabId);
    if (type == "input" || type == "binary") {
        std::string data;
        if (!t || !term::jsonString(json, "data", data)) return;
        if (type == "binary") {                   // one byte per character (xterm mouse reports)
            std::wstring w = term::widen(data);
            data.clear();
            for (wchar_t c : w) data.push_back((char)(c & 0xFF));
        }
        if (t->session && t->session->running()) {
            t->session->write(std::move(data));
        } else if (t->waitingRestart && data.find('\r') != std::string::npos) {
            sendJson(z, tabJson("notice", t->id, ",\"text\":\"\""));
            startSession(z, *t);
        }
    } else if (type == "ready") {
        z.jsReady = true;
        z.themeKey.clear();
        z.fontSent = 0;
        z.reloads.up(GetTickCount64());
        z.rebuilds.up(GetTickCount64());
        LOGI("page ready (%s zone, %d tab%s)%s", kZoneNames[z.index], (int)z.rt.size(), z.rt.size() == 1 ? "" : "s",
             pageShown(z) ? "" : " (hidden: a program starts when the terminal shows)");
        sendJson(z, "{\"type\":\"pty\",\"build\":" + std::to_string(windowsBuild()) + "}");
        pushTheme(z);
        pushFont(z);
        for (auto& [sid, set] : z.sets)            // the page starts with no tabs: every project's, then the shown one
            for (auto& spec : set->list.tabs()) {
                Tab* o = tabOf(z, spec.id);
                if (!o) continue;
                pageAdd(z, *o);
                if (o->session) {                  // a reloaded page: the console may have another size now
                    o->repaintPending = true;
                    o->gridDeferred = true;
                }
            }
        pageSelect(z);
        for (auto& [id, o] : z.rt) flushOutput(z, *o);
        if ((z.viewVisible || z.poppedOut) && focusIsOurs(z)) focusTerminal(z);
    } else if (type == "resize") {
        if (!t) return;
        long long c = 0, r = 0, shown = 0;
        term::jsonInt(json, "cols", c);
        term::jsonInt(json, "rows", r);
        term::jsonInt(json, "shown", shown);
        if (c > 0 && r > 0) { t->cols = (int)c; t->rows = (int)r; }
        // The reply to "shown" / "select" (shown:1) carries a grid measured on a shown page: with no session yet, it
        // starts the program.
        if (shown && !t->session && t->wantStart && pageShown(z) && z.cur->list.active() == t->id) startSession(z, *t);
        else applyGrid(z, *t);
    } else if (type == "copy") {
        std::string text;
        if (term::jsonString(json, "text", text)) setClipboard(z.hostHwnd, text);
    } else if (type == "pasteRequest") {
        std::string text = getClipboard(z.hostHwnd);
        if (!text.empty() && t) sendJson(z, tabJson("paste", t->id, ",\"text\":\"" + term::jsonEscape(text) + "\""));
    } else if (type == "error") {
        std::string msg;
        term::jsonString(json, "msg", msg);
        LOGW("page (%s zone): %s", kZoneNames[z.index], msg.c_str());
    }
}

bool isOurPage(const std::wstring& uri) { return uri.rfind(std::wstring(L"https://") + kVirtualHost + L"/", 0) == 0; }

// ---- fault guard of the page messages -----------------------------------------------------------------------------
// Windows modules (their file lies under the Windows directory) and the MSVC runtime: code the mod calls through, never
// the one to blame. The mod's own loader notification keeps the table current (a module unloaded leaves it, one loaded
// later joins it), the modules already loaded are classified once; the filter only looks them up.
term::ImageTable g_sysImages;
wchar_t g_winDir[MAX_PATH]{};                    // "C:\Windows\"
size_t g_winDirLen = 0;
PVOID g_dllCookie = nullptr;

struct LdrText { USHORT length, maxLength; PWSTR buffer; };
struct LdrDllData { ULONG flags; const LdrText* fullName; const LdrText* baseName; PVOID base; ULONG size; };

// Under the loader's lock: no allocation, no loader call.
VOID CALLBACK onDllNotification(ULONG reason, const LdrDllData* d, PVOID)
{
    if (!d) return;
    if (reason == 1 && d->fullName && term::systemImagePath(d->fullName->buffer, d->fullName->length / 2, g_winDir, g_winDirLen))
        g_sysImages.add(d->base);                                                 // loaded
    else if (reason == 2)
        g_sysImages.remove(d->base);                                              // unloaded
}

// Once per module copy, after it is pinned (pinModule): the callback's code then stays mapped even if the core unloads
// the mod without CubaysModExit. Not pinned, only the modules loaded now are listed (later ones count as foreign).
void watchSystemImages(bool pinned)
{
    static bool done = false;
    if (done) return;
    done = true;
    UINT n = GetSystemWindowsDirectoryW(g_winDir, MAX_PATH - 1);
    if (!n || n >= MAX_PATH - 1) { LOGW("fault guard: no Windows directory; every module counts as foreign"); return; }
    if (g_winDir[n - 1] != L'\\') g_winDir[n++] = L'\\';
    g_winDir[n] = 0;
    g_winDirLen = n;
    using RegisterFn = LONG(NTAPI*)(ULONG, decltype(&onDllNotification), PVOID, PVOID*);
    if (pinned)
        if (auto reg = (RegisterFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"))
            if (reg(0, &onDllNotification, nullptr, &g_dllCookie) != 0) g_dllCookie = nullptr;
    // After the notification is in place, so a module loaded meanwhile is listed either way. Each one is held while it
    // is classified: unloaded before, it is skipped; unloaded after, the notification drops it.
    std::vector<HMODULE> mods(512);
    DWORD bytes = 0;
    while (K32EnumProcessModules(GetCurrentProcess(), mods.data(), (DWORD)(mods.size() * sizeof(HMODULE)), &bytes) &&
           bytes > mods.size() * sizeof(HMODULE))
        mods.resize(bytes / sizeof(HMODULE) + 64);
    mods.resize(std::min<size_t>(mods.size(), bytes / sizeof(HMODULE)));
    for (HMODULE m : mods) {
        HMODULE held = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(m), &held)) continue;
        wchar_t p[MAX_PATH];
        DWORD len = GetModuleFileNameW(held, p, MAX_PATH);
        if (held == m && len && len < MAX_PATH && term::systemImagePath(p, len, g_winDir, g_winDirLen)) g_sysImages.add(m);
        FreeLibrary(held);
    }
    LOGI("fault guard: %d Windows / MSVC runtime modules of %zu listed%s", g_sysImages.count(), mods.size(),
         g_dllCookie ? ", kept current by a loader notification" : " (no loader notification: modules loaded later count as foreign)");
}

void stopWatchingSystemImages()
{
    using UnregisterFn = LONG(NTAPI*)(PVOID);
    if (!g_dllCookie) return;
    if (auto unreg = (UnregisterFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrUnregisterDllNotification"))
        unreg(g_dllCookie);
    g_dllCookie = nullptr;
}

HMODULE imageOf(DWORD64 pc)
{
    PVOID base = nullptr;
    RtlPcToFileHeader(reinterpret_cast<PVOID>(pc), &base);
    return (HMODULE)base;
}

// The first frame from the fault outward that is not Windows or the MSVC runtime decides (as the core's guard): the mod's own image is the mod's fault; the core (a host API), WebView2, Cubase, code outside every image
// or a walk that ends first are not, and go on as if there were no guard.
__declspec(noinline) bool ownFrames(const CONTEXT* at)
{
    HMODULE self = reinterpret_cast<HMODULE>(&__ImageBase);
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    CONTEXT ctx = *at;
    for (int i = 0; i < 64 && ctx.Rip && ctx.Rsp >= low && ctx.Rsp + 8 <= high; ++i) {
        HMODULE b = imageOf(ctx.Rip);
        if (b == self) return true;
        if (!b || !g_sysImages.contains(b)) return false;
        DWORD64 sp = ctx.Rsp, imageBase = 0;
        PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
        if (!fe) { ctx.Rip = *reinterpret_cast<DWORD64*>(ctx.Rsp); ctx.Rsp += 8; continue; }
        PVOID handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fe, &ctx, &handlerData, &establisher, nullptr);
        if (ctx.Rsp <= sp) break;
    }
    return false;
}

// The fault taken last (for the log line); guardBack: after a stack overflow, _resetstkoflw put the guard page back.
struct { DWORD code; void* address; HMODULE image; bool guardBack; } g_pageFault;

// Stack the walk may need: its CONTEXT copy, the unwinder's frames, and a nested fault's own dispatch should it fault.
// With less left, an overflow inside the walk would be swallowed by its handler with no guard page put back, and the
// fault would go on to Cubase's crash handling on a stack without one.
constexpr size_t kWalkStack = 64 * 1024;

// A stack overflow, or a fault with less stack left than the walk needs, is judged by the fault address alone (the
// walk's frame is not even entered): the mod's own image or not.
LONG pageFaultFilter(EXCEPTION_POINTERS* ep)
{
    const EXCEPTION_RECORD* r = ep->ExceptionRecord;
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    bool own = false;
    if (r->ExceptionCode == EXCEPTION_STACK_OVERFLOW || !ep->ContextRecord ||
        !term::stackLeft(reinterpret_cast<uintptr_t>(&low), low, kWalkStack))
        own = imageOf((DWORD64)r->ExceptionAddress) == reinterpret_cast<HMODULE>(&__ImageBase);
    else
        __try { own = ownFrames(ep->ContextRecord); } __except (EXCEPTION_EXECUTE_HANDLER) { own = false; }
    if (!own) return EXCEPTION_CONTINUE_SEARCH;
    g_pageFault.code = ep->ExceptionRecord->ExceptionCode;
    g_pageFault.address = ep->ExceptionRecord->ExceptionAddress;
    g_pageFault.image = imageOf((DWORD64)g_pageFault.address);   // the MSVC runtime or Windows for a bad call the mod made
    g_pageFault.guardBack = true;
    return EXCEPTION_EXECUTE_HANDLER;
}

// Page messages arrive in WebView2's callback, outside the core's fault guard (as do the WebView2 completion handlers
// and the session's worker threads). A fault in the mod's own code while handling one stops the terminal instead of
// Cubase: every session is abandoned (its tree ended, nothing waited for: the fault may have left a session lock held)
// and the pages closed; the mod stays loaded with empty tabs until it is reloaded.
int pageMessageGuarded(Zone* z, const std::string* json)
{
    __try {
        onPageMessage(*z, *json);
        return 1;
    } __except (pageFaultFilter(GetExceptionInformation())) {
        // The guard page back, or the next overflow ends Cubase (onPageFault logs a failure).
        if (g_pageFault.code == EXCEPTION_STACK_OVERFLOW) g_pageFault.guardBack = _resetstkoflw() != 0;
        return 0;
    }
}

void shutdown(const char* why);

void onPageFault()
{
    S.faulted = true;                              // no more messages, no new session
    std::string pids;
    for (auto& z : Z) {
        if (!z) continue;
        for (auto& [id, t] : z->rt) {
            if (!t->session) continue;
            pids += (pids.empty() ? "" : ", ") + std::to_string((unsigned long)t->session->pid());
            ++t->gen;
            t->session.release()->abandon();       // never freed: a held lock or a worker thread may still use it
        }
    }
    wchar_t path[MAX_PATH]{};
    if (g_pageFault.image) GetModuleFileNameW(g_pageFault.image, path, MAX_PATH);
    const wchar_t* name = wcsrchr(path, L'\\');
    LOGE("fault 0x%08lx at %s+0x%llx while handling a page message: the terminal stops, session pid %s ended "
         "(reload the mod to start it again)", (unsigned long)g_pageFault.code, term::narrow(name ? name + 1 : path).c_str(),
         (unsigned long long)((DWORD64)g_pageFault.address - (DWORD64)g_pageFault.image), pids.empty() ? "-" : pids.c_str());
    if (!g_pageFault.guardBack)
        LOGE("the stack's guard page could not be put back after the overflow (_resetstkoflw failed): another stack "
             "overflow on this thread ends Cubase");
    H->postToUi(H, [](void*) { shutdown("fault in a page message"); invalidateAll(); }, nullptr);
}

std::wstring localAppData()
{
    std::wstring d = envVar(L"LOCALAPPDATA");
    return d.empty() ? std::wstring() : d + L"\\Cubays";
}

// Folders "webview2-<pid>" left by a Cubase that had to use its own one (a second Cubase at the same time):
// removed once their process is gone.
void removeStaleDataFolders()
{
    std::error_code ec;
    std::filesystem::path base(localAppData());
    if (base.empty() || !std::filesystem::is_directory(base, ec)) return;
    for (auto& e : std::filesystem::directory_iterator(base, ec)) {
        std::wstring n = e.path().filename().wstring();
        if (n.rfind(L"webview2-", 0) != 0 || !e.is_directory(ec)) continue;
        DWORD pid = (DWORD)wcstoul(n.c_str() + 9, nullptr, 10);
        if (!pid || pid == GetCurrentProcessId()) continue;
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
        bool alive = p && WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
        if (p) CloseHandle(p);
        if (!alive) std::filesystem::remove_all(e.path(), ec);
    }
}

// WebView2 calls into this DLL later (completion handlers, events) and may release its handler objects after the
// controller is closed, while a hot reload frees the DLL right after CubaysModExit. Pinned before the first WebView2
// call, this copy (the core loads a fresh shadow copy per reload) stays mapped until Cubase exits, so a late call
// never lands in freed code. Cost: one stale copy in memory per reload.
bool pinModule()
{
    static bool pinned = false;
    if (pinned) return true;
    HMODULE m = nullptr;
    pinned = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(&pinModule), &m) != 0;
    if (pinned) {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(m, path, MAX_PATH);
        LOGI("module pinned for WebView2's callbacks: %s", term::narrow(path).c_str());
    } else {
        LOGW("module could not be pinned (%lu): a hot reload while WebView2 is starting may crash", GetLastError());
    }
    return pinned;
}

void createWebView(Zone& z);
void closeWebView(Zone& z);

// The page is gone (closed, or its process ended): the next one starts with no tabs and is told them at its "ready".
void pageLost(Zone& z)
{
    z.jsReady = false;
    for (auto& [id, t] : z.rt) t->inPage = false;
}

void webViewFailed(Zone& z, HRESULT hr, const char* step)
{
    z.creating = false;
    z.env.Reset();
    // A second Cubase holds the shared data folder (seen as ERROR_BUSY; with other options, such as the developer
    // DevTools port, the error may be another one): any failure but a missing runtime retries once in a folder of
    // our own.
    if (!S.triedFallbackFolder && hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
        S.triedFallbackFolder = true;
        S.dataDir = localAppData() + L"\\webview2-" + std::to_wstring(GetCurrentProcessId());
        LOGW("WebView2 %s failed (%s zone, 0x%08lx; the shared folder may be held by another Cubase): retrying with %s", step, kZoneNames[z.index],
             (unsigned long)hr, term::narrow(S.dataDir).c_str());
        createWebView(z);
        return;
    }
    LOGE("WebView2 %s failed (%s zone, 0x%08lx): the terminal cannot show. Is the WebView2 Runtime installed?", step,
         kZoneNames[z.index], (unsigned long)hr);
    invalidateAll();
}

void dock(Zone& z, const char* why);

// WebView2 kept failing: the view is closed and the tab says so (canvasPaint) instead of staying blank. The session
// runs on, hidden, until the mod is reloaded or Cubase quits.
void giveUpView(Zone& z, const char* what)
{
    if (z.viewDead || S.shuttingDown) return;
    z.viewDead = true;
    LOGE("%s (%s zone): the terminal view stays closed until the mod is reloaded (the programs keep running, hidden)", what,
         kZoneNames[z.index]);
    closeWebView(z);
    dock(z, "terminal view closed");
    setBodyBounds(z);
    invalidateZone(z);
}

// From WebView2's event: the controller is not closed inside its own callback.
struct PostedGiveUp { int zone; const char* what; };
void postGiveUp(Zone& z, const char* what)
{
    H->postToUi(H, [](void* p) {
        auto* g = static_cast<PostedGiveUp*>(p);
        if (Z[g->zone]) giveUpView(*Z[g->zone], g->what);
        delete g;
    }, new PostedGiveUp{ z.index, what });
}

void setupWebView(Zone& z)
{
    ComPtr<ICoreWebView2Settings> st;
    if (SUCCEEDED(z.wv->get_Settings(&st))) {
        st->put_IsScriptEnabled(TRUE);
        st->put_IsWebMessageEnabled(TRUE);
        st->put_AreDefaultContextMenusEnabled(FALSE);
        st->put_AreDefaultScriptDialogsEnabled(FALSE);
        st->put_IsStatusBarEnabled(FALSE);
        st->put_IsZoomControlEnabled(FALSE);
        st->put_AreDevToolsEnabled(FALSE);
        ComPtr<ICoreWebView2Settings3> s3;
        if (SUCCEEDED(st.As(&s3))) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);   // F5, Ctrl+R, Ctrl+F, F12 ...
        ComPtr<ICoreWebView2Settings4> s4;
        if (SUCCEEDED(st.As(&s4))) { s4->put_IsGeneralAutofillEnabled(FALSE); s4->put_IsPasswordAutosaveEnabled(FALSE); }
        ComPtr<ICoreWebView2Settings5> s5;
        if (SUCCEEDED(st.As(&s5))) s5->put_IsPinchZoomEnabled(FALSE);
        ComPtr<ICoreWebView2Settings6> s6;
        if (SUCCEEDED(st.As(&s6))) s6->put_IsSwipeNavigationEnabled(FALSE);
    }
    z.wv->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
        [&z](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT {
            if (S.shuttingDown || S.faulted) return S_OK;
            LPWSTR src = nullptr;                 // only the mod's own page talks to the native side
            bool ours = SUCCEEDED(a->get_Source(&src)) && src && isOurPage(src);
            if (src) CoTaskMemFree(src);
            LPWSTR raw = nullptr;
            if (ours && SUCCEEDED(a->TryGetWebMessageAsString(&raw)) && raw) {
                std::string s = term::narrow(raw);
                CoTaskMemFree(raw);
                if (!pageMessageGuarded(&z, &s)) onPageFault();
            }
            return S_OK;
        }).Get(), &z.tokMessage);
    // Tab stays in the terminal instead of moving focus back to Cubase.
    z.ctrl->add_MoveFocusRequested(Callback<ICoreWebView2MoveFocusRequestedEventHandler>(
        [](ICoreWebView2Controller*, ICoreWebView2MoveFocusRequestedEventArgs* a) -> HRESULT {
            a->put_Handled(TRUE);
            return S_OK;
        }).Get(), &z.tokFocus);
    // The page never leaves the mod's own files and opens no windows.
    z.wv->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
        [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) -> HRESULT {
            LPWSTR uri = nullptr;
            if (SUCCEEDED(a->get_Uri(&uri)) && uri) {
                std::wstring u = uri;
                CoTaskMemFree(uri);
                if (!isOurPage(u)) a->put_Cancel(TRUE);
            }
            return S_OK;
        }).Get(), &z.tokNavigation);
    z.wv->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
        [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {
            a->put_Handled(TRUE);
            return S_OK;
        }).Get(), &z.tokNewWindow);
    z.wv->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
        [&z](ICoreWebView2* sender, ICoreWebView2ProcessFailedEventArgs* a) -> HRESULT {
            COREWEBVIEW2_PROCESS_FAILED_KIND k{};
            a->get_ProcessFailedKind(&k);
            LOGW("WebView2 process failed (%s zone, kind %d)", kZoneNames[z.index], (int)k);
            if (S.shuttingDown || z.viewDead || !z.wv || sender != z.wv.Get()) return S_OK;   // a closed view's report
            if (k == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
                pageLost(z);
                if (!z.reloads.take(GetTickCount64())) {
                    postGiveUp(z, "the terminal page's render process ended again");
                    return S_OK;
                }
                LOGW("the terminal page's render process ended (%s zone): reloading the page (%d of %d)", kZoneNames[z.index],
                     z.reloads.used(), z.reloads.cap());
                z.wv->Reload();                   // the sessions keep running; the page reconnects to them
            } else if (k == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                // The browser is gone and this controller with it: a new one, outside this callback. The sessions
                // keep running; the new page takes their output from here on. One rebuild per view: a second report
                // for the same one is dropped (a second creation would leak the first controller).
                pageLost(z);
                if (z.rebuildFor == z.webGen) return S_OK;
                if (!z.rebuilds.take(GetTickCount64())) {
                    postGiveUp(z, "WebView2's browser process ended again");
                    return S_OK;
                }
                z.rebuildFor = z.webGen;
                H->postToUi(H, [](void* p) {
                    auto* g = static_cast<Posted*>(p);
                    int zi = g->zone, gen = g->gen;
                    delete g;
                    if (!Z[zi]) return;
                    Zone& z = *Z[zi];
                    if (S.shuttingDown || z.viewDead || gen != z.webGen) return;
                    LOGW("WebView2 browser process ended: rebuilding the terminal view (%s zone, %d of %d)", kZoneNames[zi],
                         z.rebuilds.used(), z.rebuilds.cap());
                    closeWebView(z);
                    createWebView(z);
                }, new Posted{ z.index, 0, z.webGen });
            }
            return S_OK;
        }).Get(), &z.tokFailed);

    ComPtr<ICoreWebView2_3> wv3;
    std::wstring ui = std::wstring(H->modDir) + L"\\ui";
    if (SUCCEEDED(z.wv.As(&wv3)))
        wv3->SetVirtualHostNameToFolderMapping(kVirtualHost, ui.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
    CuColor b = termBg();
    ComPtr<ICoreWebView2Controller2> c2;
    if (SUCCEEDED(z.ctrl.As(&c2)))
        c2->put_DefaultBackgroundColor({ 255, (BYTE)((b >> 16) & 255), (BYTE)((b >> 8) & 255), (BYTE)(b & 255) });
    z.wv->Navigate((std::wstring(L"https://") + kVirtualHost + L"/index.html?zone=" + term::widen(kZoneNames[z.index])).c_str());
}

void createWebView(Zone& z)
{
    if (z.ctrl || z.creating || S.shuttingDown || S.faulted || z.viewDead || !z.hostHwnd) return;
    watchSystemImages(pinModule());              // before the first page message the guard may judge
    if (S.dataDir.empty()) {
        removeStaleDataFolders();
        S.dataDir = localAppData() + L"\\webview2";
    }
    z.creating = true;
    int gen = z.webGen;
    auto opts = Make<CoreWebView2EnvironmentOptions>();
    // Development only: CUBAYS_TERMINAL_DEBUG_PORT=<port> in Cubase's environment opens the page's DevTools
    // protocol on localhost (tests drive and read the terminal through it).
    std::wstring port = envVar(L"CUBAYS_TERMINAL_DEBUG_PORT");
    if (!port.empty() && port.size() <= 5 && port.find_first_not_of(L"0123456789") == std::wstring::npos) {
        opts->put_AdditionalBrowserArguments((L"--remote-debugging-port=" + port).c_str());
        LOGW("DevTools protocol open on localhost:%s (CUBAYS_TERMINAL_DEBUG_PORT)", term::narrow(port).c_str());
    }
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, S.dataDir.c_str(), opts.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [&z, gen](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
                if (gen != z.webGen) return S_OK;   // closed since (closeWebView): a later creation may be under way
                if (S.shuttingDown) { z.creating = false; return S_OK; }
                if (FAILED(hr) || !env) { webViewFailed(z, hr, "environment"); return S_OK; }
                z.env = env;
                HWND parent = z.hostHwnd;
                HRESULT h2 = env->CreateCoreWebView2Controller(parent,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [&z, gen](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
                            if (gen != z.webGen || S.shuttingDown) {
                                if (gen == z.webGen) z.creating = false;
                                if (c) c->Close();          // never kept: z.ctrl may be a later one's
                                return S_OK;
                            }
                            if (FAILED(hr) || !c) { webViewFailed(z, hr, "controller"); return S_OK; }
                            z.creating = false;
                            z.ctrl = c;
                            z.ctrl->get_CoreWebView2(&z.wv);
                            LPWSTR ver = nullptr;
                            if (z.env && SUCCEEDED(z.env->get_BrowserVersionString(&ver)) && ver) {
                                LOGI("WebView2 %s ready (%s zone, data folder %s)", term::narrow(ver).c_str(), kZoneNames[z.index],
                                     term::narrow(S.dataDir).c_str());
                                CoTaskMemFree(ver);
                            }
                            setupWebView(z);
                            applyHost(z);
                            return S_OK;
                        }).Get());
                if (FAILED(h2)) webViewFailed(z, h2, "controller");
                return S_OK;
            }).Get());
    if (FAILED(hr)) webViewFailed(z, hr, "environment");
}

void closeWebView(Zone& z)
{
    if (z.wv) {
        z.wv->remove_WebMessageReceived(z.tokMessage);
        z.wv->remove_NavigationStarting(z.tokNavigation);
        z.wv->remove_NewWindowRequested(z.tokNewWindow);
        z.wv->remove_ProcessFailed(z.tokFailed);
    }
    if (z.ctrl) {
        z.ctrl->remove_MoveFocusRequested(z.tokFocus);
        z.ctrl->Close();
    }
    z.tokMessage = z.tokFocus = z.tokNavigation = z.tokNewWindow = z.tokFailed = {};
    ++z.webGen;                                   // a creation still under way, or a report still posted, is dropped
    z.wv.Reset();
    z.ctrl.Reset();
    z.env.Reset();
    pageLost(z);
    z.creating = false;
}

// ---- child view and floating window -------------------------------------------------------------------------------
void onHostChanged(void* user, CuChildView, void* hwnd, int parked, int wPx, int hPx, float)
{
    Zone& z = *static_cast<Zone*>(user);
    z.hostHwnd = (HWND)hwnd;
    z.parked = parked != 0;
    z.wPx = wPx;
    z.hPx = hPx;
    if (!z.ctrl) createWebView(z);
    else applyHost(z);
}

// Shown: the page measures again once the view's size has reached it and sends its grid (shown:1). A program not
// started yet (the page loaded while hidden) starts with that grid, not with what the page measured hidden.
void onViewVisible(void* user, CuChildView, int visible)
{
    Zone& z = *static_cast<Zone*>(user);
    z.viewVisible = visible != 0;
    applyHost(z);
    if (!pageShown(z) || !z.jsReady) return;
    sendJson(z, "{\"type\":\"shown\",\"w\":" + std::to_string(z.wPx) + ",\"h\":" + std::to_string(z.hPx) + "}");
    if (z.poppedOut && focusIsOurs(z)) focusTerminal(z);   // the window is back from the taskbar: its terminal had the focus
}

void onFocusRequested(void* user, CuChildView) { focusTerminal(*static_cast<Zone*>(user)); }

// The view fills the canvas below the toolbar (the zone's canvas, or the pop-out window's); with no tab to show (or a
// view that stopped working) it has no height: the core hides its host and the canvas says why.
void setBodyBounds(Zone& z)
{
    if (!z.view) return;
    CuCanvas c = z.poppedOut ? z.winCanvas : z.canvas;
    if (!c) {
        if (z.poppedOut) H->childViewSetBounds(z.view, { 0, 0, 0, 0 });   // no window canvas: fills the window
        return;
    }
    CuRect b = H->canvasBounds(c);
    bool none = z.viewDead || z.cur->list.empty();
    H->childViewSetBounds(z.view, { 0, kBodyTop, b.w, none ? 0.f : std::max(0.f, b.h - kBodyTop) });
}

// The view shows another project's tabs (the user went to its window, or its strip was used).
void switchTo(Zone& z, TabSet& s)
{
    if (z.cur == &s) return;
    z.cur = &s;
    LOGI("%s zone shows the tabs of another project (%d tab%s)", kZoneNames[z.index], s.list.size(), s.list.size() == 1 ? "" : "s");
    pageSelect(z);
    setBodyBounds(z);
    invalidateZone(z);
}

void dock(Zone& z, const char* why)
{
    if (!z.poppedOut) return;
    z.poppedOut = false;
    LOGI("terminal docked (%s zone, %s)", kZoneNames[z.index], why);
    if (!z.canvas) z.canvas = z.cur->canvas;        // the last shown one closed: the project whose tabs are shown
    if (z.view) H->childViewAttachCanvas(z.view, z.canvas);   // NULL canvas parks it until a canvas shows
    if (z.canvas) {
        if (TabSet* ts = setOf(z, z.canvas)) switchTo(z, *ts);   // it docks into the canvas it was last used in
    }
    setBodyBounds(z);
    if (z.win) H->floatWindowShow(z.win, 0);
    invalidateZone(z);
}

int onFloatClose(void* user, CuFloatWindow)
{
    dock(*static_cast<Zone*>(user), "window closed");
    return 1;                                     // keep the window for the next pop-out
}

void onFloatActivated(void* user, CuFloatWindow, int active)
{
    Zone& z = *static_cast<Zone*>(user);
    if (active && z.poppedOut) focusTerminal(z);
}

// Focus landed on the window's canvas (a right click on the strip, the window back from the taskbar): it goes on into
// the terminal, so that nothing typed there, Alt+key included, reaches Cubase.
void onWindowCanvasFocus(void* user, CuCanvas, int focused)
{
    if (!focused) return;
    Zone& z = *static_cast<Zone*>(user);
    H->postToUi(H, [](void* p) {                  // outside the focus message
        auto* g = static_cast<Posted*>(p);
        if (Z[g->zone] && !S.shuttingDown) {
            Zone& z = *Z[g->zone];
            if (z.poppedOut && focusIsOurs(z)) focusTerminal(z);
        }
        delete g;
    }, new Posted{ z.index, 0, 0 });
}

// Whether the core made the window with its own taskbar button (an older core ignores the flag: the owned window).
bool hasTaskbarButton(const Zone& z)
{
    HWND h = z.win ? (HWND)H->floatWindowHwnd(z.win) : nullptr;
    return h && (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_APPWINDOW);
}

void onFloatDestroyed(void* user, CuFloatWindow)
{
    Zone& z = *static_cast<Zone*>(user);
    z.win = nullptr;
    if (z.poppedOut) dock(z, "window destroyed");
}

void popOut(Zone& z)
{
    if (z.poppedOut || !z.view || z.viewDead) return;
    if (!z.win) {
        std::string title = std::string("Terminal - ") + (z.index == 1 ? T("Right Zone", "右侧区域") : T("Lower Zone", "下部区域"));
        CuFloatWindowDesc d{};
        d.structSize = sizeof d;
        d.title = title.c_str();
        d.w = 760;
        d.h = 440;
        d.minW = 320;
        d.minH = 160;
        d.onClose = onFloatClose;
        d.onActivated = onFloatActivated;
        d.onDestroyed = onFloatDestroyed;
        d.user = &z;
        d.flags = CU_FLOATWIN_TASKBAR;            // findable when minimised, and there for all projects
        d.canvas = &z.winCls;                     // the window's own canvas: the tab strip and the dock button
        d.rectKey = kZoneNames[z.index];
        z.win = H->floatWindowCreate(H, z.canvas, &d);
        if (!z.win) { LOGE("floating window could not be created (%s zone)", kZoneNames[z.index]); return; }
    }
    z.poppedOut = true;
    LOGI("terminal popped out (%s zone)", kZoneNames[z.index]);
    // The window canvas covers the whole client area, so the view goes into it (a sibling of the canvas would sit under it).
    if (z.winCanvas) H->childViewAttachCanvas(z.view, z.winCanvas);
    else H->childViewAttachFloat(z.view, z.win);
    H->floatWindowShow(z.win, 1);
    setBodyBounds(z);
    invalidateZone(z);
}

// ---- canvas -------------------------------------------------------------------------------------------------------
// The toolbar row (y 0-24): the tabs as one button group like the Cubays strip above (reference 2.10: 25 high, BUTTON_ZONE,
// the selected one SELECTION), each with its close cross, a "+" button after them, the active tab's program and folder
// in the room left, and the pop-out button at the right. The same canvas class paints the Lower Zone, the Right Zone
// and the pop-out window.
constexpr float kGap = 5;            // between toolbar items (reference 2.1)
constexpr float kTabPad = 8;         // text inset of a tab
constexpr float kCloseW = 17, kCloseH = 19, kCloseInset = 4;   // a tab's close cell: small control (19), 4 from the tab's end
constexpr float kRad = 3;
constexpr float kPlusW = 25, kPlusH = 18;   // Cubase's add button (the track list's "+"): a 25 wide cell, 18 high, centred in the row
constexpr float kStepW = 25;                // the overflow step arrows: a two-cell group of 25 x 25, as in the Cubays strip
constexpr float kPlusGlyph = 12;            // plusIcon em 12: ink core 13 px at 125 %, the add button's
constexpr float kCrossGlyph = 9.5f;


CuColor ink(CuColor surface, float a) { return cuOverlay(surface, fg(), a); }

// One cell of a Cubase button group (the Cubays strip's groupCell): cells abut and share one 1 px divider; only the
// group's outer corners round. r starts at the cell's left edge column and, for the last cell, ends with the group's
// right outline. A cell also draws its right edge (the next cell's left column), so the cell drawn last (the selected
// tab) owns both of its edges.
void groupCell(CuCanvas c, CuRect r, bool first, bool last, CuColor fill, CuColor edge)
{
    constexpr float e = 8;                                   // past the clip: inner corners stay square
    float right = r.x + r.w + (last ? 0 : 1);
    float sx = first ? r.x : r.x - e, sr = last ? right : right + e;
    H->pushClip(c, { r.x, r.y, right - r.x, r.h });
    H->drawFillRect(c, { sx, r.y, sr - sx, r.h }, fill, kRad);
    H->drawStrokeRect(c, { sx, r.y, sr - sx, r.h }, edge, kRad, 1);
    if (!first) H->drawLine(c, { r.x + 0.5f, r.y }, { r.x + 0.5f, r.y + r.h }, edge, 1);
    if (!last) H->drawLine(c, { right - 0.5f, r.y }, { right - 0.5f, r.y + r.h }, edge, 1);
    H->popClip(c);
}

// `s` cut to `maxW` with an ellipsis (measured, so Latin and CJK both fit).
std::string fitText(CuCanvas c, const std::string& s, float maxW)
{
    if (H->measureText(c, s.c_str(), CU_FONT_LABEL) <= maxW) return s;
    std::wstring w = term::widen(s);
    while (!w.empty()) {
        w.pop_back();
        std::string t = term::narrow(w) + "\xE2\x80\xA6";
        if (H->measureText(c, t.c_str(), CU_FONT_LABEL) <= maxW) return t;
    }
    return "\xE2\x80\xA6";
}

CuRect popButton(CuCanvas c)
{
    CuRect b = H->canvasBounds(c);
    return { std::max(0.f, b.w - kBarH), 0, kBarH, kBarH };
}

CuRect closeCell(const StripBox& t, float ox) { return { ox + t.x + t.w - kCloseInset - kCloseW, (kBarH - kCloseH) / 2, kCloseW, kCloseH }; }

// The strip's geometry for this canvas: also brings the active tab into view when a select asked for it. Tabs squeeze
// (down to kTabSqueezeW, the widest first) before anything scrolls; when they still do not fit, a [<|>] step group
// follows the "+" (as the Cubays strip's overflow) and the group scrolls: the arrows, the wheel, a selected tab.
Strip layoutStrip(Zone& z, CuCanvas c)
{
    Strip s;
    s.pop = popButton(c);
    float textMax = term::kTabMaxW - 2 * kTabPad - kCloseW;
    std::vector<std::string> full;
    std::vector<float> natural;
    TabSet& ts = *setOf(z, c);
    for (auto& spec : ts.list.tabs()) {
        StripBox t;
        t.id = spec.id;
        full.push_back(term::narrow(ts.list.titleOf(spec.id)));
        t.title = fitText(c, full.back(), textMax);
        natural.push_back(std::ceil(term::tabWidth(H->measureText(c, t.title.c_str(), CU_FONT_LABEL), kTabPad, kCloseW)));
        s.tabs.push_back(std::move(t));
    }
    float room = std::max(0.f, s.pop.x - kGap - kPlusW - kGap);   // tabs, then "+", then a gap before the pop-out button
    std::vector<float> w = natural;
    if (!term::shrinkTabs(w, room, term::kTabSqueezeW)) {
        s.overflow = true;
        room = std::max(0.f, room - kGap - 2 * kStepW);
        w = natural;
        term::shrinkTabs(w, room, term::kTabSqueezeW);
    }
    float x = 0;
    for (size_t i = 0; i < s.tabs.size(); ++i) {
        StripBox& t = s.tabs[i];
        t.x = x;
        t.w = w[i];
        if (w[i] < natural[i]) t.title = fitText(c, full[i], std::max(0.f, w[i] - kTabPad - kCloseW - kCloseInset - 2));
        x += t.w;
    }
    s.total = s.tabs.empty() ? 0 : x + 1;                    // + the group's right outline
    float vw = std::min(s.total, room);
    s.view = { 0, 0, vw, kBarH };
    float px = vw > 0 ? vw + kGap : 0.f;
    s.plus = { px, (kBarH - kPlusH) / 2, kPlusW, kPlusH };
    s.plusHit = { px, 0, kPlusW, kBarH };
    float ix = px + kPlusW;
    if (s.overflow) {
        s.prev = { ix + kGap, 0, kStepW, kBarH };
        s.next = { s.prev.x + kStepW, 0, kStepW, kBarH };
        ix = s.next.x + kStepW;
    }
    ix += 8;
    s.info = { ix, 0, std::max(0.f, s.pop.x - 8 - ix), kBarH };
    if (ts.revealActive) {
        ts.revealActive = false;
        for (auto& t : s.tabs)
            if (t.id == ts.list.active()) ts.scroll = term::scrollToShow(ts.scroll, t.x, t.w, vw, s.total);
    }
    ts.scroll = term::clampScroll(ts.scroll, s.total, vw);
    return s;
}

Hit hitTest(TabSet& ts, const Strip& s, CuPoint p)
{
    Hit h;
    if (inside(s.pop, p)) return { Part::Pop, 0 };
    if (inside(s.plusHit, p)) return { Part::Plus, 0 };
    if (s.overflow && inside(s.prev, p)) return { Part::Prev, 0 };
    if (s.overflow && inside(s.next, p)) return { Part::Next, 0 };
    if (!inside(s.view, p)) return h;
    float ox = s.view.x - ts.scroll;
    for (auto& t : s.tabs) {
        if (p.x < ox + t.x || p.x >= ox + t.x + t.w) continue;
        return { inside(closeCell(t, ox), p) ? Part::Close : Part::Tab, t.id };
    }
    return h;
}

std::string tabTip(Zone& z, int id)
{
    Tab* t = tabOf(z, id);
    if (!t) return {};
    std::string tip = term::narrow(t->cmdShown);
    if (!t->cwd.empty()) tip += "  \xC2\xB7  " + term::narrow(t->cwd);
    if (!t->folderNote.empty()) tip += "  \xC2\xB7  " + t->folderNote;
    if (t->waitingRestart && (!t->session || !t->session->running())) tip += "  \xC2\xB7  " + std::string(T("exited", "已退出"));   // as drawTab
    return tip;
}

std::string popTip(const Zone& z)
{
    if (!z.poppedOut) return cubaseText("Open in Separate Window", "在单独窗口中打开");
    if (z.index == 1) return T("Open in Right Zone", "在右侧区域中打开");
    return cubaseText("Open in Lower Zone", "在下部区域中打开");
}

void onCanvasVisible(void* user, CuCanvas c, int visible)
{
    Zone& z = *static_cast<Zone*>(user);
    if (!visible || !z.view) return;
    CanvasState* cs = stateOf(c);
    if (cs && !cs->window && c != z.canvas) {
        z.canvas = c;
        if (!z.poppedOut) H->childViewAttachCanvas(z.view, c);
    }
    if (cs && !cs->window && !z.poppedOut) {      // the view shows this project window's tabs (a popped-out one keeps its window's)
        TabSet* ts = setOf(z, c);
        loadSet(z, *ts);
        switchTo(z, *ts);
    }
    setBodyBounds(z);
}

void canvasCreated(void* user, CuCanvas c)
{
    Zone& z = *static_cast<Zone*>(user);
    bool window = CU_HOST_HAS_FN(H, canvasFloatWindow) && H->canvasFloatWindow(c) != nullptr;
    z.canvases.insert(c);
    auto* cs = new CanvasState();
    cs->zone = &z;
    cs->window = window;
    H->canvasSetData(c, cs);
    if (CU_HOST_HAS_FN(H, canvasSetVisibilityCallback)) H->canvasSetVisibilityCallback(c, onCanvasVisible, &z);
    if (window) {
        z.winCanvas = c;
        return;
    }
    auto set = std::make_unique<TabSet>();
    set->canvas = c;
    set->sid = newSid();
    TabSet* sp = set.get();
    z.sets[c] = std::move(set);
    if (!z.view) {
        z.canvas = c;
        z.cur = sp;
        z.view = H->childViewCreate(H, c, &z.viewDesc);
        if (!z.view) LOGE("child view could not be created (%s zone)", kZoneNames[z.index]);
    } else if (!z.poppedOut && !z.canvas) {
        z.canvas = c;
        z.cur = sp;
        H->childViewAttachCanvas(z.view, c);
    }
    LOGI("%s zone: project window %d of this zone (canvas created)", kZoneNames[z.index], (int)z.sets.size());
    if (!S.shuttingDown && !S.faulted) loadSet(z, *sp);   // the stored tabs, or the zone's first terminal; it starts once shown
}

// About once a second: what could not be written (no saved project yet, Cubase writing the project) is tried again.
void canvasTimer(void* user, CuCanvas)
{
    Zone& z = *static_cast<Zone*>(user);
    if (++z.tick < 60) return;
    z.tick = 0;
    flushDirty(z);
}

void canvasResized(void* user, CuCanvas c, float, float)
{
    Zone& z = *static_cast<Zone*>(user);
    if (c == z.canvas || c == z.winCanvas) setBodyBounds(z);
}

void canvasDestroyed(void* user, CuCanvas c)
{
    Zone& z = *static_cast<Zone*>(user);
    delete stateOf(c);
    H->canvasSetData(c, nullptr);
    z.canvases.erase(c);
    if (c == z.winCanvas) z.winCanvas = nullptr;
    if (c == z.canvas) z.canvas = nullptr;        // the core parked the view before this
    auto it = z.sets.find(c);
    if (it == z.sets.end()) return;
    // The project window closed: its sessions end. Its stored set was written when it last changed, so it comes back.
    std::unique_ptr<TabSet> dying = std::move(it->second);
    z.sets.erase(it);
    bool wasCur = z.cur == dying.get();
    if (wasCur) z.cur = z.sets.empty() ? &z.none : z.sets.begin()->second.get();
    std::vector<int> ids;
    for (auto& spec : dying->list.tabs()) ids.push_back(spec.id);
    for (int id : ids) closeTab(z, *dying, id, "project closed", false);
    LOGI("%s zone: a project window closed (%d left)", kZoneNames[z.index], (int)z.sets.size());
    if (wasCur) {
        pageSelect(z);
        setBodyBounds(z);
        invalidateZone(z);
    }
    // The window with a taskbar button outlives the project: it docks, as the owned window does with its owner.
    if (!S.shuttingDown && term::dockAfterProjectClose(z.poppedOut, wasCur, hasTaskbarButton(z))) dock(z, "project closed");
}

void drawTab(CuCanvas c, Zone& z, const TabSet& ts, const StripBox& t, float x, bool first, bool last, bool sel, const CanvasState& cs)
{
    bool hot = cs.hot.tab == t.id && cs.hot.part != Part::None && cs.hot.part != Part::Plus && cs.hot.part != Part::Pop;
    bool pressed = cs.down.tab == t.id && cs.down.part == Part::Tab && cs.hot == cs.down;
    CuColor fill = sel ? col(CU_COL_SELECTION)
                 : pressed ? ink(col(CU_COL_BACKGROUND), .25f)            // pressed = surface + 25 %
                 : hot ? ink(buttonZone(), .05f) : buttonZone();
    groupCell(c, { x, 0, t.w + (last ? 1 : 0), kBarH }, first, last, fill, sel ? colOr(CU_COL_SELECTION_BORDER, divider()) : divider());
    Tab* rt = tabOf(z, t.id);
    bool exited = rt && (!rt->session || !rt->session->running()) && rt->waitingRestart;
    CuColor tc = ink(fill, exited ? .50f : .80f);
    H->drawText(c, { x + kTabPad, 0, std::max(0.f, t.w - kTabPad - kCloseW - kCloseInset - 2), kBarH }, t.title.c_str(),
                CU_FONT_LABEL, tc, CU_ALIGN_LEFT);

    // The close cross: a small cell that lights like Cubase's close buttons when pointed at; armed (a running program
    // asks for a second click) it turns warning-coloured.
    CuRect x0 = closeCell(t, x - t.x);   // x is the tab's own left edge
    bool xh = cs.hot.part == Part::Close && cs.hot.tab == t.id;
    bool armed = ts.armed == t.id;
    if (xh) {
        H->drawFillRect(c, x0, ink(fill, .15f), kRad);
        H->drawStrokeRect(c, x0, divider(), kRad, 1);
    }
    CuColor xc = armed ? colOr(CU_COL_WARNING, 0xFFF0963C) : xh ? fg() : ink(fill, .60f);
    H->drawIcon(c, x0, H->iconGlyph("crossIcon"), xc, kCrossGlyph);
}

void canvasPaint(void* user, CuCanvas c)
{
    Zone& z = *static_cast<Zone*>(user);
    auto* cs = stateOf(c);
    if (!cs) return;
    CuRect b = H->canvasBounds(c);
    if (c == z.canvas || z.poppedOut) pushTheme(z);   // Appearance changes repaint every canvas

    H->drawFillRect(c, { 0, 0, b.w, kBodyTop }, col(CU_COL_BACKGROUND), 0);
    cs->strip = layoutStrip(z, c);
    const Strip& s = cs->strip;
    TabSet& ts = *setOf(z, c);

    // Tabs: the other cells first, then the selected one, so its outline wins over the shared dividers.
    H->pushClip(c, s.view);
    float ox = s.view.x - ts.scroll;
    for (int pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < s.tabs.size(); ++i) {
            const StripBox& t = s.tabs[i];
            bool sel = t.id == ts.list.active();
            if (sel != (pass == 1)) continue;
            drawTab(c, z, ts, t, ox + t.x, t.x < 0.5f, t.x + t.w > s.total - 1.5f, sel, *cs);
        }
    H->popClip(c);

    // "+": a raised toolbar button after the tabs.
    bool plusHot = cs->hot.part == Part::Plus, plusDown = cs->down.part == Part::Plus && plusHot;
    CuColor pf = plusDown ? ink(buttonZone(), .25f) : plusHot ? ink(buttonZone(), .05f) : buttonZone();
    groupCell(c, s.plus, true, true, pf, divider());
    H->drawIcon(c, s.plus, H->iconGlyph("plusIcon"), colOr(CU_COL_GLYPH, ink(pf, .80f)), kPlusGlyph);

    // Overflow: the [<|>] step group (the Cubays strip's): a disabled end is dimmed.
    if (s.overflow) {
        float maxScroll = std::max(0.f, s.total - s.view.w);
        auto step = [&](CuRect r, const char* glyph, bool first, bool enabled, bool hot, bool down) {
            CuColor f = down && hot && enabled ? ink(buttonZone(), .25f) : hot && enabled ? ink(buttonZone(), .05f) : buttonZone();
            groupCell(c, r, first, !first, f, divider());
            H->drawIcon(c, r, H->iconGlyph(glyph), enabled ? colOr(CU_COL_GLYPH, ink(f, .80f)) : col(CU_COL_TEXT_DIM), 12);
        };
        step(s.prev, "leftArrowFlatIcon", true, ts.scroll > 1, cs->hot.part == Part::Prev, cs->down.part == Part::Prev);
        step(s.next, "rightArrowFlatIcon", false, ts.scroll < maxScroll - 1, cs->hot.part == Part::Next, cs->down.part == Part::Next);
    }

    // The active tab's program and where it started, in the room that is left.
    Tab* at = tabOf(z, ts.list.active());
    if (at && s.info.w > 40) {
        std::string info = term::narrow(at->cmdShown);
        if (at->session && at->session->running())
            info += "  \xC2\xB7  " + term::narrow(at->cwd) + (at->folderNote.empty() ? std::string() : "  \xC2\xB7  " + at->folderNote);
        else if (at->waitingRestart) info += "  \xC2\xB7  " + std::string(T("exited", "已退出"));
        H->drawText(c, s.info, info.c_str(), CU_FONT_LABEL, col(CU_COL_TEXT_DIM), CU_ALIGN_LEFT);
    }

    // The pop-out button (Cubase's "Open in Separate Window") at the right.
    CuRect btn = s.pop;
    bool hot = cs->hot.part == Part::Pop, down = cs->down.part == Part::Pop && hot;
    CuColor fill = down ? cuOverlay(buttonZone(), fg(), .25f) : hot ? cuOverlay(buttonZone(), fg(), .05f) : buttonZone();
    H->drawFillRect(c, btn, fill, kRad);
    H->drawStrokeRect(c, btn, divider(), kRad, 1);
    uint32_t g = H->iconGlyph(z.poppedOut ? "arrowBottomLeftIcon" : "arrowTopRightIcon");
    H->drawIcon(c, btn, g, colOr(CU_COL_GLYPH, cuOverlay(fill, fg(), .80f)), kGlyph);
    H->drawLine(c, { 0, kDivY + 0.5f }, { b.w, kDivY + 0.5f }, divider(), 1);

    // Body: the terminal's own colour behind the view (seen while the page loads, or with the terminal popped out).
    CuRect body{ 0, kBodyTop, b.w, std::max(0.f, b.h - kBodyTop) };
    H->drawFillRect(c, body, termBg(), 0);
    const char* msg = nullptr;
    if (z.viewDead) msg = T("The terminal view stopped. Reload the mod in Settings > Mods.",
                            "终端视图已停止，请在“设置 > Mods”中重新加载。");
    else if (ts.list.empty()) msg = T("No terminal is open. Click + to start one.", "没有打开的终端。点 + 新建一个。");
    else if (z.poppedOut && !cs->window) msg = T("The terminal is open in its own window.", "终端已在单独的窗口中打开。");
    else if (!z.poppedOut && !cs->window && c != z.canvas) msg = T("The terminal is shown in another project window.", "终端显示在另一个工程窗口中。");
    if (msg) H->drawText(c, body, msg, CU_FONT_LABEL, col(CU_COL_TEXT_DIM), CU_ALIGN_CENTER);
}

void setTip(CuCanvas c, const std::string& text, const CuRect& anchor)
{
    if (!CU_HOST_HAS_FN(H, canvasSetTooltip)) return;
    H->canvasSetTooltip(c, text.empty() ? nullptr : text.c_str(), text.empty() ? nullptr : &anchor);
}

void tipFor(Zone& z, CuCanvas c, const Strip& s, Hit h)
{
    TabSet& ts = *setOf(z, c);
    float ox = s.view.x - ts.scroll;
    switch (h.part) {
    case Part::Pop: setTip(c, popTip(z), s.pop); break;
    case Part::Plus: setTip(c, T("New terminal", "新建终端"), s.plusHit); break;
    case Part::Prev: setTip(c, T("Show the tabs before", "显示前面的标签"), s.prev); break;
    case Part::Next: setTip(c, T("Show the tabs after", "显示后面的标签"), s.next); break;
    case Part::Tab:
    case Part::Close:
        for (auto& t : s.tabs)
            if (t.id == h.tab) {
                CuRect r{ ox + t.x, 0, t.w, kBarH };
                if (h.part == Part::Close)
                    setTip(c, ts.armed == t.id ? std::string(T("Click again to close: the program is still running",
                                                             "再点一次关闭：程序仍在运行"))
                                              : cubaseText("Close", "关闭"),
                           closeCell(t, ox));
                else setTip(c, tabTip(z, t.id), r);
            }
        break;
    default: setTip(c, {}, {}); break;
    }
}

// A part of the strip of canvas `c` was used. The view first comes to that canvas (another project window's strip, as Pop
// always did), so a tab, "+" or cross acts where the user clicked and focus moves into this window's terminal, not into
// the one that had it. A popped-out terminal of another project docks first: the click then pops out its own.
TabSet& bringHere(Zone& z, CuCanvas c)
{
    CanvasState* cs = stateOf(c);
    if (!cs || cs->window) return *z.cur;
    TabSet& ts = *setOf(z, c);
    if (z.poppedOut && &ts != z.cur) {
        z.canvas = c;
        dock(z, "another project's strip used");
    }
    onCanvasVisible(&z, c, 1);
    return ts;
}

void onClick(Zone& z, CuCanvas c, Hit h)
{
    TabSet& ts = h.part != Part::None ? bringHere(z, c) : *setOf(z, c);
    switch (h.part) {
    case Part::Tab:
        selectTab(z, ts, h.tab);
        focusTerminal(z);
        break;
    case Part::Plus:
        newTab(z, ts);
        focusTerminal(z);
        break;
    case Part::Prev:
    case Part::Next: {
        const Strip& s = stateOf(c)->strip;
        std::vector<float> xs, ws;
        for (auto& t : s.tabs) { xs.push_back(t.x); ws.push_back(t.w); }
        ts.scroll = term::stepScroll(xs, ws, ts.scroll, s.view.w, s.total, h.part == Part::Prev ? -1 : 1);
        invalidateZone(z);
        focusTerminal(z);
        break;
    }
    case Part::Close: {
        Tab* t = tabOf(z, h.tab);
        if (!t) break;
        bool ask = t->session && term::closeNeedsConfirm(t->session->running(), t->plainShell, t->session->processCount());
        if (ask && ts.armed != h.tab) {               // a program is running: the cross asks first (a second click)
            ts.armed = h.tab;
            invalidateZone(z);
            focusTerminal(z);                          // the keys that follow go to the terminal, never to Cubase's shortcuts
            break;
        }
        closeTab(z, ts, h.tab, "closed");
        focusTerminal(z);
        break;
    }
    case Part::Pop:
        if (z.poppedOut) dock(z, "button");
        else popOut(z);
        if (CU_HOST_HAS_FN(H, canvasSetTooltip)) H->canvasSetTooltip(c, nullptr, nullptr);
        break;
    default: break;
    }
}

void canvasMouse(void* user, CuCanvas c, const CuMouseEvent* e)
{
    Zone& z = *static_cast<Zone*>(user);
    auto* cs = stateOf(c);
    if (!cs) return;
    const Strip& s = cs->strip;
    TabSet& ts = *setOf(z, c);
    if (e->kind == CU_MOUSE_WHEEL) {                  // the wheel scrolls a strip that is longer than its room
        if (e->pos.y < kBarH && s.total > s.view.w && e->pos.x < s.pop.x) {   // the vertical wheel or a sideways swipe
            ts.scroll = term::clampScroll(ts.scroll - e->wheelY * 40.f + e->wheelX * 40.f, s.total, s.view.w);
            invalidateZone(z);
        }
        return;
    }
    bool away = e->kind == CU_MOUSE_LEAVE || e->kind == CU_MOUSE_CAPTURE_LOST;
    Hit h = away ? Hit{} : hitTest(ts, s, e->pos);
    if (h != cs->hot) {
        cs->hot = h;
        if (ts.armed && !(h.part == Part::Close && h.tab == ts.armed)) ts.armed = 0;   // the second click must follow the first
        tipFor(z, c, s, h);
        H->canvasInvalidate(c);
    }
    // The canvas class has CS_DBLCLKS: the second press of a quick double click arrives as CU_MOUSE_DOUBLE. It is a press
    // like the first (a second click on an armed cross, two tabs' worth of "+"), as in Insert Rack.
    if ((e->kind == CU_MOUSE_DOWN || e->kind == CU_MOUSE_DOUBLE) && e->buttons == CU_BUTTON_LEFT && h.part != Part::None) {
        cs->down = h;
        H->canvasInvalidate(c);
    } else if (e->kind == CU_MOUSE_UP && e->buttons == CU_BUTTON_LEFT) {
        Hit d = cs->down;
        cs->down = {};
        H->canvasInvalidate(c);
        if (d.part != Part::None && d == h) {
            onClick(z, c, h);
            cs->hot = {};                             // the click may have changed what is under the pointer: the next move decides again
        } else if (c == z.canvas || c == z.winCanvas) {
            focusTerminal(z);                         // a click on empty strip space: the core focused the canvas; keys go to the terminal
        }
    } else if (e->kind == CU_MOUSE_CAPTURE_LOST) {
        cs->down = {};
    }
}

// ---- settings and events ---------------------------------------------------------------------------------------
void onSettingChanged(void*, const char* key)
{
    if (!strcmp(key, "fontSize")) {
        for (auto& z : Z)
            if (z) pushFont(*z);
        LOGI("font size %d px", fontSize());
    } else if (!strcmp(key, "startCommand")) {
        std::wstring cmd = term::startCommandText(settingText("startCommand"));
        LOGI("start command is now '%s': used by the next terminal you open (and when a program that exited is started again with Enter)",
             term::narrow(cmd.empty() ? std::wstring(L"(default shell)") : cmd).c_str());
    } else if (!strcmp(key, "startFolder") || !strcmp(key, "customFolder")) {
        LOGI("start folder setting changed: used by the next terminal you open (and when a program that exited is started again with Enter)");
    }
}

void shutdown(const char* why)
{
    if (S.shuttingDown) return;
    S.shuttingDown = true;
    for (auto& z : Z) {
        if (!z) continue;
        for (auto& [id, t] : z->rt) stopSession(*z, *t, why);
        closeWebView(*z);
    }
}

void onEvent(void*, CuEvent ev)
{
    if (ev == CU_EVENT_SHUTDOWN) {
        shutdown("Cubase is closing");
    } else if (ev == CU_EVENT_PROJECT_FILE_CHANGED) {
        // The active project is another file now: its first save (writes work from now on), Save As, Save New Version or a
        // redirected save. The sets that were bound to its old folder follow it, and what waited is written at once.
        std::string now = activeDir();
        for (auto& z : Z) {
            if (!z || S.shuttingDown) continue;
            for (auto& [c, set] : z->sets)
                if (!now.empty() && !g_activeDir.empty() && set->dir == g_activeDir) set->dir = now;
            for (auto& [c, set] : z->sets)
                if (set->dirty) saveSet(*z, *set);
            z->tick = 0;
        }
        g_activeDir = now;
    } else if (ev == CU_EVENT_PROJECT_CHANGED) {
        g_activeDir = activeDir();
        // The active project is another one now: its tab sets can be read, and what waited for it written.
        for (auto& z : Z) {
            if (!z || S.shuttingDown) continue;
            for (auto& [c, set] : z->sets) {
                loadSet(*z, *set);
                if (set->dirty) saveSet(*z, *set);
            }
            z->tick = 0;
        }
    } else if (ev == CU_EVENT_PROJECT_DATA_CLEARED) {
        // The user cleared the stored tabs: forget them. The tabs that are open stay as they are; a later change stores them again.
        for (auto& z : Z) {
            if (!z) continue;
            for (auto& [c, set] : z->sets) {
                set->dirty = false;
                set->lastRc = 0;
            }
            LOGI("%s zone: the stored tabs were cleared", kZoneNames[z->index]);
        }
    }
}

bool hostHasAll(const CuHost* h)
{
    return CU_HOST_HAS_FN(h, log) && CU_HOST_HAS_FN(h, childViewCreate) && CU_HOST_HAS_FN(h, childViewDestroy) &&
           CU_HOST_HAS_FN(h, childViewSetBounds) && CU_HOST_HAS_FN(h, childViewAttachCanvas) &&
           CU_HOST_HAS_FN(h, childViewAttachFloat) && CU_HOST_HAS_FN(h, floatWindowCreate) &&
           CU_HOST_HAS_FN(h, floatWindowDestroy) && CU_HOST_HAS_FN(h, floatWindowShow) && CU_HOST_HAS_FN(h, postToUi);
}

} // namespace

extern "C" CU_EXPORT int CubaysModMain(const CuHost* host)
{
    if (!host || host->apiVersion < 1 || !CU_HOST_HAS_FN(host, log)) return 1;
    H = host;
    if (!hostHasAll(host)) {
        LOGE("this Cubays core has no child views / floating windows (needs Cubays 0.3.0 or later)");
        return 2;
    }
    S = Globals{};
    for (int i = 0; i < kZones; ++i) {
        Z[i] = std::make_unique<Zone>(i);
        Zone& z = *Z[i];
        z.cls.user = &z;
        z.cls.paint = canvasPaint;
        z.cls.resized = canvasResized;
        z.cls.mouse = canvasMouse;
        z.cls.created = canvasCreated;
        z.cls.timer = canvasTimer;
        z.cls.destroyed = canvasDestroyed;
        z.winCls = term::windowCanvasClass(z.cls, onWindowCanvasFocus);
        z.viewDesc.structSize = sizeof z.viewDesc;
        z.viewDesc.onHostChanged = onHostChanged;
        z.viewDesc.onVisibilityChanged = onViewVisible;
        z.viewDesc.onFocusRequested = onFocusRequested;
        z.viewDesc.user = &z;
    }
    if (CU_HOST_HAS_FN(H, settingSubscribe)) S.settingTok = H->settingSubscribe(H, onSettingChanged, nullptr);
    S.eventTok = H->subscribe(H, onEvent, nullptr);

    static const std::wstring title = L"Terminal";   // the mod's own name stays English in every language
    int registered = 0;
    for (int i = 0; i < kZones; ++i) {
        CuZoneTabDesc d{};
        d.id = kTabIds[i];
        d.title = title.c_str();
        d.icon = "consoleIcon";
        d.priority = 1080;
        d.canvas = &Z[i]->cls;
        int rc;
        if (CU_HOST_HAS_FN(H, zoneTabRegisterIn)) rc = H->zoneTabRegisterIn(H, kZoneBits[i], &d);
        else rc = i == 0 ? H->zoneTabRegister(H, &d) : -1;
        if (rc != 0) LOGE("tab could not be registered in the %s zone (%d)", kZoneNames[i], rc);
        else ++registered;
    }
    if (!registered) return 3;
    LOGI("Terminal loaded");
    return 0;
}

extern "C" CU_EXPORT void CubaysModExit(void)
{
    if (!H) return;
    shutdown("mod unloading");
    stopWatchingSystemImages();
    if (S.settingTok && CU_HOST_HAS_FN(H, settingUnsubscribe)) H->settingUnsubscribe(S.settingTok);
    if (S.eventTok) H->unsubscribe(S.eventTok);
    for (auto& z : Z) {
        if (!z) continue;
        if (z->view) H->childViewDestroy(z->view);
        if (z->win) H->floatWindowDestroy(z->win);
        z->view = nullptr;
        z->win = nullptr;
    }
}

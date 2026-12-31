#pragma once
// Pure parts of the Terminal mod: PATH handling, finding the start command, the command line and environment of
// the session, settings text, the fault guard's image table, WebView2 retry counting. No Cubase and no Windows calls
// (file checks come in as a function), so terminal-selftest runs them offline with every build.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <cubays/cubays.h>

namespace term {

inline constexpr int kDefaultFontSize = 13;
inline constexpr int kMinFontSize = 8;
inline constexpr int kMaxFontSize = 32;

std::wstring widen(const std::string& utf8);
std::string narrow(const std::wstring& w);

// A PATH value split at ';': blanks and surrounding quotes removed, empty entries dropped, a trailing '\' kept off,
// duplicates (case-insensitive) dropped, order kept.
std::vector<std::wstring> splitPath(const std::wstring& path);

// The PATH a new session gets: the machine PATH, then the user PATH (both as Windows builds them for a new login,
// read fresh from the registry), then what Cubase inherited (it may know more), then extra folders (the user's bin
// folder %USERPROFILE%\.local\bin, where command-line installers such as pipx and uv put their programs). Duplicates
// and folders that are not absolute ("C:\..." or "\\server\...") dropped: a relative one would be looked up in whatever
// folder is current.
std::wstring mergePath(const std::wstring& machine, const std::wstring& user, const std::wstring& inherited,
                       const std::vector<std::wstring>& extra);

// The start command split into the program and the rest: a leading "quoted path" is one token, else the program
// ends at the first blank. Blanks around both are trimmed.
struct Command {
    std::wstring program;
    std::wstring args;
};
Command parseCommand(const std::wstring& text);

// The setting as the mod uses it: trimmed; "" (or blanks only) means the default shell (see defaultShell).
std::wstring startCommandText(const std::string& settingUtf8);

// What an empty start command starts: pwsh (PowerShell 7) when it is found in `pathDirs` (PATHEXT as findProgram),
// else Windows PowerShell at `windowsPowerShell` (always there). `args` is "-NoLogo"; `shown` names it on the toolbar.
struct Shell {
    std::wstring path;
    std::wstring args;
    std::wstring shown;
};
Shell defaultShell(const std::vector<std::wstring>& pathDirs, const std::wstring& pathext,
                   const std::wstring& windowsPowerShell, const std::function<bool(const std::wstring&)>& isFile);

// ---- start folder ------------------------------------------------------------------------------------------------
// Setting "startFolder": "project" (default) or "custom" (blanks and case ignored); anything else is "project".
// Setting "customFolder": trimmed, one pair of surrounding quotes removed.
enum class FolderMode { Project, Custom };
FolderMode folderModeOf(const std::string& settingUtf8);
std::wstring customFolderOf(const std::string& settingUtf8);

// Where the session starts. Custom: the custom folder when it is absolute and an existing folder; otherwise (empty,
// relative, missing) the project's folder as in Project mode, with note = CustomUnusable. Project: the active
// project's folder when it exists, else `home` (the user folder) when it exists, else "" (the process's own folder).
// `isDir` answers whether a path is an existing folder.
enum class FolderNote { None, CustomUnusable, SavedMissing };
struct StartFolder {
    std::wstring path;
    FolderNote note = FolderNote::None;
};
StartFolder chooseStartFolder(FolderMode mode, const std::wstring& custom, const std::wstring& project,
                              const std::wstring& home, const std::function<bool(const std::wstring&)>& isDir);

// Font size setting text -> px, clamped; text that is not a number gives the default.
int fontSizeOf(const std::string& settingText);

// Full path of `program`, or "" when it cannot be found. A program with a folder part is never looked for in PATH:
// an absolute one ("C:\x\pwsh.exe") is checked as given, a relative one (".\a.cmd", "tools\x.exe") in `baseDir`
// (the session's working folder). A bare name is looked for in every PATH folder only, never in the current folder.
// A name without an extension also tries each PATHEXT extension (".COM;.EXE;.BAT;.CMD" when empty), in that order.
// Only .exe, .com, .bat and .cmd are accepted: CreateProcess cannot start anything else. `isFile` answers whether a
// path is an existing file.
std::wstring findProgram(const std::wstring& program, const std::vector<std::wstring>& pathDirs,
                         const std::wstring& pathext, const std::wstring& baseDir,
                         const std::function<bool(const std::wstring&)>& isFile);

// One argument quoted for CommandLineToArgvW / the MSVC runtime (quotes only when needed).
std::wstring quoteArg(const std::wstring& a);

// CreateProcess command line for a found program: "<path>" args, or for a .bat / .cmd
// <comspec> /d /s /c ""<path>" args" (cmd.exe runs batch files; /s keeps the inner quotes).
std::wstring commandLine(const std::wstring& resolved, const std::wstring& args, const std::wstring& comspec);

// Command line of the fallback shell when the start command was not found: Windows PowerShell, which prints one
// line naming the missing command and pointing at the Start command setting, then stays open (-NoExit). The script goes
// in as -EncodedCommand, so no quoting of the command name can break it.
std::wstring fallbackCommandLine(const std::wstring& powershellExe, const std::wstring& missingCommand);
// The script fallbackCommandLine encodes (for the selftest and the log).
std::wstring fallbackScript(const std::wstring& missingCommand);

// Base64 of the UTF-16LE bytes of `s` (PowerShell -EncodedCommand).
std::wstring base64Utf16(const std::wstring& s);

// Environment block entries ("NAME=value") of the session, from the inherited ones: PATH replaced by `path`,
// TERM=xterm-256color, COLORTERM=truecolor, NoDefaultCurrentDirectoryInExePath=1 (cmd.exe, and so a .cmd shim such
// as one npm installs, then never runs a "node.exe" lying in the project folder); CUBAYS_TERMINAL_DEBUG_PORT dropped
// (Cubase's developer switch, not the session's). Sorted by name, case-insensitively, as CreateProcess wants.
std::vector<std::wstring> sessionEnvironment(const std::vector<std::wstring>& inherited, const std::wstring& path);

// Base64 (standard alphabet, padded) of raw bytes: PTY output on its way to the page.
std::string base64(const char* data, size_t len);

// The page's messages are small flat JSON objects. A string field (escapes and \u surrogate pairs decoded to
// UTF-8) or an integer field of the top level; false when missing or of another kind.
bool jsonString(const std::string& json, const char* key, std::string& out);
bool jsonInt(const std::string& json, const char* key, long long& out);
// Text as a JSON string body (no quotes): " and \ and control characters escaped.
std::string jsonEscape(const std::string& s);

// CF_UNICODETEXT clipboard memory of `bytes` bytes as text: up to its first NUL, never past its end (the data another
// program put there need not end in a NUL).
std::wstring clipboardText(const wchar_t* p, size_t bytes);

// ---- fault guard of the page messages (terminal.cpp) -------------------------------------------------------------
// A module file the guard looks through, never the one to blame: under the Windows directory (`winDir`, ending in
// '\'; ASCII letters compared case-insensitively) or the MSVC runtime (vcruntime140*, msvcp140*, concrt140*,
// wherever it was loaded from). `len` / `winLen` in characters; no NUL needed (the loader's names have none).
bool systemImagePath(const wchar_t* path, size_t len, const wchar_t* winDir, size_t winLen);

// Image bases of the modules systemImagePath accepts, kept current by a loader notification: add and remove from any
// thread (the loader calls under its own lock), contains from a fault filter (no lock, no allocation). A new one when
// the table is full is not listed: it counts as foreign, and a fault through it is passed on (the safe side).
class ImageTable {
public:
    static constexpr int kSize = 2048;
    bool add(const void* base);                  // false when full
    void remove(const void* base);               // every entry of it
    bool contains(const void* base) const;
    int count() const;

private:
    std::atomic<const void*> slots_[kSize]{};
};

// At least `need` bytes of stack left below `sp` down to the thread's stack end `low`.
bool stackLeft(uintptr_t sp, uintptr_t low, size_t need);

// Restarts of something that keeps failing (the page's render process, WebView2's browser process): at most `cap` in a
// row. Once it came up fine (up) and stayed up `stableMs`, the next failure counts from zero again.
class RetryBudget {
public:
    RetryBudget(int cap, uint64_t stableMs) : cap_(cap), stableMs_(stableMs) {}
    void up(uint64_t nowMs);
    bool take(uint64_t nowMs);                   // it failed: true = try again (one taken), false = give up
    int used() const { return used_; }
    int cap() const { return cap_; }

private:
    int cap_;
    uint64_t stableMs_;
    int used_ = 0;
    bool up_ = false;
    uint64_t upAt_ = 0;
};

// ---- tabs --------------------------------------------------------------------------------------------------------
// One tab of a zone's terminal. Everything a later restore needs lives here and nowhere else: the start command text
// (as the setting held it when the tab started; "" = the default shell), the folder it started in, and the program
// name it shows. The title on the strip is derived (TabList::titleOf).
struct TabSpec {
    int id = 0;                  // unique among one zone's tabs (all projects) for this load, never reused
    int serial = 0;              // this tab's number in its own list (a closed tab's number is not reused): the title's number
    std::wstring command;
    std::wstring folder;
    std::wstring shown;          // "PowerShell", "pwsh", "tool" ...: the program the tab runs
};

// The open tabs of one zone, in strip order, and the active one.
class TabList {
public:
    // A new tab at the end, active; returns its id. `forcedId` (> 0): the id comes from the caller, who keeps the ids of
    // several lists apart (the tabs of one zone in several projects); else the list's own counter.
    int add(const std::wstring& shown = {}, int forcedId = 0);
    // Removes `id`. The active tab stays unless it was `id`: then the tab that takes its place (the one to its right),
    // else the one to its left. Returns the active id afterwards, 0 when no tab is left (or `id` was not there).
    int close(int id);
    bool select(int id);                         // false when there is no such tab
    int active() const { return active_; }
    int size() const { return (int)tabs_.size(); }
    bool empty() const { return tabs_.empty(); }
    const std::vector<TabSpec>& tabs() const { return tabs_; }
    TabSpec* find(int id);
    const TabSpec* find(int id) const;
    int indexOf(int id) const;                   // -1 when there is no such tab
    // The strip caption: the program name; when another open tab shows the same name, the name and the tab's id
    // ("PowerShell 2"), so two tabs never read alike. An unnamed tab (not started yet) reads "Terminal".
    std::wstring titleOf(int id) const;

private:
    std::vector<TabSpec> tabs_;
    int active_ = 0;
    int next_ = 1;
    int serial_ = 0;
};

// Closing a tab ends its program. It asks first (a second click on the cross) only when something would be lost:
// the tab's program is running and is not the plain default shell, or the shell has started something (more than one
// process in the tab).
bool closeNeedsConfirm(bool running, bool plainShell, int processes);

// ---- stored tab set (per project, per zone) -----------------------------------------------------------------------------
// What the Terminal keeps in the project's local data (key "tabs.lower" / "tabs.right"): the order of the tabs, each tab's
// start command, folder and program name, and the active tab's index. Output is not stored. A set with no tab is a zone
// the user emptied on purpose.
struct StoredTab {
    std::wstring command;        // the start command as the tab started it; "" = the default shell
    std::wstring folder;         // the folder it started in
    std::wstring shown;          // the program name on the strip
};
struct StoredSet {
    std::string sid;             // the set that wrote it; "" when written without one
    std::vector<StoredTab> tabs;
    int active = 0;              // index into tabs
};
inline constexpr int kStoredMaxTabs = 32;
std::string writeStoredSet(const StoredSet& s);   // JSON text, UTF-8
// False when `json` is not a stored set (not an object, a version other than 1, no "tabs" array): the caller then
// starts as if nothing was stored. More than kStoredMaxTabs tabs are cut; an entry that is not an object or a field
// that is not a string reads as empty; `active` is clamped into range.
bool parseStoredSet(const std::string& json, StoredSet& out);
// The folder a restored tab starts in: the saved one when it is an existing folder; else `fallback` (the Start folder as
// for a new tab), with note SavedMissing when something was saved. An empty saved folder is no note.
StartFolder chooseRestoredFolder(const std::wstring& saved, const StartFolder& fallback,
                                 const std::function<bool(const std::wstring&)>& isDir);

// ---- tab strip geometry (DIPs; terminal.cpp draws it) ---------------------------------------------------------------
inline constexpr float kTabMinW = 64;
inline constexpr float kTabMaxW = 168;
inline constexpr float kTabSqueezeW = 54;     // the narrowest a tab squeezes to before the strip scrolls
// A tab's width for a caption of `textW`: the caption, the close cell and the paddings, between the limits.
float tabWidth(float textW, float padX, float closeW);
// Scroll offset (>= 0) of the tab group's content inside a view of `viewW`: clamped to the content's width `total`,
// and moved the least that shows the tab at [x, x + w) in full (a tab wider than the view shows its left edge).
float scrollToShow(float scroll, float x, float w, float viewW, float total);
float clampScroll(float scroll, float total, float viewW);
// Squeezes the tab widths `w` (each at least kTabSqueezeW) to fit `room` (the tab group's width: the widths + 1 px for its
// right outline): the widest tabs give up room first, narrow ones keep theirs. Whole DIPs. False when even all at `minW` do
// not fit (the widths are then min(w, minW): the strip scrolls).
bool shrinkTabs(std::vector<float>& w, float room, float minW);
// Scroll offset after one step of the overflow arrows: dir < 0 shows the tab before the first one cut off at the left
// (at its left edge), dir > 0 shows the first one cut off at the right in full.
float stepScroll(const std::vector<float>& x, const std::vector<float>& w, float scroll, float viewW, float total, int dir);

// ---- the pop-out window (terminal.cpp) ----------------------------------------------------------------------------
// The class of the pop-out window's canvas: the zone's, except that it takes every key it is given (a window with a
// taskbar button of its own hands what its canvas leaves over to Cubase as key commands: Space, Enter, Ctrl+Z ...) and
// tells `focus` when the focus lands on it (Alt+key never reaches a canvas, so the caller moves the focus on).
CuCanvasClass windowCanvasClass(const CuCanvasClass& zone, void (*focus)(void* user, CuCanvas c, int focused));
// A project window closed: whether the popped-out terminal docks. `shownClosed`: that project's tabs are the ones the
// window shows. `ownButton`: the window has its own taskbar button, so no project takes it along (the owned window of an
// older core goes with its owner).
bool dockAfterProjectClose(bool poppedOut, bool shownClosed, bool ownButton);

} // namespace term

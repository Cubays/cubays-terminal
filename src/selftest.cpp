// terminal-selftest: offline checks of term_logic (no Cubase, no Windows calls). Runs after every build of the mod;
// a failed check fails the build.
#include "term_logic.h"

#include <cstdio>
#include <cwchar>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace term;

int g_failed = 0;
int g_passed = 0;

void check(bool cond, const char* expr, int line)
{
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void testPath()
{
    auto v = splitPath(L" C:\\A ;;\"C:\\B c\\\";c:\\a\\;C:\\;  ;D:\\x/");
    CHECK(v.size() == 4);
    CHECK(v.size() == 4 && v[0] == L"C:\\A" && v[1] == L"C:\\B c" && v[2] == L"C:\\" && v[3] == L"D:\\x");
    CHECK(splitPath(L"").empty());

    std::wstring m = mergePath(L"C:\\Windows\\system32;C:\\Windows", L"C:\\Users\\u\\AppData\\npm",
                               L"C:\\WINDOWS\\System32;E:\\old", { L"C:\\Users\\u\\.local\\bin", L"c:\\windows" });
    CHECK(m == L"C:\\Windows\\system32;C:\\Windows;C:\\Users\\u\\AppData\\npm;E:\\old;C:\\Users\\u\\.local\\bin");
    CHECK(mergePath(L"", L"", L"", {}) == L"");
    // Relative entries would be looked up in the current folder: dropped. UNC and "C:/" forms stay.
    CHECK(mergePath(L".;bin;C:\\A;%NOPE%\\x;\\\\srv\\tools;C:/B;C:rel;\\rooted", L"", L"", {}) ==
          L"C:\\A;\\\\srv\\tools;C:/B");
}

void testCommand()
{
    Command c = parseCommand(L"  tool  --continue ");
    CHECK(c.program == L"tool" && c.args == L"--continue");
    c = parseCommand(L"\"C:\\My Tools\\my tool.exe\" -p \"x y\"");
    CHECK(c.program == L"C:\\My Tools\\my tool.exe" && c.args == L"-p \"x y\"");
    c = parseCommand(L"\"C:\\unclosed path");
    CHECK(c.program == L"C:\\unclosed path" && c.args.empty());
    c = parseCommand(L"   ");
    CHECK(c.program.empty() && c.args.empty());

    CHECK(startCommandText("").empty());                       // empty = the default shell, decided by defaultShell
    CHECK(startCommandText("  \t ").empty());
    CHECK(startCommandText(" pwsh -NoLogo ") == L"pwsh -NoLogo");
    CHECK(startCommandText("\xE6\xB5\x8B\xE8\xAF\x95") == L"\u6D4B\u8BD5");
}

void testFontSize()
{
    CHECK(fontSizeOf("13") == 13);
    CHECK(fontSizeOf(" 20") == 20);
    CHECK(fontSizeOf("2") == kMinFontSize);
    CHECK(fontSizeOf("99999999") == kMaxFontSize);
    CHECK(fontSizeOf("") == kDefaultFontSize);
    CHECK(fontSizeOf("abc") == kDefaultFontSize);
    CHECK(fontSizeOf("-4") == kDefaultFontSize);
}

void testFind()
{
    std::set<std::wstring> files = { L"C:\\npm\\tool.cmd", L"C:\\Users\\u\\.local\\bin\\tool.exe",
                                     L"C:\\Tools\\run.bat", L"C:\\Tools\\notes.txt", L"C:\\Tools\\tool" };
    auto isFile = [&](const std::wstring& p) {                 // case-insensitive, as NTFS
        for (auto& f : files)
            if (_wcsicmp(f.c_str(), p.c_str()) == 0) return true;
        return false;
    };
    std::vector<std::wstring> dirs = { L"C:\\Tools", L"C:\\npm", L"C:\\Users\\u\\.local\\bin" };

    // PATH order first, PATHEXT order inside a folder; the extension-less "tool" file is not startable.
    CHECK(findProgram(L"tool", dirs, L".COM;.EXE;.BAT;.CMD", L"", isFile) == L"C:\\npm\\tool.cmd");
    std::vector<std::wstring> localFirst = { L"C:\\Users\\u\\.local\\bin", L"C:\\npm" };
    CHECK(findProgram(L"tool", localFirst, L"", L"", isFile) == L"C:\\Users\\u\\.local\\bin\\tool.exe");
    CHECK(findProgram(L"tool.exe", dirs, L"", L"", isFile) == L"C:\\Users\\u\\.local\\bin\\tool.exe");
    CHECK(findProgram(L"RUN", dirs, L".EXE;.BAT", L"", isFile) == L"C:\\Tools\\RUN.bat");
    CHECK(findProgram(L"notes.txt", dirs, L"", L"", isFile).empty());
    CHECK(findProgram(L"notes", dirs, L".TXT;.EXE", L"", isFile).empty());          // .txt is in PATHEXT but not startable
    CHECK(findProgram(L"nosuchcommand", dirs, L"", L"", isFile).empty());
    CHECK(findProgram(L"", dirs, L"", L"", isFile).empty());
    // With a folder part: as given, never searched in PATH.
    CHECK(findProgram(L"C:\\Tools\\run", dirs, L"", L"", isFile) == L"C:\\Tools\\run.bat");
    CHECK(findProgram(L"C:\\Elsewhere\\tool", dirs, L"", L"", isFile).empty());
    // A relative folder part is taken from the session's folder, not from Cubase's current one.
    CHECK(findProgram(L".\\run", dirs, L"", L"C:\\Tools", isFile) == L"C:\\Tools\\run.bat");
    CHECK(findProgram(L"Tools\\run.bat", dirs, L"", L"C:\\", isFile) == L"C:\\Tools\\run.bat");
    CHECK(findProgram(L"Tools\\run.bat", dirs, L"", L"D:\\proj", isFile).empty());
    CHECK(findProgram(L"C:\\Tools\\run", dirs, L"", L"D:\\proj", isFile) == L"C:\\Tools\\run.bat");   // absolute: as given
}

void testCommandLine()
{
    CHECK(quoteArg(L"plain") == L"plain");
    CHECK(quoteArg(L"") == L"\"\"");
    CHECK(quoteArg(L"a b") == L"\"a b\"");
    CHECK(quoteArg(L"C:\\a b\\") == L"\"C:\\a b\\\\\"");
    CHECK(quoteArg(L"say \"hi\"") == L"\"say \\\"hi\\\"\"");

    CHECK(commandLine(L"C:\\x\\tool.exe", L"", L"") == L"\"C:\\x\\tool.exe\"");
    CHECK(commandLine(L"C:\\x\\tool.exe", L"--continue", L"") == L"\"C:\\x\\tool.exe\" --continue");
    CHECK(commandLine(L"C:\\npm\\tool.cmd", L"-c", L"C:\\Windows\\system32\\cmd.exe") ==
          L"C:\\Windows\\system32\\cmd.exe /d /s /c \"\"C:\\npm\\tool.cmd\" -c\"");
    CHECK(commandLine(L"C:\\a b\\x.BAT", L"", L"") == L"cmd.exe /d /s /c \"\"C:\\a b\\x.BAT\"\"");
}

std::wstring decodeUtf16Base64(const std::wstring& b64)
{
    std::string s = narrow(b64);
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        return c == '+' ? 62 : c == '/' ? 63 : -1;
    };
    std::string bytes;
    unsigned buf = 0;
    int bits = 0;
    for (char c : s) {
        int v = val(c);
        if (v < 0) break;
        buf = (buf << 6) | (unsigned)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; bytes.push_back((char)((buf >> bits) & 0xFF)); }
    }
    std::wstring w;
    for (size_t i = 0; i + 1 < bytes.size(); i += 2)
        w.push_back((wchar_t)((unsigned char)bytes[i] | ((unsigned char)bytes[i + 1] << 8)));
    return w;
}

void testFallback()
{
    // Any start command that is not found gets the same line: its name and a pointer to the setting.
    std::wstring s = fallbackScript(L"tool");
    CHECK(s.find(L"'''tool'' was not found. Check the Start command in Settings > Mods > Terminal.')") != std::wstring::npos);
    CHECK(fallbackScript(L"C:\\x\\Tool.EXE").find(L"'''C:\\x\\Tool.EXE'' was not found. Check the Start command") !=
          std::wstring::npos);
    // A quote in the command name is doubled inside the single-quoted PowerShell string.
    CHECK(fallbackScript(L"it's").find(L"'''it''s'' was not found") != std::wstring::npos);
    CHECK(fallbackScript(L"a\x1b[2Jb").find(L"'''a[2Jb''") != std::wstring::npos);

    std::wstring line = fallbackCommandLine(L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", L"nope");
    std::wstring head = L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe -NoLogo -NoExit -EncodedCommand ";
    CHECK(line.rfind(head, 0) == 0);
    CHECK(line.size() > head.size() && decodeUtf16Base64(line.substr(head.size())) == fallbackScript(L"nope"));
    CHECK(fallbackCommandLine(L"C:\\Power Shell\\ps.exe", L"x").rfind(L"\"C:\\Power Shell\\ps.exe\" -NoLogo", 0) == 0);

    CHECK(fallbackScript(L"nope").find(L"Install") == std::wstring::npos);   // no install hint for any command

    CHECK(base64("", 0).empty());
    CHECK(base64("f", 1) == "Zg==");
    CHECK(base64("fo", 2) == "Zm8=");
    CHECK(base64("foobar", 6) == "Zm9vYmFy");
    CHECK(base64Utf16(L"A") == L"QQA=");
}

void testEnvironment()
{
    std::vector<std::wstring> in = { L"=C:=C:\\x", L"Path=C:\\old", L"windir=C:\\Windows", L"TOOL_MODE=1",
                                     L"TOOL_ENTRY=cli", L"TERM=dumb", L"ComSpec=C:\\cmd.exe", L"APPDATA=C:\\ad",
                                     L"CUBAYS_TERMINAL_DEBUG_PORT=9333", L"NODEFAULTCURRENTDIRECTORYINEXEPATH=0" };
    auto out = sessionEnvironment(in, L"C:\\new;C:\\two");
    std::vector<std::wstring> want = { L"=C:=C:\\x", L"APPDATA=C:\\ad", L"COLORTERM=truecolor", L"ComSpec=C:\\cmd.exe",
                                       L"NoDefaultCurrentDirectoryInExePath=1", L"PATH=C:\\new;C:\\two",
                                       L"TERM=xterm-256color", L"TOOL_ENTRY=cli", L"TOOL_MODE=1", L"windir=C:\\Windows" };
    CHECK(out == want);
}

void testJson()
{
    std::string s;
    long long n = 0;
    std::string j = "{\"type\":\"input\",\"data\":\"a\\\"b\\\\c\\r\\u001b[A\\u4e2d\\ud83d\\ude00\",\"cols\":120,"
                    "\"nested\":{\"type\":\"inner\"},\"rows\": 30}";
    CHECK(jsonString(j, "type", s) && s == "input");
    CHECK(jsonString(j, "data", s) && s == "a\"b\\c\r\x1b[A\xE4\xB8\xAD\xF0\x9F\x98\x80");
    CHECK(jsonInt(j, "cols", n) && n == 120);
    CHECK(jsonInt(j, "rows", n) && n == 30);
    CHECK(!jsonString(j, "cols", s));
    CHECK(!jsonInt(j, "type", n));
    CHECK(!jsonString(j, "missing", s));
    CHECK(!jsonString("not json", "type", s));
    CHECK(jsonEscape("a\"b\\c\n\x01\xE4\xB8\xAD") == "a\\\"b\\\\c\\n\\u0001\xE4\xB8\xAD");
}

void testUtf()
{
    CHECK(widen("a\xE4\xB8\xAD\xF0\x9F\x98\x80") == L"a\u4E2D\U0001F600");
    CHECK(narrow(L"a\u4E2D\U0001F600") == "a\xE4\xB8\xAD\xF0\x9F\x98\x80");
    CHECK(widen("\xFF") == L"\uFFFD");
    CHECK(narrow(std::wstring(1, (wchar_t)0xD800)) == "\xEF\xBF\xBD");
}

void testClipboard()
{
    const wchar_t text[] = L"ab\0cd";
    CHECK(clipboardText(text, sizeof text) == L"ab");
    const wchar_t open[] = { L'x', L'y', L'z' };            // no NUL: stops at the end of the memory
    CHECK(clipboardText(open, sizeof open) == L"xyz");
    CHECK(clipboardText(open, 5) == L"xy");                   // an odd byte count: whole characters only
    CHECK(clipboardText(open, 0).empty());
    CHECK(clipboardText(nullptr, 8).empty());
}

void testFaultGuard()
{
    const wchar_t win[] = L"C:\\WINDOWS\\";
    const size_t wl = 11;
    auto sys = [&](const wchar_t* p) { return systemImagePath(p, std::wcslen(p), win, wl); };
    CHECK(sys(L"C:\\Windows\\System32\\ntdll.dll"));
    CHECK(sys(L"c:\\windows\\WinSxS\\x\\comctl32.dll"));
    CHECK(sys(L"E:\\Cubase\\VCRUNTIME140_1.dll"));
    CHECK(sys(L"E:\\Cubase\\msvcp140.dll"));
    CHECK(sys(L"concrt140.dll"));
    CHECK(!sys(L"C:\\WindowsApps\\x.dll"));                 // a sibling folder that only starts the same
    CHECK(!sys(L"C:\\WINDOWS\\"));                          // the folder itself is no file under it
    CHECK(!sys(L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\EmbeddedBrowserWebView.dll"));
    CHECK(!sys(L"E:\\mods\\terminal\\terminal.1.dll"));
    CHECK(!sys(L"E:\\x\\myvcruntime140.dll"));
    // The loader's names carry no NUL: only `len` characters count.
    CHECK(systemImagePath(L"C:\\Windows\\a.dll|E:\\other", 16, win, wl));
    CHECK(!systemImagePath(L"E:\\vcrunt|ime140.dll", 8, win, wl));
    CHECK(!systemImagePath(L"", 0, win, wl));

    static ImageTable t;                                       // 16 KB: not on the stack
    int a = 0, b = 0, c = 0;
    CHECK(t.count() == 0 && !t.contains(&a));
    CHECK(t.add(&a) && t.add(&b) && t.add(&a));                // a second add of a base keeps one entry
    CHECK(t.count() == 2 && t.contains(&a) && t.contains(&b) && !t.contains(&c));
    t.remove(&a);                                              // unloaded: a module later loaded at that base is new
    CHECK(!t.contains(&a) && t.contains(&b) && t.count() == 1);
    CHECK(t.add(&c) && t.contains(&c) && t.count() == 2);      // the freed slot is used again
    CHECK(!t.add(nullptr) && !t.contains(nullptr));
    std::vector<char> many(ImageTable::kSize + 1);
    int added = 0;
    for (auto& m : many) added += t.add(&m) ? 1 : 0;
    CHECK(added == ImageTable::kSize - 2);                     // full: the rest is not listed (counts as foreign)
    CHECK(!t.contains(&many.back()));
    for (auto& m : many) t.remove(&m);
    t.remove(&b);
    t.remove(&c);
    CHECK(t.count() == 0);

    CHECK(stackLeft(0x20000, 0x10000, 0x10000));
    CHECK(!stackLeft(0x1FFFF, 0x10000, 0x10000));
    CHECK(!stackLeft(0x10000, 0x10000, 0));                   // at or below the end: nothing left
    CHECK(!stackLeft(0x8000, 0x10000, 16));
}

void testDefaultShell()
{
    const std::wstring winPs = L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    std::set<std::wstring> files = { L"C:\\Program Files\\PowerShell\\7\\pwsh.exe" };
    auto isFile = [&](const std::wstring& p) { return files.count(p) > 0; };
    std::vector<std::wstring> dirs = { L"C:\\Windows\\System32", L"C:\\Program Files\\PowerShell\\7" };
    Shell s = defaultShell(dirs, L"", winPs, isFile);
    CHECK(s.path == L"C:\\Program Files\\PowerShell\\7\\pwsh.exe" && s.args == L"-NoLogo" && s.shown == L"pwsh");
    // No pwsh in PATH: Windows PowerShell, which is always there.
    s = defaultShell({ L"C:\\Windows\\System32" }, L"", winPs, isFile);
    CHECK(s.path == winPs && s.args == L"-NoLogo" && s.shown == L"PowerShell");
    s = defaultShell({}, L"", winPs, isFile);
    CHECK(s.path == winPs);
    // pwsh is looked for in PATH only: a file by that name elsewhere does not count.
    files = { L"D:\\project\\pwsh.exe" };
    CHECK(defaultShell(dirs, L"", winPs, isFile).path == winPs);

}

void testStartFolder()
{
    CHECK(folderModeOf("") == FolderMode::Project);
    CHECK(folderModeOf("project") == FolderMode::Project);
    CHECK(folderModeOf("custom") == FolderMode::Custom);
    CHECK(folderModeOf(" Custom ") == FolderMode::Custom);
    CHECK(folderModeOf("nonsense") == FolderMode::Project);

    CHECK(customFolderOf("").empty());
    CHECK(customFolderOf("  D:\\Work  ") == L"D:\\Work");
    CHECK(customFolderOf("\"D:\\My Work\"") == L"D:\\My Work");
    CHECK(customFolderOf("\"D:\\My Work") == L"\"D:\\My Work");     // an unpaired quote stays: it will not exist
    CHECK(customFolderOf("\"\"").empty());

    std::set<std::wstring> dirs = { L"D:\\Projects\\Song", L"C:\\Users\\u", L"E:\\Custom", L"\\\\srv\\share\\w" };
    auto isDir = [&](const std::wstring& p) { return dirs.count(p) > 0; };
    const std::wstring proj = L"D:\\Projects\\Song", home = L"C:\\Users\\u";

    // Follow the project: its folder; with none (or a deleted one) the user folder; with no user folder either, "".
    StartFolder f = chooseStartFolder(FolderMode::Project, L"E:\\Custom", proj, home, isDir);
    CHECK(f.path == proj && f.note == FolderNote::None);       // the custom text is ignored in Project mode
    f = chooseStartFolder(FolderMode::Project, L"", L"", home, isDir);
    CHECK(f.path == home && f.note == FolderNote::None);
    f = chooseStartFolder(FolderMode::Project, L"", L"D:\\Gone", home, isDir);
    CHECK(f.path == home && f.note == FolderNote::None);
    f = chooseStartFolder(FolderMode::Project, L"", L"", L"", isDir);
    CHECK(f.path.empty() && f.note == FolderNote::None);

    // Custom: an existing absolute folder wins over the project.
    f = chooseStartFolder(FolderMode::Custom, L"E:\\Custom", proj, home, isDir);
    CHECK(f.path == L"E:\\Custom" && f.note == FolderNote::None);
    f = chooseStartFolder(FolderMode::Custom, L"\\\\srv\\share\\w", proj, home, isDir);
    CHECK(f.path == L"\\\\srv\\share\\w" && f.note == FolderNote::None);
    // Custom but unusable (empty, missing, relative): the project's folder as in Project mode, and the note.
    f = chooseStartFolder(FolderMode::Custom, L"E:\\Missing", proj, home, isDir);
    CHECK(f.path == proj && f.note == FolderNote::CustomUnusable);
    f = chooseStartFolder(FolderMode::Custom, L"", proj, home, isDir);
    CHECK(f.path == proj && f.note == FolderNote::CustomUnusable);
    f = chooseStartFolder(FolderMode::Custom, L"Custom", proj, home, isDir);   // relative: never resolved against Cubase's folder
    CHECK(f.path == proj && f.note == FolderNote::CustomUnusable);
    f = chooseStartFolder(FolderMode::Custom, L"E:\\Missing", L"", home, isDir);
    CHECK(f.path == home && f.note == FolderNote::CustomUnusable);
    f = chooseStartFolder(FolderMode::Custom, L"E:\\Custom", proj, home, nullptr);
    CHECK(f.path.empty() && f.note == FolderNote::CustomUnusable);
}

void testRetryBudget()
{
    RetryBudget r(3, 30000);
    CHECK(r.take(0) && r.take(10) && r.take(20) && r.used() == 3);
    CHECK(!r.take(30));                                        // three in a row: give up
    RetryBudget q(3, 30000);
    CHECK(q.take(0) && q.take(10));
    q.up(100);                                                 // a page came up ...
    CHECK(q.take(200) && q.used() == 3);                       // ... and failed again at once: still counted
    CHECK(!q.take(300));
    q.up(1000);
    CHECK(q.take(31000) && q.used() == 1);                     // up for 30 s: counts from zero again
    CHECK(q.take(31010) && q.take(31020) && !q.take(31030));  // no up since: the count goes on
}

void testTabs()
{
    TabList l;
    CHECK(l.empty() && l.active() == 0 && l.size() == 0);
    int a = l.add(L"PowerShell");
    CHECK(a == 1 && l.active() == a && l.size() == 1);
    CHECK(l.titleOf(a) == L"PowerShell");                      // alone: the program's name
    int b = l.add(L"PowerShell");
    int c = l.add(L"tool");
    CHECK(b == 2 && c == 3 && l.active() == c);                // a new tab is active and goes to the end
    CHECK(l.titleOf(a) == L"PowerShell 1" && l.titleOf(b) == L"PowerShell 2");   // two alike: told apart by their ids
    CHECK(l.titleOf(c) == L"tool");
    CHECK(l.titleOf(99).empty());
    CHECK(l.indexOf(a) == 0 && l.indexOf(c) == 2 && l.indexOf(99) == -1);
    TabList names;
    names.add(L"pwsh");
    names.add(L"PWSH");                                        // names compare without case
    CHECK(names.titleOf(1) == L"pwsh 1" && names.titleOf(2) == L"PWSH 2");
    TabList blank;
    int u = blank.add();
    CHECK(blank.titleOf(u) == L"Terminal");                    // not named yet

    CHECK(l.select(a) && l.active() == a);
    CHECK(!l.select(99) && l.active() == a);
    l.select(b);
    CHECK(l.close(a) == b && l.size() == 2);                   // a tab that is not active closes: the active one stays
    CHECK(l.titleOf(b) == L"PowerShell");                      // no longer alike: the plain name again
    int d = l.add(L"cmd");                                     // ids are never reused
    CHECK(d == 4 && l.active() == d);
    l.select(b);
    CHECK(l.close(b) == c);                                    // the active one closes: the tab to its right takes over
    l.select(d);
    CHECK(l.close(d) == c && l.active() == c);                 // the last one closes: the tab to its left
    CHECK(l.close(99) == c && l.size() == 1);                  // a tab that is not there: nothing changes
    CHECK(l.close(c) == 0 && l.empty() && l.active() == 0);    // the last tab: none left
    CHECK(l.add(L"x") == 5);                                   // ids go on counting

    // What a restore needs lives in the spec.
    TabList r;
    int id = r.add(L"tool");
    TabSpec* sp = r.find(id);
    CHECK(sp && sp->shown == L"tool" && sp->command.empty() && sp->folder.empty());
    if (sp) { sp->command = L"tool --continue"; sp->folder = L"D:\\Work"; }
    const TabList& cr = r;
    CHECK(cr.find(id) && cr.find(id)->command == L"tool --continue" && cr.find(id)->folder == L"D:\\Work");
    CHECK(r.find(99) == nullptr);

    // Closing a tab asks first only when something would be lost.
    CHECK(!closeNeedsConfirm(false, true, 0));                 // nothing running
    CHECK(!closeNeedsConfirm(false, false, 0));                // a program that exited
    CHECK(!closeNeedsConfirm(true, true, 1));                  // the plain shell, idle
    CHECK(closeNeedsConfirm(true, true, 2));                   // the shell started something
    CHECK(closeNeedsConfirm(true, false, 1));                  // a program of the user's own choice
}

void testStripGeometry()
{
    CHECK(tabWidth(0, 8, 17) == kTabMinW);                     // short captions: the minimum
    CHECK(tabWidth(60, 8, 17) == 93);                          // caption + two paddings + the close cell
    CHECK(tabWidth(500, 8, 17) == kTabMaxW);                   // long ones: the maximum
    CHECK(clampScroll(-5, 300, 100) == 0);
    CHECK(clampScroll(150, 300, 100) == 150);
    CHECK(clampScroll(500, 300, 100) == 200);                  // never past the end of the group
    CHECK(clampScroll(40, 80, 100) == 0);                      // a group that fits does not scroll
    CHECK(scrollToShow(0, 0, 90, 100, 300) == 0);              // already in view: no move
    CHECK(scrollToShow(0, 150, 90, 100, 300) == 140);          // to the right of the view: its right edge at the view's
    CHECK(scrollToShow(200, 50, 90, 100, 300) == 50);          // to the left: its left edge at the view's
    CHECK(scrollToShow(0, 210, 90, 100, 300) == 200);          // the end of the group: clamped
    CHECK(scrollToShow(0, 40, 160, 100, 300) == 40);           // wider than the view: its left edge shows

    std::vector<float> w{ 100, 100, 100 };
    CHECK(shrinkTabs(w, 400, kTabSqueezeW) && w == std::vector<float>({ 100, 100, 100 }));   // room enough: unchanged
    w = { 100, 100, 100 };
    CHECK(shrinkTabs(w, 250, kTabSqueezeW) && w == std::vector<float>({ 83, 83, 83 }));      // equal tabs give up equally
    w = { 168, 64, 64 };
    CHECK(shrinkTabs(w, 200, kTabSqueezeW) && w == std::vector<float>({ 71, 64, 64 }));      // the widest gives up first
    w = { 100, 100, 100 };
    CHECK(!shrinkTabs(w, 150, kTabSqueezeW) && w == std::vector<float>({ 54, 54, 54 }));     // not even at the minimum: scrolls
    w = { 90, 90, 90 };
    CHECK(shrinkTabs(w, 3 * 54 + 1, kTabSqueezeW) && w == std::vector<float>({ 54, 54, 54 })); // exactly the minimum fits

    std::vector<float> xs{ 0, 60, 120, 180 }, ws{ 60, 60, 60, 60 };
    CHECK(stepScroll(xs, ws, 0, 100, 241, 1) == 20);           // next: the first tab cut off at the right shows in full
    CHECK(stepScroll(xs, ws, 20, 100, 241, 1) == 80);
    CHECK(stepScroll(xs, ws, 141, 100, 241, 1) == 141);        // at the end: stays
    CHECK(stepScroll(xs, ws, 20, 100, 241, -1) == 0);          // previous: the tab cut off at the left, at its left edge
    CHECK(stepScroll(xs, ws, 80, 100, 241, -1) == 60);
    CHECK(stepScroll(xs, ws, 0, 100, 241, -1) == 0);
}

} // namespace

void testStoredSet()
{
    // write -> parse round trip, with characters JSON must escape and non-ASCII text
    StoredSet w;
    w.active = 1;
    w.tabs.push_back({ L"", L"E:\\Work\\Cubays-E", L"PowerShell" });
    w.tabs.push_back({ L"tool --continue", L"D:\\\u7f16\u66f2 \"x\"", L"tool" });
    std::string j = writeStoredSet(w);
    CHECK(j.find("\"v\":1") != std::string::npos && j.find("\"tabs\":[") != std::string::npos);
    StoredSet r;
    CHECK(parseStoredSet(j, r));
    CHECK(r.active == 1 && r.tabs.size() == 2);
    CHECK(r.tabs.size() == 2 && r.tabs[0].command.empty() && r.tabs[0].folder == w.tabs[0].folder && r.tabs[0].shown == L"PowerShell");
    CHECK(r.tabs.size() == 2 && r.tabs[1].command == L"tool --continue" && r.tabs[1].folder == w.tabs[1].folder && r.tabs[1].shown == L"tool");

    // the sid of the writing set round-trips; a file without one reads as empty
    CHECK(r.sid.empty());
    w.sid = "1a2b-3c-1";
    StoredSet withSid;
    CHECK(parseStoredSet(writeStoredSet(w), withSid) && withSid.sid == "1a2b-3c-1" && withSid.tabs.size() == 2 && withSid.active == 1);

    // an emptied zone is a valid set with no tab
    StoredSet none;
    StoredSet back;
    back.tabs.push_back({ L"x", L"y", L"z" });
    CHECK(parseStoredSet(writeStoredSet(none), back) && back.tabs.empty() && back.active == 0);

    // a file written by hand or by a later version: the fields it has are read, the rest is empty or clamped
    StoredSet h;
    CHECK(parseStoredSet("{\"v\":1,\"active\":7,\"tabs\":[{\"dir\":\"C:\\\\a\"},5,{\"name\":3,\"extra\":[1,{\"q\":2}]}]}", h));
    CHECK(h.tabs.size() == 2 && h.active == 1);                  // active clamped; the number entry skipped
    CHECK(h.tabs.size() == 2 && h.tabs[0].folder == L"C:\\a" && h.tabs[0].command.empty() && h.tabs[1].shown.empty());
    StoredSet neg;
    CHECK(parseStoredSet("{\"v\":1,\"active\":-3,\"tabs\":[{}]}", neg) && neg.active == 0 && neg.tabs.size() == 1);

    // too many tabs: cut
    std::string many = "{\"v\":1,\"active\":0,\"tabs\":[";
    for (int i = 0; i < kStoredMaxTabs + 5; ++i) many += (i ? ",{}" : "{}");
    many += "]}";
    StoredSet m;
    CHECK(parseStoredSet(many, m) && (int)m.tabs.size() == kStoredMaxTabs);

    // a damaged file never half-applies: false, and `out` keeps what it had
    StoredSet keep;
    keep.tabs.push_back({ L"k", L"k", L"k" });
    const char* bad[] = { "", "   ", "not json", "[]", "{}", "{\"v\":2,\"tabs\":[]}", "{\"tabs\":[]}", "{\"v\":1}",
                          "{\"v\":1,\"tabs\":5}", "{\"v\":1,\"tabs\":[{\"dir\":\"C:", "{\"v\":1,\"tabs\":[{}", "{\"v\":1,\"tabs\":{}}",
                          "\"{\\\"v\\\":1}\"" };
    for (const char* b : bad) {
        StoredSet o = keep;
        CHECK(!parseStoredSet(b, o));
        CHECK(o.tabs.size() == 1 && o.tabs[0].shown == L"k");
    }

    // the folder of a restored tab: saved when it exists, else the start folder with the note, nothing saved = no note
    auto isDir = [](const std::wstring& p) { return p == L"E:\\here" || p == L"C:\\start"; };
    StartFolder fb;
    fb.path = L"C:\\start";
    StartFolder f1 = chooseRestoredFolder(L"E:\\here", fb, isDir);
    CHECK(f1.path == L"E:\\here" && f1.note == FolderNote::None);
    StartFolder f2 = chooseRestoredFolder(L"E:\\gone", fb, isDir);
    CHECK(f2.path == L"C:\\start" && f2.note == FolderNote::SavedMissing);
    StartFolder f3 = chooseRestoredFolder(L"", fb, isDir);
    CHECK(f3.path == L"C:\\start" && f3.note == FolderNote::None);
    StartFolder fbNote = fb;
    fbNote.note = FolderNote::CustomUnusable;
    CHECK(chooseRestoredFolder(L"", fbNote, isDir).note == FolderNote::CustomUnusable);   // the fallback's own note stays
    CHECK(chooseRestoredFolder(L"E:\\here", fbNote, isDir).note == FolderNote::None);     // a usable saved folder needs none

    // ids from the caller keep several lists apart; titles number by the list's own count
    TabList a, b;
    int a1 = a.add(L"PowerShell", 10);
    int b1 = b.add(L"PowerShell", 11);
    int b2 = b.add(L"PowerShell", 12);
    CHECK(a1 == 10 && b1 == 11 && b2 == 12 && b.active() == 12);
    CHECK(a.titleOf(a1) == L"PowerShell" && b.titleOf(b1) == L"PowerShell 1" && b.titleOf(b2) == L"PowerShell 2");
}

void testPopOutWindow()
{
    int user = 0;
    CuCanvasClass zone{};
    zone.user = &user;
    zone.paint = [](void*, CuCanvas) {};
    CuCanvasClass w = windowCanvasClass(zone, [](void*, CuCanvas, int) {});
    CHECK(w.user == zone.user && w.paint == zone.paint && w.focus && w.key);
    CHECK(!zone.key && !zone.focus);             // the zone's canvases stay as they were
    // Space, Enter, Ctrl+Z, a release and a typed character all stay in the window
    const CuKeyEvent keys[] = { { 1, 0x20, 0, 0 }, { 1, 0x0D, 0, 0 }, { 1, 'Z', 0, CU_MOD_CTRL }, { 0, 0x20, 0, 0 }, { 1, 0, 'a', 0 } };
    for (const CuKeyEvent& k : keys) CHECK(w.key && w.key(w.user, nullptr, &k) == 1);

    CHECK(dockAfterProjectClose(true, true, true));
    CHECK(!dockAfterProjectClose(true, false, true));   // another project closed: the window keeps its tabs
    CHECK(!dockAfterProjectClose(false, true, true));   // docked already
    CHECK(!dockAfterProjectClose(true, true, false));   // the owned window went with its owner
}

int main()
{
    testPath();
    testCommand();
    testFontSize();
    testFind();
    testCommandLine();
    testFallback();
    testEnvironment();
    testJson();
    testUtf();
    testClipboard();
    testFaultGuard();
    testDefaultShell();
    testStartFolder();
    testRetryBudget();
    testTabs();
    testStoredSet();
    testStripGeometry();
    testPopOutWindow();

    std::printf("terminal-selftest: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}

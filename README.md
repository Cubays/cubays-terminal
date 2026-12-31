# Terminal

English | [简体中文](README.zh-CN.md) | [繁體中文](README.zh-TW.md) | [日本語](README.ja.md)

Intro page with short demos: <https://cubays.github.io/cubays-terminal/>

Real terminals as tabs, in the Lower Zone and the Right Zone at the same time.

## What it does

Adds a **Terminal** tab to the Cubays tab of the Project window's Lower Zone and Right Zone, both at once (with Terminal
enabled the Right Zone always gets a Cubays tab; there is no Location choice on Settings > Mods). Each zone holds real
terminals, as many as you open, that start your system shell in the project's folder. Type any program in the Start
command setting (`pwsh`, `cmd /k`, a command-line tool) and they start that instead.

## Install

Needs Cubase 16.0.10, Cubays 1.2.0 or later, the Microsoft Edge WebView2 Runtime (part of Windows 11) and
Windows 10 1809 or later (ConPTY). Install the mod from Settings > Mods and enable it.

Terminal is not affiliated with Steinberg. A licensed Cubase is required; neither Terminal nor Cubays touches Cubase's licensing.

Bundled: xterm.js 6.0.0 and @xterm/addon-fit 0.11.0 (MIT), the WebView2 loader from the WebView2 SDK 1.0.4370.26
(BSD); their licences are in `licenses\`.

## Usage

- **Tabs** — a strip like Cubase's own buttons: one tab per terminal, **+** opens a new one (it starts as the settings
  say), **×** on a tab closes it. Each tab keeps its own session, output and scrollback; switching tabs loses nothing.
  The Lower Zone and the Right Zone each have their own tabs. In a narrow zone the tabs squeeze (their captions get
  shortened, the pointer shows the whole one); when they still do not fit, a **◀ ▶** pair after the **+** steps
  through them, and the wheel or a sideways swipe over the strip scrolls it. A selected tab always scrolls into view.
- **Closing** — a plain shell closes at once. When a program is running in it (a command-line tool, a build, anything the
  shell started), the first click on **×** turns it orange and the second one closes the tab and ends the program.
  The last tab can be closed too: the zone then says so, and **+** opens a terminal again.
- **Title** — the program's name (`PowerShell`, `pwsh`, `cmd`, ...); two tabs of the same program are numbered
  (`PowerShell 1`, `PowerShell 2`). Pointing at a tab shows its program and folder.
- **Toolbar** — right of the tabs, the active terminal's program and folder; at the far right **↗ Open in Separate
  Window** (Cubase's own control) moves that zone's terminals, strip and all, into a floating window ("Terminal - Lower
  Zone" or "Terminal - Right Zone"), **↙** in that state (or closing the window) puts them back. The same sessions
  move: nothing restarts.
- **Folder** — a new terminal starts in the current project's folder, or in your user folder when no saved project is
  open; the **Start folder** setting can name another folder.
- **Colours** — the terminal follows Settings > Appearance (field background, text colour); the font is monospaced
  (Cascadia Mono, then Consolas; CJK text in Microsoft YaHei).

| Key / gesture | Effect |
|---|---|
| Typing | goes to the program in the terminal only; Cubase's key commands do not fire while the terminal has focus |
| Click outside the terminal | Cubase's key commands work again |
| Ctrl+C with a selection, Ctrl+Shift+C | copy (Ctrl+C without a selection is sent to the program) |
| Ctrl+V, Ctrl+Shift+V, Shift+Insert | paste |
| Right click | copy the selection, or paste when nothing is selected |
| Tab | stays in the terminal (completion) |
| Enter after the program exited | starts it again, in that tab (there is no restart button) |

Browser keys (F5, Ctrl+R, Ctrl+F, F12, zoom) do nothing.

**Tabs follow the project.** Every project window has its own tab set per zone. The set is stored in the project's local data (this computer only, never in the project folder: the
data is personal) at every change: the order, each tab's start command, folder and program name, and the active tab.
Opening the project again, also after a restart of Cubase, restores them; each tab starts a new session in its saved
folder when it is shown, and the old output is not restored. A saved folder that is gone is replaced by the Start
folder, and the toolbar says "Saved folder not found". Closing a project ends its sessions. A project that was never
saved has one plain set that is stored once the project is saved. Settings > Mods lists Terminal under "Clear for This
Project" / "Clear for All Projects" once it has stored something; clearing forgets the stored sets and leaves the open
tabs as they are. Cubase can write data only for its active project: a change to the tabs of another open project is
stored when that project becomes the active one (and is lost if it is closed first), and a set never overwrites tabs
that another project stored.

**Finding the program.** Cubase may have been started before a program was installed, so the PATH is read fresh
from the registry (machine, then user, then what Cubase inherited), plus `%USERPROFILE%\.local\bin`, the per-user
bin folder that command-line installers such as pipx and uv use. `.exe`, `.com`, `.bat` and `.cmd` are found. When
the command is not found, Windows PowerShell starts instead and prints a line naming it and pointing at the Start
command setting.

A start command with a relative folder part (`.\tools\run.cmd`) is taken from the session's folder. The start
command itself is never taken from the current folder by bare name, and relative PATH entries are dropped. The
session runs with `NoDefaultCurrentDirectoryInExePath=1`, so `cmd.exe` (and a `.cmd` launcher such as the ones
npm installs) and programs that use Windows' own lookup do not pick up a `node.exe` or `git.exe` lying in the project
folder. Programs with a lookup of their own may ignore it (older Node.js / libuv, Python's `shutil.which` before 3.12,
Bun). Type `.\name` to run something from the current folder. Still, a project folder from someone else is the folder
the program works in: treat it as you would when opening a terminal there.

**Session lifetime.** Switching tabs or sub-tabs, switching or closing the zone and popping out / back keep every
session running (hidden while nothing shows it). Quitting Cubase ends the programs and everything they started (a job
object; no question asked). Turning the mod off, a hot reload or an update ends the sessions and the open tabs (the
next start restores the stored set); one terminal per zone starts fresh when the tab shows again. Each open project
has its own tabs in each zone: going to another project's window shows that project's tabs, and the sessions of the
other projects keep running.

Everything the program starts belongs to its tab's session, windows included: a browser it opens (only
when no browser was running yet), an editor started with `code`, a GUI tool. Those close together with the session
(closing the tab, program restart, mod reload, Cubase quit). Start long-lived apps from outside the terminal.

## Settings

Settings > Mods, stored in `%APPDATA%\Cubays\settings\terminal.json`.

| Setting | Default | Takes effect |
|---|---|---|
| **Start command** | empty | at the next terminal you open with **+**, and when a program that exited is started again: press Enter in its tab. Empty = PowerShell: `pwsh` (PowerShell 7) when it is installed, else Windows PowerShell. Any program works. Arguments allowed (`cmd /k`, `pwsh -NoProfile`); a path with spaces goes in quotes. |
| **Start folder** | Follow the current project | same moments as the start command. *Follow the current project*: the active project's folder, or your user folder when no saved project is open. *Custom folder*: the folder in **Custom folder path**. |
| **Custom folder path** | empty | the full path used when Start folder is *Custom folder* (`D:\Work`; quotes around it are removed). When it is empty, not a full path or not an existing folder, the session starts in the project's folder as above, and the toolbar adds "Custom start folder not found" (or "not set") after the folder (when the strip has room for it). |
| **Font size** | 13 px (8..32) | at once |

## Limits

- With a Start command of `pwsh` or `cmd` typed in, a tab counts as a program: closing it always asks, even when idle.
  A long job inside the default PowerShell (one process, such as a script) closes without asking.
- Two Cubase processes at the same time each get their own terminals but share one WebView2 data folder; when both
  zones start together, the second zone's terminal can stay blank until its zone is resized. When the shared folder
  cannot be used (held by the other Cubase), this one retries once in its own folder
  (`%LOCALAPPDATA%\Cubays\webview2-<pid>`, removed at a later start once that Cubase has ended).
- The open tabs are lost when the mod is reloaded or turned off (the next start restores the stored set); a tab's own
  text output is never stored.
- If the mod's own code faults while handling the terminal page (a bad call it makes into Windows or the MSVC runtime
  included), it ends all sessions' processes at once and leaves the tab empty until the mod is reloaded (Settings >
  Mods, or a restart); a fault in other code on that path (Cubays, WebView2) is left to Cubase, as if the mod had no
  guard.
- If the terminal view itself keeps failing (WebView2's page or browser process ending three times in a row), the tab
  says so and stays closed until the mod is reloaded; the program keeps running, hidden.
- If Cubays itself turns the mod off after a fault, the mod gets no chance to clean up: the session keeps running,
  hidden, until Cubase exits, and then it ends with Cubase.
- Everything a tab's program starts closes with the tab, windows included (an editor started with `code`, a GUI
  tool). Start long-lived apps from outside the terminal.
- With several projects open, a change to the tabs of a project that is not the active one is stored only when that
  project becomes active. Close it first and the change is lost.

If one of these gets in your way, [open an issue](https://github.com/Cubays/cubays-terminal/issues). Fixes are welcome as a pull request; the [contribution guide](https://github.com/Cubays/cubays/blob/main/CONTRIBUTING.md) says what to send.

## Changelog

See [CHANGELOG.md](CHANGELOG.md).

## Building

Not affiliated with Steinberg. A licensed Cubase is required, and so is Cubays (the mod loader); this repository
contains neither, it builds only the mod. Cubays never touches Cubase's licensing.

Needs Windows x64, Visual Studio 2022 with the C++ workload (MSVC x64) and CMake 3.21 or newer. In an "x64 Native
Tools" prompt (or any shell where `cl` and `nmake` work):

```
cmake -S . -B build -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
```

The staged mod folder (`mod.json`, `terminal.dll`, `CHANGELOG.md`, `CHANGELOG.zh-CN.md`, `ui\`, `licenses\`) and `terminal-1.2.1.zip` come out in `dist\`. To install, copy
`dist\terminal` to `%APPDATA%\Cubays\mods\terminal`, or use Cubays' "Install .zip". The mod is built against the Cubays mod
SDK in `sdk/` (MIT); `sdk/CUBAYS_VERSION` names the Cubays version that copy came from. The guide for mod authors is `sdk/docs/MODS.md` (task index: `sdk/docs/API-INDEX.md`).

The configure step downloads the WebView2 SDK package from nuget.org and checks its SHA-256 (offline: `-DTERMINAL_WEBVIEW2_NUPKG=<path to Microsoft.Web.WebView2.1.0.4370.26.nupkg>`). `terminal-selftest` runs after every build; a failed check fails the build. The terminal page uses xterm.js and its fit addon (MIT, in `third_party/` with their licenses; see `THIRD_PARTY_NOTICES.txt`).

English | [简体中文](CHANGELOG.zh-CN.md) | [繁體中文](CHANGELOG.zh-TW.md) | [日本語](CHANGELOG.ja.md)

# Changelog

## 1.2.1 - 2026-12-23

### Changed
- Shorten the descriptions of the mod and its settings; the details are in the README
- With Cubays 1.3.0, the pop-out window has its own taskbar button and stays when the project window is minimised

## 1.2.0 - 2026-12-19

### Changed
- Require Cubays 1.2.0 or later

## 1.0.1 - 2026-12-18

### Fixed
- Load on newer Cubase builds once Cubays supports them

## 1.0.0 - 2026-12-18

_First stable release._

### Changed
- Require Cubays 1.0.0 or later
- Keep the Terminal tab and the pop-out window titles in English ("Terminal") when Cubase runs in another language

## 0.3.0 - 2026-12-05

### Changed
- Keep the tabs per project: each open project window has its own tabs in each zone, and they come back when the project is opened again (also after restarting Cubase): the order, each tab's command, folder and name, and the active tab; each tab starts a new session in its saved folder, old output is not restored. Needs Cubays 0.9.0. The data stays on this computer and can be cleared on Settings > Mods
- **Breaking:** Show the Terminal in the Lower Zone and the Right Zone at the same time, each with its own terminals, instead of in one zone chosen on Settings > Mods; the Location choice is gone, nothing to migrate. With Terminal enabled, the Right Zone now always has a Cubays tab
- Replace the toolbar with a tab strip in Cubase's button style: the running program and its folder now sit to the right of the tabs
- Show the tab strip and the dock button in the pop-out window too; it holds all of that zone's terminals, and the two windows are titled "Terminal - Lower Zone" and "Terminal - Right Zone"

### Added
- Open several terminals as tabs in a zone: **+** opens a new one in the Start folder with the Start command, **×** closes one; each tab keeps its own session, output and scrollback
- Ask before closing a tab whose program is still running: the first click on **×** turns it orange, the second closes the tab and ends the program
- Number tabs of the same program (`PowerShell 1`, `PowerShell 2`) and show a tab's program and folder when you point at it
- Squeeze the tabs in a narrow zone and step through the rest with a ◀ ▶ pair; the wheel or a sideways swipe scrolls the strip

## 0.2.0 - 2026-12-04

### Changed
- **Breaking:** Start a shell instead of a fixed program when the Start command is empty: pwsh when it is installed, else Windows PowerShell. To keep that program, type its name in the Start command setting
- Point to the Start command setting in the line shown when a start command is not found

### Added
- Add a Start folder setting: follow the current project (as before) or use a custom folder; a custom folder that is empty or missing falls back to the project's folder and the toolbar says so

## 0.1.2 - 2026-12-03

### Fixed
- Start the program at the terminal's real size when the terminal page loaded while another tab was in front, instead of a wrong size that changes at once
- Measure the terminal only once it has its new size when it shows again
- Stop reloading the terminal page without end when it keeps crashing, and say so in the tab instead of leaving it blank
- Rebuild the terminal view only once when WebView2 reports its end twice
- Paste clipboard text from other programs safely when it has no end marker
- Keep the terminal's crash protection current as Windows modules load and unload, and keep it working when almost no stack is left
- Log when the stack's guard page cannot be restored after a stack overflow

## 0.1.1 - 2026-12-03

### Fixed
- Keep Cubase responsive when the terminal itself faults: the program and everything it started end at once, with no wait
- Let a fault outside the terminal's own code (Cubays, WebView2) reach Cubase's own crash handling instead of hiding it
- Keep Cubase running after a stack overflow the terminal caught, so a second one is caught as well
- Keep the program's size when the terminal page reloads while another tab is in front: it gets the right size and redraws when the terminal shows again

## 0.1.0 - 2026-12-03

_Initial release._

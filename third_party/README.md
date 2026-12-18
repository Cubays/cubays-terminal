# Third-party files of the Terminal mod

Copied unchanged; each ships with the mod together with its licence (staged into `licenses\`).

| Folder | What | Version | Source | Licence |
|---|---|---|---|---|
| `xterm\` | `xterm.js`, `xterm.css` (from `lib\`, `css\`) | @xterm/xterm 6.0.0 | npm `@xterm/xterm` | MIT, `xterm\LICENSE` |
| `addon-fit\` | `addon-fit.js` (from `lib\`) | @xterm/addon-fit 0.11.0 | npm `@xterm/addon-fit` | MIT, `addon-fit\LICENSE` |
| `webview2\` | `LICENSE.txt`, `NOTICE.txt` of the WebView2 SDK | Microsoft.Web.WebView2 1.0.4370.26 | nuget.org | BSD-3-Clause, `webview2\LICENSE.txt` |

The WebView2 SDK itself (headers and `WebView2LoaderStatic.lib`, linked into `terminal.dll`) is not in the repository:
CMake downloads the NuGet package at configure time and checks its SHA-256
(`1C0DACAC84B70109B3FD42F90C53A0BA942ABC3A87590D7A4E0CCD86E4A06CF4`). Offline, point
`TERMINAL_WEBVIEW2_NUPKG` at a local copy of `Microsoft.Web.WebView2.1.0.4370.26.nupkg` (or `.zip`).

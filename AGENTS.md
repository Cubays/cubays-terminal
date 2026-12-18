# Terminal — developer notes

Debugging: with `CUBAYS_TERMINAL_DEBUG_PORT=<port>` in Cubase's environment the page opens the DevTools protocol on
`localhost:<port>` (tests drive the terminal through it); the mod logs a warning when it does. The variable is not
passed on to the session. It can also be the reason the shared WebView2 data folder cannot be reused by a second
Cubase (different browser options), which then falls back to its own `webview2-<pid>` folder.

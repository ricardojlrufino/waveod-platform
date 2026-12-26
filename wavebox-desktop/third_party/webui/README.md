# WebUI 2.5.0-beta.3

https://github.com/webui-dev/webui, tag `2.5.0-beta.3` (commit `fd716ddcac980eee9f8f0c6fb6a94a240343fad0`), MIT (`LICENSE`).
It opens the web editor in a window of the browser that is installed (`src/platform/desktop/browser.c`).

The files are the original ones, unchanged: what the library needs to build on Linux, with CivetWeb (MIT, its notice at the
top of `src/civetweb/civetweb.c`). Left out: the examples, the tests, the C++ header, the bridge's sources and
`src/webview/` (Windows needs its `WebView2.h` to compile).

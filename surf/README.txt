surf

A keyboard-driven X11 browser using the Chromium Embedded Framework C API.
The page occupies the window until a prompt, completion or message appears.

Build

Install GTK 3, Xlib, pkg-config and a Linux X11 CEF distribution supporting
API 15800. Set CEFINC and CEFLIB in config.mk for the headers and runtime.
CEFLIB must contain libcef.so, the Chromium resources and locales. Keep
Chromium's sandbox available. No C++ wrapper or WebKit build is needed.

Install safecc from https://github.com/safe-c-project/safe-c/releases
(tested with 0.5.32). The Makefile uses Safe C for keys, search and marks,
extension management and page actions. GLib ownership contracts live in
types/. Functions marked __unsafe cross library boundaries. The GTK, X11
and CEF host in surf.c uses the system C compiler.

    make clean
    make
    make check
    make install PREFIX="$HOME/.local"

Edit config.h to change keys and engines.h to change searches. Keep
config.def.h in sync with the distributed defaults. Run man surf for
commands and options.

Examples

    surf https://surf.suckless.org/
    surf 'wiki Chromium'
    surf 'gh browser'

Press o to open a URL or search. Kagi is the default. Use t for a new tab,
m to name a quickmark, go to recall one, or / to find text on the page.
Tab and Shift-Tab cycle matches. Escape returns to browsing.

Extensions

Use unpacked Chromium extensions from trusted sources. In Surf type
:ext add /absolute/path/to/reader and press Enter. Restart Surf. The
directory basename is the name for :ext disable reader, :ext enable reader
and :ext remove reader. The files stay in their original directory.
:ext list reports the configuration for the next launch. Chromium validates
manifests at startup. No toolbar, extension popup or store installer is
provided. Content scripts can run in the page. Availability of other
extension APIs depends on CEF.

Data

Surf reads qutebrowser quickmarks and bookmarks without writing to them.
Surf writes its own files under $XDG_CONFIG_HOME/surf and Chromium uses
$XDG_DATA_HOME/surf/cef. A second launch opens a tab in the running profile.
The private-window commands delegate to the existing qutebrowser profiles.

MIT. See ../LICENSE.

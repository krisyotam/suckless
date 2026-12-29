surf

A keyboard-driven X11 browser using the Chromium Embedded Framework C API.
The page occupies the window until a prompt, completion or message appears.

Build

Install GTK 3, Xlib, SQLite 3, pkg-config and a Linux X11 CEF distribution supporting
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
m to name a quickmark, ,q to recall one, B to load one in a new tab,
or / to find text on the page. go edits the current URL.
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
The history menu reads qutebrowser's completion database read-only.
Ctrl-P and Ctrl-N recall previous commands and Ctrl-W removes a word.
The Folio light and dark palettes follow _SRS_APPEARANCE on the X root
window. The ,dm shortcut independently toggles forced page darkening.
Use xb, xt or xx to show the status line, tab list or both below the page.

Private windows

    surf -P incog
    surf -P tor
    surf -P i2p

:incog, :tor and :i2p launch separate Surf processes. Private windows use
temporary profiles in /dev/shm, omit normal sessions, URL and command
history, and do not load normal extensions. A normal exit deletes the
temporary profile. A crash can leave files behind. Explicit downloads,
external programs and proxy daemons can have their own persistent state.

Tor uses the local qutebrowser.torrc on 127.0.0.1 port 9052. I2P uses
i2pd/qutebrowser.conf on port 4444. These windows disable JavaScript by
default. :js toggles it for the current site. The gray incognito window
opens with JavaScript enabled. The Tor and I2P palettes use purple.

The proxy modes require the corresponding local daemon and configuration.
The optional qutebrowser/harden.js and tor-fonts.conf are read locally.
A failed proxy connection may require a reload while the daemon starts.
This is Chromium with a proxy. For anonymity use Tor Browser.

Page styles

The five style shortcuts load Solarized Everything CSS from the existing
qutebrowser checkout or $XDG_CONFIG_HOME/surf/styles/NAME-all-sites.css.
Source: https://github.com/alphapapa/solarized-everything-css
The files are separate from this repository. The external helper shortcuts
use the existing user-installed programs. No password store is imported.

MIT. See ../LICENSE.

surf

A keyboard-driven X11 browser using the Chromium Embedded Framework C API.
The top strip holds tabs on the left and extension icons on the right.
Press xt to hide or restore it. Ctrl-p pins the current tab as an icon.
Click a tab to select it or drag it to change its position. Pinned tabs
stay together on the left. Press d to close the current tab or middle-click
a regular tab to close it. Prompts and search stay below the page.

Build

Install GTK 3, GLib 2.80 or later, JSON-GLib, Xlib, SQLite 3, pkg-config
and a Linux X11 CEF distribution supporting API 15800. Set CEFINC and
CEFLIB in config.mk for the headers and runtime.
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
The open menu lists search engines first, then quickmarks, bookmarks,
history and matching file paths. Tab and Shift-Tab cycle matches.
Ctrl-Tab and Ctrl-Shift-Tab jump between groups. Escape returns to
browsing. Use wo to open in a new window or xo for a background tab.
Use T for tabs in this window and gt for tabs in every normal window.
Pause after the first key of a chord to see the matching bindings.

Press Ctrl-n or type :window for a new normal window. Each window has
its own tabs and pins. Normal windows share cookies, logins and
extensions. Ctrl-Shift-n opens a private window. Use :q to close
the current window.

When Surf starts, it reopens the last normal session. A URL supplied
at launch opens in an additional tab. Surf also saves a recovery copy
after tab changes in case the desktop shuts down before Surf can quit.

After installing an update, type :restart to run the new binary.
Surf restores each window's tabs in order, including pins and selection.
Pinned tabs and the selected tab load immediately. Other restored tabs
keep their titles and load on first use. Pin a page if it should receive
notifications as soon as Surf starts. Tabs opened in the background
during browsing still load immediately.
Pages load again, so save unfinished edits and let downloads finish first.
Private windows do not save sessions and cannot use :restart.
Use :reload to refresh only the current page.

Extensions

Surf pins new Chrome Web Store extensions to the right of the tabs.
Use "Pin to toolbar" in the extension's details at chrome://extensions
to hide or restore an icon. These changes take effect immediately.

For unpacked extensions, use trusted sources. The registry is
$XDG_CONFIG_HOME/surf/extensions (normally ~/.config/surf/extensions).
Each INI group has an absolute path and an enabled boolean. The directory
must contain manifest.json. The directory basename becomes the name.

    :ext add /absolute/path/to/reader
    :ext list
    :ext disable reader
    :ext enable reader
    :ext remove reader

Use ,e to list entries, ,E for the command prompt and ,A to add a folder.
A plus or minus shows the setting for the next launch. Quit all ordinary
Surf windows and restart to apply changes. Removing a registration leaves
the files on disk. Unpacked copies need to be updated separately.

Click an icon to open its declared popup. Escape or a click outside closes
it. Right-click opens options, or Chromium's details for the extension if
it has no options page. A left click on a background-only extension does the
same. The popup uses the current profile. Surf does not synthesize an
extension action event or a temporary activeTab permission. Some extensions
depend on those Chrome UI features. No extensions load in private windows.

Data

Surf reads qutebrowser quickmarks and bookmarks without writing to them.
Surf writes its own files under $XDG_CONFIG_HOME/surf and Chromium uses
$XDG_DATA_HOME/surf/cef. If Surf is already running, surf opens a new window
and surf URI opens a tab in the active window.
The open menu reads qutebrowser's completion database read-only.
In the prompt, Ctrl-p and Ctrl-n recall commands. Ctrl-w removes a word.
Type :theme to switch between the light and dark states of Folio in all
normal windows. Use :theme light or :theme dark to set a state directly.
Surf remembers the choice. Use :theme auto to follow _SRS_APPEARANCE on
the X root window again. The ,dm shortcut controls forced page darkening
independently.
Use xb for the bottom status line, xt for the top strip and xx for both.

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

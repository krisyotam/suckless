# Quickshell top bar

A 34 pixel translucent top bar for Kris's dwm on X11. One panel is created
per monitor. The focused monitor also hosts the StatusNotifier system tray.

The bar starts automatically through dwm's anybar integration. Run
`~/.local/bin/dwm-topbar` to start it manually. Quickshell watches its QML
files and reloads visual edits automatically.

Requires Quickshell with X11 support, python-xlib, Inter, Symbols Nerd Font,
and Picom for transparency. The canonical Picom config in `~/src/dots`
enables background blur only for Quickshell windows. Volume uses wpctl;
network settings use `st -e nmtui`.

Controls:

- Click a number to switch tags; right-click to toggle it in the view.
- Shift-click a number to move the selected window to that tag;
  Shift-right-click toggles that tag on the window.
- Click the layout icon to cycle forward; right-click to cycle backward.
- Super+B retains dwm's normal bar toggle.
- Click the Apple icon for applications and system actions.
- Click sound for volume controls, right-click to mute, or scroll to adjust.
- Click the network icon for network settings and search for dmenu.
- Click outside a popup to dismiss it.

`QUICKSHELL_PATCH` exports `_DWM_QUICKSHELL_STATE` as CARDINAL data:
version, tag count, record width, then one 12-field record per monitor:
number, x, y, width, height, viewed tags, occupied tags, urgent tags,
layout index, bar visibility, selected client XID, focused-monitor flag.
State is published only when it changes. The Python bridge also watches
selected-window properties for title changes and checks system status
every three seconds.

`_DWM_QUICKSHELL_COMMAND` is a root-window ClientMessage with format 32.
Its fields are command, monitor number, value, 0, 0. Commands 1 through 6
are view, toggleview, tag, toggletag, cyclelayout, and togglebar. Tag values
are bitmasks. Commands are validated and use dwm's existing functions.
The patch requires `BAR_ANYBAR_PATCH` and `CYCLELAYOUTS_PATCH`.

The integration was checked on an isolated Xvfb display: automatic startup,
panel placement and reserved space, real QML tag clicks, moving windows,
multi-tag views, layout cycling, bar toggling, popup dismissal, and a
seamless dwm reload preserving clients and tags with exactly one panel.

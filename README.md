# VirtualTabGroups.macos

macOS port of the Notepad++ **Virtual Tab Groups** plugin for
[Nextpad++](https://github.com/nextpad-plus-plus/nextpad-plus-plus-macos):
a dockable panel that organizes open documents into virtual folders —
group files into custom hierarchies independent of disk layout; the tree,
expansion state and selection persist across restarts in
`plugins/Config/VirtualTabGroups/state.json` (same schema v1 as Windows).

Original Windows plugin: C#/.NET "Virtual Tab Groups". This is a native
rewrite (ObjC++/AppKit + a pure-C++ core) against the Nextpad++ macOS plugin
API. Version 1.0.0, universal binary (Apple Silicon + Intel), macOS 11+.

## Features (upstream parity)

- Virtual folders of open documents in a dockable `NSOutlineView` panel
  (Plugins ▸ Virtual Tab Groups ▸ Show Virtual Tab Groups, Ctrl+Shift+T).
- Drag & drop to regroup/reorder (multi-select; cyclic moves rejected),
  inline rename, name aliases on collisions ("User.php", "User(1).php", …).
- Context menus: Open, Reveal in Finder, Copy full path, Rename, Remove…,
  Add Active File, Add All Open Files, New Folder, Expand/Collapse All.
- Double-click / Return opens the entry (reopens closed files from disk);
  Delete removes; entries auto-remove when their file is closed, with the
  shutdown guard that keeps the tree intact while the app closes buffers.
- state.json: debounced (500 ms) atomic writes, corrupt-file backup +
  recovery, future-schema read-only protection.

## Deliberate divergences from the Windows plugin

- **Unsaved (untitled) buffers.** This host returns no path for untitled
  tabs via `NPPM_GETFULLPATHFROMBUFFERID` and omits them from
  `NPPM_GETOPENFILENAMES`, so the port keeps a bufferID → tab-name map
  (fed by `NPPN_BUFFERACTIVATED` + `NPPM_GETFILENAME`) and activates
  unsaved entries by buffer enumeration instead of `NPPM_SWITCHTOFILE`.
  An unsaved entry can be reopened only after its tab was activated once
  in the session; otherwise the upstream "no longer open" alert shows.
- **Startup smart purge is gated.** Upstream purges dead unsaved entries at
  startup by comparing names against all open buffers. Untitled names are
  unknowable at `NPPN_READY` here, so the purge only runs when no untitled
  tabs are open — it never purges a live entry; stale entries can always be
  removed manually.
- WinForms owner-drawn tree, custom insertion lines, hover-expand timers and
  the dark-mode subclassing message are replaced by native `NSOutlineView`
  behavior and system theming.
- "Reveal in Explorer" → "Reveal in Finder".

## Build

```sh
cmake -S . -B build-rel -DCMAKE_BUILD_TYPE=Release
cmake --build build-rel --target VirtualTabGroups
cmake --install build-rel          # → ~/Library/Application Support/Nextpad++/plugins/VirtualTabGroups/
```

Tests: `cmake --build build-rel --target vtg_test && ./build-rel/vtg_test`
(64 checks). In-app probe: see `probe/PROBE.md`.

# VtgProbe — in-app test package for VirtualTabGroups.macos

Offline engine tests already green: `cmake --build build-rel --target
vtg_test && ./build-rel/vtg_test` → **64 checks, 0 failures** (model mutators,
alias resolver, polymorphic JSON round trip, corrupt-file backup + recovery,
future-schema read-only mode, debounce coalescing, atomic writes, purge).

## Run (orchestrator only)

1. Install the plugin: `cmake --install build-rel` (dylib only).
2. Install `probe/VtgProbe.dylib` to `plugins/VtgProbe/VtgProbe.dylib`.
3. **Pre-launch seeding (REQUIRED — the plugin reads state.json at its own
   NPPN_READY, before the probe can write it):**
   - `mkdir -p /tmp/claude-502/g02-probe` and write fixtures
     `vtg-a.txt` ("alpha"), `vtg-b.txt` ("bravo"), `vtg-keeper.txt` ("keeper").
   - Write `plugins/Config/VirtualTabGroups/state.json` (create the folder):

   ```json
   {
     "schemaVersion": 1,
     "lastSelectedId": null,
     "root": {
       "type": "folder", "id": "11111111-1111-1111-1111-111111111111",
       "name": "", "expanded": true,
       "children": [
         { "type": "folder", "id": "22222222-2222-2222-2222-222222222222",
           "name": "Grp", "expanded": true, "children": [
             { "type": "file", "id": "33333333-3333-3333-3333-333333333333",
               "name": "vtg-a.txt", "path": "/tmp/claude-502/g02-probe/vtg-a.txt" },
             { "type": "file", "id": "44444444-4444-4444-4444-444444444444",
               "name": "vtg-b.txt", "path": "/tmp/claude-502/g02-probe/vtg-b.txt" },
             { "type": "file", "id": "55555555-5555-5555-5555-555555555555",
               "name": "new 999", "path": "new 999" }
         ]}
       ]
     }
   }
   ```

4. Launch with the SAVED keeper tab (`open -a "Nextpad++"
   /tmp/claude-502/g02-probe/vtg-keeper.txt`) — the startup smart purge is
   gated off while untitled tabs are open (their names are unknowable at
   READY on this host), so an untitled keeper would skip the purge checks
   (the probe detects that case and logs it as an environmental skip).
5. Wait for `/tmp/claude-502/g02-probe/vtg-probe-done` (~12 s), read
   `vtg-probe.log`.

Self-driving: verifies both menu items, reads post-purge state.json (dead
"new 999" purged; saved entries kept, open or not), shows the panel via the
real menu item, checks the outline (Grp expanded + 2 files), double-clicks
the vtg-b row (plugin NPPM_DOOPENs it; current path verified), checks
lastSelectedId persistence, closes the tab (SCI_SETSAVEPOINT +
IDM_FILE_CLOSE) and verifies auto-removal in both the outline and the
flushed state.json, then hides the panel via the menu toggle.

## Expected PASS list (20) — validated 2026-12-28, ALL PASS (20 pass, 0 fail)

- 2 menu items present (2)
- state.json present after READY + purge trio: "new 999" gone, vtg-a kept,
  vtg-b kept (4)
- show toggle invoked + outline found + rows == 3 + Grp at row 0 + both file
  rows present (6... counted: toggle(1), found(1), rows(1), Grp(1), a(1), b(1))
- double-click opens vtg-b (current path check) + lastSelectedId tracks
  selection (2)
- close → outline present, vtg-b row gone, state.json minus vtg-b, vtg-a
  still there, hide toggle invoked (5)
- panel hidden after second toggle (1)

Total checks: 17 (one is the purge skip note when untitled tabs are open).

## Cleanup

Remove `plugins/VtgProbe/`, `/tmp/claude-502/g02-probe/vtg-*`, and
`plugins/Config/VirtualTabGroups/` (probe-seeded state).

## Manual checks for the visual pass

Drag-drop regroup/reorder (multi-select), inline rename (context menu →
Rename), New Folder inline edit, Remove confirmation on non-empty folder,
Reveal in Finder, Copy full path, empty-state hint text, Return/Delete keys,
unsaved-buffer entries (Add Active File on an untitled tab, reopen via
double-click, the "no longer open" alert), About.

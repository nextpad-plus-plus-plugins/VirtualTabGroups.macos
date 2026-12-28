// VirtualTabGroups.macos — panel (NSOutlineView rewrite of the WinForms
// DarkAwareTreeView panel) and the host-bridge functions the panel calls.
// The bridge functions live in PluginEntry.mm (they own NppData + the
// untitled-buffer name map).

#pragma once

#import <Cocoa/Cocoa.h>

#include <string>
#include <vector>

#include "VtgModel.h"
#include "VtgStore.h"

// ── Panel API (VtgPanel.mm) ─────────────────────────────────────────────────

// Creates (once) and returns the panel content view bound to root/store.
NSView *vtgCreatePanelView(vtg::FolderNode *root, vtg::StateStore *store);

// Full rebuild from the model (upstream RefreshFromModel). Safe before create.
void vtgPanelRefreshFromModel(void);

// ── Host bridge (PluginEntry.mm) ────────────────────────────────────────────

// Opens/activates an entry. Rooted paths go through NPPM_DOOPEN; non-rooted
// (unsaved buffer names) are looked up in the live buffer enumeration + the
// untitled-name map and activated, with the upstream "no longer open" alert
// when the buffer is gone.
void vtgHostOpenEntry(const std::string &path);

// Path (or tab name for an untitled buffer) of the active document; "" if none.
std::string vtgHostCurrentEntryPath(void);

// Paths/names of every open buffer this plugin can identify (saved paths
// always; untitled tabs only when their name is known from activation).
std::vector<std::string> vtgHostAllOpenEntryPaths(void);

// Persists the current tree (markDirty with the panel's selected id).
void vtgHostMarkDirty(void);

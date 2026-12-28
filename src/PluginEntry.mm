// VirtualTabGroups.macos — macOS port of the Notepad++ Virtual Tab Groups
// plugin (original Windows plugin: C#/.NET "Virtual Tab Groups" — dockable
// panel organizing open documents into virtual folders; this port is a
// native rewrite against the Nextpad++ macOS plugin API).
//
// Deliberate divergences from Windows (documented in README):
//  - Unsaved ("untitled") buffers: this host's NPPM_GETFULLPATHFROMBUFFERID
//    returns "" for untitled tabs and NPPM_GETOPENFILENAMES omits them, so
//    the port keeps a bufferID → tab-name map fed by NPPN_BUFFERACTIVATED
//    (+ NPPM_GETFILENAME) and activates unsaved entries by enumerating
//    NPPM_GETBUFFERIDFROMPOS instead of NPPM_SWITCHTOFILE.
//  - The startup "smart purge" of dead unsaved entries only runs when NO
//    untitled tabs are open (their names are unknowable at NPPN_READY on
//    this host). Conservative: never purges a live entry; stale ones still
//    surface via the "no longer open" alert + manual Remove, as upstream.
//  - Shortcut: Ctrl+Shift+T (upstream parity; the host accepts Cmd/Ctrl
//    chords for plugin FuncItems).

#import <Cocoa/Cocoa.h>

#include "NppPluginInterfaceMac.h"
#include "Scintilla.h"

#import "VtgPanel.h"

#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#define PLUGIN_NAME "VirtualTabGroups"
static const int NB_FUNC = 2;

static NppData nppData;
static FuncItem funcItem[NB_FUNC];
static ShortcutKey showPanelKey;

static std::unique_ptr<vtg::StateStore> gStore;
static std::unique_ptr<vtg::FolderNode> gRoot;
static bool gIsShuttingDown = false;

static uint64_t gPanelHandle = 0;
static NSView *sPanelView = nil;

// Untitled buffers: bufferID → last-known tab name ("new 3", …).
static std::unordered_map<void *, std::string> gUntitledNames;

static intptr_t npp(uint32_t msg, uintptr_t w = 0, intptr_t l = 0) {
    return nppData._sendMessage(nppData._nppHandle, msg, w, l);
}

// ── Host helpers ────────────────────────────────────────────────────────────

static std::string pathForBufferId(void *bufferId) {
    if (!bufferId) return "";
    char buf[1024] = {0};
    npp(NPPM_GETFULLPATHFROMBUFFERID, (uintptr_t)bufferId, (intptr_t)buf);
    return buf;
}

static std::string currentFileName() {
    char buf[1024] = {0};
    npp(NPPM_GETFILENAME, sizeof(buf), (intptr_t)buf);
    return buf;
}

struct OpenBuffer {
    void *bufferId;
    int view;      // 0 main, 1 sub
    int index;     // position within the view
    std::string path;  // "" for untitled
};

static std::vector<OpenBuffer> enumerateOpenBuffers() {
    std::vector<OpenBuffer> result;
    for (int view = 0; view <= 1; view++) {
        intptr_t count = npp(NPPM_GETNBOPENFILES, 0, view == 0 ? 1 : 2);
        for (int i = 0; i < (int)count; i++) {
            void *bufferId = (void *)npp(NPPM_GETBUFFERIDFROMPOS, (uintptr_t)i, view);
            if (!bufferId) continue;
            result.push_back({bufferId, view, i, pathForBufferId(bufferId)});
        }
    }
    return result;
}

std::string vtgHostCurrentEntryPath(void) {
    void *bufferId = (void *)npp(NPPM_GETCURRENTBUFFERID);
    if (!bufferId) return "";
    std::string path = pathForBufferId(bufferId);
    if (!path.empty()) return path;
    // Untitled buffer: use the tab name (upstream stored "new 40"-style
    // names) and remember it for close-time removal.
    std::string name = currentFileName();
    if (!name.empty()) gUntitledNames[bufferId] = name;
    return name;
}

std::vector<std::string> vtgHostAllOpenEntryPaths(void) {
    std::vector<std::string> result;
    for (const OpenBuffer &buf : enumerateOpenBuffers()) {
        if (!buf.path.empty()) {
            result.push_back(buf.path);
        } else {
            auto found = gUntitledNames.find(buf.bufferId);
            if (found != gUntitledNames.end()) result.push_back(found->second);
        }
    }
    return result;
}

void vtgHostOpenEntry(const std::string &path) {
    if (path.empty()) return;

    if (vtg::isPathRooted(path)) {
        // NPPM_DOOPEN handles both already-open and on-disk cases.
        npp(NPPM_DOOPEN, 0, (intptr_t)path.c_str());
        return;
    }

    // Unsaved buffer: find it among open untitled buffers by remembered name.
    for (const OpenBuffer &buf : enumerateOpenBuffers()) {
        if (!buf.path.empty()) continue;
        auto found = gUntitledNames.find(buf.bufferId);
        if (found != gUntitledNames.end() && vtg::pathEqualsCI(found->second, path)) {
            npp(NPPM_ACTIVATEDOC, (uintptr_t)buf.view, buf.index);
            return;
        }
    }

    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleInformational;
    alert.messageText = @"Virtual Tab Groups";
    alert.informativeText = [NSString
        stringWithFormat:
            @"The unsaved document '%s' is no longer open in Nextpad++.\n\n"
            @"Its data was lost when it was closed without saving. You can "
            @"remove this entry via the context menu.",
        path.c_str()];
    [alert addButtonWithTitle:@"OK"];
    [alert runModal];
}

void vtgHostMarkDirty(void) {
    if (gStore && gRoot) gStore->markDirty(*gRoot, gStore->lastSelectedId());
}

// ── Save-failure / recovery observer (upstream NotepadPlusPlusObserver) ─────

struct AlertObserver : vtg::StateStore::Observer {
    void onRecoveredFromCorruptFile(const std::string &backupPath) override {
        std::string copy = backupPath;
        dispatch_async(dispatch_get_main_queue(), ^{
          NSAlert *alert = [[NSAlert alloc] init];
          alert.alertStyle = NSAlertStyleWarning;
          alert.messageText = @"Virtual Tab Groups";
          alert.informativeText = [NSString
              stringWithFormat:@"state.json was unreadable and has been moved "
                               @"aside:\n%s\n\nStarting with an empty tree.",
                               copy.c_str()];
          [alert addButtonWithTitle:@"OK"];
          [alert runModal];
        });
    }
    void onFutureSchemaVersion(int versionFound, int currentVersion) override {
        dispatch_async(dispatch_get_main_queue(), ^{
          NSAlert *alert = [[NSAlert alloc] init];
          alert.alertStyle = NSAlertStyleWarning;
          alert.messageText = @"Virtual Tab Groups";
          alert.informativeText = [NSString
              stringWithFormat:@"state.json was written by a newer plugin "
                               @"version (schema %d, this plugin reads %d). "
                               @"Running read-only to protect it.",
                               versionFound, currentVersion];
          [alert addButtonWithTitle:@"OK"];
          [alert runModal];
        });
    }
    // Save failures stay silent in the log-less port (upstream wrote a crash
    // log and only alerted on hard crashes); the write retries on next change.
};
static AlertObserver gObserver;

// ── Panel ───────────────────────────────────────────────────────────────────

static bool panelIsShown() {
    return sPanelView && sPanelView.window != nil &&
           !sPanelView.hiddenOrHasHiddenAncestor;
}

static void cmdShowPanel() {
    if (gPanelHandle == 0) {
        if (!gRoot) return;  // READY not reached yet
        sPanelView = vtgCreatePanelView(gRoot.get(), gStore.get());
        if (!sPanelView) return;
        intptr_t h = npp(NPPM_DMM_REGISTERPANEL,
                         (uintptr_t)(__bridge void *)sPanelView,
                         (intptr_t)"Virtual Tab Groups");
        if (h > 0) {
            gPanelHandle = (uint64_t)h;
            NppPanelInfo info = {PLUGIN_NAME, 0};
            npp(NPPM_DMM_SETPANELINFO, (uintptr_t)gPanelHandle, (intptr_t)&info);
        }
        if (gPanelHandle == 0) return;
        npp(NPPM_DMM_SHOWPANEL, (uintptr_t)gPanelHandle, 0);
        npp(NPPM_SETMENUITEMCHECK, (uintptr_t)funcItem[0]._cmdID, 1);
        return;
    }
    bool show = !panelIsShown();
    npp(show ? NPPM_DMM_SHOWPANEL : NPPM_DMM_HIDEPANEL, (uintptr_t)gPanelHandle, 0);
    npp(NPPM_SETMENUITEMCHECK, (uintptr_t)funcItem[0]._cmdID, show ? 1 : 0);
}

static void cmdAbout() {
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Virtual Tab Groups";
    alert.informativeText =
        @"Version 1.0.0\n\n"
        @"Organize open documents into virtual folders, independent of disk "
        @"layout. Groups persist across restarts.\n\n"
        @"Original Windows plugin: Virtual Tab Groups\n"
        @"macOS port for Nextpad++.";
    [alert addButtonWithTitle:@"OK"];
    [alert runModal];
}

// ── Notification handlers ───────────────────────────────────────────────────

static void onReady() {
    if (!gStore) return;
    gRoot = gStore->load();

    // Smart purge of dead unsaved entries — gated: untitled tab names are
    // unknowable at READY on this host, so only purge when none are open
    // (then every unsaved entry is provably dead).
    bool anyUntitled = false;
    std::vector<std::string> livePaths;
    for (const OpenBuffer &buf : enumerateOpenBuffers()) {
        if (buf.path.empty()) anyUntitled = true;
        else livePaths.push_back(buf.path);
    }
    if (!anyUntitled) {
        int purged = vtg::purgeDeadUnsavedEntries(*gRoot, livePaths);
        if (purged > 0) vtgHostMarkDirty();
    }
}

static void onFileClosed(void *bufferId, bool beforeClose) {
    if (gIsShuttingDown || !gRoot || !gStore) return;

    std::string path = pathForBufferId(bufferId);
    if (path.empty()) {
        auto found = gUntitledNames.find(bufferId);
        if (found != gUntitledNames.end()) path = found->second;
    }
    if (!beforeClose) gUntitledNames.erase(bufferId);
    if (path.empty()) return;

    if (vtg::removeAllByPath(*gRoot, path) == 0) return;
    vtgPanelRefreshFromModel();
    vtgHostMarkDirty();
}

static void onBufferActivated(void *bufferId) {
    if (!bufferId) return;
    if (pathForBufferId(bufferId).empty()) {
        std::string name = currentFileName();
        if (!name.empty()) gUntitledNames[bufferId] = name;
    }
}

static void onShutdown() {
    if (gPanelHandle) {
        npp(NPPM_DMM_UNREGISTERPANEL, (uintptr_t)gPanelHandle, 0);
        gPanelHandle = 0;
    }
    if (gStore) {
        gStore->flush();
        gStore.reset();  // destructor joins the debounce worker
    }
}

// ── Plugin exports ──────────────────────────────────────────────────────────

extern "C" {

NPP_EXPORT void setInfo(struct NppData data) {
    nppData = data;

    char configDir[1024] = {0};
    npp(NPPM_GETPLUGINSCONFIGDIR, sizeof(configDir), (intptr_t)configDir);
    if (configDir[0]) {
        NSString *dir = [NSString stringWithFormat:@"%s/VirtualTabGroups", configDir];
        [[NSFileManager defaultManager] createDirectoryAtPath:dir
                                  withIntermediateDirectories:YES
                                                   attributes:nil
                                                        error:nil];
        std::string statePath = std::string(dir.UTF8String) + "/state.json";
        gStore = std::make_unique<vtg::StateStore>(statePath, &gObserver);
    }
}

NPP_EXPORT const char *getName() { return "Virtual Tab Groups"; }

NPP_EXPORT FuncItem *getFuncsArray(int *count) {
    auto setItem = [](int i, const char *name, PFUNCPLUGINCMD fn, ShortcutKey *key) {
        std::strncpy(funcItem[i]._itemName, name, sizeof(funcItem[i]._itemName) - 1);
        funcItem[i]._pFunc = fn;
        funcItem[i]._init2Check = false;
        funcItem[i]._pShKey = key;
    };
    showPanelKey = {true, false, true, false, 'T'};  // Ctrl+Shift+T (upstream)
    setItem(0, "Show Virtual Tab Groups", &cmdShowPanel, &showPanelKey);
    setItem(1, "About Virtual Tab Groups", &cmdAbout, nullptr);
    *count = NB_FUNC;
    return funcItem;
}

NPP_EXPORT void beNotified(SCNotification *notification) {
    if (!notification) return;
    switch (notification->nmhdr.code) {
        case NPPN_READY:
            onReady();
            break;
        case NPPN_BUFFERACTIVATED:
            onBufferActivated((void *)notification->nmhdr.idFrom);
            break;
        case NPPN_FILEBEFORECLOSE:
            // Buffer still resolvable here (upstream relies on the same).
            onFileClosed((void *)notification->nmhdr.idFrom, true);
            break;
        case NPPN_FILECLOSED:
            // Fallback + name-map cleanup.
            onFileClosed((void *)notification->nmhdr.idFrom, false);
            break;
        case NPPN_BEFORESHUTDOWN:
            gIsShuttingDown = true;
            break;
        case NPPN_CANCELSHUTDOWN:
            gIsShuttingDown = false;
            break;
        case NPPN_SHUTDOWN:
            onShutdown();
            break;
        default:
            break;
    }
}

NPP_EXPORT intptr_t messageProc(uint32_t, uintptr_t, intptr_t) { return 1; }

NPP_EXPORT int isUnicode() { return 1; }

}  // extern "C"

// VirtualTabGroups.macos — offline engine tests.
// Mirrors upstream tests/VirtualTabGroups.Tests (StateStoreTests,
// TreeMutatorTests, AliasResolverTests, NodeJsonConverterTests) plus the
// purge gate used by the macOS polyfill. Upstream's Dispose_CalledTwice test
// has no C++ equivalent (RAII destructor); everything else is mirrored.
//
// Build: cmake --build build-rel --target vtg_test && ./build-rel/vtg_test

#include "VtgJson.h"
#include "VtgModel.h"
#include "VtgStore.h"

#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <thread>

using namespace vtg;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, what)                               \
    do {                                                \
        if (cond) { g_pass++; }                         \
        else { g_fail++; printf("[FAIL] %s\n", what); } \
    } while (0)

static std::string newTempStatePath() {
    char tmpl[] = "/tmp/vtg_test_XXXXXX";
    std::string dir = mkdtemp(tmpl);
    return dir + "/state.json";
}

static void writeFile(const std::string &path, const std::string &content) {
    std::ofstream out(path, std::ios::binary);
    out << content;
}

static std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static bool fileExists(const std::string &path) {
    return access(path.c_str(), F_OK) == 0;
}

struct CapturingObserver : StateStore::Observer {
    std::string corruptBackupPath;
    int futureSchemaSeen = -1;
    int currentSchemaSeen = -1;
    std::string saveError;
    void onRecoveredFromCorruptFile(const std::string &backupPath) override {
        corruptBackupPath = backupPath;
    }
    void onFutureSchemaVersion(int versionFound, int currentVersion) override {
        futureSchemaSeen = versionFound;
        currentSchemaSeen = currentVersion;
    }
    void onSaveFailed(const std::string &error) override { saveError = error; }
};

struct ThrowingObserver : StateStore::Observer {
    void onRecoveredFromCorruptFile(const std::string &) override {
        throw std::runtime_error("boom");
    }
    void onFutureSchemaVersion(int, int) override { throw std::runtime_error("boom"); }
    void onSaveFailed(const std::string &) override { throw std::runtime_error("boom"); }
};

static void sleepMs(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

int main() {
    // ── AliasResolver ────────────────────────────────────────────────────────
    {
        FolderNode folder("");
        CHECK(resolveAlias(folder, "/src/User.php") == "User.php",
              "alias: empty folder returns bare filename");

        folder.children.push_back(std::make_unique<FileNode>("User.php", "/a/User.php"));
        CHECK(resolveAlias(folder, "/b/User.php") == "User(1).php",
              "alias: one collision returns (1)");

        folder.children.push_back(std::make_unique<FileNode>("User(1).php", "/b/User.php"));
        CHECK(resolveAlias(folder, "/c/User.php") == "User(2).php",
              "alias: two collisions returns (2)");

        FolderNode sparse("");
        sparse.children.push_back(std::make_unique<FileNode>("User.php", "/a/User.php"));
        sparse.children.push_back(std::make_unique<FileNode>("User(2).php", "/c/User.php"));
        CHECK(resolveAlias(sparse, "/d/User.php") == "User(1).php",
              "alias: sparse collisions fill smallest unused");

        FolderNode noExt("");
        noExt.children.push_back(std::make_unique<FileNode>("README", "/a/README"));
        CHECK(resolveAlias(noExt, "/b/README") == "README(1)",
              "alias: no extension aliases correctly");

        FolderNode multiDot("");
        multiDot.children.push_back(
            std::make_unique<FileNode>("app.config.json", "/a/app.config.json"));
        CHECK(resolveAlias(multiDot, "/b/app.config.json") == "app.config(1).json",
              "alias: multi-dot treats last dot as extension");

        FolderNode folderChild("");
        folderChild.children.push_back(std::make_unique<FolderNode>("User.php"));
        CHECK(resolveAlias(folderChild, "/a/User.php") == "User.php",
              "alias: folder children do not count, only file siblings");
    }

    // ── TreeMutator: addFile ─────────────────────────────────────────────────
    {
        FolderNode folder("");
        FileNode *added = addFile(folder, "/src/User.php");
        CHECK(added != nullptr && added->name == "User.php" &&
                  added->path == "/src/User.php" && folder.children.size() == 1 &&
                  folder.children[0].get() == added,
              "addFile: empty folder appends file with bare name");

        FileNode *aliased = addFile(folder, "/b/User.php");
        CHECK(aliased != nullptr && aliased->name == "User(1).php" &&
                  aliased->path == "/b/User.php" && folder.children.size() == 2,
              "addFile: duplicate name different path appends with alias");

        FileNode *dup = addFile(folder, "/SRC/USER.PHP");
        CHECK(dup == nullptr && folder.children.size() == 2,
              "addFile: same path (CI) already present returns null, no duplicate");
    }

    // ── TreeMutator: removeNode ──────────────────────────────────────────────
    {
        FolderNode root("");
        auto auth = std::make_unique<FolderNode>("Auth");
        FolderNode *authRaw = auth.get();
        root.children.push_back(std::move(auth));
        FileNode *user = addFile(*authRaw, "/src/User.php");
        CHECK(removeNode(user, root) && authRaw->children.empty(),
              "removeNode: file in folder removed from container");

        CHECK(removeNode(authRaw, root) && root.children.empty(),
              "removeNode: folder in root removes entire subtree");

        FileNode orphan("x.txt", "/x.txt");
        CHECK(!removeNode(&orphan, root), "removeNode: node not in tree returns false");
    }

    // ── TreeMutator: moveNode ────────────────────────────────────────────────
    {
        FolderNode root("");
        auto fa = std::make_unique<FolderNode>("A");
        auto fb = std::make_unique<FolderNode>("B");
        FolderNode *a = fa.get(), *b = fb.get();
        root.children.push_back(std::move(fa));
        root.children.push_back(std::move(fb));
        FileNode *user = addFile(*a, "/src/User.php");

        CHECK(moveNode(user, *b, 0, root) && a->children.empty() &&
                  b->children.size() == 1 && user->name == "User.php",
              "moveNode: file to other folder, no clash, preserves name");

        FileNode *moving = addFile(*a, "/other/User.php");
        CHECK(moveNode(moving, *b, 1, root) && moving->name == "User(1).php" &&
                  b->children.size() == 2,
              "moveNode: clashing name re-resolves alias");

        CHECK(!moveNode(a, *a, 0, root), "moveNode: folder into itself rejected");

        auto inner = std::make_unique<FolderNode>("Inner");
        FolderNode *innerRaw = inner.get();
        a->children.push_back(std::move(inner));
        CHECK(!moveNode(a, *innerRaw, 0, root),
              "moveNode: folder into descendant rejected");
    }

    // ── TreeMutator: removeAllByPath ─────────────────────────────────────────
    {
        FolderNode root("");
        auto auth = std::make_unique<FolderNode>("Auth");
        FolderNode *authRaw = auth.get();
        root.children.push_back(std::move(auth));
        addFile(*authRaw, "/src/User.php");
        CHECK(removeAllByPath(root, "/src/User.php") == 1 && authRaw->children.empty(),
              "removeAllByPath: single path removed");

        auto f1 = std::make_unique<FolderNode>("A");
        auto f2 = std::make_unique<FolderNode>("B");
        FolderNode *r1 = f1.get(), *r2 = f2.get();
        root.children.push_back(std::move(f1));
        root.children.push_back(std::move(f2));
        addFile(*r1, "/shared/x.txt");
        addFile(*r2, "/shared/x.txt");
        CHECK(removeAllByPath(root, "/shared/x.txt") == 2 && r1->children.empty() &&
                  r2->children.empty(),
              "removeAllByPath: path in multiple folders removes all");

        addFile(*r1, "/case/Foo.TXT");
        CHECK(removeAllByPath(root, "/CASE/foo.txt") == 1,
              "removeAllByPath: case-insensitive match");

        addFile(*r1, "/keep/me.txt");
        CHECK(removeAllByPath(root, "/not/in/tree.txt") == 0 && r1->children.size() == 1,
              "removeAllByPath: path not in tree returns zero");
    }

    // ── purgeDeadUnsavedEntries ──────────────────────────────────────────────
    {
        FolderNode root("");
        auto grp = std::make_unique<FolderNode>("Grp");
        FolderNode *g = grp.get();
        root.children.push_back(std::move(grp));
        g->children.push_back(std::make_unique<FileNode>("saved.txt", "/disk/saved.txt"));
        g->children.push_back(std::make_unique<FileNode>("new 7", "new 7"));
        g->children.push_back(std::make_unique<FileNode>("new 9", "new 9"));

        int purged = purgeDeadUnsavedEntries(root, {"new 7"});
        CHECK(purged == 1 && g->children.size() == 2,
              "purge: dead unsaved removed, live unsaved kept");
        CHECK(g->children[0]->name == "saved.txt" && g->children[1]->name == "new 7",
              "purge: saved files kept even when closed");

        int purged2 = purgeDeadUnsavedEntries(root, {});
        CHECK(purged2 == 1 && g->children.size() == 1,
              "purge: no live buffers purges every unsaved entry");
    }

    // ── NodeJsonConverter parity (serialize/parse) ───────────────────────────
    {
        FolderNode root("");
        root.expanded = true;
        auto auth = std::make_unique<FolderNode>("Auth");
        auth->children.push_back(
            std::make_unique<FileNode>("User.php", "/src/auth/User.php"));
        root.children.push_back(std::move(auth));
        root.children.push_back(std::make_unique<FileNode>("README", "/src/README"));
        std::string rootId = root.id;
        std::string selId = root.children[0]->id;

        std::string json = serializeState(root, selId);
        LoadedState back = parseState(json);
        CHECK(back.root != nullptr, "roundtrip: parses");
        CHECK(back.root && back.root->id == rootId && back.root->expanded &&
                  back.root->children.size() == 2,
              "roundtrip: root id/expanded/children preserved");
        if (back.root && back.root->children.size() == 2) {
            auto *authBack = dynamic_cast<FolderNode *>(back.root->children[0].get());
            CHECK(authBack && authBack->name == "Auth" && !authBack->expanded &&
                      authBack->children.size() == 1,
                  "roundtrip: nested folder preserved");
            auto *userBack =
                authBack ? dynamic_cast<FileNode *>(authBack->children[0].get()) : nullptr;
            CHECK(userBack && userBack->name == "User.php" &&
                      userBack->path == "/src/auth/User.php",
                  "roundtrip: nested file name+path preserved");
            auto *readmeBack = dynamic_cast<FileNode *>(back.root->children[1].get());
            CHECK(readmeBack && readmeBack->name == "README",
                  "roundtrip: sibling file preserved");
        }
        CHECK(back.lastSelectedId == selId, "roundtrip: lastSelectedId preserved");

        LoadedState missingExpanded = parseState(
            "{\"schemaVersion\":1,\"root\":{\"type\":\"folder\","
            "\"id\":\"11111111-1111-1111-1111-111111111111\",\"name\":\"\","
            "\"children\":[]}}");
        CHECK(missingExpanded.root && !missingExpanded.root->expanded,
              "parse: missing expanded field defaults to false");

        LoadedState unknownType = parseState(
            "{\"schemaVersion\":1,\"root\":{\"type\":\"gadget\","
            "\"id\":\"11111111-1111-1111-1111-111111111111\",\"name\":\"\"}}");
        CHECK(unknownType.root == nullptr,
              "parse: unknown type discriminator fails (corrupt path)");
    }

    // ── guid helpers ─────────────────────────────────────────────────────────
    {
        std::string g1 = newGuid(), g2 = newGuid();
        CHECK(guidIsValid(g1) && guidIsValid(g2) && g1 != g2,
              "guid: valid v4 format, unique");
        CHECK(!guidIsValid("not-a-guid") && !guidIsValid(""),
              "guid: rejects malformed");
    }

    // ── StateStore: load paths ───────────────────────────────────────────────
    {
        std::string path = newTempStatePath();
        StateStore store(path);
        auto root = store.load();
        CHECK(root && root->name == "" && root->children.empty() &&
                  store.lastSelectedId().empty(),
              "load: missing file returns empty root");
    }
    {
        std::string path = newTempStatePath();
        writeFile(path, "");
        StateStore store(path);
        auto root = store.load();
        CHECK(root && root->children.empty(), "load: empty file returns empty root");
    }
    {
        // Fixture: root(expanded) > Auth(collapsed) > User.php; lastSelectedId.
        std::string path = newTempStatePath();
        writeFile(path,
                  "{\"schemaVersion\":1,"
                  "\"lastSelectedId\":\"99e0a4d2-4b5c-4d6e-8f70-112233445566\","
                  "\"root\":{\"type\":\"folder\",\"id\":"
                  "\"11111111-1111-1111-1111-111111111111\",\"name\":\"\","
                  "\"expanded\":true,\"children\":["
                  "{\"type\":\"folder\",\"id\":\"22222222-2222-2222-2222-222222222222\","
                  "\"name\":\"Auth\",\"expanded\":false,\"children\":["
                  "{\"type\":\"file\",\"id\":\"33333333-3333-3333-3333-333333333333\","
                  "\"name\":\"User.php\",\"path\":\"/src/auth/User.php\"}]}]}}");
        StateStore store(path);
        auto root = store.load();
        CHECK(root && root->expanded && root->children.size() == 1,
              "load: valid v1 file returns tree");
        auto *auth = root ? dynamic_cast<FolderNode *>(root->children[0].get()) : nullptr;
        CHECK(auth && auth->name == "Auth" && !auth->expanded &&
                  auth->children.size() == 1,
              "load: nested folder correct");
        auto *user = auth ? dynamic_cast<FileNode *>(auth->children[0].get()) : nullptr;
        CHECK(user && user->name == "User.php" && user->path == "/src/auth/User.php",
              "load: nested file correct");
        CHECK(store.lastSelectedId() == "99e0a4d2-4b5c-4d6e-8f70-112233445566",
              "load: lastSelectedId parsed");
    }
    {
        std::string path = newTempStatePath();
        writeFile(path, "this is not json {");
        CapturingObserver obs;
        StateStore store(path, &obs);
        auto root = store.load();
        CHECK(root && root->children.empty(), "corrupt: returns empty root");
        CHECK(!obs.corruptBackupPath.empty() && fileExists(obs.corruptBackupPath),
              "corrupt: backup file exists on disk");
        CHECK(!fileExists(path), "corrupt: original moved away");
        std::string expectedPrefix = path + ".corrupt-";
        CHECK(obs.corruptBackupPath.compare(0, expectedPrefix.size(), expectedPrefix) == 0,
              "corrupt: backup name prefixed .corrupt-");
    }
    {
        // Valid envelope but root is a file node (invalid).
        std::string path = newTempStatePath();
        writeFile(path,
                  "{\"schemaVersion\":1,"
                  "\"lastSelectedId\":\"99e0a4d2-4b5c-4d6e-8f70-112233445566\","
                  "\"root\":{\"type\":\"file\",\"id\":"
                  "\"00000000-0000-0000-0000-000000000001\",\"name\":\"oops\","
                  "\"path\":\"/x\"}}");
        CapturingObserver obs;
        StateStore store(path, &obs);
        auto root = store.load();
        CHECK(root && root->children.empty() && store.lastSelectedId().empty(),
              "corrupt root field: empty root + selection reset");
        CHECK(!obs.corruptBackupPath.empty() && fileExists(obs.corruptBackupPath) &&
                  !fileExists(path),
              "corrupt root field: backed up and moved");
    }
    {
        std::string path = newTempStatePath();
        writeFile(path,
                  "{\"schemaVersion\":2,\"root\":{\"type\":\"folder\",\"id\":"
                  "\"11111111-1111-1111-1111-111111111111\",\"name\":\"\","
                  "\"children\":[]}}");
        std::string original = readFile(path);
        CapturingObserver obs;
        StateStore store(path, &obs);
        auto root = store.load();
        CHECK(root && root->children.empty() && obs.futureSchemaSeen == 2 &&
                  obs.currentSchemaSeen == 1 && store.isReadOnly(),
              "future schema: notifies and enters read-only mode");
        CHECK(readFile(path) == original, "future schema: file untouched");
    }

    // ── StateStore: save paths ───────────────────────────────────────────────
    {
        std::string path = newTempStatePath();
        FolderNode root("");
        auto auth = std::make_unique<FolderNode>("Auth");
        auth->expanded = true;
        addFile(*auth, "/src/User.php");
        std::string selectedId = auth->children[0]->id;
        root.children.push_back(std::move(auth));

        {
            StateStore store(path);
            store.markDirty(root, selectedId);
            store.flush();
        }
        StateStore store2(path);
        auto reloaded = store2.load();
        auto *authBack =
            reloaded && reloaded->children.size() == 1
                ? dynamic_cast<FolderNode *>(reloaded->children[0].get())
                : nullptr;
        CHECK(authBack && authBack->name == "Auth" && authBack->expanded &&
                  authBack->children.size() == 1 &&
                  authBack->children[0]->name == "User.php",
              "save+reload: tree preserved");
        CHECK(store2.lastSelectedId() == selectedId, "save+reload: selection preserved");
    }
    {
        std::string path = newTempStatePath();
        {
            StateStore store(path);
            store.markDirty(FolderNode(""), "");
            store.flush();
        }
        CHECK(fileExists(path) && !fileExists(path + ".tmp"),
              "atomic write: state exists, no .tmp left");
    }
    {
        std::string path = newTempStatePath();
        {
            StateStore store(path, nullptr, std::chrono::milliseconds(150));
            for (int i = 0; i < 30; i++) {
                FolderNode root("");
                root.children.push_back(std::make_unique<FileNode>(
                    "file" + std::to_string(i) + ".txt", "/f.txt"));
                store.markDirty(root, "");
            }
            CHECK(!fileExists(path), "debounce: no write during burst");
            sleepMs(400);
            CHECK(fileExists(path), "debounce: one write after window expires");
        }
        StateStore store2(path);
        auto reloaded = store2.load();
        CHECK(reloaded && reloaded->children.size() == 1 &&
                  reloaded->children[0]->name == "file29.txt",
              "debounce: final state reflects last markDirty");
    }
    {
        // IO failure: parent directory does not exist.
        std::string bogus = "/tmp/vtg-doesnotexist-" + newGuid() + "/state.json";
        CapturingObserver obs;
        StateStore store(bogus, &obs, std::chrono::milliseconds(50));
        store.markDirty(FolderNode(""), "");
        sleepMs(250);
        CHECK(!obs.saveError.empty(), "save failure: observer notified");
        store.markDirty(FolderNode(""), "");  // dirty state still usable
        g_pass++;                             // reaching here without crash = pass
    }
    {
        // Observer that throws must not take down the worker thread.
        std::string bogus = "/tmp/vtg-doesnotexist-" + newGuid() + "/state.json";
        StateStore store(bogus, new ThrowingObserver(), std::chrono::milliseconds(50));
        store.markDirty(FolderNode(""), "");
        sleepMs(200);
        store.markDirty(FolderNode(""), "");
        sleepMs(200);
        g_pass++;  // no crash = pass (observer leaked deliberately; test-only)
    }
    {
        std::string path = newTempStatePath();
        StateStore store(path, nullptr, std::chrono::seconds(10));
        store.markDirty(FolderNode(""), "");
        CHECK(!fileExists(path), "flush: nothing written before flush (long debounce)");
        store.flush();
        CHECK(fileExists(path), "flush: writes synchronously");
    }
    {
        std::string path = newTempStatePath();
        {
            StateStore store(path, nullptr, std::chrono::seconds(10));
            store.markDirty(FolderNode(""), "");
        }  // destructor = Dispose
        CHECK(fileExists(path), "destructor flushes pending write");
    }
    {
        std::string path = newTempStatePath();
        writeFile(path,
                  "{\"schemaVersion\":99,\"root\":{\"type\":\"folder\",\"id\":"
                  "\"11111111-1111-1111-1111-111111111111\",\"name\":\"\","
                  "\"children\":[]}}");
        std::string original = readFile(path);
        {
            StateStore store(path);
            store.load();
            CHECK(store.isReadOnly(), "read-only: set by future schema");
            store.markDirty(FolderNode(""), "");
            store.flush();
        }
        CHECK(readFile(path) == original, "read-only: markDirty+flush suppressed");
    }
    {
        std::string path = newTempStatePath();
        writeFile(path,
                  "{\"schemaVersion\":1,\"futureField\":\"hello\","
                  "\"root\":{\"type\":\"folder\",\"id\":"
                  "\"11111111-1111-1111-1111-111111111111\",\"name\":\"\","
                  "\"expanded\":false,\"color\":\"#ff0000\",\"children\":[]}}");
        StateStore store(path);
        auto root = store.load();
        CHECK(root && root->children.empty() && !store.isReadOnly(),
              "unknown fields silently ignored");
    }
    {
        std::string path = newTempStatePath();
        writeFile(path,
                  "{\"schemaVersion\":1,\"lastSelectedId\":\"not-a-guid\","
                  "\"root\":{\"type\":\"folder\",\"id\":"
                  "\"11111111-1111-1111-1111-111111111111\",\"name\":\"\","
                  "\"children\":[]}}");
        StateStore store(path);
        auto root = store.load();
        CHECK(root != nullptr && store.lastSelectedId().empty(),
              "malformed lastSelectedId does not throw, resets to none");
    }

    printf("RESULT: %s (%d pass, %d fail)\n", g_fail ? "FAILURES" : "ALL PASS",
           g_pass, g_fail);
    return g_fail ? 1 : 0;
}

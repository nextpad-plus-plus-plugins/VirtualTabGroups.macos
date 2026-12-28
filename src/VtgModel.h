// VirtualTabGroups.macos — tree model, mutators, alias resolver, JSON
// (de)serialization. Pure C++ port of upstream Core/ (TreeNodeModel, FileNode,
// FolderNode, TreeMutator, AliasResolver, NodeJsonConverter), testable
// without AppKit.
//
// Parity notes:
//  - Node ids are GUID strings (lowercase "D" format), like C# Guid.
//  - Path comparisons are ordinal case-insensitive (ASCII fold), mirroring
//    upstream's StringComparison.OrdinalIgnoreCase.
//  - "Unsaved buffer" entries are FileNodes whose Path is not rooted. On
//    Windows that's !Path.IsPathRooted; here: does not start with '/'.

#pragma once

#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace vtg {

std::string newGuid();                       // RFC 4122 v4, lowercase D format
bool guidIsValid(const std::string &s);      // 8-4-4-4-12 lowercase/uppercase hex

// Ordinal ASCII case-insensitive equality (upstream OrdinalIgnoreCase).
bool pathEqualsCI(const std::string &a, const std::string &b);

struct Node {
    std::string id = newGuid();
    std::string name;
    virtual ~Node() = default;
    virtual bool isFolder() const = 0;
};

struct FileNode : Node {
    std::string path;
    FileNode(std::string n, std::string p) {
        name = std::move(n);
        path = std::move(p);
    }
    bool isFolder() const override { return false; }
};

struct FolderNode : Node {
    bool expanded = false;
    std::vector<std::unique_ptr<Node>> children;
    explicit FolderNode(std::string n) { name = std::move(n); }
    bool isFolder() const override { return true; }
};

inline bool isPathRooted(const std::string &p) {
    return !p.empty() && p[0] == '/';
}

// ── AliasResolver ────────────────────────────────────────────────────────────
// Computes a display name unique among the folder's direct FileNode children:
// "name.ext", then "name(1).ext", "name(2).ext", … filling the smallest hole.
std::string resolveAlias(const FolderNode &folder, const std::string &incomingPath);

// ── TreeMutator ──────────────────────────────────────────────────────────────

// Appends a FileNode for absolutePath unless one with the same path (CI)
// already exists as a direct child. Returns the new node or nullptr.
FileNode *addFile(FolderNode &folder, const std::string &absolutePath);

// Removes `node` from whichever folder contains it (walks from root).
bool removeNode(Node *node, FolderNode &root);

// Folder that directly contains `target`, or nullptr.
FolderNode *findContainer(FolderNode &root, const Node *target);

// Moves `node` into `destination` at `position` (clamped). Rejects cyclic
// moves. Re-resolves a file's alias when changing folders.
bool moveNode(Node *node, FolderNode &destination, int position, FolderNode &root);

// Removes every FileNode whose path matches (CI), at any depth. Returns count.
int removeAllByPath(FolderNode &root, const std::string &path);

// Upstream PluginMain.PurgeDeadUnsavedEntries: removes unsaved-buffer entries
// (non-rooted paths) not present in liveBufferNames (CI). Saved files and
// folders always kept. Returns count removed.
int purgeDeadUnsavedEntries(FolderNode &folder,
                            const std::vector<std::string> &liveBufferNames);

// ── Serialization (NodeJsonConverter + StateStore envelope) ─────────────────

// Serializes the full state envelope (schemaVersion 1) as indented JSON.
// lastSelectedId: empty string means null.
std::string serializeState(const FolderNode &root, const std::string &lastSelectedId);

struct LoadedState {
    std::unique_ptr<FolderNode> root;  // null => parse failure (corrupt)
    std::string lastSelectedId;        // "" when absent/invalid
    bool futureSchema = false;         // schemaVersion > 1
    int schemaVersionFound = 1;
};

// Parses a state.json document. On any structural problem (bad JSON, missing
// root, root not a folder, bad node id, unknown discriminator) root is null.
LoadedState parseState(const std::string &json);

}  // namespace vtg

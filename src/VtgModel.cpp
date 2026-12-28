// VirtualTabGroups.macos — model implementation.

#include "VtgModel.h"

#include <stdlib.h>  // arc4random_buf

#include <cctype>
#include <cstdio>
#include <cstring>

#include "VtgJson.h"

namespace vtg {

std::string newGuid() {
    unsigned char b[16];
    arc4random_buf(b, sizeof(b));
    b[6] = (unsigned char)((b[6] & 0x0F) | 0x40);
    b[8] = (unsigned char)((b[8] & 0x3F) | 0x80);
    char out[37];
    snprintf(out, sizeof(out),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10],
             b[11], b[12], b[13], b[14], b[15]);
    return out;
}

bool guidIsValid(const std::string &s) {
    if (s.size() != 36) return false;
    for (size_t i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else if (!isxdigit((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

static std::string guidLower(const std::string &s) {
    std::string out = s;
    for (char &c : out) c = (char)tolower((unsigned char)c);
    return out;
}

bool pathEqualsCI(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}

// ── AliasResolver ────────────────────────────────────────────────────────────

static std::string lastPathComponent(const std::string &p) {
    size_t slash = p.find_last_of('/');
    return slash == std::string::npos ? p : p.substr(slash + 1);
}

std::string resolveAlias(const FolderNode &folder, const std::string &incomingPath) {
    std::string base = lastPathComponent(incomingPath);
    // C# Path.GetExtension: substring from the LAST dot (inclusive), "" if none.
    size_t dot = base.find_last_of('.');
    std::string stem = dot == std::string::npos ? base : base.substr(0, dot);
    std::string ext = dot == std::string::npos ? "" : base.substr(dot);

    std::unordered_set<int> taken;
    bool baseTaken = false;

    for (const auto &child : folder.children) {
        const auto *file = dynamic_cast<const FileNode *>(child.get());
        if (!file) continue;
        const std::string &name = file->name;
        // Matches "{stem}{ext}" or "{stem}({N}){ext}" exactly (case-sensitive,
        // as upstream's regex without IgnoreCase).
        if (name.size() < stem.size() + ext.size()) continue;
        if (name.compare(0, stem.size(), stem) != 0) continue;
        if (name.compare(name.size() - ext.size(), ext.size(), ext) != 0) continue;
        std::string middle = name.substr(stem.size(), name.size() - stem.size() - ext.size());
        if (middle.empty()) {
            baseTaken = true;
        } else if (middle.size() >= 3 && middle.front() == '(' && middle.back() == ')') {
            bool digits = true;
            for (size_t i = 1; i + 1 < middle.size(); i++)
                if (!isdigit((unsigned char)middle[i])) { digits = false; break; }
            if (digits) taken.insert(atoi(middle.substr(1, middle.size() - 2).c_str()));
        }
    }

    if (!baseTaken) return base;
    for (int n = 1;; n++) {
        if (!taken.count(n)) {
            return stem + "(" + std::to_string(n) + ")" + ext;
        }
    }
}

// ── TreeMutator ──────────────────────────────────────────────────────────────

FileNode *addFile(FolderNode &folder, const std::string &absolutePath) {
    if (absolutePath.empty()) return nullptr;
    for (const auto &child : folder.children) {
        const auto *file = dynamic_cast<const FileNode *>(child.get());
        if (file && pathEqualsCI(file->path, absolutePath)) return nullptr;
    }
    auto node = std::make_unique<FileNode>(resolveAlias(folder, absolutePath), absolutePath);
    FileNode *raw = node.get();
    folder.children.push_back(std::move(node));
    return raw;
}

FolderNode *findContainer(FolderNode &root, const Node *target) {
    for (const auto &child : root.children)
        if (child.get() == target) return &root;
    for (const auto &child : root.children) {
        if (auto *sub = dynamic_cast<FolderNode *>(child.get())) {
            if (FolderNode *found = findContainer(*sub, target)) return found;
        }
    }
    return nullptr;
}

bool removeNode(Node *node, FolderNode &root) {
    if (!node) return false;
    FolderNode *container = findContainer(root, node);
    if (!container) return false;
    for (size_t i = 0; i < container->children.size(); i++) {
        if (container->children[i].get() == node) {
            container->children.erase(container->children.begin() + (long)i);
            return true;
        }
    }
    return false;
}

static bool isDescendant(const FolderNode &ancestor, const Node *candidate) {
    for (const auto &child : ancestor.children) {
        if (child.get() == candidate) return true;
        if (const auto *sub = dynamic_cast<const FolderNode *>(child.get()))
            if (isDescendant(*sub, candidate)) return true;
    }
    return false;
}

bool moveNode(Node *node, FolderNode &destination, int position, FolderNode &root) {
    if (!node) return false;

    if (auto *draggedFolder = dynamic_cast<FolderNode *>(node)) {
        if (draggedFolder == &destination) return false;
        if (isDescendant(*draggedFolder, &destination)) return false;
    }

    FolderNode *source = findContainer(root, node);
    if (!source) return false;

    std::unique_ptr<Node> owned;
    for (size_t i = 0; i < source->children.size(); i++) {
        if (source->children[i].get() == node) {
            owned = std::move(source->children[i]);
            source->children.erase(source->children.begin() + (long)i);
            break;
        }
    }
    if (!owned) return false;

    if (auto *file = dynamic_cast<FileNode *>(owned.get())) {
        if (source != &destination) file->name = resolveAlias(destination, file->path);
    }

    int count = (int)destination.children.size();
    if (position < 0) position = 0;
    if (position > count) position = count;
    destination.children.insert(destination.children.begin() + position, std::move(owned));
    return true;
}

int removeAllByPath(FolderNode &root, const std::string &path) {
    if (path.empty()) return 0;
    int total = 0;
    for (long i = (long)root.children.size() - 1; i >= 0; i--) {
        Node *child = root.children[(size_t)i].get();
        if (auto *file = dynamic_cast<FileNode *>(child)) {
            if (pathEqualsCI(file->path, path)) {
                root.children.erase(root.children.begin() + i);
                total++;
            }
        } else if (auto *sub = dynamic_cast<FolderNode *>(child)) {
            total += removeAllByPath(*sub, path);
        }
    }
    return total;
}

int purgeDeadUnsavedEntries(FolderNode &folder,
                            const std::vector<std::string> &liveBufferNames) {
    int purged = 0;
    for (long i = (long)folder.children.size() - 1; i >= 0; i--) {
        Node *child = folder.children[(size_t)i].get();
        if (auto *file = dynamic_cast<FileNode *>(child)) {
            if (!isPathRooted(file->path)) {
                bool live = false;
                for (const auto &name : liveBufferNames)
                    if (pathEqualsCI(name, file->path)) { live = true; break; }
                if (!live) {
                    folder.children.erase(folder.children.begin() + i);
                    purged++;
                }
            }
        } else if (auto *sub = dynamic_cast<FolderNode *>(child)) {
            purged += purgeDeadUnsavedEntries(*sub, liveBufferNames);
        }
    }
    return purged;
}

// ── Serialization ────────────────────────────────────────────────────────────

static void writeNode(std::string &out, const Node &node, int indent) {
    std::string pad((size_t)indent * 2, ' ');
    std::string pad1((size_t)(indent + 1) * 2, ' ');
    if (const auto *file = dynamic_cast<const FileNode *>(&node)) {
        out += "{\n";
        out += pad1 + "\"type\": \"file\",\n";
        out += pad1 + "\"id\": \"" + jsonEscape(file->id) + "\",\n";
        out += pad1 + "\"name\": \"" + jsonEscape(file->name) + "\",\n";
        out += pad1 + "\"path\": \"" + jsonEscape(file->path) + "\"\n";
        out += pad + "}";
        return;
    }
    const auto &folder = static_cast<const FolderNode &>(node);
    out += "{\n";
    out += pad1 + "\"type\": \"folder\",\n";
    out += pad1 + "\"id\": \"" + jsonEscape(folder.id) + "\",\n";
    out += pad1 + "\"name\": \"" + jsonEscape(folder.name) + "\",\n";
    out += pad1 + "\"expanded\": " + (folder.expanded ? "true" : "false") + ",\n";
    out += pad1 + "\"children\": [";
    for (size_t i = 0; i < folder.children.size(); i++) {
        if (i) out += ",";
        out += "\n" + pad1 + "  ";
        writeNode(out, *folder.children[i], indent + 2);
    }
    if (!folder.children.empty()) out += "\n" + pad1;
    out += "]\n";
    out += pad + "}";
}

std::string serializeState(const FolderNode &root, const std::string &lastSelectedId) {
    std::string out = "{\n  \"schemaVersion\": 1,\n  \"lastSelectedId\": ";
    if (lastSelectedId.empty()) out += "null";
    else out += "\"" + jsonEscape(lastSelectedId) + "\"";
    out += ",\n  \"root\": ";
    writeNode(out, root, 1);
    out += "\n}\n";
    return out;
}

static std::unique_ptr<Node> parseNode(const JValue &v) {
    if (!v.isObject()) return nullptr;
    const JValue *type = v.get("type");
    if (!type || !type->isString()) return nullptr;
    const JValue *id = v.get("id");
    if (!id || !id->isString() || !guidIsValid(id->str)) return nullptr;
    const JValue *name = v.get("name");
    std::string nameStr = (name && name->isString()) ? name->str : "";

    if (type->str == "file") {
        const JValue *path = v.get("path");
        auto file = std::make_unique<FileNode>(
            nameStr, (path && path->isString()) ? path->str : "");
        file->id = guidLower(id->str);
        return file;
    }
    if (type->str == "folder") {
        auto folder = std::make_unique<FolderNode>(nameStr);
        folder->id = guidLower(id->str);
        const JValue *expanded = v.get("expanded");
        folder->expanded = expanded && expanded->type == JValue::Bool && expanded->boolean;
        if (const JValue *children = v.get("children")) {
            if (children->isArray()) {
                for (const JValue &child : children->arr) {
                    auto node = parseNode(child);
                    if (!node) return nullptr;  // corrupt child poisons the tree
                    folder->children.push_back(std::move(node));
                }
            }
        }
        return folder;
    }
    return nullptr;  // unknown discriminator
}

LoadedState parseState(const std::string &json) {
    LoadedState result;

    JValue doc;
    if (!jsonParse(json, doc) || !doc.isObject()) return result;

    int schemaVersion = 1;
    if (const JValue *sv = doc.get("schemaVersion")) {
        if (sv->type == JValue::Num) schemaVersion = (int)sv->number;
    }
    result.schemaVersionFound = schemaVersion;
    if (schemaVersion > 1) {
        result.futureSchema = true;
        return result;
    }

    if (const JValue *sel = doc.get("lastSelectedId")) {
        if (sel->isString() && guidIsValid(sel->str))
            result.lastSelectedId = guidLower(sel->str);
    }

    const JValue *rootVal = doc.get("root");
    if (!rootVal) return result;  // missing root => corrupt
    auto node = parseNode(*rootVal);
    if (!node || !node->isFolder()) {
        result.lastSelectedId.clear();
        return result;
    }
    result.root.reset(static_cast<FolderNode *>(node.release()));
    return result;
}

}  // namespace vtg

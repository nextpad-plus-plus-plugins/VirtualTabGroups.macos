// VirtualTabGroups.macos — minimal JSON DOM (parser + escape helper).
// Replaces upstream's Newtonsoft.Json for the one file this plugin owns
// (state.json). Strict enough for the StateStore contract: malformed input
// fails cleanly so Load() can take the corrupt-backup path; unknown fields
// are preserved in the DOM and simply ignored by the model reader.

#pragma once

#include <string>
#include <utility>
#include <vector>

namespace vtg {

struct JValue {
    enum Type { Null, Bool, Num, Str, Arr, Obj };
    Type type = Null;
    bool boolean = false;
    double number = 0;
    std::string str;
    std::vector<JValue> arr;
    std::vector<std::pair<std::string, JValue>> obj;  // insertion order kept

    const JValue *get(const std::string &key) const {
        if (type != Obj) return nullptr;
        for (const auto &kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    bool isString() const { return type == Str; }
    bool isObject() const { return type == Obj; }
    bool isArray() const { return type == Arr; }
};

// Parses `text` into `out`. Returns false on any syntax error or trailing
// non-whitespace garbage.
bool jsonParse(const std::string &text, JValue &out);

// Escapes a UTF-8 string for embedding in a JSON string literal (no quotes).
std::string jsonEscape(const std::string &s);

}  // namespace vtg

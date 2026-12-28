// VirtualTabGroups.macos — StateStore: debounced, atomic persistence of
// state.json. Port of upstream Core/StateStore.cs. The debounce timer is a
// dedicated worker thread (file IO only — it never talks to the host or
// AppKit). markDirty/flush are called from the main thread, as upstream.

#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "VtgModel.h"

namespace vtg {

class StateStore {
public:
    struct Observer {
        virtual ~Observer() = default;
        virtual void onRecoveredFromCorruptFile(const std::string &backupPath) {}
        virtual void onFutureSchemaVersion(int versionFound, int currentVersion) {}
        virtual void onSaveFailed(const std::string &error) {}
    };

    explicit StateStore(std::string stateFilePath, Observer *observer = nullptr,
                        std::chrono::milliseconds debounce = std::chrono::milliseconds(500));
    ~StateStore();  // Dispose: flush + stop the worker. Idempotent.

    StateStore(const StateStore &) = delete;
    StateStore &operator=(const StateStore &) = delete;

    // Loads state.json. Missing/empty file => fresh empty root. Corrupt file
    // => moved aside to "<path>.corrupt-<stamp>-<rand>", observer notified,
    // fresh empty root. Future schemaVersion => read-only mode, file untouched.
    std::unique_ptr<FolderNode> load();

    // Serializes now (caller thread), schedules the debounced write.
    // selectedId: empty = none. No-op in read-only mode.
    void markDirty(const FolderNode &root, const std::string &selectedId);

    // Cancels the pending debounce and writes synchronously on this thread.
    void flush();

    bool isReadOnly() const { return readOnly_; }
    const std::string &lastSelectedId() const { return lastSelectedId_; }

private:
    void writePendingNow();
    std::string backupCorruptFile();

    std::string path_;
    Observer *observer_;
    std::chrono::milliseconds debounce_;
    bool readOnly_ = false;
    std::string lastSelectedId_;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::string pendingJson_;  // empty = nothing pending
    std::chrono::steady_clock::time_point deadline_;
    bool deadlineActive_ = false;
    bool stop_ = false;
    bool disposed_ = false;
    std::thread worker_;
};

}  // namespace vtg

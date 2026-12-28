// VirtualTabGroups.macos — StateStore implementation.

#include "VtgStore.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fstream>
#include <sstream>

namespace vtg {

StateStore::StateStore(std::string stateFilePath, Observer *observer,
                       std::chrono::milliseconds debounce)
    : path_(std::move(stateFilePath)), observer_(observer), debounce_(debounce) {
    worker_ = std::thread([this] {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!stop_) {
            if (deadlineActive_) {
                cv_.wait_until(lock, deadline_);
                // Re-check after wake: the deadline may have been re-armed
                // (markDirty burst) or cancelled (flush) while we waited.
                if (!stop_ && deadlineActive_ &&
                    std::chrono::steady_clock::now() >= deadline_) {
                    deadlineActive_ = false;
                    lock.unlock();
                    writePendingNow();
                    lock.lock();
                }
            } else {
                cv_.wait(lock);
            }
        }
    });
}

StateStore::~StateStore() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (disposed_) return;
        disposed_ = true;
    }
    flush();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

std::unique_ptr<FolderNode> StateStore::load() {
    lastSelectedId_.clear();

    struct stat st;
    if (stat(path_.c_str(), &st) != 0 || st.st_size == 0) {
        return std::make_unique<FolderNode>("");
    }

    std::string json;
    {
        std::ifstream in(path_, std::ios::binary);
        if (!in) return std::make_unique<FolderNode>("");
        std::ostringstream ss;
        ss << in.rdbuf();
        json = ss.str();
    }

    LoadedState state = parseState(json);

    if (state.futureSchema) {
        readOnly_ = true;
        if (observer_) {
            try {
                observer_->onFutureSchemaVersion(state.schemaVersionFound, 1);
            } catch (...) {}
        }
        return std::make_unique<FolderNode>("");
    }

    if (!state.root) {
        std::string backupPath = backupCorruptFile();
        if (!backupPath.empty() && observer_) {
            try {
                observer_->onRecoveredFromCorruptFile(backupPath);
            } catch (...) {}
        }
        return std::make_unique<FolderNode>("");
    }

    lastSelectedId_ = state.lastSelectedId;
    return std::move(state.root);
}

void StateStore::markDirty(const FolderNode &root, const std::string &selectedId) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (disposed_ || readOnly_) return;
    }
    std::string json = serializeState(root, selectedId);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pendingJson_ = std::move(json);
        deadline_ = std::chrono::steady_clock::now() + debounce_;
        deadlineActive_ = true;
    }
    cv_.notify_all();
}

void StateStore::writePendingNow() {
    std::string json;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pendingJson_.empty()) return;
        json = pendingJson_;
        // Do NOT clear yet — only on successful write.
    }

    std::string tmpPath = path_ + ".tmp";
    bool ok = false;
    std::string error;

    FILE *f = fopen(tmpPath.c_str(), "wb");
    if (!f) {
        error = std::string("open failed: ") + strerror(errno);
    } else {
        size_t written = fwrite(json.data(), 1, json.size(), f);
        int closeRc = fclose(f);
        if (written != json.size() || closeRc != 0) {
            error = "short write";
            unlink(tmpPath.c_str());
        } else if (rename(tmpPath.c_str(), path_.c_str()) != 0) {
            error = std::string("rename failed: ") + strerror(errno);
            unlink(tmpPath.c_str());
        } else {
            ok = true;
        }
    }

    if (ok) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pendingJson_ == json) pendingJson_.clear();
    } else {
        if (observer_) {
            try {
                observer_->onSaveFailed(error);
            } catch (...) {}
        }
        // Leave pendingJson_ set so the next markDirty/flush retries.
    }
}

void StateStore::flush() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (readOnly_) return;
        deadlineActive_ = false;
    }
    writePendingNow();
}

std::string StateStore::backupCorruptFile() {
    char stamp[32];
    time_t now = time(nullptr);
    struct tm utc;
    gmtime_r(&now, &utc);
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%SZ", &utc);
    std::string randomToken = newGuid().substr(0, 8);
    std::string backupPath = path_ + ".corrupt-" + stamp + "-" + randomToken;
    if (rename(path_.c_str(), backupPath.c_str()) != 0) return "";
    return backupPath;
}

}  // namespace vtg

#include "reader.h"
#include "device.h"
#include <algorithm>
#include <chrono>
#include <cstring>

using namespace std::chrono_literals;

namespace {
constexpr auto TRY_AGAIN_AFTER = 250ms;

std::string windowsText(DWORD code) {
    if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return "no such file";
    if (code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION) return "no access";
    return "Windows error " + std::to_string(code);
}

class File : public Source {
  public:
    static std::unique_ptr<Source> open(const std::wstring& path, std::string& error) {
        auto f = std::make_unique<File>();
        f->path = path;
        LARGE_INTEGER n;
        if (!f->connect() || !GetFileSizeEx(f->handle, &n)) return error = "cannot open the video: " + windowsText(GetLastError()), nullptr;
        f->length = n.QuadPart;
        return f;
    }
    ~File() override { close(); }
    int64_t size() override { return length; }
    bool read(int64_t at, uint8_t* to, int n) override {
        if (handle == INVALID_HANDLE_VALUE && !connect()) return false;
        while (n) {
            OVERLAPPED o{};
            o.Offset = (DWORD)at, o.OffsetHigh = (DWORD)(at >> 32);
            DWORD done = 0;
            // after a lost connection the old handle never works again
            if (!ReadFile(handle, to, n, &done, &o) || !done) return close(), false;
            at += done, to += done, n -= (int)done;
        }
        return true;
    }

  private:
    bool connect() {
        // others may replace or delete the file meanwhile, as with a browser
        handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        return handle != INVALID_HANDLE_VALUE;
    }
    void close() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
    std::wstring path;
    HANDLE handle = INVALID_HANDLE_VALUE;
    int64_t length = 0;
};
}

OpenSource openSource = File::open;

std::unique_ptr<Reader> Reader::open(const std::wstring& path, std::string& error) {
    auto source = openSource(path, error);
    return source ? std::make_unique<Reader>(std::move(source)) : nullptr;
}

Reader::Reader(std::unique_ptr<Source> s) : source(std::move(s)), bytes(source->size()), blocks((bytes + BLOCK - 1) / BLOCK) {
    thread = std::thread([this] {
        SetThreadDescription(GetCurrentThread(), L"reader");
        run();
    });
}

Reader::~Reader() {
    cancel();
    // a read that waits for the network ends by itself only after a long time
    while (WaitForSingleObject(thread.native_handle(), 10) == WAIT_TIMEOUT) CancelSynchronousIo(thread.native_handle());
    thread.join();
}

void Reader::cancel() {
    std::lock_guard g(m);
    stop = true;
    changed.notify_all();
}

void Reader::loops(bool on) {
    std::lock_guard g(m);
    wrap = on;
    changed.notify_all();
}

int Reader::length(int64_t block) const { return (int)std::min<int64_t>(BLOCK, bytes - block * BLOCK); }

int64_t Reader::distance(int64_t block) const { return (block - current + blocks) % blocks; }

int64_t Reader::wanted() {
    for (int64_t i = 0; i < std::min<int64_t>(AHEAD, blocks); i++) {
        if (!wrap && current + i >= blocks) break;
        if (const int64_t b = (current + i) % blocks; !kept.count(b)) return b;
    }
    return -1;
}

void Reader::run() {
    std::vector<uint8_t> data;
    std::unique_lock g(m);
    while (!stop) {
        const int64_t block = blocks ? wanted() : -1;
        there = block < 0 ? std::min<int64_t>(AHEAD * (int64_t)BLOCK, bytes) : distance(block) * BLOCK;
        if (block < 0) {
            changed.wait(g);
            continue;
        }
        g.unlock();
        data.resize(length(block));
        const bool ok = source->read(block * BLOCK, data.data(), (int)data.size());
        g.lock();
        if (!ok) {
            if (failingSince < 0) failingSince = (int64_t)GetTickCount64();
            changed.notify_all();
            changed.wait_for(g, TRY_AGAIN_AFTER, [this] { return stop; });
            continue;
        }
        failingSince = -1;
        kept[block] = std::move(data);
        data = {};
        // what is needed last goes first: that is what was just used
        while (kept.size() > KEPT) kept.erase(std::max_element(kept.begin(), kept.end(), [this](auto& a, auto& b) { return distance(a.first) < distance(b.first); }));
        changed.notify_all();
    }
}

void Reader::seek(int64_t to) {
    at = std::clamp<int64_t>(to, 0, bytes);
    if (at == bytes) return;
    std::lock_guard g(m);
    current = at / BLOCK;
    changed.notify_all();
}

int Reader::read(uint8_t* to, int n) {
    if (at >= bytes) return 0;
    const int64_t block = at / BLOCK;
    std::unique_lock g(m);
    if (current != block) current = block, changed.notify_all();
    auto found = kept.find(block);
    if (found == kept.end()) {
        waits = true;
        while (!stop && (found = kept.find(block)) == kept.end()) {
            if (failingSince >= 0 && (int64_t)GetTickCount64() - failingSince > GIVE_UP_MS) break;
            changed.wait_for(g, 100ms);
        }
        waits = false;
    }
    if (stop || found == kept.end()) return -1;
    const int from = (int)(at - block * BLOCK);
    n = std::min(n, (int)found->second.size() - from);
    std::memcpy(to, found->second.data() + from, n);
    at += n;
    return n;
}

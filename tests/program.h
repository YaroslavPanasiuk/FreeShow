#pragma once
// The real program, talked to as FreeShow does it.
#include "../src/device.h"
#include "check.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <json.hpp>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

using nlohmann::json;
using namespace std::chrono_literals;
inline double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// one end of a pipe, read by a thread
struct Pipe {
    HANDLE h = INVALID_HANDLE_VALUE;
    std::thread reader;
    std::mutex m;
    bool open(const std::string& name, std::function<void(const json&)> each) {
        for (int i = 0; i < 100 && h == INVALID_HANDLE_VALUE; i++) {
            h = CreateFileW((L"\\\\.\\pipe\\" + wide(name)).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (h == INVALID_HANDLE_VALUE) std::this_thread::sleep_for(50ms);
        }
        if (h == INVALID_HANDLE_VALUE) return false;
        reader = std::thread([this, each = std::move(each)] {
            std::string text;
            char part[65536];
            DWORD n;
            while (move(false, part, sizeof part, n) && n) {
                text.append(part, n);
                for (size_t at; (at = text.find('\n')) != std::string::npos; text.erase(0, at + 1)) each(json::parse(text.substr(0, at)));
            }
        });
        return true;
    }
    bool move(bool write, void* data, DWORD size, DWORD& n) {
        OVERLAPPED o{};
        o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        n = 0;
        const BOOL started = write ? WriteFile(h, data, size, nullptr, &o) : ReadFile(h, data, size, nullptr, &o);
        const bool ok = (started || GetLastError() == ERROR_IO_PENDING) && GetOverlappedResult(h, &o, &n, TRUE);
        CloseHandle(o.hEvent);
        return ok;
    }
    void say(const json& j) {
        std::lock_guard g(m);
        std::string line = j.dump() + "\n";
        DWORD n;
        move(true, line.data(), (DWORD)line.size(), n);
    }
    ~Pipe() {
        if (h != INVALID_HANDLE_VALUE) CancelIoEx(h, nullptr);
        if (reader.joinable()) reader.join();
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
};

struct Seen {
    double at;
    int number, corner; // the clip's frame number, -1 for none; brightness of the first pixel
};
struct Engine {
    PROCESS_INFORMATION process{};
    Pipe main, frames;
    std::mutex m;
    std::vector<json> heard;
    std::map<std::string, std::vector<Seen>> seen;
    struct Ring {
        HANDLE mapping = nullptr;
        const uint8_t* data = nullptr;
        size_t slotBytes = 0;
        int width = 0;
    };
    std::map<std::string, Ring> rings; // by memory
    std::string stats;
    // how many pictures an output has drawn so far; written once a second
    int64_t drawn(const std::string& output) {
        std::ifstream file(stats);
        int64_t n = -1;
        for (std::string line; std::getline(file, line);)
            if (const json j = json::parse(line, nullptr, false); !j.is_discarded())
                for (auto& o : j["outputs"])
                    if (o["id"] == output) n = o["refreshes"];
        return n;
    }

    DWORD endsWith = 0;
    bool start(const std::string& program, const std::string& gpu, const std::string& more = "") {
        static int count = 0;
        const std::string name = "engine-test-" + std::to_string(GetCurrentProcessId()) + gpu + std::to_string(++count);
        stats = (std::filesystem::temp_directory_path() / (name + ".jsonl")).string();
        std::wstring line = wide("\"" + program + "\" --pipe " + name + " --gpu " + gpu + " --max-seconds 60 --stats \"" + stats + "\" " + more);
        STARTUPINFOW info{};
        info.cb = sizeof info;
        if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &info, &process)) return false;
        return main.open(name, [this](const json& j) {
            std::lock_guard g(m);
            heard.push_back(j);
        }) && frames.open(name + "-frames", [this](const json& j) { picture(j); });
    }
    void picture(const json& j) {
        const std::string id = j["id"], memory = j["memory"];
        if (j["type"] == "frames") {
            Ring r;
            r.mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, wide(memory).c_str());
            r.data = (const uint8_t*)MapViewOfFile(r.mapping, FILE_MAP_READ, 0, 0, 0);
            r.slotBytes = j["slotBytes"];
            r.width = j["width"];
            rings[memory] = r;
            return;
        }
        const Ring& r = rings[memory];
        if (!r.data) return;
        // the barcode of the test clips in the first row of blocks, as brightness
        const uint8_t* p = r.data + r.slotBytes * (int)j["slot"];
        const int block = r.width / 40;
        const auto y = [&](int x) { return p[(size_t)block * r.width * 2 + x * 2 + 1]; };
        int number = y(block) < 160 ? -1 : 0;
        for (int k = 0; number >= 0 && k < 12; k++)
            if (y(block * (k + 2)) > 128) number |= 1 << k;
        const Seen one{now(), number, p[1]};
        frames.say({{"type", "frameDone"}, {"id", id}, {"slot", j["slot"]}, {"memory", memory}});
        std::lock_guard g(m);
        seen[id].push_back(one);
    }
    // what arrives in this time
    std::map<std::string, std::vector<Seen>> watch(double seconds) {
        {
            std::lock_guard g(m);
            seen.clear();
        }
        std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
        std::lock_guard g(m);
        return seen;
    }
    bool wait(const json& part, double seconds) {
        for (const double end = now() + seconds; now() < end; std::this_thread::sleep_for(10ms)) {
            std::lock_guard g(m);
            for (auto& j : heard) {
                bool all = true;
                for (auto& [k, v] : part.items()) all = all && j.contains(k) && j[k] == v;
                if (all) return true;
            }
        }
        return false;
    }
    // an output is complete with its text; an unusable one counts, too
    void text(const std::string& output) { main.say({{"type", "text"}, {"output", output}, {"seq", 1}, {"handle", "1"}, {"width", 10}, {"height", 10}}); }
    void forget() {
        std::lock_guard g(m);
        heard.clear();
    }
    ~Engine() {
        main.say({{"type", "quit"}});
        DWORD code = 99;
        const bool ended = WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0;
        GetExitCodeProcess(process.hProcess, &code);
        CHECK(ended && code == endsWith, "the engine ended with %lu instead of %lu", code, endsWith);
        if (!ended) TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
};

inline int uneven(const std::vector<Seen>& s) {
    int n = 0;
    for (size_t i = 1; i < s.size(); i++) n += (s[i].number - s[i - 1].number + 1000) % 1000 != 1;
    return n;
}
inline json hidden(const std::string& id, int w = 1920, int h = 1080, double fps = 50) { return {{"id", id}, {"size", {w, h}}, {"fps", fps}}; }
inline json stream(const std::string& id, const std::string& output, int w = 1920, int h = 1080, int fps = 50) { return {{"id", id}, {"output", output}, {"width", w}, {"height", h}, {"fps", fps}}; }
inline json scene(const std::string& output, const std::vector<std::pair<int, std::string>>& videos, std::array<int, 3> fill = {0, 0, 0}) {
    json s{{"type", "scene"}, {"output", output}, {"at", 0}, {"fill", fill}, {"layers", json::array()}, {"videos", json::array()}};
    for (auto& [id, path] : videos) {
        s["layers"].push_back({{"id", id}, {"video", id}});
        s["videos"].push_back({{"id", id}, {"path", path}});
    }
    return s;
}

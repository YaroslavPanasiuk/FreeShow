// screens_test <gpu> <folder with the test clips> <fsengine.exe>: several outputs in the real program, without a window.
// Their pictures are read as FreeShow's sender does it.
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
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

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

    bool start(const std::string& program, const std::string& gpu) {
        const std::string name = "screens-test-" + std::to_string(GetCurrentProcessId()) + gpu;
        stats = (std::filesystem::temp_directory_path() / (name + ".jsonl")).string();
        std::wstring line = wide("\"" + program + "\" --pipe " + name + " --gpu " + gpu + " --max-seconds 60 --stats \"" + stats + "\"");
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
        CHECK(ended && code == 0, "the engine did not end by itself: %lu", code);
        if (!ended) TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
};

static int uneven(const std::vector<Seen>& s) {
    int n = 0;
    for (size_t i = 1; i < s.size(); i++) n += (s[i].number - s[i - 1].number + 1000) % 1000 != 1;
    return n;
}
static json hidden(const std::string& id, int w = 1920, int h = 1080, double fps = 50) { return {{"id", id}, {"size", {w, h}}, {"fps", fps}}; }
static json stream(const std::string& id, const std::string& output, int w = 1920, int h = 1080, int fps = 50) { return {{"id", id}, {"output", output}, {"width", w}, {"height", h}, {"fps", fps}}; }
static json scene(const std::string& output, const std::vector<std::pair<int, std::string>>& videos, std::array<int, 3> fill = {0, 0, 0}) {
    json s{{"type", "scene"}, {"output", output}, {"at", 0}, {"fill", fill}, {"layers", json::array()}, {"videos", json::array()}};
    for (auto& [id, path] : videos) {
        s["layers"].push_back({{"id", id}, {"video", id}});
        s["videos"].push_back({{"id", id}, {"path", path}});
    }
    return s;
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string gpu = argv[1], clips = argv[2], A = clips + "/h264_1080p50_A.mp4", B = clips + "/h264_1080p50_B.mp4";
    {
        Engine e;
        if (!e.start(argv[3], gpu)) return std::printf("the engine did not start\n"), 1;
        e.main.say({{"type", "hello"}, {"v", 2}});
        e.frames.say({{"type", "hello"}, {"v", 2}});
        CHECK(e.wait({{"type", "hello"}, {"v", 2}}, 3), "no greeting");
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("b")}}});
        e.main.say({{"type", "frames"}, {"streams", {stream("a", "a"), stream("b", "b"), stream("a-small", "a", 1280, 720)}}});
        e.main.say(scene("a", {{1, A}}));
        e.main.say(scene("b", {{1, A}}));
        e.text("a"), e.text("b");
        CHECK(e.wait({{"type", "playing"}, {"output", "a"}, {"id", 1}}, 5) && e.wait({{"type", "playing"}, {"output", "b"}, {"id", 1}}, 5), "both should play");
        CHECK(e.wait({{"type", "shown"}, {"output", "a"}}, 5) && e.wait({{"type", "shown"}, {"output", "b"}}, 5), "both should be shown");
        std::this_thread::sleep_for(500ms);
        auto got = e.watch(3);
        for (const char* id : {"a", "b", "a-small"}) CHECK(got[id].size() >= 147 && got[id].size() <= 153 && uneven(got[id]) == 0, "%s: %zu pictures in 3 s, %d uneven steps", id, got[id].size(), uneven(got[id]));
        const auto apart = [&] {
            int most = 0;
            for (auto& x : got["a"])
                for (auto& y : got["b"])
                    if (std::abs(x.at - y.at) < 0.004) most = std::max(most, std::min((x.number - y.number + 1000) % 1000, (y.number - x.number + 1000) % 1000));
            return most;
        };
        CHECK(apart() <= 1, "%d frames apart", apart());

        // a scene, its colour and its text answer belong to one output; the other goes on
        e.main.say(scene("b", {}, {255, 255, 255}));
        e.main.say({{"type", "text"}, {"output", "b"}, {"seq", 5}, {"handle", "1"}, {"width", 10}, {"height", 10}});
        got = e.watch(1);
        CHECK(uneven(got["a"]) == 0 && got["a"].size() > 45, "a was disturbed: %d uneven of %zu", uneven(got["a"]), got["a"].size());
        CHECK(!got["b"].empty() && got["b"].back().corner > 230 && got["a"].back().corner < 60, "the colour went to the wrong output");
        CHECK(e.wait({{"type", "textDone"}, {"output", "b"}, {"seq", 5}}, 1), "no answer about the text of b");

        // outputs come and go ten times while a plays
        e.forget();
        std::thread changes([&] {
            for (int i = 0; i < 10; i++) {
                e.main.say({{"type", "outputs"}, {"outputs", i % 2 ? json::array({hidden("a"), hidden("b")}) : json::array({hidden("a")})}});
                if (i % 2) e.main.say(scene("b", {{1, A}})), e.text("b");
                std::this_thread::sleep_for(200ms);
            }
        });
        got = e.watch(2.2);
        changes.join();
        CHECK(uneven(got["a"]) == 0 && got["a"].size() > 100, "a while b came and went: %d uneven of %zu", uneven(got["a"]), got["a"].size());
        CHECK(e.wait({{"type", "shown"}, {"output", "b"}}, 3), "b is not shown again");
        got = e.watch(0.5);
        CHECK(got["b"].size() > 20 && got["b"].back().number >= 0 && apart() <= 1, "b after ten changes: %zu pictures, %d apart", got["b"].size(), apart());

        // a stream moves to another output: no picture of the old one afterwards
        e.main.say(scene("b", {}, {255, 255, 255}));
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("a", "b")})}});
        std::this_thread::sleep_for(500ms);
        got = e.watch(0.5);
        int wrong = 0;
        for (auto& x : got["a"]) wrong += x.corner < 230;
        CHECK(got["a"].size() > 20 && wrong == 0, "moved stream: %zu pictures, %d of the old output", got["a"].size(), wrong);
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("a", "a")})}});

        // a video that cannot be played names its number, the others go on; so does a missing screen
        std::this_thread::sleep_for(500ms);
        e.main.say(scene("b", {{7, clips + "/prores4444_1080p50_alpha.mov"}}));
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("b"), {{"id", "gone"}, {"at", {99999, 99999}}}}}});
        got = e.watch(1);
        CHECK(e.wait({{"type", "error"}, {"what", "video"}, {"video", 7}}, 1), "no word about the video");
        CHECK(e.wait({{"type", "error"}, {"what", "output"}, {"output", "gone"}}, 1), "no word about the missing screen");
        CHECK(uneven(got["a"]) == 0 && got["a"].size() > 45, "a was disturbed by the others' errors: %d uneven", uneven(got["a"]));

        // another rate
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("c", 1280, 720, 25)}}});
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("c", "c", 1280, 720)})}});
        e.main.say(scene("c", {{1, A}}));
        e.text("c");
        CHECK(e.wait({{"type", "shown"}, {"output", "c"}}, 3), "c is not shown");
        std::this_thread::sleep_for(100ms);
        got = e.watch(1);
        CHECK(got["c"].size() >= 24 && got["c"].size() <= 26, "25 a second: %zu", got["c"].size());

        // with nobody receiving FreeShow asks for one picture a second, and no more are drawn; a receiver gets all of them at once
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("c", "c", 1280, 720, 1)})}});
        std::this_thread::sleep_for(1500ms);
        const int64_t before = e.drawn("c");
        got = e.watch(3);
        const int64_t idle = e.drawn("c") - before;
        CHECK(before > 0 && idle >= 2 && idle <= 5 && got["c"].size() >= 2 && got["c"].size() <= 4, "idle: %d drawn, %zu sent in 3 s", (int)idle, got["c"].size());
        e.main.say({{"type", "frames"}, {"streams", json::array({stream("c", "c", 1280, 720)})}});
        std::this_thread::sleep_for(100ms);
        got = e.watch(1);
        CHECK(got["c"].size() >= 24 && got["c"].size() <= 26, "a receiver came: %zu", got["c"].size());

        // it covers a window that shows the video already, so it waits until it is told what to show and that has faded in
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("late")}}});
        e.text("late");
        CHECK(!e.wait({{"type", "shown"}, {"output", "late"}}, 3.5), "shown without a word about videos");
        json faint = scene("late", {{1, A}});
        faint["layers"][0]["alpha"] = 0.0;
        e.main.say(faint);
        CHECK(e.wait({{"type", "playing"}, {"output", "late"}, {"id", 1}}, 3), "it should play before it is shown");
        CHECK(!e.wait({{"type", "shown"}, {"output", "late"}}, 1), "shown before the video has faded in");
        e.main.say({{"type", "alpha"}, {"output", "late"}, {"at", 10.0}, {"values", {{1, 1.0}}}});
        CHECK(e.wait({{"type", "shown"}, {"output", "late"}}, 1), "not shown with the complete picture");
        // without a video, too
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("plain")}}});
        e.main.say(scene("plain", {}));
        e.text("plain");
        CHECK(e.wait({{"type", "shown"}, {"output", "plain"}}, 2), "not shown without a video");
        std::lock_guard g(e.m);
        int errors = 0;
        for (auto& j : e.heard) errors += j["type"] == "error";
        CHECK(errors == 2, "%d errors instead of 2", errors);
    }
    std::printf(failures ? "screens: %d failures\n" : "screens: all passed\n", failures);
    return failures ? 1 : 0;
}

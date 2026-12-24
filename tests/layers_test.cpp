// layers_test <gpu> <folder with the test clips>: several videos, pausing, jumping, sound; in real time at 50 refreshes a second
#include "../src/layers.h"
#include "barcode.h"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <thread>

using namespace std::chrono_literals;

struct Screen {
    Device& d;
    Videos videos;
    Layers layers;
    ComPtr<ID3D11Texture2D> copyHd, copy4k;
    int64_t refresh = 0;
    std::chrono::steady_clock::time_point begun = std::chrono::steady_clock::now();
    explicit Screen(Device& device) : d(device), videos(device), layers(device, videos) {}
    void show(const SceneMsg& m, double at) { layers.scene(m, videos.players(m), at); }
    void clock(const ClockMsg& c, double) { videos.clock(c); }
    double seconds() const { return refresh / 50.0; }
    // each: called after every refresh with the layers' numbers on the screen
    void run(double length, const std::function<void(const std::vector<Drawn>&)>& each = {}) {
        for (const int64_t end = refresh + std::llround(length * 50); refresh < end;) {
            refresh++;
            std::this_thread::sleep_until(begun + 20ms * refresh);
            auto& shown = layers.frames(refresh, seconds(), 50);
            if (each) each(shown);
        }
    }
    int number(const Drawn& l) { return l.frame ? readBarcode(d, *l.frame, l.frame->width > 2000 ? copy4k : copyHd) : -9; }
};

struct One {
    LayerMsg layer;
    VideoMsg video;
};
// each layer has a video of its own with the same number
static One layer(int id, const std::string& path, double alpha = 1) { return {{id, id, alpha}, {id, path}}; }
static SceneMsg scene(std::vector<One> layers) {
    SceneMsg s;
    for (auto& l : layers) s.layers.push_back(l.layer), s.videos.push_back(l.video);
    return s;
}
static ClockMsg clockOf(int id, double time, bool paused, bool jump = false, bool loop = true, bool sound = false) { return {id, time, paused, loop, sound, jump}; }

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;
    const std::string clips = argv[2], A = clips + "/h264_1080p50_A.mp4", B = clips + "/h264_1080p50_B.mp4", K = clips + "/h264_2160p50.mp4";

    {
        Screen s(*d);
        s.show(scene({layer(1, A)}), 0);
        s.run(1);
        CHECK(s.layers.takeStarted() == std::vector<int>{1}, "the first video did not start");
        // the second one is not there yet: the first stays as it is
        s.show(scene({layer(1, A), layer(2, B, 0)}), s.seconds());
        int last = -1, gaps = 0, both = 0;
        s.run(1, [&](auto& shown) {
            const int n = s.number(shown[0]);
            if (last >= 0 && n != last + 1) gaps++;
            last = n;
            if (shown.size() == 2 && shown[1].frame) both++;
        });
        CHECK(gaps == 0, "the first video missed %d frames while the second one opened", gaps);
        CHECK(both > 25, "both for %d refreshes", both);
        CHECK(s.layers.takeStarted() == std::vector<int>{2}, "the second video did not start");
        // a third one: only two are decoded, the first keeps its picture
        s.show(scene({layer(1, A), layer(2, B), layer(3, A)}), s.seconds());
        int still = -1, moved = 0, second = 0, before = -1;
        s.run(1, [&](auto& shown) {
            const int n = s.number(shown[0]), m = s.number(shown[1]);
            if (still >= 0 && n != still) moved++;
            still = n;
            if (before >= 0 && m != before + 1) second++;
            before = m;
        });
        CHECK(moved == 0 && still >= 0, "the first video moved %d times", moved);
        CHECK(second == 0, "the second video missed %d frames", second);
        CHECK(s.videos.decoding() == 2, "%d decoders", s.videos.decoding());
        CHECK(s.layers.takeStarted() == std::vector<int>{3}, "the same file under another number did not start");
        // the fade is shown a moment later, so the others stay for that long, in their order
        s.show(scene({layer(3, A)}), s.seconds());
        s.run(0.02, [&](auto& shown) { CHECK(shown.size() == 3 && shown[0].id == 1 && shown[1].id == 2 && shown[2].id == 3, "%zu layers right after", shown.size()); });
        s.run(0.06);
        s.run(0.1, [&](auto& shown) { CHECK(shown.size() == 1 && shown[0].id == 3 && shown[0].frame, "one layer should be left"); });

        // pause: the same picture, then the next one
        last = -1;
        s.run(0.1, [&](auto& shown) { last = s.number(shown[0]); });
        s.clock(clockOf(3, last / 50.0, true), s.seconds());
        s.run(1, [&](auto& shown) { CHECK(s.number(shown[0]) == last, "moves while paused"); });
        s.clock(clockOf(3, last / 50.0, false), s.seconds());
        s.run(0.5, [&](auto& shown) {
            const int n = s.number(shown[0]);
            CHECK(n == last + 1, "frame %d after %d", n, last);
            last = n;
        });
        // jump while paused, and a fade does not care about pauses
        s.clock(clockOf(3, last / 50.0, true), s.seconds());
        s.clock(clockOf(3, 7.3, true, true), s.seconds());
        int empty = 0;
        s.run(0.8, [&](auto& shown) {
            if (shown.empty() || !shown[0].frame) empty++;
            else last = s.number(shown[0]);
        });
        CHECK(empty == 0 && last == 365, "jump while paused: frame %d, %d empty", last, empty);
        AlphaMsg a;
        double alpha = 1;
        for (int i = 1; i <= 25; i++) {
            a.at = i * 20.0;
            a.values = {{3, 1 - i / 25.0}};
            s.layers.alpha(a, s.seconds());
            s.run(0.02, [&](auto& shown) { alpha = shown[0].alpha; });
        }
        CHECK(alpha < 0.3 && alpha > 0, "opacity %.2f", alpha);
        s.run(0.1, [&](auto& shown) { alpha = shown[0].alpha; });
        CHECK(alpha == 0, "opacity %.2f at the end", alpha);
    }
    {
        // started in the middle, as after a crash
        Screen s(*d);
        One l = layer(1, K);
        l.video.time = 12.4;
        s.show(scene({l}), 0);
        double off = 9;
        s.run(1.6, [&](auto& shown) { if (!shown.empty() && shown[0].frame) off = shown[0].frame->time - (12.4 + s.seconds()); });
        CHECK(std::abs(off) < 0.15, "started in the middle: %.3f s off", off);
        // jump while playing: the old picture stays until the new one is there
        s.clock(clockOf(1, 3, false, true), s.seconds());
        const double asked = s.seconds();
        int empty = 0;
        s.run(1.2, [&](auto& shown) {
            if (!shown[0].frame) empty++;
            else off = shown[0].frame->time - (3 + s.seconds() - asked);
        });
        CHECK(empty == 0 && std::abs(off) < 0.15, "jump while playing: %.3f s off, %d empty", off, empty);
        // no loop: stays at the end; loop again: from the start
        s.clock(clockOf(1, 19.7, false, true, false), s.seconds());
        int n = -1;
        s.run(1.5, [&](auto& shown) { n = s.number(shown[0]); });
        CHECK(n == 999, "ends with frame %d", n);
        // a jump aims at real time, which can be ahead of the refreshes counted here when the computer is busy
        const auto real = std::chrono::steady_clock::now();
        s.clock(clockOf(1, 20, false, false, true), s.seconds());
        s.run(1, [&](auto& shown) { n = s.number(shown[0]); });
        const double passed = std::chrono::duration<double>(std::chrono::steady_clock::now() - real).count();
        std::printf("loop on: frame %d after %.2f s\n", n, passed);
        CHECK(n > 10 && n < passed * 50 + 10, "after switching the loop on: frame %d after %.2f s", n, passed);
    }
    const std::string withSound = (std::filesystem::temp_directory_path() / ("fsengine_sound_" + std::string(argv[1]) + ".mp4")).string();
    std::system(("ffmpeg -v error -y -i \"" + A + "\" -f lavfi -i sine=440 -c:v copy -c:a aac -shortest \"" + withSound + "\"").c_str());
    for (int kind = 0; kind < 3; kind++) {
        // FreeShow's time is 0.2 s ahead: only a video that is heard follows, and evenly
        const bool sound = kind == 0, track = kind != 1;
        Screen s(*d);
        s.show(scene({layer(1, track ? withSound : A)}), 0);
        s.run(0.6);
        double at = 0;
        s.run(0.02, [&](auto& shown) { at = shown[0].frame->time; });
        s.clock(clockOf(1, at + 0.2, false, false, true, kind != 2), s.seconds());
        const double since = s.seconds();
        int last = -1, sinceSkip = 99;
        double off = 9;
        s.run(2, [&](auto& shown) {
            const int n = s.number(shown[0]);
            if (last >= 0 && n != last + 1) {
                CHECK(n == last + 2 && sinceSkip >= 4, "from %d to %d after %d frames", last, n, sinceSkip);
                sinceSkip = 0;
            } else sinceSkip++;
            last = n;
            off = at + 0.2 + s.seconds() - since - shown[0].frame->time;
        });
        CHECK(sound ? std::abs(off) < 0.045 : off > 0.17 && off < 0.23, "kind %d: %.3f s behind", kind, off);
    }
    {
        Screen s(*d);
        s.show(scene({layer(1, A), layer(2, clips + "/none.mp4")}), 0);
        int ok = 0;
        s.run(0.6, [&](auto& shown) { for (auto& l : shown) if (l.id == 1 && l.frame) ok++; });
        int id = 0;
        CHECK(s.layers.takeError(error, id) && id == 2 && error.find("none.mp4") != std::string::npos && ok > 5, "a missing video: %d %s, %d", id, error.c_str(), ok);
        // many changes in a short time must not make the screen wait
        double longest = 0;
        auto t = std::chrono::steady_clock::now();
        for (int i = 3; i < 40; i++) {
            s.show(scene({layer(i - 1, i % 2 ? A : K, 0.5), layer(i, i % 2 ? K : A)}), s.seconds());
            for (int k = 0; k < 2; k++) {
                s.refresh++;
                std::this_thread::sleep_until(s.begun + 20ms * s.refresh);
                t = std::chrono::steady_clock::now();
                s.layers.frames(s.refresh, s.seconds(), 50);
                longest = std::max(longest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
            }
        }
        CHECK(longest < 15, "waited %.1f ms", longest);
        s.run(1.5);
        CHECK(s.videos.decoding() == 2, "%d decoders after many changes", s.videos.decoding());
    }
    std::printf(failures ? "layers: %d failures\n" : "layers: all passed\n", failures);
    return failures ? 1 : 0;
}

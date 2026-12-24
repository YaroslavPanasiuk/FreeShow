// videos_test <gpu> <folder with the test clips>: one video on several screens, each with its own refresh rate, in real time
#include "../src/layers.h"
#include "barcode.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <thread>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

static const Clock::time_point zero = Clock::now();
static double now() { return std::chrono::duration<double>(Clock::now() - zero).count(); }

struct Screen {
    Layers layers;
    double hz, phase;
    int64_t refresh;
    std::vector<int64_t> frames; // number shown at each refresh, -1 for none
    std::vector<double> times;
    const VideoFrame* top = nullptr; // of the last refresh
    int64_t lower = -1;               // the frame of the lowest layer
    Screen(Device& d, Videos& v, double rate, double off) : layers(d, v), hz(rate), phase(off), refresh((int64_t)(now() * rate) + 1) {}
    double due() const { return refresh / hz + phase; }
};

// lets all screens run, each at its own rate, on one thread: the order of their refreshes is what matters here
static void run(std::vector<Screen*> screens, double length, const std::function<void(Screen&)>& each = {}) {
    for (auto* s : screens) s->refresh = std::max(s->refresh, (int64_t)((now() - s->phase) * s->hz)); // one refresh may be a little late
    for (const double end = now() + length;;) {
        Screen& s = **std::min_element(screens.begin(), screens.end(), [](auto* a, auto* b) { return a->due() < b->due(); });
        if (s.due() > end) return;
        std::this_thread::sleep_until(zero + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s.due())));
        auto& shown = s.layers.frames(s.refresh, s.due(), s.hz);
        s.top = shown.empty() ? nullptr : shown.back().frame.get();
        s.lower = shown.empty() || !shown[0].frame ? -1 : shown[0].frame->index;
        s.frames.push_back(s.top ? s.top->index : -1);
        s.times.push_back(s.due());
        if (each) each(s);
        s.refresh++;
    }
}

static SceneMsg one(const std::string& path, int layer = 1, int video = 1, double alpha = 1) {
    SceneMsg s;
    s.layers = {{layer, video, alpha}};
    s.videos = {{video, path}};
    return s;
}
static void show(Videos& v, Screen& s, const SceneMsg& m) { s.layers.scene(m, v.players(m), now()); }

static int gaps(const Screen& s, size_t from = 0) {
    int n = 0;
    int64_t last = -1;
    for (size_t i = from; i < s.frames.size(); i++) {
        if (s.frames[i] < 0) continue;
        if (last >= 0 && (s.frames[i] > last + 1 || s.frames[i] < last)) n++;
        last = s.frames[i];
    }
    return n;
}
// the most frames between two screens at one moment
static int64_t apart(const Screen& a, const Screen& b, double after) {
    int64_t most = 0;
    size_t k = 0;
    for (size_t i = 0; i < a.times.size(); i++) {
        while (k + 1 < b.times.size() && b.times[k + 1] <= a.times[i]) k++;
        if (a.times[i] < after || b.times.empty() || b.times[k] > a.times[i] || a.times[i] - b.times[k] > 1.5 / b.hz || a.frames[i] < 0 || b.frames[k] < 0) continue;
        most = std::max(most, std::abs(a.frames[i] - b.frames[k]));
    }
    return most;
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;
    const std::string clips = argv[2], A = clips + "/h264_1080p50_A.mp4", B = clips + "/h264_1080p50_B.mp4";

    for (auto [hzA, hzB] : {std::pair{50.0, 120.0}, {50.0, 50.0}, {60.0, 50.0}}) {
        Videos videos(*d);
        Screen a(*d, videos, hzA, 0), b(*d, videos, hzB, 0.004);
        show(videos, a, one(A));
        show(videos, b, one(A));
        run({&a, &b}, 3);
        CHECK(videos.decoding() == 1, "%d decoders for one video", videos.decoding());
        CHECK(gaps(a) + gaps(b) == 0 && a.frames.back() > 100, "%g and %g Hz: %d and %d gaps, at frame %lld", hzA, hzB, gaps(a), gaps(b), (long long)a.frames.back());
        CHECK(apart(a, b, 0) <= 1, "%g and %g Hz: %lld frames apart", hzA, hzB, (long long)apart(a, b, 0));
        CHECK(a.layers.takeStarted() == std::vector<int>{1} && b.layers.takeStarted() == std::vector<int>{1}, "both have to say that they started");
    }
    {
        Videos videos(*d);
        Screen a(*d, videos, 50, 0), b(*d, videos, 120, 0.003), c(*d, videos, 50, 0.011);
        show(videos, a, one(A));
        show(videos, b, one(A));
        run({&a, &b}, 1);
        // a pause stops both at the same frame
        videos.clock({1, 0, true});
        run({&a, &b}, 0.1);
        const int64_t still = a.frames.back();
        CHECK(b.frames.back() == still, "paused at %lld and %lld", (long long)still, (long long)b.frames.back());
        // one that comes while it stands gets the same picture
        show(videos, c, one(A));
        run({&a, &b, &c}, 0.3);
        CHECK(a.frames.back() == still && b.frames.back() == still && c.frames.back() == still, "stands at %lld, %lld, %lld", (long long)a.frames.back(), (long long)b.frames.back(), (long long)c.frames.back());
        videos.clock({1, 0, false});
        const double resumed = now();
        run({&a, &b, &c}, 1);
        const auto since = [&](const Screen& s, double t) { return (size_t)(std::lower_bound(s.times.begin(), s.times.end(), t) - s.times.begin()); };
        CHECK(gaps(a) <= 1 && gaps(b) <= 1 && gaps(c) <= 1, "after a pause: %d, %d, %d gaps", gaps(a), gaps(b), gaps(c));
        for (auto* s : {&a, &b, &c}) CHECK(gaps(*s, since(*s, resumed + 0.05)) == 0, "%g Hz: gaps later than the start", s->hz);
        CHECK(apart(a, b, resumed) <= 1 && apart(a, c, resumed) <= 1, "after a pause %lld and %lld apart", (long long)apart(a, b, resumed), (long long)apart(a, c, resumed));
        // a jump reaches all, and nobody is black meanwhile
        videos.clock({1, 7, false, true, false, true});
        const size_t fromA = a.frames.size(), fromB = b.frames.size();
        const double jumped = now();
        double offA = 9, offB = 9;
        run({&a, &b, &c}, 1, [&](Screen& s) {
            if (s.top) (&s == &a ? offA : offB) = s.top->time - (7 + s.due() - jumped);
        });
        CHECK(std::abs(offA) < 0.15 && std::abs(offB) < 0.15, "after a jump %.3f and %.3f s off", offA, offB);
        CHECK(std::count(a.frames.begin() + fromA, a.frames.end(), -1) + std::count(b.frames.begin() + fromB, b.frames.end(), -1) == 0, "black during a jump");
        // one leaves, the others go on; the last one ends the decoder
        const size_t from = a.frames.size();
        b.layers.scene(SceneMsg{}, {}, now());
        run({&a, &b, &c}, 0.6);
        CHECK(gaps(a, from) == 0 && videos.decoding() == 1 && b.layers.empty(), "one screen left: %d gaps", gaps(a, from));
        a.layers.scene(SceneMsg{}, {}, now());
        c.layers.scene(SceneMsg{}, {}, now());
        run({&a, &c}, 0.2);
        CHECK(videos.decoding() == 0, "%d decoders with nobody watching", videos.decoding());
    }
    {
        // a crossfade that starts a little later on the second screen, which leaves in the middle
        Videos videos(*d);
        Screen a(*d, videos, 50, 0), b(*d, videos, 50, 0.009);
        show(videos, a, one(A));
        show(videos, b, one(A));
        run({&a, &b}, 0.8);
        SceneMsg both = one(A);
        both.layers.push_back({2, 2, 0});
        both.videos.push_back({2, B});
        int64_t last = -1;
        int gapsA = 0;
        const auto lower = [&](Screen& s) {
            if (&s != &a) return;
            if (last >= 0 && (s.lower < last || s.lower > last + 1)) gapsA++, std::printf("  frame %lld after %lld, %.1f ms late\n", (long long)s.lower, (long long)last, (now() - s.due()) * 1000);
            last = s.lower;
        };
        show(videos, a, both);
        run({&a, &b}, 0.06, lower);
        show(videos, b, both);
        run({&a, &b}, 0.6, lower);
        CHECK(videos.decoding() == 2, "%d decoders in a crossfade on two screens", videos.decoding());
        b.layers.scene(SceneMsg{}, {}, now());
        run({&a, &b}, 0.4, lower);
        CHECK(gapsA == 0 && last > 50, "the lower video had %d gaps on the screen that stays, at %lld", gapsA, (long long)last);
        // one screen goes its own way: same layer, same file, another number; the picture stays until the new video is there
        show(videos, a, one(A));
        run({&a}, 0.3);
        SceneMsg own = one(A, 1, 3);
        own.videos[0].time = 15;
        const size_t from = a.frames.size();
        show(videos, a, own);
        double at = 0;
        run({&a}, 1, [&](Screen& s) { at = s.top ? s.top->time : -1; });
        CHECK(std::count(a.frames.begin() + from, a.frames.end(), -1) == 0 && at > 15.7 && at < 16.3, "its own way: at %.2f s", at);
        CHECK(videos.decoding() == 1, "%d decoders afterwards", videos.decoding());
    }
    {
        // screens on threads of their own, videos coming and going
        Videos videos(*d);
        std::atomic<bool> stop{false};
        std::atomic<int> refreshes{0}, slow{0};
        std::vector<std::thread> threads;
        for (int i = 0; i < 3; i++)
            threads.emplace_back([&, i] {
                Screen s(*d, videos, i == 1 ? 120 : 50, i * 0.003);
                for (int n = 0; !stop; n++) {
                    show(videos, s, one(n % 2 ? A : B, n + 1, n % 5 + 1));
                    run({&s}, 0.05 + 0.02 * i, [&](Screen&) { refreshes++; });
                    if (now() - s.due() > 0.03) slow++;
                }
            });
        for (int n = 0; n < 60; n++) {
            videos.clock({n % 5 + 1, n * 0.1, n % 3 == 0, true, false, n % 4 == 0});
            std::this_thread::sleep_for(50ms);
        }
        stop = true;
        for (auto& t : threads) t.join();
        std::printf("  threads: %d refreshes, %d late\n", refreshes.load(), slow.load());
        CHECK(refreshes > 300 && slow < 6 && videos.decoding() == 0, "%d refreshes, %d late, %d decoders left", refreshes.load(), slow.load(), videos.decoding());
    }
    std::printf(failures ? "videos: %d failures\n" : "videos: all passed\n", failures);
    return failures ? 1 : 0;
}

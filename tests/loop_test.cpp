// loop_test <gpu> <folder with the test clips>: speed, loops with their own start and end, and the soft loop, by the numbers printed in the clip
#include "stage.h"
#include <filesystem>
#include <string>

struct Seen {
    int frame = -1, over = -1;
    double alpha = 0;
};

struct Stage : Screen {
    using Screen::Screen;
    std::vector<Seen> play(double length) {
        std::vector<Seen> out;
        run(length, [&](auto& shown) {
            Seen s;
            if (!shown.empty() && shown[0].frame) {
                s.frame = number(shown[0]);
                s.alpha = shown[0].overAlpha;
                if (shown[0].over) s.over = readBarcode(d, *shown[0].over, copyHd);
            }
            out.push_back(s);
        });
        return out;
    }
};

static SceneMsg with(const std::string& path, Course course, double time = 0, bool paused = false) {
    One l = layer(1, path);
    l.video.course = course;
    l.video.time = time;
    l.video.paused = paused;
    return scene({l});
}
static ClockMsg said(double time, Course course, bool jump = false, bool paused = false, bool loop = true, bool sound = false) {
    ClockMsg c = clockOf(1, time, paused, jump, loop, sound);
    c.course = course;
    return c;
}

// how often the picture is not the next one of a loop from first to last that goes on with "again"
static int breaks(const std::vector<Seen>& seen, int last, int again, int& loops, int step = 1) {
    int n = 0, before = -1;
    loops = 0;
    for (auto& s : seen) {
        if (s.frame < 0) {
            n += before >= 0;
            continue;
        }
        if (before >= 0) {
            const bool round = before + step > last && s.frame >= again && s.frame < again + step;
            loops += round;
            if (s.frame != before + step && !round) n++, std::printf("  %d after %d\n", s.frame, before);
        }
        before = s.frame;
    }
    return n;
}

static void trimmed(Device& d, const std::string& A) {
    Stage s(d);
    // from the frame 115 to the frame 199; neither of them is a key frame
    s.show(with(A, {1, 2.3, 4}, 2.3), 0);
    const auto seen = s.play(6);
    int first = -1, loops;
    for (auto& f : seen)
        if (first < 0) first = f.frame;
    CHECK(first == 115, "starts with %d", first);
    CHECK(breaks(seen, 199, 115, loops) == 0 && loops >= 3, "%d loops", loops);
    CHECK(s.videos.decoding() == 1, "one video");
    // without the loop it stays at its end, and goes on from its start
    s.clock(said(3.9, {1, 2.3, 4}, true, false, false), s.seconds());
    auto end = s.play(1);
    CHECK(end.back().frame == 199, "stays at %d", end.back().frame);
    s.clock(said(4, {1, 2.3, 4}), s.seconds());
    end = s.play(1);
    CHECK(end.back().frame > 130 && end.back().frame < 170, "goes on, at %d", end.back().frame);
    // the end moves while it plays: always a picture, and then the new loop
    s.clock(said(end.back().frame / 50.0, {1, 2.3, 3.5}), s.seconds());
    end = s.play(3);
    CHECK(std::all_of(end.begin(), end.end(), [](auto& f) { return f.frame >= 0 && f.frame <= 174; }), "a frame outside");
    end.erase(end.begin(), end.begin() + 50);
    CHECK(breaks(end, 174, 115, loops) == 0 && loops >= 1, "%d loops with another end", loops);
    // and without any limits
    s.clock(said(3, {}), s.seconds());
    end = s.play(2.5);
    CHECK(end.back().frame > 230, "runs on, at %d", end.back().frame);
}

static void soft(Device& d, const std::string& A) {
    Stage s(d);
    // the frames 0 to 149; from 100 on the start fades in, so the next loop goes on with 50
    const Course course{1, 0, 3, 1};
    s.show(with(A, course), 0);
    auto seen = s.play(7);
    int loops;
    CHECK(breaks(seen, 149, 50, loops) == 0 && loops >= 2, "%d loops", loops);
    int fading = 0;
    for (auto& f : seen) {
        if (f.frame < 100) {
            CHECK(f.over < 0, "%d over %d", f.over, f.frame);
            continue;
        }
        fading++;
        CHECK(f.over == f.frame - 100 && std::abs(f.alpha - (f.frame - 100) / 50.0) < 0.025, "%d over %d, opacity %.2f", f.over, f.frame, f.alpha);
    }
    CHECK(fading >= 100, "%d frames of a fade", fading);
    // a jump into the fade
    s.clock(said(2.5, course, true), s.seconds());
    seen = s.play(0.8);
    int over = 0;
    for (auto& f : seen)
        if (f.over >= 0) {
            over++;
            CHECK(std::abs(f.over - (f.frame - 100)) <= 4, "after a jump %d over %d", f.over, f.frame);
        }
    CHECK(over > 2, "no fade after a jump");
    // paused in the middle of it
    s.clock(said(2, course, true), s.seconds());
    seen = s.play(0.75);
    const Seen last = seen.back();
    CHECK(last.over > 5, "%d over %d", last.over, last.frame);
    s.clock(said(last.frame / 50.0, course, false, true), s.seconds());
    for (auto& f : s.play(0.4)) CHECK(f.frame == last.frame && f.over == last.over && f.alpha == last.alpha, "%d over %d moves while paused", f.over, f.frame);
    s.clock(said(last.frame / 50.0, course), s.seconds());
    seen = s.play(2);
    CHECK(seen[0].frame == last.frame + 1 && breaks(seen, 149, 50, loops) == 0 && loops == 1, "after the pause %d after %d", seen[0].frame, last.frame);
}

static void wholeFile(Device& d, const std::string& A) {
    // without an end of its own the soft loop ends with the file
    Stage s(d);
    s.show(with(A, {1, 0, 0, 0.5}), 0);
    s.play(0.5);
    double length = 0;
    {
        std::string error;
        length = Decoder::open(d, wide(A), error)->info().length;
    }
    s.clock(said(length - 1.5, {1, 0, 0, 0.5}, true), s.seconds());
    const auto seen = s.play(3);
    int loops;
    std::vector<Seen> after(seen.begin() + 25, seen.end());
    CHECK(breaks(after, (int)std::lround(length * 50) - 1, 25, loops) == 0 && loops == 1, "%d loops at %.2f s", loops, length);
}

static void speed(Device& d, const std::string& A) {
    for (double rate : {2.0, 0.5, 1.5, 4.0}) {
        Stage s(d);
        s.show(with(A, {rate}), 0);
        s.play(0.4);
        const auto seen = s.play(1.2);
        int most = 0, least = 99;
        for (size_t i = 1; i < seen.size(); i++) most = std::max(most, seen[i].frame - seen[i - 1].frame), least = std::min(least, seen[i].frame - seen[i - 1].frame);
        const double real = double(seen.back().frame - seen[0].frame) / (seen.size() - 1);
        CHECK(least >= std::floor(rate) && most <= std::ceil(rate) && std::abs(real - rate) < 0.05, "speed %.1f: %.2f frames a refresh, %d to %d", rate, real, least, most);
        // another speed while it plays: the next frames, no jump
        const int last = seen.back().frame;
        s.clock(said(last / 50.0, {1}), s.seconds());
        const auto normal = s.play(0.5);
        int loops;
        CHECK(normal[0].frame - last >= 0 && normal[0].frame - last <= 2 && breaks(normal, 9999, 0, loops) == 0, "from speed %.1f to 1: %d after %d", rate, normal[0].frame, last);
    }
    // a jump aims with the speed too, and a trimmed loop keeps it
    Stage s(d);
    s.show(with(A, {2, 1, 3}, 1), 0);
    int loops;
    CHECK(breaks(s.play(3.5), 149, 50, loops, 2) == 0 && loops >= 2, "%d loops at speed 2", loops);
}

static void sound(Device& d, const std::string& A, const char* gpu) {
    const std::string heard = (std::filesystem::temp_directory_path() / ("fsengine_loop_" + std::string(gpu) + ".mp4")).string();
    std::system(("ffmpeg -v error -y -i \"" + A + "\" -f lavfi -i sine=440 -c:v copy -c:a aac -shortest \"" + heard + "\"").c_str());
    // FreeShow's time runs with the speed and is 0.2 s ahead; the loop goes round meanwhile
    Stage s(d);
    const Course course{1.5, 1, 4};
    s.show(with(heard, course, 1), 0);
    s.play(0.6);
    double at = 0;
    s.run(0.02, [&](auto& shown) { at = shown[0].frame->time; });
    s.clock(said(at + 0.2, course, false, false, true, true), s.seconds());
    const double since = s.seconds();
    double off = 9;
    s.run(3, [&](auto& shown) {
        double should = at + 0.2 + (s.seconds() - since) * 1.5;
        while (should >= 4) should -= 3;
        off = std::remainder(should - shown[0].frame->time, 3.0);
    });
    CHECK(std::abs(off) < 0.09, "%.3f s behind the sound", off);
}

static void twoScreens(Device& d, const std::string& A) {
    // the second screen shows each frame half a refresh later, also around the end of a loop
    Videos videos(d);
    Layers one(d, videos), two(d, videos);
    const SceneMsg m = with(A, {1, 1.1, 2.3, 0.3}, 1.1);
    one.scene(m, videos.players(m), 0);
    two.scene(m, videos.players(m), 0);
    ComPtr<ID3D11Texture2D> copy;
    std::vector<Seen> seen[2];
    const auto begun = std::chrono::steady_clock::now();
    for (int i = 1; i < 500; i++) {
        std::this_thread::sleep_until(begun + 10ms * i);
        Layers& l = i % 2 ? one : two;
        auto& shown = l.frames(i / 2 + 1, i / 100.0, 50);
        seen[i % 2].push_back({shown[0].frame ? readBarcode(d, *shown[0].frame, copy) : -1});
    }
    int loops;
    for (int k : {1, 0}) CHECK(breaks(seen[k], 114, 70, loops) == 0 && loops >= 4, "screen %d: %d loops", 2 - k, loops);
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string error;
    auto d = Device::create(argv[1], error);
    if (!d) return std::printf("no device: %s\n", error.c_str()), 1;
    const std::string A = std::string(argv[2]) + "/h264_1080p50_A.mp4";
    std::printf("trimmed\n"), trimmed(*d, A);
    std::printf("soft\n"), soft(*d, A);
    std::printf("whole file\n"), wholeFile(*d, A);
    std::printf("speed\n"), speed(*d, A);
    std::printf("sound\n"), sound(*d, A, argv[1]);
    std::printf("two screens\n"), twoScreens(*d, A);
    std::printf(failures ? "loop: %d failures\n" : "loop: all passed\n", failures);
    return failures ? 1 : 0;
}

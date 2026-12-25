#include "../src/timing.h"
#include "check.h"
#include <map>
#include <random>
#include <vector>

struct Result {
    std::vector<int64_t> frames;
    int skipped = 0, repeated = 0, backwards = 0;
    std::map<int64_t, int> held; // frame -> refreshes
};

static Result play(double fps, double hz, int refreshes, int jumpAt = -1, unsigned seed = 1) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> jitter(-0.003, 0.003);
    FrameClock clock(fps, hz);
    Result r;
    int64_t refresh = 1000; // the screen has been running for a while
    for (int i = 0; i < refreshes; i++, refresh++) {
        if (i == jumpAt) refresh++;
        double t = (refresh - 1000) / hz + jitter(rng);
        int64_t f = clock.frameFor(refresh, t);
        if (!r.frames.empty()) {
            int64_t step = f - r.frames.back();
            if (step < 0) r.backwards++;
            if (step == 0) r.repeated++;
            if (step > 1) r.skipped += int(step - 1);
        }
        r.frames.push_back(f);
        r.held[f]++;
    }
    return r;
}

static void holds(const Result& r, int low, int high, const char* name) {
    int64_t first = r.frames.front(), last = r.frames.back();
    for (auto [f, n] : r.held)
        if (f != first && f != last) CHECK(n >= low && n <= high, "%s: frame %lld held for %d refreshes", name, (long long)f, n);
}

// uneven steps in a minute of what NDI gets, and how many pictures it gets
static std::pair<int, int> picked(double clipFps, double screenHz, double ndiFps, unsigned seed, double noise = 0.001) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<double> off(-noise, noise), start(0, 0.02);
    FrameClock clock(clipFps, screenHz);
    FramePick pick(ndiFps, screenHz);
    std::vector<int64_t> got;
    const double begin = start(random);
    for (int64_t r = 0; r < (int64_t)(screenHz * 62); r++) {
        const double seconds = r / screenHz + begin + off(random);
        const int64_t frame = clock.frameFor(r, seconds);
        if (pick.due(r, seconds, clock.beat()) && r > screenHz * 2) got.push_back(frame);
    }
    // the steps that even picking would give: one or two neighbouring sizes
    const double step = clipFps / ndiFps;
    int uneven = 0;
    for (size_t i = 1; i < got.size(); i++)
        if (got[i] - got[i - 1] < std::floor(step + 0.01) || got[i] - got[i - 1] > std::ceil(step - 0.01)) uneven++;
    return {uneven, (int)got.size()};
}

// Two screens show one video for an hour; the second, never the faster one, keeps step with the first. Returns the most frames between them.
static int64_t together(double fps, double hzA, double hzB, double phase, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> jitter(-0.002, 0.002);
    FrameClock a(fps, hzA), b(fps, hzB);
    int64_t ra = 0, rb = 0, fa = 0, fb = 0, most = 0, skipped = 0, back = 0;
    while (ra < (int64_t)(hzA * 3600)) {
        if (ra / hzA <= phase + rb / hzB) {
            fa = a.frameFor(ra, ra / hzA + jitter(rng));
            ra++;
        } else {
            const int64_t f = b.frameFor(rb, phase + rb / hzB + jitter(rng), a.behind());
            if (rb && f < fb) back++;
            if (rb && f > fb + 1) skipped += f - fb - 1;
            fb = f;
            rb++;
        }
        if (rb) most = std::max(most, std::abs(fa - fb));
    }
    // a slower screen has no refresh for some frames
    const double expected = std::max(0.0, std::min(hzA, fps) - hzB) * 3600;
    CHECK(back == 0 && skipped <= expected * 1.05 + 2, "%.3f and %.3f Hz: %lld frames skipped, %lld backwards", hzA, hzB, (long long)skipped, (long long)back);
    return most;
}

// The cable of a 50 Hz screen is pulled and put back. For a moment Windows has the window on another screen, whose count is far higher.
// The numbers have to go on with the time, else a video races ahead and then waits until the time is there.
static void cablePulled() {
    RefreshCount count;
    const double hz = 50;
    double t = 3.0; // the program runs a while before the output opens
    double worst = 0, early = 0, uneven = 0;
    RefreshCount::Moment before{};
    bool any = false;
    const auto check = [&](RefreshCount::Moment m, bool twice = false) {
        worst = std::max(worst, m.seconds - t), early = std::max(early, t - m.seconds);
        if (any) {
            uneven = std::max(uneven, std::abs((double)(m.refresh - before.refresh) - (m.seconds - before.seconds) * hz));
            CHECK(m.refresh > before.refresh || (twice && m.refresh == before.refresh), "%lld after %lld", (long long)m.refresh, (long long)before.refresh);
        }
        before = m, any = true;
    };
    const auto run = [&](double seconds, double from, double rate) { // a screen whose count is "from" at the time 0
        for (const double end = t + seconds; t < end; t += 1 / hz) {
            const double number = std::ceil(from + (t + 0.004) * rate);
            check(count.reported((int64_t)number, (number - from) / rate, t, hz));
        }
    };
    const auto silent = [&](int pictures) {
        for (int i = 0; i < pictures; i++, t += 1 / hz) check(count.estimated(t, hz));
    };
    silent(3);
    run(10, 4.2e5, 50);
    run(1, 11812047, 120.002); // on the other screen
    for (const double end = t + 22; t < end; t += 0.005) check(count.without(t, hz), true);
    silent(10);
    const int64_t first = before.refresh;
    const double at = before.seconds;
    run(5, 77, 50); // back, and its count begins again
    CHECK(worst < 0.1 && early < 0.03, "told %.3f s ahead and %.3f s too early", worst, early);
    CHECK(uneven < 3, "the numbers are %.0f refreshes away from the time", uneven);
    CHECK(std::abs((before.refresh - first) - (before.seconds - at) * hz) < 2, "%lld refreshes in %.2f s", (long long)(before.refresh - first), before.seconds - at);
}

int main() {
    unsigned run = 1;
    for (auto [hzA, hzB] : {std::pair{50.0, 50.0}, {50.0, 49.95}, {50.003, 49.997}, {120.0, 50.0}, {120.0, 60.0}, {60.0, 59.94}, {60.0, 50.0}, {100.0, 50.01}, {144.0, 49.97}})
        for (double phase : {0.0, 0.007, 0.0135, 0.0199}) {
            const int64_t apart = together(50, hzA, hzB, phase, run++);
            CHECK(apart <= 1, "%.3f and %.3f Hz, started %.1f ms apart: up to %lld frames apart", hzA, hzB, phase * 1000, (long long)apart);
        }
    // Joins 0.8 frames after the start with the first frame, then leads itself: it has to stay where it began.
    {
        FrameClock first(50, 50), second(50, 50);
        second.startWith(0);
        int64_t wrong = 0;
        for (int64_t r = 0; r < 500; r++) {
            const int64_t a = r < 10 ? first.frameFor(r, r / 50.0) : first.frameFor(r, r / 50.0, second.behind());
            const int64_t b = r < 10 ? second.frameFor(r, r / 50.0 + 0.016, first.behind()) : second.frameFor(r, r / 50.0 + 0.016);
            wrong += (a != r) + (b != r);
        }
        CHECK(wrong == 0, "%lld wrong frames after a late start", (long long)wrong);
    }
    for (unsigned seed = 1; seed <= 20; seed++) {
        {
            Result r = play(50, 50, 750, -1, seed);
            for (int i = 0; i < 750; i++) CHECK(r.frames[i] == i, "steady50: refresh %d shows %lld", i, (long long)r.frames[i]);
        }
        {
            Result r = play(50, 50.05, 3003, -1, seed);
            CHECK(r.skipped == 0 && r.backwards == 0, "slightlyFast: %d skipped", r.skipped);
            CHECK(r.repeated >= 2 && r.repeated <= 4, "slightlyFast: %d repeated", r.repeated);
        }
        {
            Result r = play(50, 120.002, 2400, -1, seed);
            CHECK(r.skipped == 0 && r.backwards == 0, "panel120: %d skipped, %d back", r.skipped, r.backwards);
            holds(r, 2, 3, "panel120");
        }
        {
            Result r = play(30, 50, 1000, -1, seed);
            CHECK(r.skipped == 0 && r.backwards == 0, "film30on50: %d skipped, %d back", r.skipped, r.backwards);
            holds(r, 1, 2, "film30on50");
        }
        {
            Result r = play(50, 50, 300, 100, seed);
            CHECK(r.skipped == 1 && r.repeated == 0, "missedRefresh: %d skipped, %d repeated", r.skipped, r.repeated);
            CHECK(r.frames[100] == 101 && r.frames[299] == 300, "missedRefresh: %lld, %lld", (long long)r.frames[100], (long long)r.frames[299]);
        }
    }
    for (double hz : {50.0, 49.998, 59.94, 60.0, 120.002, 144.0})
        for (auto [clip, ndi] : {std::pair{25.0, 50.0}, {50.0, 50.0}, {30.0, 30.0}, {25.0, 25.0}, {50.0, 25.0}, {60.0, 60.0}, {50.0, 1.0}})
            for (unsigned seed = 1; seed <= 5; seed++) {
                if (ndi > hz * 1.005 || (clip == 60 && hz < 59)) continue;
                const auto [uneven, count] = picked(clip, hz, ndi, seed);
                CHECK(uneven <= (clip > hz ? 5 : 3), "%g fps clip, %g Hz, NDI %g: %d uneven steps a minute", clip, hz, ndi, uneven);
                CHECK(std::abs(count - ndi * 60) <= std::max(2.0, ndi * 60 * 0.003), "%g fps clip, %g Hz, NDI %g: %d pictures", clip, hz, ndi, count);
            }
    {
        // a screen slower than NDI gives all it has; a standing picture goes on
        FramePick slow(60, 50), still(50, 60);
        int a = 0, b = 0;
        for (int r = 0; r < 600; r++) a += slow.due(r, r / 50.0, {}), b += still.due(r, r / 60.0, {});
        CHECK(a == 600 && b >= 499 && b <= 501, "slow screen %d, still picture %d", a, b);
        // missed refreshes and a sleeping computer do not make it catch up
        FramePick locked(50, 50);
        a = 0;
        for (int r : {0, 1, 2, 5, 6, 7, 1000, 1001}) a += locked.due(r, r / 50.0, {});
        CHECK(a == 8, "after missed refreshes: %d", a);
    }
    cablePulled();
    std::printf(failures ? "timing: %d failures\n" : "timing: all passed\n", failures);
    return failures ? 1 : 0;
}

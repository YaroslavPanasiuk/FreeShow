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

int main() {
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
    std::printf(failures ? "timing: %d failures\n" : "timing: all passed\n", failures);
    return failures ? 1 : 0;
}

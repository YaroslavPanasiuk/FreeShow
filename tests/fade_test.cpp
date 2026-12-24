#include "../src/fade.h"
#include "check.h"
#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

// a fade of one second as the page reports it and as the screen shows it at 50 Hz
static std::vector<double> play(unsigned seed, bool rough, double startedAt = 0) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> late(0.001, 0.008);
    struct Report { double at, arrives, alpha; };
    std::vector<Report> reports;
    const double gaps[] = {0.020, 0.010, 0.030, 0.020, 0.037, 0.010, 0.013};
    int n = 0;
    for (double t = 0; t < 1; t += rough ? gaps[n++ % 7] : 0.020) reports.push_back({5000 + t * 1000, startedAt + t + late(rng), t});
    reports.push_back({6000, startedAt + 1 + late(rng), 1});
    Fade f(0);
    std::vector<double> shown;
    size_t next = 0;
    for (double s = startedAt; s < startedAt + 1.4; s += 0.02) {
        for (; next < reports.size() && reports[next].arrives <= s; next++) f.set(reports[next].at, reports[next].alpha, s);
        shown.push_back(f.value(s));
    }
    return shown;
}

int main() {
    for (unsigned seed = 1; seed <= 20; seed++)
        for (bool rough : {false, true}) {
            auto v = play(seed, rough);
            CHECK(v.back() == 1, "ends at %.4f", v.back());
            int uneven = 0;
            for (size_t i = 1; i < v.size(); i++) {
                const double step = v[i] - v[i - 1];
                CHECK(step >= 0, "goes back by %.4f", -step);
                // the first moments may settle on the best arrival time
                if (v[i - 1] > 0.15 && v[i] < 1 && std::abs(step - 0.02) > 0.002) uneven++;
            }
            CHECK(uneven == 0, "%d uneven steps (%s)", uneven, rough ? "rough" : "even");
            const size_t half = std::find_if(v.begin(), v.end(), [](double a) { return a >= 0.5; }) - v.begin();
            CHECK(half * 0.02 < 0.62, "half after %.2f s", half * 0.02);
        }
    {
        Fade f(0.25);
        CHECK(f.value(3) == 0.25, "start");
        f.set(1000, 0.25, 10);
        f.set(4000, 1, 13); // nothing in between: a cut
        CHECK(f.value(13) == 0.25 || f.value(13) == 1, "a cut is no fade");
        CHECK(f.value(13.04) == 0.25 || f.value(13.04) == 1, "a cut is no fade");
        CHECK(f.value(13.08) == 1, "cut arrives");
        CHECK(f.value(1000) == 1, "stays");
    }
    {
        // the time stood still for a while, as with a hidden screen
        Fade f(0);
        for (int i = 0; i < 50; i++) f.set(1000 + i * 20, 0, 2);
        double before = 0, largest = 0;
        for (int i = 0; i <= 60; i++) {
            f.set(5000 + i * 20, std::min(1.0, i / 50.0), 6 + i * 0.02);
            const double a = f.value(6 + i * 0.02);
            largest = std::max(largest, a - before);
            before = a;
        }
        CHECK(largest < 0.05 && before > 0.9, "after standing still: largest step %.3f, at the end %.3f", largest, before);
    }
    std::printf(failures ? "fade: %d failures\n" : "fade: all passed\n", failures);
    return failures ? 1 : 0;
}

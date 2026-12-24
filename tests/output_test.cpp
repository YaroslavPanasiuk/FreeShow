// output_test <gpu>: two windows on the same screen, the second one over the first, on a busy PC. Shows them for a few seconds.
// Windows does not count the refreshes that a covered window misses.
#include "../src/output.h"
#include "check.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

struct Probe : Drawing {
    double from, until, early = 0, late = 0; // how far the time it is told is from the real one
    int pictures = 0;
    int64_t first = 0, last = 0;
    double told = 0, span = 0; // the time of the first one, and from there to the last
    Probe(double a, double b) : from(a), until(b) {}
    bool prepare(int64_t refresh, double seconds) override {
        const double t = secondsNow();
        if (t >= from) {
            if (!pictures++) first = refresh, told = seconds;
            last = refresh, span = seconds - told;
            early = std::max(early, t - seconds), late = std::max(late, seconds - t);
        }
        if (pictures % 5 == 0) std::this_thread::sleep_for(15ms); // a busy PC: some pictures miss their refresh
        return t < until;
    }
    bool needed() const override { return false; }
    void draw(ID3D11RenderTargetView* target, int, int) override {
        const float grey[4]{.2f, .2f, .2f, 1};
        device->ctx->ClearRenderTargetView(target, grey);
    }
    Device* device = nullptr;
};

int main(int argc, char** argv) {
    std::string error;
    auto device = Device::create(argc > 1 ? argv[1] : "auto", error);
    const std::wstring screen = displayAt(0, 0);
    if (!device || screen.empty()) return std::printf("not tested: %s\n", device ? "no screen" : error.c_str()), 0;
    const double start = secondsNow();
    Probe covered(start + 1.5, start + 7), above(start + 1.5, start + 7);
    double hz = 0;
    const auto show = [&](Probe& p) {
        std::string problem;
        p.device = device.get();
        auto o = Output::open(*device, screen, true, problem);
        CHECK(o != nullptr, "%s", problem.c_str());
        if (o) hz = o->refreshHz(), o->run(p);
    };
    std::thread a([&] { show(covered); });
    std::this_thread::sleep_for(500ms);
    std::thread b([&] { show(above); });
    a.join(), b.join();
    for (Probe* p : {&covered, &above}) {
        std::printf("%s: %d pictures, told up to %.0f ms too early and %.0f ms ahead, %lld refreshes of %.0f\n", p == &covered ? "covered" : "above", p->pictures, p->early * 1000, p->late * 1000, (long long)(p->last - p->first), p->span * hz);
        CHECK(p->pictures > 50 && p->span > 5, "%d in %.3f s", p->pictures, p->span);
        CHECK(p->early < 0.05 && p->late < 0.1, "%.3f %.3f", p->early, p->late);
    }
    std::printf(failures ? "output: %d failures\n" : "output: all passed\n", failures);
    return failures ? 1 : 0;
}

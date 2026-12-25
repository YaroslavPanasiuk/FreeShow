#pragma once
// Plays layers in real time at 50 refreshes a second.
#include "../src/layers.h"
#include "barcode.h"
#include <chrono>
#include <cmath>
#include <functional>
#include <thread>
#include <timeapi.h>

using namespace std::chrono_literals;

// as the program does it: otherwise a refresh here comes up to 16 ms late, and the next one right after it
inline const MMRESULT fineTimer = timeBeginPeriod(1);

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
inline One layer(int id, const std::string& path, double alpha = 1) { return {{id, id, alpha}, {id, path}}; }
inline SceneMsg scene(std::vector<One> layers) {
    SceneMsg s;
    for (auto& l : layers) s.layers.push_back(l.layer), s.videos.push_back(l.video);
    return s;
}
inline ClockMsg clockOf(int id, double time, bool paused, bool jump = false, bool loop = true, bool sound = false) { return {id, time, paused, loop, sound, jump}; }

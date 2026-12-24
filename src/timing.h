#pragma once
#include <cstdint>

// Decides which video frame belongs to which screen refresh. No graphics code, so it can be tested on its own.
class FrameClock {
  public:
    FrameClock(double clipFps, double refreshHz);

    // refresh: number of the screen refresh that will show the picture; seconds: its time since the start
    int64_t frameFor(int64_t refresh, double seconds);

    // the refresh rate is close enough to a whole multiple of the clip rate to count refreshes
    bool locked() const { return perFrame > 0; }

  private:
    double fps, hz;
    int64_t perFrame = 0; // refreshes per frame when locked
    bool started = false;
    double offset = 0; // real time minus counted refreshes, smoothed
    int64_t anchorRefresh = 0, anchorFrame = 0, last = 0;
};

#pragma once
#include <cstdint>
#include <optional>

// Numbers the refreshes of an output, one after the other, also while its screen is away. All times are seconds since the start of the program.
class RefreshCount {
  public:
    struct Moment {
        int64_t refresh;
        double seconds; // when it becomes visible
    };
    // the screen says that its refresh with this number comes at this time
    Moment reported(int64_t number, double when, double now, double hz);
    // it says nothing
    Moment estimated(double now, double hz);
    // there is no screen: the one of now, which can come twice
    Moment without(double now, double hz);
    int64_t missed() const { return left; }

  private:
    Moment take(int64_t steps, double when);
    int64_t last = 0, theirs = 0, left = 0; // theirs: the screen's own number of the last one
    double at = 0;                          // when the last one was due
    bool started = false, known = false;
};

// How a running video goes on, for others that have to keep step with it.
struct Beat {
    double fps = 0;   // 0: it stands, or changes at fixed refreshes
    double since = 0; // seconds since the shown frame was due
};

// How far a clock's frames are behind real time, in frames. A second screen with the same video keeps close to it,
// so the two are never more than one frame apart, although each counts its own refreshes.
struct Behind {
    double frames = 0; // in the middle of a refresh
    double spread = 0; // to both sides, because the frames do not change exactly with the refreshes
};

// Decides which video frame belongs to which screen refresh. No graphics code, so it can be tested on its own.
class FrameClock {
  public:
    FrameClock(double clipFps, double refreshHz);

    // refresh: number of the screen refresh that will show the picture; seconds: its time since the start
    // lead: of the screen that this one follows
    int64_t frameFor(int64_t refresh, double seconds, const std::optional<Behind>& lead = {});
    Behind behind() const { return delay; }
    // Starts with this frame if that keeps step with the lead; otherwise with the one that is due.
    void startWith(int64_t frame) { first = frame; }
    // when the frame 0 is due, for a clip that starts with this refresh: seconds after it
    double head() const { return perFrame || several ? 0 : 0.5 / fps; }

    // the refresh rate is close enough to a whole multiple of the clip rate to count refreshes
    bool locked() const { return perFrame > 0; }
    Beat beat() const { return perFrame ? Beat{} : now; }

  private:
    double fps, hz;
    int64_t perFrame = 0; // refreshes per frame when locked
    bool several = false; // a whole number of frames per refresh; they are taken in the middle between two changes
    bool started = false;
    double offset = 0; // real time minus counted refreshes, smoothed
    int64_t anchorRefresh = 0, anchorFrame = 0, last = 0;
    Beat now;
    Behind delay;
    double home = 0; // where a locked clock without a lead keeps its delay
    std::optional<int64_t> first;
};

// Decides at which refreshes a picture goes out to a receiver with its own rate, such as NDI.
// When that rate does not divide the screen's, the moments keep clear of the video's own changes, so no frame is sent twice or left out.
class FramePick {
  public:
    FramePick(double fps, double screenHz);
    bool due(int64_t refresh, double seconds, const Beat& video);

  private:
    double fps, hz;
    int64_t every = 0; // refreshes, when the rates fit
    bool started = false;
    int64_t last = 0, count = 0;
    double offset = 0; // real time minus counted refreshes, smoothed
    double grid = 0;   // the moments: grid + n / fps
};

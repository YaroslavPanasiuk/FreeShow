#pragma once
#include "decoder.h"
#include "scene.h"
#include "timing.h"
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

struct Opened {
    std::unique_ptr<Decoder> decoder;
    std::string error;
};

// Opening and closing files takes long, so what is no longer needed ends in the background. For several threads.
class Closing {
  public:
    ~Closing();
    // the last frame too: with it can go the whole graphics device of its decoder, which takes up to a second
    void add(std::unique_ptr<Decoder> decoder, std::shared_ptr<VideoFrame> last = nullptr);
    void add(std::future<Opened> opening);

  private:
    std::mutex m;
    std::vector<std::future<void>> running;
};

struct PlayerCounters {
    int64_t shown = 0, repeated = 0, skipped = 0, late = 0; // late: the frame that was due was not decoded yet
    double behindSound = 0; // seconds, of the last video that is heard
};

// What a screen shows of a video.
struct Shown {
    std::shared_ptr<VideoFrame> frame, over; // over: the start of a soft loop, fading in
    double overAlpha = 0;
};

class View;

// Plays one video for all screens that show it, and never makes them wait for the file or the decoder. For several threads.
class Player {
  public:
    Player(Device& device, Closing& closing, const VideoMsg& video);
    ~Player();
    void clock(const ClockMsg& c);
    bool takeError(std::string& text); // once
    bool decoding() const;
    DecoderStats stats() const;

    const int id;
    const std::string path;

  private:
    friend class View;
    // without a frame until there is one
    Shown frameFor(View& v, int64_t refresh, double seconds, double refreshHz);
    void join(View& v);
    void leave(View& v);
    void seek(double at);
    Decoder::Start startAt(double at) const;
    double rate() const { return decoder->info().fps * course.speed; } // frames in a second
    double endAt() const, fromAt() const, softLength() const, period() const;
    bool parted() const; // the loop needs a second decoder that waits at its start
    void rewind();
    Shown pictureAt(int64_t due);
    void begin(double seconds, double refreshHz, int64_t frame);
    const View* leader(const View& asking, double seconds) const;
    void followSound(View& v, double seconds);

    Device& device;
    mutable std::mutex m;
    Closing& closing;
    std::vector<View*> views;
    std::future<Opened> opening;
    std::unique_ptr<Decoder> decoder;
    std::optional<Decoder::Start> later; // a jump that came before the file was open
    Shown newest;  // the furthest one that any screen shows
    // For a loop with its own start, end or fade: it waits at the start, takes over at the end, and the other one goes back and waits.
    std::unique_ptr<Decoder> ahead;
    std::future<Opened> aheadOpening;
    std::shared_ptr<VideoFrame> before;  // the last one of the decoder that was replaced
    bool aheadRuns = false, aheadSought = false, aheadFailed = false;
    std::string error;
    bool paused, loop, sound;
    Course course;
    bool waiting = true;  // for the first frames after opening or a jump
    bool restart = false; // after a pause the frames go on from "next"
    bool failed = false;
    // The frames count from "base" at the time "zero", the same for all screens. Each new start is a run of its own.
    int64_t run = 0, jumps = 0, base = 0, next = 0, sinceCorrection = 0;
    double zero = 0;
    // where FreeShow is, for videos with sound
    double soundTime = 0, soundAt = -1, soughtAt = -1e9;
    bool soundNew = false, correcting = false;
};

// One screen's eye on a video. Only for the thread of that screen.
class View {
  public:
    View(std::shared_ptr<Player> player, Closing& closing, PlayerCounters& counters);
    ~View();
    View(const View&) = delete;
    // for the picture that will be visible at this refresh; without a frame until the first one is there
    const Shown& frameFor(int64_t refresh, double seconds, double refreshHz);
    void turnTo(std::shared_ptr<Player> other); // the picture stays until the other video has one
    void freeze() { turnTo(nullptr); }          // keeps the picture and lets the video go
    const std::shared_ptr<Player>& video() const { return player; }
    Beat beat() const { return rhythm; }
    bool takeStarted(); // once, when the first frame is on this screen

  private:
    friend class Player;
    std::shared_ptr<Player> player;
    Closing& closing;
    PlayerCounters& counters;
    Shown held;
    bool told = false;
    Beat rhythm;
    // the player's notes about this screen
    std::optional<FrameClock> pace;
    int64_t run = -1, jump = -1, zeroRefresh = 0, next = -1;
    double hz = 0, asked = -1e9;
};

// The videos that run, by FreeShow's numbers. Each is decoded once and ends with the last screen that shows it.
class Videos {
  public:
    explicit Videos(Device& d) : device(d) {}
    // for the layers of a scene: the ones that run already, and new ones
    std::map<int, std::shared_ptr<Player>> players(const SceneMsg& s);
    void clock(const ClockMsg& c);
    int decoding();
    Closing closing;

  private:
    Device& device;
    std::mutex m;
    std::map<int, std::weak_ptr<Player>> running;
};

#pragma once
#include "decoder.h"
#include "scene.h"
#include "timing.h"
#include <future>
#include <optional>
#include <vector>

struct Opened {
    std::unique_ptr<Decoder> decoder;
    std::string error;
};

// Opening and closing files takes long, so what is no longer needed ends in the background.
class Closing {
  public:
    ~Closing();
    // the last frame too: with it can go the whole graphics device of its decoder, which takes up to a second
    void add(std::unique_ptr<Decoder> decoder, std::shared_ptr<VideoFrame> last = nullptr);
    void add(std::future<Opened> opening);

  private:
    std::vector<std::future<void>> running;
};

struct PlayerCounters {
    int64_t shown = 0, repeated = 0, skipped = 0, late = 0; // late: the frame that was due was not decoded yet
    double behindSound = 0; // seconds, of the last video that is heard
};

// Plays one video and never makes the screen wait for the file or the decoder.
class Player {
  public:
    Player(Device& device, Closing& closing, PlayerCounters& counters, const LayerMsg& layer);
    ~Player();
    void clock(const ClockMsg& c);
    // the frame for the picture that will be visible at this refresh; null until the first one is there
    std::shared_ptr<VideoFrame> frameFor(int64_t refresh, double seconds, double refreshHz);
    Beat beat() const { return pace && !paused ? pace->beat() : Beat{}; }
    void freeze(); // keeps the picture and gives the decoder back
    bool decoding() const { return decoder || opening.valid(); }
    bool takeStarted(); // once, when the first frame is on screen
    std::string error;  // for the owner to take

    DecoderStats stats() const { return decoder ? decoder->stats() : DecoderStats{}; }

  private:
    void seek(double at);
    void followSound(double seconds);

    Closing& closing;
    PlayerCounters& counters;
    const std::string path;
    std::future<Opened> opening;
    std::unique_ptr<Decoder> decoder;
    std::optional<Decoder::Start> later; // a jump that came before the file was open
    std::shared_ptr<VideoFrame> held;
    std::optional<FrameClock> pace;
    bool paused, loop, sound;
    bool waiting = true;  // for the first frames after opening or a jump
    bool restart = true;  // the pace starts anew with the frame "next"
    bool started = false, told = false, failed = false;
    int64_t zeroRefresh = 0, base = 0, next = 0, sinceCorrection = 0;
    double zeroSeconds = 0;
    // where FreeShow is, for videos with sound
    double soundTime = 0, soundAt = -1, soughtAt = -1e9;
    bool soundNew = false, correcting = false;
};

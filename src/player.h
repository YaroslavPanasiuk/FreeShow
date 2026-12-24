#pragma once
#include "decoder.h"
#include "timing.h"
#include <future>
#include <optional>

// Changes from one video to the next without making the screen wait for files or decoders.
class Player {
  public:
    explicit Player(Device& d) : device(d) {}
    ~Player();
    void show(std::optional<std::string> path); // the same path again changes nothing
    // the frame for the picture that will be visible at this refresh; null for none
    std::shared_ptr<VideoFrame> frameFor(int64_t refresh, double seconds, double refreshHz);
    const std::string& path() const { return playingPath; } // of the video frameFor() last returned
    bool takeError(std::string& text);
    bool takePlaying(std::string& path); // once for every show() whose video is on screen

    int64_t shown = 0, repeated = 0, skipped = 0, late = 0; // late: the frame that was due was not decoded yet
    std::optional<DecoderStats> decoder() const;

  private:
    struct Opened {
        std::unique_ptr<Decoder> decoder;
        std::string error;
    };
    void retire(std::unique_ptr<Decoder> old);
    void begin();

    Device& device;
    std::optional<std::string> wanted;
    bool openAgain = false;
    std::future<Opened> opening;
    std::unique_ptr<Decoder> playing, coming;
    std::optional<FrameClock> clock;
    std::vector<std::future<void>> retiring;
    int64_t zeroRefresh = 0, lastIndex = -1;
    double zeroSeconds = 0;
    std::string error, playingPath;
    bool reported = false, announce = false;
};

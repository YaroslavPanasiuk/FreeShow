#pragma once
#include "fade.h"
#include "player.h"

struct Drawn {
    int id;
    std::shared_ptr<VideoFrame> frame; // null until the first one is there
    double alpha;
    const std::string* path;
};

// The background videos on top of each other, as FreeShow orders them.
class Layers {
  public:
    static constexpr int DECODING = 2; // a crossfade needs two; with a third the oldest keeps its last picture

    explicit Layers(Device& d) : device(d) {}
    void scene(const SceneMsg& s, double seconds);
    void alpha(const AlphaMsg& a, double seconds);
    void clock(const ClockMsg& c, double seconds);
    // bottom to top, for the picture that will be visible at this refresh
    const std::vector<Drawn>& frames(int64_t refresh, double seconds, double refreshHz);

    std::vector<int> takeStarted(); // videos whose first frame is on screen, each once
    bool takeError(std::string& text, int& id);
    bool empty() const { return layers.empty(); }
    int newest() const; // 0 for none
    Beat beat() const;    // of the newest video
    int decoding() const;
    DecoderStats decoder() const; // of the newest video
    PlayerCounters counters;

  private:
    struct Layer {
        int id;
        std::string path;
        Fade fade;
        std::unique_ptr<Player> player;
        int64_t order;
        double until = 1e18; // when a video that is no longer in the scene goes
    };
    Layer* find(int id);

    Device& device;
    Closing closing; // after the layers are gone, waits for what they left
    std::vector<Layer> layers;
    std::vector<Drawn> drawn;
    int64_t orders = 0;
};

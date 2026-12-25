#pragma once
#include "fade.h"
#include "player.h"

struct Drawn {
    int id;
    std::shared_ptr<VideoFrame> frame; // null until the first one is there
    double alpha;
    int video; // 0 when it stands because others need the decoder
    const std::string* path;
    const Look* look;
    std::shared_ptr<VideoFrame> over; // the start of a soft loop, fading in
    double overAlpha;
};

// The background videos of one output on top of each other, as FreeShow orders them.
class Layers {
  public:
    static constexpr int DECODING = 2; // a crossfade needs two; with a third the oldest keeps its last picture

    Layers(Device& d, Videos& v) : device(d), videos(v) {}
    // players: by number, for all videos of the scene
    void scene(const SceneMsg& s, const std::map<int, std::shared_ptr<Player>>& players, double seconds);
    void alpha(const AlphaMsg& a, double seconds);
    // bottom to top, for the picture that will be visible at this refresh
    const std::vector<Drawn>& frames(int64_t refresh, double seconds, double refreshHz);

    std::vector<int> takeStarted(); // videos whose first frame is on screen, each once
    bool takeError(std::string& text, int& video);
    bool empty() const { return layers.empty(); }
    int newest() const; // 0 for none
    Beat beat() const;    // of the newest video
    int decoding() const; // videos that go on
    DecoderStats decoder() const; // of the newest video
    PlayerCounters counters;

  private:
    struct Layer {
        int id, video;
        std::string path;
        Look look;
        Fade fade;
        std::unique_ptr<View> view;
        int64_t order;
        double until = 1e18; // when a video that is no longer in the scene goes
    };
    Layer* find(int id);

    Device& device;
    Videos& videos;
    std::vector<Layer> layers;
    std::vector<Drawn> drawn;
    int64_t orders = 0;
};

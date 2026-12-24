#pragma once
#include "frames.h"
#include "link.h"
#include "timing.h"
#include <future>
#include <vector>

// The streams that FreeShow wants from this output. Setting them up and ending them takes long, so both happen in the background.
class Sending {
  public:
    Sending(Device& d, std::unique_ptr<Link> l) : device(d), link(std::move(l)) {}
    ~Sending();
    void want(const FramesMsg& wish, double screenHz);
    void listen(); // to the reader of the pictures
    bool wanted() const { return !streams.empty() && link->connected(); }
    // the output's finished picture at this refresh
    void take(ID3D11RenderTargetView* target, int64_t refresh, double seconds, const Beat& video);
    // a place to draw while no screen is there
    ID3D11RenderTargetView* spare(int width, int height);
    bool takeError(std::string& text);
    // pictures handed over, and left out because someone was behind
    std::pair<int64_t, int64_t> counts() const;

  private:
    struct Opened {
        std::unique_ptr<Frames> frames;
        std::string error;
    };
    struct Stream {
        StreamMsg wish;
        FramePick pick;
        std::future<Opened> opening;
        std::unique_ptr<Frames> frames;
    };
    void announce(const Stream& s);
    void end(Stream& s);

    Device& device;
    std::unique_ptr<Link> link; // outlives the streams, whose threads write to it
    std::vector<Stream> streams;
    std::vector<std::future<void>> ending;
    std::string error;
    int64_t given = 0, leftOut = 0; // of ended streams
    ComPtr<ID3D11Texture2D> spareTexture;
    ComPtr<ID3D11RenderTargetView> spareView;
};

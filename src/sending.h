#pragma once
#include "frames.h"
#include "link.h"
#include "timing.h"
#include <future>
#include <vector>

// The streams that FreeShow wants from one output. Setting them up and ending them takes long, so both happen in the background.
class Sending {
  public:
    Sending(Device& d, Link& l) : device(d), link(l) {} // the link has to outlive it
    ~Sending();
    void want(const FramesMsg& wish, double screenHz);
    void newReader();                  // it has nothing to give back
    void done(const FrameDoneMsg& d);  // it has read one
    void poll();                       // streams that are ready
    // which streams get the picture of this refresh; to be asked once for each, before it is drawn
    void choose(int64_t refresh, double seconds, const Beat& video);
    bool wanted() const;
    // the output's finished picture, for the chosen ones
    void take(ID3D11RenderTargetView* target);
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
        bool due = false;
    };
    void announce(const Stream& s);
    void end(Stream& s);

    Device& device;
    Link& link;
    std::vector<Stream> streams;
    std::vector<std::future<void>> ending;
    std::string error;
    int64_t given = 0, leftOut = 0; // of ended streams
};

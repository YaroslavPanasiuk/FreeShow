#pragma once
#include "layers.h"
#include "link.h"
#include "output.h"
#include "pictures.h"
#include "renderer.h"
#include "sending.h"
#include "textlayer.h"
#include <atomic>
#include <deque>
#include <thread>

struct ScreenStats {
    std::string id;
    OutputStats output;
    PlayerCounters videos;
    DecoderStats decoder;
    int64_t copies = 0, sent = 0, leftOut = 0;
};

// What all outputs share.
class Shared {
  public:
    Shared(Device& d, Renderer& r, Link* l, Link* p, Link* f, int always) : device(d), renderer(r), link(l), pictures(p), frames(f), copiesAlways(always), videos(d) {}
    Device& device;
    Renderer& renderer;
    Link *const link, *const pictures, *const frames; // null when the engine runs on its own
    const int copiesAlways; // width; for measuring
    Videos videos;

    // Receivers of the small copies know a video by its path, so one output makes them for each path, of its newest video.
    bool copiesFor(const std::string& path, int video, const void* output, double seconds);
    void tell(const std::string& what, const std::string& message);

  private:
    struct Claim {
        int video = 0;
        const void* output = nullptr;
        double seconds = -1e9;
    };
    std::mutex m;
    std::map<std::string, Claim> claims;
};

// One output with a thread of its own: everything it shows belongs to that thread, and messages come in through a queue.
class Screen : Drawing {
  public:
    struct Scene {
        SceneMsg scene;
        std::map<int, std::shared_ptr<Player>> players;
    };
    struct Text {
        TextMsg text;
        DWORD sender;
    };
    struct NewReader {};
    struct Report {};
    using Item = std::variant<Hello, Scene, AlphaMsg, Text, PicturesMsg, FramesMsg, FrameDoneMsg, NewReader, Report>;

    // display: instead of the position; atOnce: shows itself without waiting for a complete picture
    Screen(Shared& shared, const OutputMsg& wish, std::wstring display = L"", bool atOnce = false);
    ~Screen(); // waits for the thread
    void post(Item item);
    void end() { ending = true; }
    bool running() const { return !ended; }
    int idle() const { return (int)std::min<ULONGLONG>(GetTickCount64() - moved, 1000000); } // ms since its thread last went round
    std::optional<ScreenStats> report(); // the answer to Report
    void clearReport() {
        std::lock_guard g(m);
        answer.reset();
    }

    const OutputMsg wish;

  private:
    struct Copier {
        std::unique_ptr<Pictures> pictures;
        int video = 0;
    };
    void run();
    void take(Item& item, double seconds);
    void copies();
    bool prepare(int64_t refresh, double seconds) override;
    bool needed() const override { return told && sending && sending->wanted(); }
    void draw(ID3D11RenderTargetView* target, int width, int height) override;
    void moves() override { moved = GetTickCount64(); }

    Shared& shared;
    const std::wstring display;
    const bool atOnce;
    std::atomic<bool> ending{false}, ended{false};
    std::atomic<ULONGLONG> moved{GetTickCount64()};
    std::mutex m;
    std::deque<Item> inbox;
    std::optional<ScreenStats> answer;

    // only for the thread
    std::unique_ptr<Output> output;
    std::unique_ptr<Layers> layers;
    std::unique_ptr<TextLayer> text;
    std::unique_ptr<Sending> sending;
    std::array<Copier, Layers::DECODING> copiers; // both videos of a crossfade go on in the preview
    std::array<uint8_t, 3> fill{0, 0, 0};
    const std::vector<Drawn>* frames = nullptr;
    int64_t refreshNow = 0, chosen = -1, copied = 0;
    double secondsNow = 0, every = Pictures::EVERY;
    int asked = 0;
    // The window opens when the picture is complete, because it covers one that is. Then the other side is told.
    bool complete = false, told = false;
    bool sceneKnown = false;
    ULONGLONG lastText = 0, videoSince = 0;

    std::thread thread;
};

// All outputs. For the thread that reads the messages.
class Screens {
  public:
    explicit Screens(Shared& s) : shared(s) {}
    ~Screens();
    void want(const OutputsMsg& wish);
    void add(std::unique_ptr<Screen> screen) { screens.push_back(std::move(screen)); }
    void take(Message& message, DWORD sender);
    void newReader();
    bool running() const;
    std::vector<std::pair<std::string, int>> idle() const;
    void askReports();
    bool reports(std::vector<ScreenStats>& out); // true when all have answered

  private:
    Screen* find(const std::string& id);
    void share(Screen& s); // the streams that take its picture

    Shared& shared;
    std::vector<std::unique_ptr<Screen>> screens;
    std::vector<std::future<void>> ending;
    PicturesMsg pictures;
    FramesMsg streams;
};

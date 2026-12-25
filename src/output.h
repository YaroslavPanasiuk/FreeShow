#pragma once
#include "device.h"
#include "timing.h"
#include <string>

struct OutputStats {
    int64_t refreshes = 0; // pictures handed to the screen
    int64_t missed = 0;    // refreshes that got no new picture from us
    double gpuMs = 0;      // drawing time of the last picture
    double refreshHz = 0;
    bool exactTiming = false; // the screen reports its refreshes; otherwise they are estimated
    int width = 0, height = 0;
    // longest step since the owner last set them to 0, in ms
    double waitMs = 0, prepareMs = 0, lockMs = 0, drawMs = 0, presentMs = 0;
};

// What an output shows, for its thread.
struct Drawing {
    virtual ~Drawing() = default;
    // Before each refresh, with the card free for others; false ends the output. refresh and seconds tell when the picture will be
    // visible; the seconds count from the start of the program, the same for all outputs.
    virtual bool prepare(int64_t refresh, double seconds) = 0;
    virtual bool needed() const = 0; // also while no screen shows it
    virtual void moves() {}          // the thread is not stuck
    virtual void draw(ID3D11RenderTargetView* target, int width, int height) = 0; // holds the context
};

// A borderless window that fills one screen and shows a new picture at every refresh, or the same without a screen.
class Output {
  public:
    // draws without a screen, so many times a second
    static std::unique_ptr<Output> open(Device& device, int width, int height, double fps);
    // not visible: run() draws without a target until reveal()
    static std::unique_ptr<Output> open(Device& device, const std::wstring& display, bool visible, std::string& error);
    ~Output();

    void run(Drawing& drawing); // on the thread that opened it
    void reveal() { revealed = true, onScreen = onScreen || timed; }
    bool visible() const { return onScreen; }

    double refreshHz() const { return counters.refreshHz; }
    const OutputStats& stats() const { return counters; }
    void resetLongest() { counters.waitMs = counters.prepareMs = counters.lockMs = counters.drawMs = counters.presentMs = 0; }

  private:
    Output(Device& d, std::wstring name, bool t = false) : device(d), display(std::move(name)), timed(t) {}
    bool show(std::string& error);
    void hide();
    bool screenChanged() const;
    RefreshCount::Moment nextRefresh();
    void runTimed(Drawing& drawing);
    ID3D11RenderTargetView* hidden(); // a place to draw while no screen is there

    Device& device;
    std::wstring display;
    RECT area{};
    HWND window = nullptr;
    ComPtr<IDXGISwapChain3> chain;
    HANDLE ready = nullptr;
    OutputStats counters;
    RefreshCount count;
    bool revealed = false, onScreen = false;
    const bool timed = false;
    ComPtr<ID3D11Texture2D> hiddenTexture;
    ComPtr<ID3D11RenderTargetView> hiddenView;
};

// exact refresh rate and position of a display such as \\.\DISPLAY1
bool findDisplay(const std::wstring& name, RECT& area, double& refreshHz);
std::wstring displayAt(int x, int y); // the name of the one with this pixel; empty for none
double secondsNow(); // since the start of the program

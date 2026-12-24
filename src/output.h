#pragma once
#include "device.h"
#include <functional>
#include <string>

struct OutputStats {
    int64_t refreshes = 0; // pictures handed to the screen
    int64_t missed = 0;    // refreshes that got no new picture from us
    double gpuMs = 0;      // drawing time of the last picture
    double refreshHz = 0;
    bool exactTiming = false; // the screen reports its refreshes; otherwise they are estimated
    int width = 0, height = 0;
    // longest step since the owner last set them to 0, in ms
    double waitMs = 0, lockMs = 0, drawMs = 0, presentMs = 0;
};

// A borderless window that fills one screen and shows a new picture at every refresh.
class Output {
  public:
    // not visible: run() draws without a target until reveal()
    static std::unique_ptr<Output> open(Device& device, const std::wstring& display, bool visible, std::string& error);
    ~Output();

    // draws until drawFrame returns false. refresh and seconds tell when the picture will be visible.
    using Draw = std::function<bool(int64_t refresh, double seconds, ID3D11RenderTargetView* target, int width, int height)>;
    void run(const Draw& drawFrame);
    void reveal() { revealed = true; }
    bool visible() const { return onScreen; }

    double refreshHz() const { return counters.refreshHz; }
    const OutputStats& stats() const { return counters; }
    void resetLongest() { counters.waitMs = counters.lockMs = counters.drawMs = counters.presentMs = 0; }

  private:
    Output(Device& d, std::wstring name) : device(d), display(std::move(name)) {}
    bool show(std::string& error);
    void hide();
    bool screenChanged() const;
    void nextRefresh(int64_t& refresh, double& seconds);

    Device& device;
    std::wstring display;
    RECT area{};
    HWND window = nullptr;
    ComPtr<IDXGISwapChain3> chain;
    HANDLE ready = nullptr;
    OutputStats counters;
    int64_t lastRefresh = 0, zero = 0, baseRefresh = 0, baseTime = 0;
    bool started = false, revealed = false, onScreen = false;
};

// exact refresh rate and position of a display such as \\.\DISPLAY1
bool findDisplay(const std::wstring& name, RECT& area, double& refreshHz);

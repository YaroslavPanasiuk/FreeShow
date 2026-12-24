#include "output.h"
#include <algorithm>
#include <avrt.h>
#include <cmath>
#include <vector>

namespace {
int64_t now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
double perSecond() {
    static const double f = [] {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        return (double)q.QuadPart;
    }();
    return f;
}

// one zero for all outputs, so that they agree on where a video is
const int64_t zero = now();

LRESULT CALLBACK onMessage(HWND w, UINT msg, WPARAM a, LPARAM b) {
    if (msg == WM_SETCURSOR) return SetCursor(nullptr), TRUE;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_CLOSE) return PostQuitMessage(0), 0;
    return DefWindowProcW(w, msg, a, b);
}
}

double secondsNow() { return (now() - zero) / perSecond(); }

std::wstring displayAt(int x, int y) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); // the position is in real pixels
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof monitor;
    return GetMonitorInfoW(MonitorFromPoint({x, y}, MONITOR_DEFAULTTONULL), &monitor) ? monitor.szDevice : L"";
}

bool findDisplay(const std::wstring& name, RECT& area, double& refreshHz) {
    MONITORINFOEXW found{};
    struct Search {
        const std::wstring& name;
        MONITORINFOEXW& found;
        bool ok = false;
    } search{name, found};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
        auto& s = *(Search*)p;
        MONITORINFOEXW info{};
        info.cbSize = sizeof info;
        if (GetMonitorInfoW(m, &info) && s.name == info.szDevice) return s.found = info, s.ok = true, FALSE;
        return TRUE;
    }, (LPARAM)&search);
    if (!search.ok) return false;
    area = found.rcMonitor;

    refreshHz = 0;
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) == ERROR_SUCCESS) {
        std::vector<DISPLAYCONFIG_PATH_INFO> p(paths);
        std::vector<DISPLAYCONFIG_MODE_INFO> m(modes);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, p.data(), &modes, m.data(), nullptr) == ERROR_SUCCESS)
            for (UINT32 i = 0; i < paths; i++) {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
                source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof source, p[i].sourceInfo.adapterId, p[i].sourceInfo.id};
                const auto rate = p[i].targetInfo.refreshRate;
                if (DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS && name == source.viewGdiDeviceName && rate.Denominator) refreshHz = (double)rate.Numerator / rate.Denominator;
            }
    }
    if (refreshHz < 10) {
        DEVMODEW mode{};
        mode.dmSize = sizeof mode;
        refreshHz = EnumDisplaySettingsW(name.c_str(), ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 60;
    }
    return true;
}

std::unique_ptr<Output> Output::open(Device& device, const std::wstring& display, bool visible, std::string& error) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW c{};
    c.lpfnWndProc = onMessage;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = L"FreeShowEngineOutput";
    RegisterClassW(&c);
    std::unique_ptr<Output> o(new Output(device, display));
    o->revealed = visible;
    if (!findDisplay(display, o->area, o->counters.refreshHz)) return error = "screen not found: " + utf8(display), nullptr;
    o->counters.width = o->area.right - o->area.left;
    o->counters.height = o->area.bottom - o->area.top;
    if (visible && !o->show(error)) return nullptr;
    return o;
}

std::unique_ptr<Output> Output::open(Device& device, int width, int height, double fps) {
    std::unique_ptr<Output> o(new Output(device, L"", true));
    o->counters.width = width;
    o->counters.height = height;
    o->counters.refreshHz = fps;
    return o;
}

Output::~Output() { hide(); }

ID3D11RenderTargetView* Output::hidden() {
    D3D11_TEXTURE2D_DESC desc{};
    if (hiddenTexture) hiddenTexture->GetDesc(&desc);
    if ((int)desc.Width == counters.width && (int)desc.Height == counters.height) return hiddenView.Get();
    desc = {(UINT)counters.width, (UINT)counters.height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    hiddenView.Reset();
    if (FAILED(device.d3d->CreateTexture2D(&desc, nullptr, hiddenTexture.ReleaseAndGetAddressOf())) || FAILED(device.d3d->CreateRenderTargetView(hiddenTexture.Get(), nullptr, &hiddenView))) return nullptr;
    return hiddenView.Get();
}

void Output::runTimed(Drawing& drawing) {
    const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    for (;;) {
        const int64_t refresh = std::max(lastRefresh + 1, (int64_t)std::ceil(secondsNow() * counters.refreshHz));
        const double seconds = refresh / counters.refreshHz;
        LARGE_INTEGER wait;
        wait.QuadPart = -(int64_t)((seconds - secondsNow()) * 1e7);
        if (wait.QuadPart < 0 && timer && SetWaitableTimer(timer, &wait, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 1000);
        else if (wait.QuadPart < 0) Sleep((DWORD)(-wait.QuadPart / 10000));
        if (started) counters.missed += refresh - lastRefresh - 1;
        started = true;
        lastRefresh = refresh;
        if (!drawing.prepare(refresh, seconds)) break;
        if (!drawing.needed()) continue;
        ContextLock g(device);
        if (auto* target = hidden()) drawing.draw(target, counters.width, counters.height);
        device.ctx->Flush();
        counters.refreshes++;
    }
    if (timer) CloseHandle(timer);
}

bool Output::show(std::string& error) {
    if (!findDisplay(display, area, counters.refreshHz)) return error = "screen not found: " + utf8(display), false;
    counters.width = area.right - area.left;
    counters.height = area.bottom - area.top;
    window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FreeShowEngineOutput", L"FreeShow output", WS_POPUP, area.left, area.top, counters.width, counters.height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return error = "no window: " + hresultText(HRESULT_FROM_WIN32(GetLastError())), false;

    ComPtr<IDXGIFactory2> factory;
    HRESULT hr = device.adapter->GetParent(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = counters.width;
    desc.Height = counters.height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT; // the finished picture is read for NDI
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    ComPtr<IDXGISwapChain1> first;
    if (SUCCEEDED(hr)) hr = factory->CreateSwapChainForHwnd(device.d3d.Get(), window, &desc, nullptr, nullptr, &first);
    if (SUCCEEDED(hr)) hr = first.As(&chain);
    if (FAILED(hr)) return error = "the window cannot show pictures: " + hresultText(hr), hide(), false;
    factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    chain->SetMaximumFrameLatency(1);
    ready = chain->GetFrameLatencyWaitableObject();
    baseRefresh = 0;
    return true;
}

void Output::hide() {
    if (onScreen && window) {
        // Its last picture leaves the screen first. Otherwise the flush below waits for that and keeps the other outputs from drawing.
        ShowWindow(window, SW_HIDE);
        Sleep((DWORD)(2500 / counters.refreshHz));
    }
    if (ready) CloseHandle(ready);
    ready = nullptr;
    chain.Reset();
    {
        ContextLock g(device);
        device.ctx->ClearState();
        device.ctx->Flush(); // the window can only go once its pictures are gone
    }
    if (window) DestroyWindow(window);
    window = nullptr;
    onScreen = false;
}

bool Output::screenChanged() const {
    RECT a;
    double hz;
    return !findDisplay(display, a, hz) || !EqualRect(&a, &area) || std::abs(hz - counters.refreshHz) > 0.01;
}

// When the next picture will be visible: its refresh number and its time since the start.
void Output::nextRefresh(int64_t& refresh, double& seconds) {
    const double period = perSecond() / counters.refreshHz;
    DXGI_FRAME_STATISTICS s{};
    UINT handed = 0;
    int64_t r = 0, when = 0;
    counters.exactTiming = SUCCEEDED(chain->GetFrameStatistics(&s)) && s.SyncQPCTime.QuadPart && s.PresentRefreshCount && SUCCEEDED(chain->GetLastPresentCount(&handed));
    if (counters.exactTiming) {
        // pictures already handed over take one refresh each
        r = (int64_t)s.PresentRefreshCount + (int64_t)(handed + 1 - s.PresentCount);
        when = s.SyncQPCTime.QuadPart + (int64_t)((r - (int64_t)s.SyncRefreshCount) * period);
        // the refreshes that a covered window misses are not in there, and no picture becomes visible in the past
        const double past = (now() - when) / period;
        if (past > 1) {
            const int64_t n = (int64_t)std::ceil(past);
            r += n;
            when += (int64_t)(n * period);
        }
        if (!baseRefresh) baseRefresh = r - lastRefresh - 1;
        r -= baseRefresh; // go on counting after the screen came back
    } else {
        const int64_t t = now();
        if (!baseTime) baseTime = t - (int64_t)(lastRefresh * period);
        r = std::max(lastRefresh + 1, (int64_t)std::llround((t - baseTime) / period));
        when = baseTime + (int64_t)(r * period);
    }
    if (r <= lastRefresh) r = lastRefresh + 1;
    if (started) counters.missed += r - lastRefresh - 1;
    started = true;
    lastRefresh = r;
    refresh = r;
    seconds = (when - zero) / perSecond();
}

void Output::run(Drawing& drawing) {
    DWORD task = 0;
    HANDLE priority = AvSetMmThreadCharacteristicsW(L"Playback", &task);
    if (timed) {
        runTimed(drawing);
        if (priority) AvRevertMmThreadCharacteristics(priority);
        return;
    }
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);

    ComPtr<ID3D11Query> disjoint, begin, end;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    device.d3d->CreateQuery(&q, &disjoint);
    q.Query = D3D11_QUERY_TIMESTAMP;
    device.d3d->CreateQuery(&q, &begin);
    device.d3d->CreateQuery(&q, &end);
    bool measuring = false;
    ComPtr<ID3D11RenderTargetView> view;
    int64_t checked = now();
    bool first = !window;

    for (bool go = true; go;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) go = false;
            DispatchMessageW(&msg);
        }
        if (now() - checked > perSecond()) {
            checked = now();
            if (window && screenChanged()) {
                view.Reset();
                hide();
            }
            std::string ignored;
            if (!window && revealed) show(ignored); // the screen may be back
        }
        if (!window) {
            Sleep(5);
            // nobody sees it, but the time goes on and the owner has to notice when to stop
            const double seconds = secondsNow();
            const int64_t refresh = std::max(lastRefresh, (int64_t)std::llround(seconds * counters.refreshHz));
            started = true;
            go = go && drawing.prepare(refresh, seconds);
            if (go && refresh != lastRefresh && drawing.needed()) {
                ContextLock g(device);
                if (auto* target = hidden()) drawing.draw(target, counters.width, counters.height);
                device.ctx->Flush();
            }
            lastRefresh = refresh;
            std::string ignored;
            if (first && revealed) first = false, show(ignored);
            continue;
        }
        int64_t mark = now();
        const auto step = [&mark](double& longest) {
            const int64_t t = now();
            longest = std::max(longest, (t - mark) * 1000.0 / perSecond());
            mark = t;
        };
        if (WaitForSingleObjectEx(ready, 200, FALSE) != WAIT_OBJECT_0) continue;
        step(counters.waitMs);

        ComPtr<ID3D11Texture2D> back;
        view.Reset();
        if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&back))) || FAILED(device.d3d->CreateRenderTargetView(back.Get(), nullptr, &view))) {
            hide();
            continue;
        }
        int64_t refresh;
        double seconds;
        nextRefresh(refresh, seconds);
        go = drawing.prepare(refresh, seconds) && go;
        step(counters.prepareMs);
        {
            ContextLock g(device);
            step(counters.lockMs);
            if (measuring) {
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT rate;
                UINT64 a, b;
                if (device.ctx->GetData(disjoint.Get(), &rate, sizeof rate, 0) == S_OK && device.ctx->GetData(begin.Get(), &a, sizeof a, 0) == S_OK && device.ctx->GetData(end.Get(), &b, sizeof b, 0) == S_OK) {
                    if (!rate.Disjoint) counters.gpuMs = (b - a) * 1000.0 / rate.Frequency;
                    measuring = false;
                }
            }
            const bool measure = !measuring;
            if (measure) {
                device.ctx->Begin(disjoint.Get());
                device.ctx->End(begin.Get());
            }
            drawing.draw(view.Get(), counters.width, counters.height);
            if (measure) {
                device.ctx->End(end.Get());
                device.ctx->End(disjoint.Get());
                measuring = true;
            }
        }
        step(counters.drawMs);
        view.Reset();
        back.Reset();
        const HRESULT hr = chain->Present(1, 0);
        step(counters.presentMs);
        if (FAILED(hr)) hide(); // tried again within a second
        else if (!onScreen) {
            // only now, so the window never appears without its picture
            ShowWindow(window, SW_SHOWNOACTIVATE);
            onScreen = true;
        }
        counters.refreshes++;
    }
    SetThreadExecutionState(ES_CONTINUOUS);
    if (priority) AvRevertMmThreadCharacteristics(priority);
}

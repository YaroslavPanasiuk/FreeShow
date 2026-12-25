#include "device.h"
#include <cstdio>
#include <vector>

std::string hresultText(HRESULT hr) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08lx", (unsigned long)hr);
    return text;
}

std::string utf8(const std::wstring& text) {
    if (text.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    std::wstring out(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), n);
    return out;
}

static bool drives(IDXGIAdapter1* adapter, const std::wstring& display) {
    ComPtr<IDXGIOutput> output;
    for (UINT i = 0; adapter->EnumOutputs(i, output.ReleaseAndGetAddressOf()) == S_OK; i++) {
        DXGI_OUTPUT_DESC desc;
        if (SUCCEEDED(output->GetDesc(&desc)) && display == desc.DeviceName) return true;
    }
    return false;
}

std::unique_ptr<Device> Device::create(const std::string& gpu, std::string& error, const std::wstring& display) {
    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return error = "no DXGI factory: " + hresultText(hr), nullptr;

    const UINT want = gpu == "nvidia" || gpu == "auto" ? 0x10de : gpu == "intel" ? 0x8086 : gpu == "amd" ? 0x1002 : 0;
    if (!want) return error = "unknown graphics card choice: " + gpu, nullptr;

    ComPtr<IDXGIAdapter1> chosen, onDisplay, any, item;
    for (UINT i = 0; factory->EnumAdapters1(i, item.ReleaseAndGetAddressOf()) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 desc;
        if (FAILED(item->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        if (!any) any = item;
        if (!chosen && desc.VendorId == want) chosen = item;
        if (!onDisplay && !display.empty() && drives(item.Get(), display)) onDisplay = item;
    }
    if (!chosen && gpu == "auto") chosen = onDisplay ? onDisplay : any;
    if (!chosen) return error = "no such graphics card: " + gpu, nullptr;
    return createOn(chosen.Get(), error);
}

HANDLE deviceLost() {
    static const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return event;
}

bool watchForLoss(ID3D11Device4* device, DWORD& cookie) { return SUCCEEDED(device->RegisterDeviceRemovedEvent(deviceLost(), &cookie)); }

Device::~Device() {
    if (watched) d3d->UnregisterDeviceRemoved(watch);
}

bool Device::lost() const {
    if (FAILED(d3d->GetDeviceRemovedReason())) SetEvent(deviceLost());
    return WaitForSingleObject(deviceLost(), 0) == WAIT_OBJECT_0;
}

std::unique_ptr<Device> Device::createOn(IDXGIAdapter1* chosen, std::string& error) {
    auto d = std::make_unique<Device>();
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(chosen, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels, 2, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) return error = "Direct3D 11 could not start: " + hresultText(hr), nullptr;
    if (FAILED(device.As(&d->d3d)) || FAILED(context.As(&d->ctx)) || FAILED(context.As(&d->lock))) return error = "Direct3D 11.4 is not available", nullptr;
    d->lock->SetMultithreadProtected(TRUE);
    d->watched = watchForLoss(d->d3d.Get(), d->watch);

    DXGI_ADAPTER_DESC1 desc;
    chosen->GetDesc1(&desc);
    d->adapter = chosen;
    d->name = utf8(desc.Description);
    d->luid = desc.AdapterLuid;
    return d;
}

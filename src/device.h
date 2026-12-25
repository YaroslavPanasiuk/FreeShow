#pragma once
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <memory>
#include <string>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

std::string hresultText(HRESULT hr);
std::string utf8(const std::wstring& text);
std::wstring wide(const std::string& text);

// Set when Windows has taken a graphics device away from this program, for example because the driver was reset. Nothing on it works any
// more, so the program has to start again.
HANDLE deviceLost();
bool watchForLoss(ID3D11Device4* device, DWORD& cookie);

// The graphics card everything is decoded and drawn on.
struct Device {
    Device() = default;
    ~Device();
    Device(const Device&) = delete;
    bool lost() const; // also tells deviceLost()
    ComPtr<ID3D11Device5> d3d;
    ComPtr<ID3D11DeviceContext4> ctx;
    ComPtr<ID3D11Multithread> lock; // several threads use the one context
    ComPtr<IDXGIAdapter1> adapter;
    std::string name;
    LUID luid{};
    DWORD watch = 0;
    bool watched = false;

    // gpu: auto (first NVIDIA card, else the one driving the display), nvidia, intel, amd
    static std::unique_ptr<Device> createOn(IDXGIAdapter1* adapter, std::string& error);
    static std::unique_ptr<Device> create(const std::string& gpu, std::string& error, const std::wstring& display = L"");
};

// Holds the context for a group of calls that must not be mixed with another thread's.
struct ContextLock {
    explicit ContextLock(const Device& d) : m(d.lock.Get()) { m->Enter(); }
    ~ContextLock() { m->Leave(); }
    ContextLock(const ContextLock&) = delete;
    ContextLock& operator=(const ContextLock&) = delete;

  private:
    ID3D11Multithread* m;
};

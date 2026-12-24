#pragma once
#include "device.h"
#include <cstdint>
#include <vector>

// The text picture drawn by Chromium. It is copied once on the graphics card, so Chromium can reuse its own.
class TextLayer {
  public:
    explicit TextLayer(Device& d) : device(d) {}
    // handle belongs to the sender's process. error is "other-gpu" when its picture is on another graphics card.
    bool take(DWORD senderPid, uint64_t handle, int64_t seq, std::string& error);
    ID3D11ShaderResourceView* view() const { return shown.Get(); }
    // pictures the card has finished copying since the last call
    std::vector<int64_t> finished();

  private:
    struct Pending {
        int64_t seq;
        ComPtr<ID3D11Query> done;
        ComPtr<ID3D11Texture2D> source; // kept open until copied
    };
    Device& device;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> shown;
    std::vector<Pending> pending;
};

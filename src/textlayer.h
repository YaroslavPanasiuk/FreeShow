#pragma once
#include "across.h"
#include <cstdint>
#include <vector>

// The text picture drawn by Chromium. It is copied once on the graphics card, so Chromium can reuse its own.
class TextLayer {
  public:
    explicit TextLayer(Device& d) : device(d) {}
    // handle belongs to the sender's process; its picture may be on another graphics card
    bool take(DWORD senderPid, uint64_t handle, int64_t seq, std::string& error);
    ID3D11ShaderResourceView* view() const { return shown.Get(); }
    // pictures the card has finished copying since the last call
    struct Done {
        int64_t seq;
        std::string error; // empty: the sender can reuse its picture
    };
    std::vector<Done> finished();

  private:
    bool copy(ComPtr<ID3D11Texture2D> source, int64_t seq, bool brought, std::string& error);
    struct Pending {
        int64_t seq;
        ComPtr<ID3D11Query> done;
        ComPtr<ID3D11Texture2D> source; // kept open until copied
        bool brought;                   // from the other card
    };
    Device& device;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> shown;
    std::vector<Pending> pending;
    std::unique_ptr<Across> across; // while the pictures come from another card
};

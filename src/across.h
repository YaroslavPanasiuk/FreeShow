#pragma once
#include "device.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

// Brings pictures over from another graphics card, through normal memory. It has a thread of its own, because a 4K picture takes some milliseconds.
class Across {
  public:
    struct Arrived {
        int64_t seq;
        std::string error;            // "other-gpu": no card can open it
        ComPtr<ID3D11Texture2D> here; // to copy from on our card, then give it back
    };
    explicit Across(Device& here);
    ~Across();
    void take(HANDLE picture, int64_t seq); // owns the handle from now on
    std::optional<Arrived> next();
    void giveBack(ComPtr<ID3D11Texture2D> picture); // once our card has copied it

  private:
    struct Job {
        HANDLE picture;
        int64_t seq;
    };
    void run();
    std::string bring(HANDLE picture, ComPtr<ID3D11Texture2D>& result);
    ComPtr<ID3D11Texture2D> open(HANDLE picture);
    ComPtr<ID3D11Texture2D> space(const D3D11_TEXTURE2D_DESC& like);

    Device& here;
    std::unique_ptr<Device> there; // only for the thread, like its texture
    ComPtr<ID3D11Texture2D> readable;
    std::mutex m;
    std::condition_variable news;
    std::deque<Job> jobs;
    std::deque<Arrived> arrived;
    std::vector<ComPtr<ID3D11Texture2D>> free;
    bool ending = false;
    std::thread thread;
};

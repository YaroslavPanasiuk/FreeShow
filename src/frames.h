#pragma once
#include "device.h"
#include "scene.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

// Finished pictures of the output for a sender in another process, such as NDI. They are converted on the graphics card, fetched
// without making the screen wait, and put into shared memory by a thread of their own.
class Frames {
  public:
    static constexpr int SLOTS = 4;
    using Tell = std::function<void(const std::string&)>; // called from the thread

    static std::unique_ptr<Frames> create(Device& device, const StreamMsg& stream, Tell tell, std::string& error);
    ~Frames();
    std::string announcement(double fps) const; // where the pictures are
    // false: left out, because the reader or the graphics card is behind. The texture must be readable by a shader.
    bool take(ID3D11Texture2D* picture);
    const std::string& memoryName() const { return name; }
    void done(int slot); // the reader has read it
    void allDone();      // the reader has gone, or a new one starts

    const StreamMsg stream;
    std::atomic<int64_t> given{0}, leftOut{0};

  private:
    enum State { FREE, WAITING, GIVEN };
    struct Slot {
        ComPtr<ID3D11Texture2D> staging;
        State state = FREE;
    };
    Frames(Device& d, const StreamMsg& s, Tell t) : stream(s), device(d), tell(std::move(t)) {}
    void run();

    Device& device;
    Tell tell;
    std::string name;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11Texture2D> packed;
    ComPtr<ID3D11RenderTargetView> target;
    HANDLE mapping = nullptr;
    uint8_t* memory = nullptr;
    size_t slotBytes = 0;

    std::mutex m;
    std::condition_variable news;
    std::array<Slot, SLOTS> slots;
    std::deque<int> waiting; // oldest first
    bool ending = false;
    std::thread thread;
};

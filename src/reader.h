#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Where a file's bytes come from. read() may take as long as it wants.
class Source {
  public:
    virtual ~Source() = default;
    virtual int64_t size() = 0;
    virtual bool read(int64_t at, uint8_t* to, int n) = 0; // all of them; false: failed, a later try may work
};
using OpenSource = std::function<std::unique_ptr<Source>(const std::wstring& path, std::string& error)>;
extern OpenSource openSource; // the file itself; tests put a slow one in its place

// Reads a file ahead of the one who needs it, in large pieces, so that a pause of a network drive is not seen. What was read stays as
// long as there is room, so a short video that starts again and again is read once.
class Reader {
  public:
    static constexpr int BLOCK = 256 * 1024;
    static constexpr int AHEAD = 128, KEPT = 256; // blocks: 32 and 64 MB
    static constexpr int GIVE_UP_MS = 5000;       // so long a needed block may fail to come

    static std::unique_ptr<Reader> open(const std::wstring& path, std::string& error);
    explicit Reader(std::unique_ptr<Source> source);
    ~Reader(); // does not wait for a drive that does not answer

    // For one thread. The bytes from the present place on, waits for at least one; 0 at the end, -1 failed or cancelled.
    int read(uint8_t* to, int n);
    void seek(int64_t at);
    int64_t place() const { return at; }
    int64_t size() const { return bytes; }

    // For any thread.
    void cancel(); // read() comes back at once, now and later
    void loops(bool on); // after the end comes the start
    bool waiting() const { return waits; } // read() is waiting for the drive
    int64_t ready() const { return there; } // bytes read already from the present place on, about

  private:
    void run();
    int64_t wanted(); // the next block to read, -1 for none
    int64_t distance(int64_t block) const; // blocks until this one is needed
    int length(int64_t block) const;

    std::unique_ptr<Source> source;
    int64_t bytes = 0, blocks = 0;
    int64_t at = 0; // only for the reading thread
    std::mutex m;
    std::condition_variable changed;
    std::map<int64_t, std::vector<uint8_t>> kept;
    int64_t current = 0; // the block that is needed now
    bool wrap = true, stop = false;
    int64_t failingSince = -1;
    std::atomic<bool> waits{false};
    std::atomic<int64_t> there{0};
    std::thread thread;
};

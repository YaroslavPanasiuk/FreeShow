#pragma once
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <windows.h>

// Named pipe server for one client at a time; another may connect after the first has gone.
class Link {
  public:
    struct Line {
        std::string text;
        DWORD sender; // process id, as Windows reports it
    };
    static std::unique_ptr<Link> open(const std::string& name, const std::string& greeting, std::string& error);
    ~Link();
    void notify(HANDLE event) { news = event; } // set with every line
    bool next(Line& line);
    void send(const std::string& text); // dropped when nobody is connected
    bool sendBytes(std::string&& bytes); // false: the last ones have not left yet, or nobody is connected
    bool connected() const { return client; }

  private:
    Link() = default;
    void run();
    bool transfer(bool write, void* data, DWORD size, DWORD& done);

    HANDLE pipe = INVALID_HANDLE_VALUE, stop = nullptr, wake = nullptr;
    std::string greeting;
    std::mutex m;
    std::deque<Line> in;
    std::string out;
    std::thread thread;
    std::atomic<bool> client{false};
    std::atomic<HANDLE> news{nullptr};
};

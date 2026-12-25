// life_test <gpu> <folder with the test clips> <fsengine.exe>: does the program notice that it cannot go on, and tell FreeShow about it?
#include "program.h"
#include <d3d11on12.h>
#include <tlhelp32.h>

// Windows takes the graphics device away from this test only, as after a reset of the driver
static void lostDevice(const std::string& gpu) {
    std::string error;
    auto d = Device::create(gpu, error);
    ComPtr<ID3D12Device5> below;
    ComPtr<ID3D12CommandQueue> queue;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    if (!d || FAILED(D3D12CreateDevice(d->adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&below))) || FAILED(below->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)))) {
        CHECK(false, "no device: %s", error.c_str());
        return;
    }
    IUnknown* queues[] = {queue.Get()};
    ComPtr<ID3D11Device> above;
    ComPtr<ID3D11Device4> watched;
    if (FAILED(D3D11On12CreateDevice(below.Get(), 0, nullptr, 0, queues, 1, 0, &above, nullptr, nullptr)) || FAILED(above.As(&watched))) {
        CHECK(false, "no Direct3D 11 on 12");
        return;
    }
    DWORD cookie = 0;
    CHECK(watchForLoss(watched.Get(), cookie), "cannot be watched");
    CHECK(!d->lost() && WaitForSingleObject(deviceLost(), 100) == WAIT_TIMEOUT, "lost too early");
    below->RemoveDevice();
    CHECK(WaitForSingleObject(deviceLost(), 1000) == WAIT_OBJECT_0, "nobody told that the device is gone");
    ResetEvent(deviceLost());
}

static void suspend(DWORD process, const std::wstring& name, bool stop) {
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 t{sizeof t};
    for (BOOL ok = Thread32First(all, &t); ok; ok = Thread32Next(all, &t)) {
        if (t.th32OwnerProcessID != process) continue;
        const HANDLE h = OpenThread(THREAD_ALL_ACCESS, FALSE, t.th32ThreadID);
        PWSTR text = nullptr;
        if (h && SUCCEEDED(GetThreadDescription(h, &text)) && name == text) stop ? SuspendThread(h) : ResumeThread(h);
        LocalFree(text);
        if (h) CloseHandle(h);
    }
    CloseHandle(all);
}

// asks and waits for the answer: ms since each output last moved
static json ask(Engine& e) {
    e.forget();
    e.main.say({{"type", "ping"}});
    if (!e.wait({{"type", "pong"}}, 1)) return nullptr;
    std::lock_guard g(e.m);
    for (auto& j : e.heard)
        if (j["type"] == "pong") return j["idle"];
    return nullptr;
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string gpu = argv[1], A = std::string(argv[2]) + "/h264_1080p50_A.mp4", K = std::string(argv[2]) + "/h264_2160p50.mp4";
    lostDevice(gpu);
    {
        Engine e;
        if (!e.start(argv[3], gpu)) return std::printf("the engine did not start\n"), 1;
        CHECK(e.wait({{"type", "hello"}, {"pid", (int)e.process.dwProcessId}}, 3), "the greeting does not tell the right process");
        e.main.say({{"type", "hello"}, {"v", 2}});
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a"), hidden("b")}}});
        e.main.say({{"type", "frames"}, {"streams", {stream("a", "a"), stream("b", "b")}}});
        e.main.say(scene("a", {{1, A}}));
        e.main.say(scene("b", {{1, A}}));
        // busy: outputs come and go, videos start
        int longest = 0, answers = 0;
        for (int i = 0; i < 40; i++) {
            if (i % 4 == 0) e.main.say({{"type", "outputs"}, {"outputs", i % 8 ? json::array({hidden("a"), hidden("b"), hidden("c")}) : json::array({hidden("a"), hidden("b")})}});
            if (i % 4 == 2) e.main.say(scene("b", {{i, i % 8 == 2 ? K : A}}));
            const json idle = ask(e);
            if (!idle.is_object()) continue;
            answers++;
            for (auto& [id, ms] : idle.items()) longest = std::max(longest, ms.get<int>());
            std::this_thread::sleep_for(50ms);
        }
        std::printf("  longest pause of an output: %d ms\n", longest);
        CHECK(answers == 40 && longest < 1500, "%d answers, an output paused for %d ms", answers, longest);
        suspend(e.process.dwProcessId, L"output b", true);
        std::this_thread::sleep_for(2700ms);
        const json idle = ask(e);
        CHECK(idle.is_object() && idle["b"] > 2500, "output b stands still, but the answer is %s", idle.dump().c_str());
        suspend(e.process.dwProcessId, L"output b", false);
        std::this_thread::sleep_for(200ms);
        const json again = ask(e);
        CHECK(again.is_object() && again["b"] < 200, "output b goes on, but the answer is %s", again.dump().c_str());

        // a decoder that stands still is told like a video that cannot be played; a paused video is not
        json still = scene("a", {{70, A}});
        still["videos"][0]["paused"] = true;
        e.main.say(still);
        e.main.say(scene("b", {}));
        CHECK(!e.wait({{"type", "error"}}, 4), "a paused video counts as failed");
        e.main.say(scene("a", {{71, A}}));
        CHECK(e.wait({{"type", "playing"}, {"id", 71}}, 3), "does not play");
        suspend(e.process.dwProcessId, L"decoder", true);
        CHECK(!e.wait({{"type", "error"}}, 2) && e.wait({{"type", "error"}, {"what", "video"}, {"video", 71}}, 3), "no word about the decoder that stands still");
        suspend(e.process.dwProcessId, L"decoder", false);
    }
    {
        Engine e;
        e.endsWith = 6;
        if (!e.start(argv[3], gpu, "--lose-after 1.5")) return std::printf("the engine did not start\n"), 1;
        e.main.say({{"type", "outputs"}, {"outputs", {hidden("a")}}});
        e.main.say(scene("a", {{1, A}}));
        CHECK(WaitForSingleObject(e.process.hProcess, 4000) == WAIT_OBJECT_0, "it goes on without its graphics device");
        CHECK(!e.wait({{"type", "error"}}, 0.1), "it blames something else");
    }
    std::printf(failures ? "life: %d failures\n" : "life: all passed\n", failures);
    return failures ? 1 : 0;
}

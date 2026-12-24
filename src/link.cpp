#include "link.h"
#include "device.h"
#include <sddl.h>
#include <vector>

namespace {
constexpr size_t LONGEST = 1 << 20; // a line longer than this is not one of ours

// only the user who runs the engine
std::wstring onlyThisUser() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    std::vector<uint8_t> data(256);
    DWORD size = 0;
    std::wstring out;
    if (GetTokenInformation(token, TokenUser, data.data(), (DWORD)data.size(), &size)) {
        LPWSTR sid = nullptr;
        if (ConvertSidToStringSidW(((TOKEN_USER*)data.data())->User.Sid, &sid)) {
            out = std::wstring(L"D:P(A;;GA;;;") + sid + L")";
            LocalFree(sid);
        }
    }
    CloseHandle(token);
    return out;
}
}

std::unique_ptr<Link> Link::open(const std::string& name, const std::string& greeting, std::string& error) {
    std::unique_ptr<Link> l(new Link());
    SECURITY_ATTRIBUTES access{sizeof access, nullptr, FALSE};
    const std::wstring rule = onlyThisUser();
    if (rule.empty() || !ConvertStringSecurityDescriptorToSecurityDescriptorW(rule.c_str(), SDDL_REVISION_1, &access.lpSecurityDescriptor, nullptr)) return error = "cannot protect the pipe", nullptr;
    l->pipe = CreateNamedPipeW((L"\\\\.\\pipe\\" + wide(name)).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, &access);
    const DWORD code = GetLastError();
    LocalFree(access.lpSecurityDescriptor);
    if (l->pipe == INVALID_HANDLE_VALUE) return error = "cannot open the pipe: " + hresultText(HRESULT_FROM_WIN32(code)), nullptr;
    l->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    l->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!greeting.empty()) l->greeting = greeting + "\n";
    l->thread = std::thread([p = l.get()] { p->run(); });
    return l;
}

Link::~Link() {
    if (stop) SetEvent(stop);
    if (thread.joinable()) thread.join();
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    if (stop) CloseHandle(stop);
    if (wake) CloseHandle(wake);
}

bool Link::next(Line& line) {
    std::lock_guard g(m);
    if (in.empty()) return false;
    line = std::move(in.front());
    in.pop_front();
    return true;
}

void Link::send(const std::string& text) {
    std::lock_guard g(m);
    if (out.size() > LONGEST) return; // the client does not read
    out += text + "\n";
    SetEvent(wake);
}

bool Link::sendBytes(std::string&& bytes) {
    if (!client) return false;
    std::lock_guard g(m);
    if (!out.empty()) return false;
    out = std::move(bytes);
    SetEvent(wake);
    return true;
}

bool Link::transfer(bool write, void* data, DWORD size, DWORD& done) {
    OVERLAPPED o{};
    o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    BOOL ok = write ? WriteFile(pipe, data, size, nullptr, &o) : ReadFile(pipe, data, size, nullptr, &o);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        HANDLE any[] = {o.hEvent, stop};
        if (WaitForMultipleObjects(2, any, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(pipe, &o);
        ok = TRUE;
    }
    if (ok) ok = GetOverlappedResult(pipe, &o, &done, TRUE);
    CloseHandle(o.hEvent);
    return ok;
}

void Link::run() {
    while (WaitForSingleObject(stop, 0) != WAIT_OBJECT_0) {
        OVERLAPPED o{};
        o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool connected = ConnectNamedPipe(pipe, &o) || GetLastError() == ERROR_PIPE_CONNECTED;
        if (!connected && GetLastError() == ERROR_IO_PENDING) {
            HANDLE any[] = {o.hEvent, stop};
            DWORD n;
            if (WaitForMultipleObjects(2, any, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(pipe, &o);
            connected = GetOverlappedResult(pipe, &o, &n, TRUE);
        }
        CloseHandle(o.hEvent);
        if (connected) {
            ULONG sender = 0;
            GetNamedPipeClientProcessId(pipe, &sender);
            {
                std::lock_guard g(m);
                out = greeting;
                client = true;
                SetEvent(wake);
            }
            std::string line;
            std::vector<char> chunk(65536);
            OVERLAPPED r{};
            r.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            bool alive = true;
            while (alive) {
                ResetEvent(r.hEvent);
                if (!ReadFile(pipe, chunk.data(), (DWORD)chunk.size(), nullptr, &r) && GetLastError() != ERROR_IO_PENDING) break;
                // answers go out while waiting for the next message
                for (;;) {
                    HANDLE any[] = {r.hEvent, stop, wake};
                    const DWORD w = WaitForMultipleObjects(3, any, FALSE, INFINITE);
                    if (w == WAIT_OBJECT_0) break;
                    if (w == WAIT_OBJECT_0 + 2) {
                        std::string text;
                        {
                            std::lock_guard g(m);
                            text.swap(out);
                        }
                        DWORD done = 0;
                        if (text.empty() || transfer(true, text.data(), (DWORD)text.size(), done)) continue;
                    }
                    alive = false;
                    CancelIoEx(pipe, &r);
                    break;
                }
                DWORD n = 0;
                if (!GetOverlappedResult(pipe, &r, &n, TRUE) || !n) break;
                for (DWORD i = 0; i < n; i++) {
                    if (chunk[i] != '\n') {
                        if (line.size() < LONGEST) line += chunk[i];
                        continue;
                    }
                    std::lock_guard g(m);
                    if (!line.empty()) in.push_back({std::move(line), sender});
                    if (HANDLE event = news) SetEvent(event);
                    line.clear();
                }
            }
            CloseHandle(r.hEvent);
            client = false;
        }
        DisconnectNamedPipe(pipe);
    }
}

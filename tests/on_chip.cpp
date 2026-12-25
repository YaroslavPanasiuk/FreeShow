// on_chip <nvidia|intel|amd> <program> [arguments]: runs a test, or ends with 77 when the PC has no such graphics card.
#include "../src/device.h"
#include <cstdio>
#include <process.h>
#include <vector>

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) return 2;
    std::string error;
    if (!Device::create(utf8(argv[1]), error)) {
        if (error.rfind("no such graphics card", 0)) return std::printf("%s\n", error.c_str()), 1; // it is there, but cannot be used
        return std::printf("not tested: %s\n", error.c_str()), 77;
    }
    std::vector<std::wstring> quoted; // _wspawnv joins them with spaces
    for (int i = 2; i < argc; i++) quoted.push_back(L"\"" + std::wstring(argv[i]) + L"\"");
    std::vector<const wchar_t*> list;
    for (auto& q : quoted) list.push_back(q.c_str());
    list.push_back(nullptr);
    return (int)_wspawnv(_P_WAIT, argv[2], list.data());
}

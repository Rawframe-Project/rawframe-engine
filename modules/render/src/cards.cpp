#include "cards.h"

// WIN32_LEAN_AND_MEAN and NOMINMAX come from the build, for every file.
#if defined(_WIN32)
#include <algorithm>
#include <array>
#include <cwchar>
#include <dxgi.h>
#include <iterator>
#include <string_view>
#include <utility>
#include <windows.h>
#endif

namespace rawframe::render {

std::vector<std::string> cardsOfWindows() {
    std::vector<std::string> names;
#if defined(_WIN32)
    // Microsoft's own, its rasterizer, which older systems do not mark; and
    // what VMware, VirtualBox, Parallels, QEMU and virtio show a guest.
    constexpr std::array<UINT, 7> kNoCards{0x1414, 0x15AD, 0x80EE, 0x1AB8, 0x1234, 0x1B36, 0x1AF4};
    HMODULE library = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library == nullptr) {
        return names;
    }
    const auto kCreate = reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(
        reinterpret_cast<void*>(GetProcAddress(library, "CreateDXGIFactory1")));
    // IDXGIFactory1's own identity, which its header leaves to a library.
    constexpr GUID kFactory{0x770AAE78, 0xF26F, 0x4DBA, {0xA8, 0x29, 0x25, 0x3C, 0x83, 0xD1, 0xB3, 0x87}};
    IDXGIFactory1* factory = nullptr;
    if (kCreate != nullptr && SUCCEEDED(kCreate(kFactory, reinterpret_cast<void**>(&factory)))) {
        IDXGIAdapter1* adapter = nullptr;
        for (UINT at = 0; SUCCEEDED(factory->EnumAdapters1(at, &adapter)); ++at) {
            DXGI_ADAPTER_DESC1 described{};
            if (SUCCEEDED(adapter->GetDesc1(&described)) && (described.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 &&
                std::ranges::find(kNoCards, described.VendorId) == kNoCards.end()) {
                const std::wstring_view kWide{described.Description,
                                              wcsnlen(described.Description, std::size(described.Description))};
                std::string name(kWide.size() * 3, '\0');
                name.resize(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8,
                                                                         0,
                                                                         kWide.data(),
                                                                         static_cast<int>(kWide.size()),
                                                                         name.data(),
                                                                         static_cast<int>(name.size()),
                                                                         nullptr,
                                                                         nullptr)));
                names.push_back(std::move(name));
            }
            adapter->Release();
        }
        factory->Release();
    }
    FreeLibrary(library);
#endif
    return names;
}

} // namespace rawframe::render

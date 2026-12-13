#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <future>
#include <mutex>
#include <stacktrace>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <wrl/client.h>

#include <spdlog/spdlog.h>
#include <utility/Thread.hpp>
#include <utility/Module.hpp>
#include <utility/String.hpp>
#include <utility/RTTI.hpp>
#include <utility/Scan.hpp>
#include <utility/ScopeGuard.hpp>

#include "REFramework.hpp"

#include "WindowFilter.hpp"

#include "D3D12Hook.hpp"

static D3D12Hook* g_d3d12_hook = nullptr;
thread_local bool g_inside_d3d12_hook = false;

D3D12Hook::~D3D12Hook() {
    unhook();
}

void* D3D12Hook::Streamline::link_swapchain_to_cmd_queue(void* rcx, void* rdx, void* r8, void* r9) {
    if (g_inside_d3d12_hook) {
        spdlog::info("[Streamline] linkSwapchainToCmdQueue: {:x} (inside D3D12 hook)", (uintptr_t)_ReturnAddress());

        auto& hook = D3D12Hook::s_streamline.link_swapchain_to_cmd_queue_hook;
        return hook->get_original<decltype(link_swapchain_to_cmd_queue)>()(rcx, rdx, r8, r9);
    }

    while (g_framework == nullptr) {
        std::this_thread::yield();
    }

    std::scoped_lock _{g_framework->get_hook_monitor_mutex()};

    spdlog::info("[Streamline] linkSwapchainToCmdQueue: {:x}", (uintptr_t)_ReturnAddress());

    bool hook_was_nullptr = g_d3d12_hook == nullptr;

    if (g_d3d12_hook != nullptr) {
        g_framework->on_reset(); // Needed to prevent a crash due to resources hanging around
        g_d3d12_hook->unhook(); // Removes all vtable hooks
    }

    auto& hook = D3D12Hook::s_streamline.link_swapchain_to_cmd_queue_hook;
    const auto result = hook->get_original<decltype(link_swapchain_to_cmd_queue)>()(rcx, rdx, r8, r9);

    // Re-hooks present after the above function creates the swapchain
    // This allows the hook to immediately still function
    // rather than waiting on the hook monitor to notice the hook isn't working
    if (!hook_was_nullptr) {
        g_framework->hook_d3d12();
    }

    return result;
}

HRESULT WINAPI D3D12Hook::create_swapchain(IDXGIFactory4* factory, IUnknown* device, HWND hwnd, const DXGI_SWAP_CHAIN_DESC* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* p_fullscreen_desc, IDXGIOutput* p_restrict_to_output, IDXGISwapChain** swap_chain) {
    auto create_swap_chain_fn = s_create_swapchain_hook->get_original<decltype(D3D12Hook::create_swapchain)*>();

    if (g_inside_d3d12_hook) {
        spdlog::info("create_swapchain (inside D3D12 hook)");
        return create_swap_chain_fn(factory, device, hwnd, desc, p_fullscreen_desc, p_restrict_to_output, swap_chain);
    }

    spdlog::info("create_swapchain called");

    while (g_framework == nullptr) {
        std::this_thread::yield();
    }

    // A swap chain for another window (an overlay's, an in-process VR runtime's) does not replace the game's: no reset,
    // no rehook and no lock, because its creator may hold locks of its own. An OpenXR runtime creates its window inside
    // xrBeginSession under OpenXR::sync_mtx, which VR::on_device_reset waits for while a resize holds the hook mutex.
    const auto game_wnd = g_framework->get_window();

    if (game_wnd != nullptr && hwnd != game_wnd) {
        spdlog::info("create_swapchain: not the game's window ({:x}), passing it through", (uintptr_t)hwnd);
        return create_swap_chain_fn(factory, device, hwnd, desc, p_fullscreen_desc, p_restrict_to_output, swap_chain);
    }

    std::scoped_lock _{g_framework->get_hook_monitor_mutex()};

    bool hook_was_nullptr = g_d3d12_hook == nullptr;

    if (g_d3d12_hook != nullptr && g_framework->get_d3d12_hook() != nullptr) {
        g_framework->on_reset(); // Needed to prevent a crash due to resources hanging around
        g_d3d12_hook->unhook(); // Removes all vtable hooks
    }

    const auto result = create_swap_chain_fn(factory, device, hwnd, desc, p_fullscreen_desc, p_restrict_to_output, swap_chain);

    // rather than waiting on the hook monitor to notice the hook isn't working
    if (!hook_was_nullptr) {
        g_framework->hook_d3d12();
    }

    return result;
}

void D3D12Hook::hook_streamline(HMODULE dlssg_module) try {
    if (D3D12Hook::s_streamline.setup) {
        return;
    }

    std::scoped_lock _{D3D12Hook::s_streamline.hook_mutex};

    if (D3D12Hook::s_streamline.setup) {
        return;
    }

    spdlog::info("[Streamline] Hooking Streamline");

    if (dlssg_module == nullptr) {
        dlssg_module = GetModuleHandleW(L"sl.dlss_g.dll");
    }

    if (dlssg_module == nullptr) {
        spdlog::error("[Streamline] Failed to get sl.dlss_g.dll module handle");
        return;
    }

    const auto str = utility::scan_string(dlssg_module, "linkSwapchainToCmdQueue");

    if (!str) {
        spdlog::error("[Streamline] Failed to find linkSwapchainToCmdQueue");
        return;
    }

    const auto str_ref = utility::scan_displacement_reference(dlssg_module, *str);

    if (!str_ref) {
        spdlog::error("[Streamline] Failed to find linkSwapchainToCmdQueue reference");
        return;
    }

    const auto fn = utility::find_function_start_with_call(*str_ref);

    if (!fn) {
        spdlog::error("[Streamline] Failed to find linkSwapchainToCmdQueue function");
        return;
    }

    D3D12Hook::s_streamline.link_swapchain_to_cmd_queue_hook = std::make_unique<FunctionHook>(*fn, (uintptr_t)&Streamline::link_swapchain_to_cmd_queue);

    if (D3D12Hook::s_streamline.link_swapchain_to_cmd_queue_hook->create()) {
        spdlog::info("[Streamline] Hooked linkSwapchainToCmdQueue");
    } else {
        spdlog::error("[Streamline] Failed to hook linkSwapchainToCmdQueue");
    }

    D3D12Hook::s_streamline.setup = true;
} catch(...) {
    spdlog::error("[Streamline] Failed to hook Streamline");
}

// True only for Wine running on a macOS host (CrossOver / Game Porting Toolkit, where D3D12 is D3DMetal).
// Wine exports wine_get_version/wine_get_host_version from ntdll.dll; real Windows does not.
// Linux/Proton/Steam Deck report "Linux" here and keep the original code paths.
bool D3D12Hook::is_wine_on_macos() {
    static const bool result = []() {
        const auto ntdll = GetModuleHandleA("ntdll.dll");

        if (ntdll == nullptr || GetProcAddress(ntdll, "wine_get_version") == nullptr) {
            return false;
        }

        using wine_get_host_version_t = void(__cdecl*)(const char** sysname, const char** release);
        const auto wine_get_host_version = (wine_get_host_version_t)GetProcAddress(ntdll, "wine_get_host_version");

        if (wine_get_host_version == nullptr) {
            return false;
        }

        const char* sysname = nullptr;
        const char* release = nullptr;
        wine_get_host_version(&sysname, &release);

        const bool is_macos = sysname != nullptr && strcmp(sysname, "Darwin") == 0;
        spdlog::info("Wine detected, host: {} {} -> macOS/D3DMetal paths {}", sysname != nullptr ? sysname : "?", release != nullptr ? release : "?", is_macos ? "enabled" : "disabled");

        return is_macos;
    }();

    return result;
}

// --- Wine/D3DMetal command queue lookup helpers (adapted from upstream PR #1589) ---
//
// D3DMetal wraps its COM objects, so the raw pointer stored inside the swapchain is often NOT
// the same address as the ID3D12CommandQueue* we created. QueryInterface can deadlock there,
// so instead we identify the queue by refcount: hold one extra reference on our queue, then
// AddRef/Release each candidate pointer and see if the count moves by exactly one.
static constexpr auto COMMAND_QUEUE_SCAN_BYTES = 512 * sizeof(void*);
static intptr_t s_wine_cq_delta = 0; // (our queue pointer) - (raw pointer found in the swapchain)

struct HeldRefcountProbe {
    IUnknown* object{};
    void** vtable{};
    void* vtable_addref{};
    HMODULE vtable_module{};
    ULONG held_refcount{};
    bool valid{};
};

// ReadProcessMemory(GetCurrentProcess(), ...) handles both Win32 VirtualAlloc memory and
// macOS-native 0x7f... heap/Mach-O addresses allocated by D3DMetal (where VirtualQuery returns 0),
// catching bad reads in Wine's Unix signal handler before a game's VEH ever sees them.
static bool safe_read_memory(const void* ptr, void* out, size_t size) {
    if (ptr == nullptr || out == nullptr || size == 0) {
        return false;
    }

    const auto addr = reinterpret_cast<uintptr_t>(ptr);
    if (addr < 0x10000 || addr > UINTPTR_MAX - size) {
        return false;
    }

    SIZE_T bytes_read = 0;
    return ReadProcessMemory(GetCurrentProcess(), ptr, out, size, &bytes_read) && bytes_read == size;
}

template <typename T>
static bool safe_read_ptr(uintptr_t addr, T& out) {
    return safe_read_memory(reinterpret_cast<const void*>(addr), &out, sizeof(T));
}

static bool is_likely_code_ptr(const void* ptr) {
    if (ptr == nullptr) {
        return false;
    }

    const auto addr = reinterpret_cast<uintptr_t>(ptr);
    if (addr < 0x10000) {
        return false;
    }

    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        if (mbi.State == MEM_COMMIT) {
            if ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
                return false;
            }

            const DWORD prot = mbi.Protect & 0xFF;
            constexpr DWORD exec_mask =
                PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            return (prot & exec_mask) != 0;
        }

        // Wine on macOS reports MEM_FREE for macOS dyld-mapped frameworks (e.g. D3DMetal.framework)
        // below user_space_limit that are outside Wine's VirtualAlloc arena.
        if (mbi.State != MEM_FREE) {
            return false;
        }
    }

    // Outside Wine's VirtualAlloc arena (MEM_FREE or VirtualQuery failure): verify readable instructions
    uint32_t probe_bytes = 0;
    return safe_read_memory(ptr, &probe_bytes, sizeof(probe_bytes));
}

namespace wine_display_modes {
struct CustomDisplayMode {
    uint32_t width;
    uint32_t height;
    uint32_t hz;
};

static constexpr CustomDisplayMode CUSTOM_MODES[] = {
    {1920, 1260, 60},
    {1920, 1260, 120},
    {2560, 1680, 60},
    {2560, 1680, 120},
    {3024, 1986, 60},
    {3024, 1986, 120},
    {2560, 1440, 120},
    {2560, 1440, 240},
};

struct CachedEnumModes {
    UINT real_count{};
    DEVMODEW template_dm{};
    bool has_template{};
    std::vector<CustomDisplayMode> extra_modes{};
};

static std::unique_ptr<PointerHook> s_get_display_mode_list_hook{};
static std::unique_ptr<PointerHook> s_get_display_mode_list1_hook{};
static std::unique_ptr<FunctionHook> s_enum_display_settings_w_hook{};
static std::unique_ptr<FunctionHook> s_enum_display_settings_ex_w_hook{};
static std::mutex s_enum_cache_mutex{};
static std::unordered_map<std::wstring, CachedEnumModes> s_enum_cache{};
thread_local bool s_in_dxgi_mode_hook = false;
thread_local bool s_in_enum_display_settings = false;

static double rational_hz(const DXGI_RATIONAL& r) {
    return r.Denominator != 0 ? static_cast<double>(r.Numerator) / static_cast<double>(r.Denominator) : 0.0;
}

template <typename ModeDesc>
static void merge_dxgi_modes(std::vector<ModeDesc>& modes, DXGI_FORMAT enum_format) {
    for (const auto& cm : CUSTOM_MODES) {
        const bool already_present = std::any_of(modes.begin(), modes.end(), [&](const ModeDesc& m) {
            return m.Width == cm.width && m.Height == cm.height &&
                std::abs(rational_hz(m.RefreshRate) - static_cast<double>(cm.hz)) <= 1.5;
        });

        if (!already_present) {
            ModeDesc desc{};
            desc.Width = cm.width;
            desc.Height = cm.height;
            desc.RefreshRate.Numerator = cm.hz * 1000u;
            desc.RefreshRate.Denominator = 1000u;
            desc.Format = enum_format;
            desc.ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE;
            desc.Scaling = DXGI_MODE_SCALING_UNSPECIFIED;
            if constexpr (std::is_same_v<ModeDesc, DXGI_MODE_DESC1>) {
                desc.Stereo = FALSE;
            }
            modes.push_back(desc);
        }
    }

    std::sort(modes.begin(), modes.end(), [](const ModeDesc& a, const ModeDesc& b) {
        if (a.Width != b.Width) {
            return a.Width < b.Width;
        }
        if (a.Height != b.Height) {
            return a.Height < b.Height;
        }
        return rational_hz(a.RefreshRate) < rational_hz(b.RefreshRate);
    });
}

template <typename Iface, typename ModeDesc>
static HRESULT handle_get_display_mode_list(
    Iface* self,
    PointerHook* hook,
    DXGI_FORMAT enum_format,
    UINT flags,
    UINT* p_num_modes,
    ModeDesc* p_desc,
    const char* api_name)
{
    using orig_fn_t = HRESULT(WINAPI*)(Iface*, DXGI_FORMAT, UINT, UINT*, ModeDesc*);
    auto orig = hook->get_original<orig_fn_t>();

    if (s_in_dxgi_mode_hook || p_num_modes == nullptr) {
        return orig(self, enum_format, flags, p_num_modes, p_desc);
    }

    s_in_dxgi_mode_hook = true;
    utility::ScopeGuard flag_guard{[]() {
        s_in_dxgi_mode_hook = false;
    }};

    UINT orig_count = 0;
    HRESULT hr = orig(self, enum_format, flags, &orig_count, nullptr);
    if (FAILED(hr) || orig_count == 0) {
        if (p_desc == nullptr) {
            *p_num_modes = orig_count;
        }
        return hr;
    }

    std::vector<ModeDesc> modes(orig_count);
    hr = orig(self, enum_format, flags, &orig_count, modes.data());
    if (hr == DXGI_ERROR_MORE_DATA && orig_count > modes.size()) {
        modes.resize(orig_count);
        hr = orig(self, enum_format, flags, &orig_count, modes.data());
    }
    if (FAILED(hr)) {
        return hr;
    }
    modes.resize(orig_count);

    merge_dxgi_modes(modes, enum_format);

    static std::mutex s_log_mutex{};
    static std::unordered_set<uint64_t> s_logged_formats{};
    {
        std::lock_guard _{s_log_mutex};
        const uint64_t key = (static_cast<uint64_t>(sizeof(ModeDesc)) << 32) | static_cast<uint32_t>(enum_format);
        if (s_logged_formats.insert(key).second) {
            spdlog::info("[WineDisplayModes] {}(fmt={}): {} original -> {} total modes", api_name, static_cast<uint32_t>(enum_format), orig_count, modes.size());
        }
    }

    if (p_desc == nullptr) {
        *p_num_modes = static_cast<UINT>(modes.size());
        return S_OK;
    }

    const UINT capacity = *p_num_modes;
    const UINT to_copy = (std::min)(capacity, static_cast<UINT>(modes.size()));
    if (to_copy > 0) {
        std::memcpy(p_desc, modes.data(), to_copy * sizeof(ModeDesc));
    }

    if (capacity < modes.size()) {
        *p_num_modes = to_copy;
        return DXGI_ERROR_MORE_DATA;
    }

    *p_num_modes = static_cast<UINT>(modes.size());
    return S_OK;
}

static HRESULT WINAPI hooked_get_display_mode_list(
    IDXGIOutput* self,
    DXGI_FORMAT enum_format,
    UINT flags,
    UINT* p_num_modes,
    DXGI_MODE_DESC* p_desc)
{
    return handle_get_display_mode_list(
        self,
        s_get_display_mode_list_hook.get(),
        enum_format,
        flags,
        p_num_modes,
        p_desc,
        "GetDisplayModeList");
}

static HRESULT WINAPI hooked_get_display_mode_list1(
    IDXGIOutput1* self,
    DXGI_FORMAT enum_format,
    UINT flags,
    UINT* p_num_modes,
    DXGI_MODE_DESC1* p_desc)
{
    return handle_get_display_mode_list(
        self,
        s_get_display_mode_list1_hook.get(),
        enum_format,
        flags,
        p_num_modes,
        p_desc,
        "GetDisplayModeList1");
}

template <typename OrigCaller>
static BOOL handle_enum_display_settings_common(
    LPCWSTR lpszDeviceName,
    DWORD iModeNum,
    DEVMODEW* lpDevMode,
    OrigCaller&& call_orig)
{
    if (s_in_enum_display_settings || lpDevMode == nullptr ||
        iModeNum == ENUM_CURRENT_SETTINGS || iModeNum == ENUM_REGISTRY_SETTINGS) {
        return call_orig(lpszDeviceName, iModeNum, lpDevMode);
    }

    if (call_orig(lpszDeviceName, iModeNum, lpDevMode)) {
        return TRUE;
    }

    const std::wstring device_key = lpszDeviceName != nullptr ? lpszDeviceName : L"__DEFAULT__";

    CachedEnumModes cached{};
    bool found = false;
    {
        std::lock_guard _{s_enum_cache_mutex};
        if (const auto it = s_enum_cache.find(device_key); it != s_enum_cache.end()) {
            cached = it->second;
            found = true;
        }
    }

    if (!found) {
        s_in_enum_display_settings = true;
        utility::ScopeGuard flag_guard{[]() {
            s_in_enum_display_settings = false;
        }};

        CachedEnumModes built{};
        std::vector<DEVMODEW> real_modes{};
        DEVMODEW probe{};
        probe.dmSize = sizeof(DEVMODEW);

        DWORD m = 0;
        while (call_orig(lpszDeviceName, m, &probe)) {
            if (!built.has_template && probe.dmPelsWidth > 0 && probe.dmPelsHeight > 0 && probe.dmBitsPerPel >= 32) {
                built.template_dm = probe;
                built.has_template = true;
            }
            real_modes.push_back(probe);
            if (++m > 4096) {
                break;
            }
            ZeroMemory(&probe, sizeof(probe));
            probe.dmSize = sizeof(DEVMODEW);
        }
        built.real_count = m;

        if (!built.has_template && !real_modes.empty()) {
            built.template_dm = real_modes.back();
            built.has_template = true;
        }

        if (!built.has_template) {
            ZeroMemory(&probe, sizeof(probe));
            probe.dmSize = sizeof(DEVMODEW);
            if (call_orig(lpszDeviceName, ENUM_CURRENT_SETTINGS, &probe)) {
                built.template_dm = probe;
                built.has_template = true;
            }
        }

        for (const auto& cm : CUSTOM_MODES) {
            const bool exists = std::any_of(real_modes.begin(), real_modes.end(), [&](const DEVMODEW& dm) {
                return dm.dmBitsPerPel >= 32 &&
                    dm.dmPelsWidth == cm.width &&
                    dm.dmPelsHeight == cm.height &&
                    std::abs(static_cast<int>(dm.dmDisplayFrequency) - static_cast<int>(cm.hz)) <= 1;
            });
            if (!exists) {
                built.extra_modes.push_back(cm);
            }
        }

        spdlog::info("[WineDisplayModes] EnumDisplaySettingsW: {} OS modes + {} custom modes cached", built.real_count, built.extra_modes.size());

        {
            std::lock_guard _{s_enum_cache_mutex};
            s_enum_cache.emplace(device_key, built);
        }
        cached = std::move(built);
    }

    if (!cached.has_template || iModeNum < cached.real_count) {
        return FALSE;
    }

    const size_t extra_idx = static_cast<size_t>(iModeNum - cached.real_count);
    if (extra_idx >= cached.extra_modes.size()) {
        return FALSE;
    }

    const auto& cm = cached.extra_modes[extra_idx];
    const WORD orig_size = lpDevMode->dmSize;
    const WORD orig_extra = lpDevMode->dmDriverExtra;
    const size_t copy_bytes = (std::min)(static_cast<size_t>(orig_size), sizeof(DEVMODEW));
    if (copy_bytes < offsetof(DEVMODEW, dmDisplayFrequency) + sizeof(lpDevMode->dmDisplayFrequency)) {
        return FALSE;
    }

    std::memcpy(lpDevMode, &cached.template_dm, copy_bytes);
    lpDevMode->dmSize = orig_size;
    lpDevMode->dmDriverExtra = orig_extra;
    lpDevMode->dmPelsWidth = cm.width;
    lpDevMode->dmPelsHeight = cm.height;
    lpDevMode->dmBitsPerPel = 32;
    lpDevMode->dmDisplayFrequency = cm.hz;
    lpDevMode->dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    return TRUE;
}

static BOOL WINAPI hooked_enum_display_settings_w(LPCWSTR lpszDeviceName, DWORD iModeNum, DEVMODEW* lpDevMode) {
    auto orig = s_enum_display_settings_w_hook->get_original<decltype(::EnumDisplaySettingsW)>();
    return handle_enum_display_settings_common(lpszDeviceName, iModeNum, lpDevMode, [&](LPCWSTR d, DWORD m, DEVMODEW* dm) {
        return orig(d, m, dm);
    });
}

static BOOL WINAPI hooked_enum_display_settings_ex_w(LPCWSTR lpszDeviceName, DWORD iModeNum, DEVMODEW* lpDevMode, DWORD dwFlags) {
    auto orig = s_enum_display_settings_ex_w_hook->get_original<decltype(::EnumDisplaySettingsExW)>();
    return handle_enum_display_settings_common(lpszDeviceName, iModeNum, lpDevMode, [&](LPCWSTR d, DWORD m, DEVMODEW* dm) {
        return orig(d, m, dm, dwFlags);
    });
}
} // namespace wine_display_modes

void D3D12Hook::install_wine_display_mode_hooks() {
    static std::once_flag s_once{};
    std::call_once(s_once, []() {
        if (!is_wine_on_macos()) {
            return;
        }

        spdlog::info("[WineDisplayModes] Installing DXGI & Win32 display mode injection hooks");

        if (const auto user32 = LoadLibraryA("user32.dll")) {
            if (const auto addr = GetProcAddress(user32, "EnumDisplaySettingsW")) {
                wine_display_modes::s_enum_display_settings_w_hook =
                    std::make_unique<FunctionHook>(reinterpret_cast<uintptr_t>(addr), reinterpret_cast<uintptr_t>(&wine_display_modes::hooked_enum_display_settings_w));
                if (wine_display_modes::s_enum_display_settings_w_hook->create()) {
                    spdlog::info("[WineDisplayModes] Hooked EnumDisplaySettingsW");
                } else {
                    spdlog::warn("[WineDisplayModes] Failed to hook EnumDisplaySettingsW");
                    wine_display_modes::s_enum_display_settings_w_hook.reset();
                }
            }

            if (const auto addr = GetProcAddress(user32, "EnumDisplaySettingsExW")) {
                wine_display_modes::s_enum_display_settings_ex_w_hook =
                    std::make_unique<FunctionHook>(reinterpret_cast<uintptr_t>(addr), reinterpret_cast<uintptr_t>(&wine_display_modes::hooked_enum_display_settings_ex_w));
                if (wine_display_modes::s_enum_display_settings_ex_w_hook->create()) {
                    spdlog::info("[WineDisplayModes] Hooked EnumDisplaySettingsExW");
                } else {
                    spdlog::warn("[WineDisplayModes] Failed to hook EnumDisplaySettingsExW");
                    wine_display_modes::s_enum_display_settings_ex_w_hook.reset();
                }
            }
        }

        const auto dxgi_module = LoadLibraryA("dxgi.dll");
        if (dxgi_module == nullptr) {
            spdlog::warn("[WineDisplayModes] Failed to load dxgi.dll");
            return;
        }

        const auto create_dxgi_factory = reinterpret_cast<decltype(CreateDXGIFactory)*>(GetProcAddress(dxgi_module, "CreateDXGIFactory"));
        if (create_dxgi_factory == nullptr) {
            spdlog::warn("[WineDisplayModes] CreateDXGIFactory export not found");
            return;
        }

        IDXGIFactory1* factory = nullptr;
        IDXGIAdapter1* adapter = nullptr;
        IDXGIOutput* output = nullptr;
        utility::ScopeGuard cleanup{[&]() {
            if (output != nullptr) {
                output->Release();
            }
            if (adapter != nullptr) {
                adapter->Release();
            }
            if (factory != nullptr) {
                factory->Release();
            }
        }};

        if (FAILED(create_dxgi_factory(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || factory == nullptr) {
            spdlog::warn("[WineDisplayModes] CreateDXGIFactory failed");
            return;
        }

        if (FAILED(factory->EnumAdapters1(0, &adapter)) || adapter == nullptr) {
            spdlog::warn("[WineDisplayModes] EnumAdapters1(0) failed");
            return;
        }

        if (FAILED(adapter->EnumOutputs(0, &output)) || output == nullptr) {
            spdlog::warn("[WineDisplayModes] EnumOutputs(0) failed");
            return;
        }

        void** output_vtable = nullptr;
        if (!safe_read_ptr(reinterpret_cast<uintptr_t>(output), output_vtable) || output_vtable == nullptr) {
            spdlog::warn("[WineDisplayModes] Failed to read IDXGIOutput vtable");
            return;
        }

        try {
            wine_display_modes::s_get_display_mode_list_hook =
                std::make_unique<PointerHook>(&output_vtable[8], reinterpret_cast<void*>(&wine_display_modes::hooked_get_display_mode_list));
            spdlog::info("[WineDisplayModes] Hooked IDXGIOutput::GetDisplayModeList (slot 8)");
        } catch (const std::exception& e) {
            spdlog::warn("[WineDisplayModes] Failed to hook IDXGIOutput::GetDisplayModeList: {}", e.what());
        }

        void* slot19 = nullptr;
        if (safe_read_ptr(reinterpret_cast<uintptr_t>(&output_vtable[19]), slot19) && is_likely_code_ptr(slot19)) {
            try {
                wine_display_modes::s_get_display_mode_list1_hook =
                    std::make_unique<PointerHook>(&output_vtable[19], reinterpret_cast<void*>(&wine_display_modes::hooked_get_display_mode_list1));
                spdlog::info("[WineDisplayModes] Hooked IDXGIOutput1::GetDisplayModeList1 (slot 19)");
            } catch (const std::exception& e) {
                spdlog::warn("[WineDisplayModes] Failed to hook IDXGIOutput1::GetDisplayModeList1: {}", e.what());
            }
        }
    });
}

static HMODULE module_for_address(const void* addr) {
    if (!is_likely_code_ptr(addr)) {
        return nullptr;
    }

    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(addr),
            &mod)) {
        return nullptr;
    }

    return mod;
}

static bool is_allowed_com_module(HMODULE mod, HMODULE probe_mod) {
    if (mod == nullptr) {
        return false;
    }

    if (mod == probe_mod) {
        return true;
    }

    static constexpr const char* ALLOWED_MODULES[] = {
        "d3d12.dll",
        "d3d12core.dll",
        "dxgi.dll",
        "d3d12shim.dll",
        "dxgishim.dll",
        "sl.interposer.dll",
        "sl.dlss_g.dll",
        "nvngx_dlssg.dll",
        "amd_fidelityfx_framegeneration_dx12.dll",
    };

    for (const auto* name : ALLOWED_MODULES) {
        const auto allowed = GetModuleHandleA(name);
        if (allowed != nullptr && mod == allowed) {
            return true;
        }
    }

    return false;
}

static bool is_within_native_code_range(const void* a, const void* b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }

    const auto addr_a = reinterpret_cast<uintptr_t>(a);
    const auto addr_b = reinterpret_cast<uintptr_t>(b);
    const auto diff = addr_a > addr_b ? (addr_a - addr_b) : (addr_b - addr_a);
    return diff <= 0x4000000;
}

// These helpers use __try/__except, so they must not contain C++ objects that need unwinding.
static HeldRefcountProbe hold_refcount_probe(IUnknown* object) {
    HeldRefcountProbe probe{};

    void** vtable = nullptr;
    if (object == nullptr || !safe_read_memory(object, &vtable, sizeof(vtable))) {
        return probe;
    }

    if (vtable == nullptr || (reinterpret_cast<uintptr_t>(vtable) & (sizeof(void*) - 1)) != 0) {
        return probe;
    }

    void* slots[3]{};
    if (!safe_read_memory(vtable, slots, sizeof(slots))) {
        return probe;
    }

    if (!is_likely_code_ptr(slots[1]) || !is_likely_code_ptr(slots[2])) {
        return probe;
    }

    probe.vtable = vtable;
    probe.vtable_addref = slots[1];
    probe.vtable_module = module_for_address(slots[1]);

    __try {
        probe.object = object;
        probe.held_refcount = object->AddRef();
        probe.valid = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Invalid COM pointer, ignore
    }

    return probe;
}

static void release_refcount_probe(HeldRefcountProbe& probe) {
    if (!probe.valid || probe.object == nullptr) {
        return;
    }

    __try {
        probe.object->Release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Invalid COM pointer, ignore
    }

    probe.valid = false;
    probe.object = nullptr;
    probe.vtable = nullptr;
    probe.vtable_addref = nullptr;
    probe.vtable_module = nullptr;
    probe.held_refcount = 0;
}

static bool has_valid_com_vtable(IUnknown* candidate, const HeldRefcountProbe& probe, bool require_same_vtable) {
    if (!probe.valid || probe.vtable == nullptr || candidate == nullptr) {
        return false;
    }

    if ((reinterpret_cast<uintptr_t>(candidate) & (sizeof(void*) - 1)) != 0) {
        return false;
    }

    void** vtable = nullptr;
    if (!safe_read_memory(candidate, &vtable, sizeof(vtable))) {
        return false;
    }

    if (vtable == nullptr || (reinterpret_cast<uintptr_t>(vtable) & (sizeof(void*) - 1)) != 0) {
        return false;
    }

    if (require_same_vtable && vtable != probe.vtable) {
        return false;
    }

    void* slots[3]{};
    if (!safe_read_memory(vtable, slots, sizeof(slots))) {
        return false;
    }

    if (!is_likely_code_ptr(slots[0]) || !is_likely_code_ptr(slots[1]) || !is_likely_code_ptr(slots[2])) {
        return false;
    }

    if (vtable == probe.vtable) {
        return true;
    }

    const auto mod0 = module_for_address(slots[0]);
    const auto mod1 = module_for_address(slots[1]);
    const auto mod2 = module_for_address(slots[2]);
    if (mod1 != nullptr && mod0 == mod1 && mod2 == mod1) {
        return is_allowed_com_module(mod1, probe.vtable_module);
    }

    if (probe.vtable_module != nullptr) {
        return false;
    }

    return is_within_native_code_range(slots[0], probe.vtable_addref) &&
        is_within_native_code_range(slots[1], probe.vtable_addref) &&
        is_within_native_code_range(slots[2], probe.vtable_addref);
}

static bool matches_refcount_probe(IUnknown* candidate, const HeldRefcountProbe& probe, bool require_same_vtable = false) {
    if (!has_valid_com_vtable(candidate, probe, require_same_vtable)) {
        return false;
    }

    bool match = false;

    __try {
        const auto r1 = candidate->AddRef();
        const auto r2 = probe.object->AddRef();
        probe.object->Release();
        const auto r3 = candidate->Release();
        match = (r1 == probe.held_refcount + 1) &&
                (r2 == probe.held_refcount + 2) &&
                (r3 == probe.held_refcount);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Invalid COM pointer, ignore
    }

    return match;
}

// D3DMetal stores its internal C++ D3DMCommandQueue* subobject inside DXGISwapChain (e.g. swap_chain + 0x18),
// which lives inside the same D3D12CommandQueue allocation at a small fixed offset from ID3D12CommandQueue*
// (e.g. command_queue + 0x58). Locate it via address proximity + readable C++ vtable with zero COM calls.
static uint32_t scan_for_d3dmetal_subobject_match(
    void* object,
    ID3D12CommandQueue* command_queue,
    const void* device,
    const void* factory,
    const void* swap_chain1,
    const void* swap_chain)
{
    if (object == nullptr || command_queue == nullptr) {
        return 0;
    }

    const auto abs_diff = [](uintptr_t a, uintptr_t b) -> uintptr_t {
        return a > b ? (a - b) : (b - a);
    };

    const auto cq_addr = reinterpret_cast<uintptr_t>(command_queue);
    const uintptr_t other_addrs[] = {
        reinterpret_cast<uintptr_t>(device),
        reinterpret_cast<uintptr_t>(factory),
        reinterpret_cast<uintptr_t>(swap_chain1),
        reinterpret_cast<uintptr_t>(swap_chain),
    };

    constexpr uintptr_t MAX_SUBOBJECT_DELTA = 0x2000;
    uint32_t best_offset = 0;
    uintptr_t best_diff = MAX_SUBOBJECT_DELTA + 1;

    for (uint32_t i = 0; i < COMMAND_QUEUE_SCAN_BYTES; i += sizeof(void*)) {
        uintptr_t raw = 0;
        if (!safe_read_ptr(reinterpret_cast<uintptr_t>(object) + i, raw)) {
            break;
        }

        if (raw < 0x10000 || (raw & (sizeof(void*) - 1)) != 0) {
            continue;
        }

        const auto diff = abs_diff(raw, cq_addr);
        if (diff == 0 || diff > MAX_SUBOBJECT_DELTA || diff >= best_diff) {
            continue;
        }

        bool closer_to_other = false;
        for (const auto other : other_addrs) {
            if (other != 0 && abs_diff(raw, other) <= diff) {
                closer_to_other = true;
                break;
            }
        }
        if (closer_to_other) {
            continue;
        }

        uintptr_t raw_vtable = 0;
        if (!safe_read_ptr(raw, raw_vtable) || raw_vtable < 0x10000 || (raw_vtable & (sizeof(void*) - 1)) != 0) {
            continue;
        }

        void* slot0 = nullptr;
        if (!safe_read_ptr(raw_vtable, slot0) || !is_likely_code_ptr(slot0)) {
            continue;
        }

        best_offset = i;
        best_diff = diff;
    }

    return best_offset;
}

static uint32_t scan_for_refcount_match(void* object, const HeldRefcountProbe& probe) {
    if (object == nullptr || !probe.valid) {
        return 0;
    }

    for (const bool require_same_vtable : {true, false}) {
        for (auto i = 0; i < COMMAND_QUEUE_SCAN_BYTES; i += sizeof(void*)) {
            IUnknown* data = nullptr;

            if (!safe_read_ptr((uintptr_t)object + i, data)) {
                break;
            }

            if (matches_refcount_probe(data, probe, require_same_vtable)) {
                return i;
            }
        }
    }

    return 0;
}

// Isolated on purpose: functions containing __try/__except cannot also contain
// C++ objects that need unwinding (e.g. std::vector, RAII guards), so this call
// is pulled out into its own small function with no such locals.
//
// This exists because calling through a temporarily-unpatched D3D12CreateDevice
// can crash outright under some non-Windows D3D12 translation layers (e.g.
// D3DMetal via CrossOver/Wine on macOS) instead of failing cleanly. Wrapping it
// turns that hard crash into a normal, loggable failure so the rest of the game
// can keep running even if this dummy-device step doesn't succeed.
static HRESULT __declspec(noinline) d3d12_hook_call_create_device_safe(decltype(D3D12CreateDevice)* fn, IUnknown* adapter, D3D_FEATURE_LEVEL feature_level, ID3D12Device** device_out) {
    HRESULT hr = E_FAIL;

    __try {
        hr = fn(adapter, feature_level, IID_PPV_ARGS(device_out));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        spdlog::error("Exception occurred while calling D3D12CreateDevice directly (code {:x})", (unsigned long)GetExceptionCode());
        hr = E_FAIL;
    }

    return hr;
}

bool D3D12Hook::hook() {
    spdlog::info("Hooking D3D12");

    g_d3d12_hook = this;
    g_inside_d3d12_hook = true;

    utility::ScopeGuard guard{[]() {
        g_inside_d3d12_hook = false;
    }};

    if (s_command_queue_offset != 0 && s_swapchain_vtable != nullptr && s_factory_vtable != nullptr) {
        spdlog::info("Reinitializing D3D12Hook via known pointers");

        try {
            hook_impl();
        } catch (const std::exception& e) {
            spdlog::error("Failed to initialize hooks: {}", e.what());
            m_hooked = false;
        }

        return m_hooked;
    }

    const auto wine = is_wine_on_macos();

    IDXGISwapChain1* swap_chain1{ nullptr };
    IDXGISwapChain3* swap_chain{ nullptr };
    ID3D12Device* device{ nullptr };
    IDXGIFactory4* factory{ nullptr };
    ID3D12CommandQueue* command_queue{ nullptr };
    HWND hwnd = 0;
    WNDCLASSEX wc{};

    utility::ScopeGuard dummy_cleanup{[&]() {
        if (swap_chain != nullptr) {
            swap_chain->Release();
        }
        if (swap_chain1 != nullptr) {
            swap_chain1->Release();
        }
        if (command_queue != nullptr) {
            command_queue->Release();
        }
        if (factory != nullptr) {
            factory->Release();
        }
        if (device != nullptr) {
            device->Release();
        }
        // Wine/macOS: never destroy the dummy HWND from a background thread; macdrv_DestroyWindow
        // acquires winemac locks in reverse order vs win32u client_surface_present (AB-BA deadlock).
        if (!wine) {
            if (hwnd != nullptr) {
                ::DestroyWindow(hwnd);
            }
            if (wc.lpszClassName != nullptr) {
                ::UnregisterClass(wc.lpszClassName, wc.hInstance);
            }
        }
    }};

    D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;
    DXGI_SWAP_CHAIN_DESC1 swap_chain_desc1;

    ZeroMemory(&swap_chain_desc1, sizeof(swap_chain_desc1));

    swap_chain_desc1.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    swap_chain_desc1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap_chain_desc1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    swap_chain_desc1.BufferCount = 2;
    swap_chain_desc1.SampleDesc.Count = 1;
    swap_chain_desc1.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    swap_chain_desc1.Width = 1;
    swap_chain_desc1.Height = 1;

    // Manually get D3D12CreateDevice export because the user may be running Windows 7
    const auto d3d12_module = LoadLibraryA("d3d12.dll");
    if (d3d12_module == nullptr) {
        spdlog::error("Failed to load d3d12.dll");
        return false;
    }

    auto d3d12_create_device = (decltype(D3D12CreateDevice)*)GetProcAddress(d3d12_module, "D3D12CreateDevice");
    if (d3d12_create_device == nullptr) {
        spdlog::error("Failed to get D3D12CreateDevice export");
        return false;
    }

    // Manually get CreateDXGIFactory export because the user may be running Windows 7
    // (loaded before the dummy device now, because the Wine path below needs it to find an adapter)
    const auto dxgi_module = LoadLibraryA("dxgi.dll");
    if (dxgi_module == nullptr) {
        spdlog::error("Failed to load dxgi.dll");
        return false;
    }

    auto create_dxgi_factory = (decltype(CreateDXGIFactory)*)GetProcAddress(dxgi_module, "CreateDXGIFactory");

    if (create_dxgi_factory == nullptr) {
        spdlog::error("Failed to get CreateDXGIFactory export");
        return false;
    }

    spdlog::info("Creating dummy device");

    if (wine) {
        // Wine/CrossOver/D3DMetal: skip the "is D3D12CreateDevice hooked?" check used in the else branch.
        // It compares the loaded d3d12.dll against the file on disk, which is not meaningful here
        // (this isn't Microsoft's d3d12.dll), and patching live D3DMetal code is risky.
        // Also, D3DMetal reportedly crashes when given a null adapter (see upstream PR #1589),
        // so hand it a real adapter from DXGI instead.
        spdlog::info("Wine on macOS detected, creating dummy device with an enumerated adapter (no unhook dance)");

        IDXGIFactory4* adapter_factory{ nullptr };
        if (FAILED(create_dxgi_factory(IID_PPV_ARGS(&adapter_factory)))) {
            spdlog::error("Wine: failed to create DXGI factory for adapter enumeration");
            return false;
        }

        IDXGIAdapter* adapter{ nullptr };
        const auto enum_hr = adapter_factory->EnumAdapters(0, &adapter);
        adapter_factory->Release();

        if (FAILED(enum_hr) || adapter == nullptr) {
            spdlog::error("Wine: no DXGI adapter found ({:x})", (uint32_t)enum_hr);
            return false;
        }

        spdlog::info("Wine: calling D3D12CreateDevice with adapter {:x}", (uintptr_t)adapter);

        const auto hr = d3d12_hook_call_create_device_safe(d3d12_create_device, adapter, feature_level, &device);
        adapter->Release();

        if (FAILED(hr)) {
            spdlog::error("Wine: failed to create D3D12 dummy device ({:x})", (uint32_t)hr);
            return false;
        }
    } else {
        // Get the original on-disk bytes of the D3D12CreateDevice export
        const auto original_bytes = utility::get_original_bytes(d3d12_create_device);

        // Temporarily unhook D3D12CreateDevice
        // it allows compatibility with ReShade and other overlays that hook it
        // this is just a dummy device anyways, we don't want the other overlays to be able to use it
        if (original_bytes) {
            spdlog::info("D3D12CreateDevice appears to be hooked, temporarily unhooking");

            std::vector<uint8_t> hooked_bytes(original_bytes->size());
            memcpy(hooked_bytes.data(), d3d12_create_device, original_bytes->size());

            ProtectionOverride protection_override{ d3d12_create_device, original_bytes->size(), PAGE_EXECUTE_READWRITE };
            memcpy(d3d12_create_device, original_bytes->data(), original_bytes->size());

            if (FAILED(d3d12_hook_call_create_device_safe(d3d12_create_device, nullptr, feature_level, &device))) {
                spdlog::error("Failed to create D3D12 Dummy device");
                memcpy(d3d12_create_device, hooked_bytes.data(), hooked_bytes.size());
                return false;
            }

            spdlog::info("Restoring hooked bytes for D3D12CreateDevice");
            memcpy(d3d12_create_device, hooked_bytes.data(), hooked_bytes.size());
        } else { // D3D12CreateDevice is not hooked
            if (FAILED(d3d12_hook_call_create_device_safe(d3d12_create_device, nullptr, feature_level, &device))) {
                spdlog::error("Failed to create D3D12 Dummy device");
                return false;
            }
        }
    }

    spdlog::info("Dummy device: {:x}", (uintptr_t)device);

    spdlog::info("Creating dummy DXGI factory");

    if (FAILED(create_dxgi_factory(IID_PPV_ARGS(&factory)))) {
        spdlog::error("Failed to create D3D12 Dummy DXGI Factory");
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queue_desc.Priority = 0;
    queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    queue_desc.NodeMask = 0;

    spdlog::info("Creating dummy command queue");

    if (FAILED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&command_queue)))) {
        spdlog::error("Failed to create D3D12 Dummy Command Queue");
        return false;
    }

    spdlog::info("Creating dummy swapchain");

    // used in CreateSwapChainForHwnd fallback

    auto init_dummy_window = [&]() {
        if (wine) {
            static HWND s_wine_dummy_hwnd = nullptr;
            if (s_wine_dummy_hwnd == nullptr || !::IsWindow(s_wine_dummy_hwnd)) {
                WNDCLASSEX wine_wc{};
                wine_wc.cbSize = sizeof(WNDCLASSEX);
                wine_wc.style = CS_HREDRAW | CS_VREDRAW;
                wine_wc.lpfnWndProc = DefWindowProc;
                wine_wc.hInstance = GetModuleHandle(NULL);
                wine_wc.lpszClassName = TEXT("REFRAMEWORK_DX12_DUMMY");

                ::RegisterClassEx(&wine_wc);
                s_wine_dummy_hwnd = ::CreateWindow(wine_wc.lpszClassName, TEXT("REF DX Dummy Window"), WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wine_wc.hInstance, NULL);
            }
            hwnd = s_wine_dummy_hwnd;
        } else {
            // fallback to CreateSwapChainForHwnd
            wc.cbSize = sizeof(WNDCLASSEX);
            wc.style = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc = DefWindowProc;
            wc.cbClsExtra = 0;
            wc.cbWndExtra = 0;
            wc.hInstance = GetModuleHandle(NULL);
            wc.hIcon = NULL;
            wc.hCursor = NULL;
            wc.hbrBackground = NULL;
            wc.lpszMenuName = NULL;
            wc.lpszClassName = TEXT("REFRAMEWORK_DX12_DUMMY");
            wc.hIconSm = NULL;

            ::RegisterClassEx(&wc);

            hwnd = ::CreateWindow(wc.lpszClassName, TEXT("REF DX Dummy Window"), WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);
        }

        swap_chain_desc1.BufferCount = 3;
        swap_chain_desc1.Width = 0;
        swap_chain_desc1.Height = 0;
        swap_chain_desc1.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        swap_chain_desc1.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        swap_chain_desc1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swap_chain_desc1.SampleDesc.Count = 1;
        swap_chain_desc1.SampleDesc.Quality = 0;
        swap_chain_desc1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        swap_chain_desc1.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
        swap_chain_desc1.Scaling = DXGI_SCALING_STRETCH;
        swap_chain_desc1.Stereo = FALSE;
    };

    std::vector<std::function<bool ()>> swapchain_attempts{
        // we call CreateSwapChainForComposition instead of CreateSwapChainForHwnd
        // because some overlays will have hooks on CreateSwapChainForHwnd
        // and all we're doing is creating a dummy swapchain
        // we don't want to screw up the overlay
        [&]() {
            return !FAILED(factory->CreateSwapChainForComposition(command_queue, &swap_chain_desc1, nullptr, &swap_chain1));
        },
        [&]() {
            init_dummy_window();

            return !FAILED(factory->CreateSwapChainForHwnd(command_queue, hwnd, &swap_chain_desc1, nullptr, nullptr, &swap_chain1));
        },
        [&]() {
            return !FAILED(factory->CreateSwapChainForHwnd(command_queue, GetDesktopWindow(), &swap_chain_desc1, nullptr, nullptr, &swap_chain1));
        },
    };

    bool any_succeed = false;

    for (auto i = 0; i < swapchain_attempts.size(); i++) {
        auto& attempt = swapchain_attempts[i];
        
        try {
            spdlog::info("Trying swapchain attempt {}", i);

            if (attempt()) {
                spdlog::info("Created dummy swapchain on attempt {}", i);
                any_succeed = true;
                break;
            }
        } catch (std::exception& e) {
            spdlog::error("Failed to create dummy swapchain on attempt {}: {}", i, e.what());
        } catch(...) {
            spdlog::error("Failed to create dummy swapchain on attempt {}: unknown exception", i);
        }

        spdlog::error("Attempt {} failed", i);
    }

    if (!any_succeed) {
        spdlog::error("Failed to create D3D12 Dummy Swap Chain");
        return false;
    }

    spdlog::info("Querying dummy swapchain");

    if (FAILED(swap_chain1->QueryInterface(IID_PPV_ARGS(&swap_chain)))) {
        spdlog::error("Failed to retrieve D3D12 DXGI SwapChain");
        return false;
    }

    try {
        const auto ti = utility::rtti::get_type_info(swap_chain1);
        const auto swapchain_classname = ti != nullptr && ti->name() != nullptr ? std::string_view{ti->name()} : "unknown";
        const auto raw_name = ti != nullptr && ti->raw_name() != nullptr ? std::string_view{ti->raw_name()} : "unknown";

        spdlog::info("Swapchain type info: {}", swapchain_classname);
        spdlog::info("Swapchain raw type info: {}", raw_name);
        
        if (swapchain_classname.contains("interposer::DXGISwapChain")) { // DLSS3
            spdlog::info("Found Streamline (DLSSFG) swapchain during dummy initialization: {:x}", (uintptr_t)swap_chain1);
            m_using_frame_generation_swapchain = true;
        } else if (swapchain_classname.contains("FrameInterpolationSwapChain")) { // FSR3
            spdlog::info("Found FSR3 swapchain during dummy initialization: {:x}", (uintptr_t)swap_chain1);
            m_using_frame_generation_swapchain = true;
        }
    } catch (const std::exception& e) {
        spdlog::error("Failed to get type info: {}", e.what());
    } catch (...) {
        spdlog::error("Failed to get type info: unknown exception");
    }


    spdlog::info("Finding command queue offset");

    s_command_queue_offset = 0;
    s_wine_cq_delta = 0;

    auto command_queue_refcount_probe = wine ? hold_refcount_probe(command_queue) : HeldRefcountProbe{};
    utility::ScopeGuard refcount_guard{[&]() {
        release_refcount_probe(command_queue_refcount_probe);
    }};

    if (wine) {
        spdlog::info(
            "Wine dummy pointers: swap_chain1=0x{:X}, swap_chain=0x{:X}, command_queue=0x{:X}",
            (uintptr_t)swap_chain1,
            (uintptr_t)swap_chain,
            (uintptr_t)command_queue);

        if (command_queue_refcount_probe.valid) {
            spdlog::info(
                "Wine command queue probe ready: vtable=0x{:X}, addref=0x{:X}, module=0x{:X}, held_refcount={}",
                (uintptr_t)command_queue_refcount_probe.vtable,
                (uintptr_t)command_queue_refcount_probe.vtable_addref,
                (uintptr_t)command_queue_refcount_probe.vtable_module,
                command_queue_refcount_probe.held_refcount);
        } else {
            spdlog::warn("Wine command queue probe failed to initialize");
        }
    }

    // Find the command queue offset in the swapchain
    for (auto i = 0; i < 512 * sizeof(void*); i += sizeof(void*)) {
        ID3D12CommandQueue* data = nullptr;

        // reached the end
        if (!safe_read_ptr((uintptr_t)swap_chain1 + i, data)) {
            break;
        }

        if (data == command_queue) {
            s_command_queue_offset = i;
            spdlog::info("Found command queue offset: {:x}", i);
            break;
        }
    }

    // Wine/D3DMetal: the swapchain often stores an internal D3DMCommandQueue* subobject at a fixed offset
    // inside the same allocation as command_queue (zero COM calls), or a wrapped COM queue (refcount scan).
    if (s_command_queue_offset == 0 && wine) {
        s_command_queue_offset = scan_for_d3dmetal_subobject_match(swap_chain1, command_queue, device, factory, swap_chain1, swap_chain);

        if (s_command_queue_offset != 0) {
            spdlog::info("Found command queue offset via Wine/D3DMetal subobject scan: 0x{:X}", s_command_queue_offset);
        } else {
            s_command_queue_offset = scan_for_refcount_match(swap_chain1, command_queue_refcount_probe);

            if (s_command_queue_offset != 0) {
                spdlog::info("Found command queue offset via Wine refcount scan: {:x}", s_command_queue_offset);
            }
        }
    }

    auto target_swapchain = swap_chain;

    // Scan throughout the swapchain for a valid pointer to scan through
    // this is usually only necessary for Proton
    if (s_command_queue_offset == 0) {
        for (const bool require_same_vtable : {true, false}) {
            if (!require_same_vtable && !wine) {
                break;
            }

            bool should_break = false;

            for (auto base = 0; base < 512 * sizeof(void*); base += sizeof(void*)) {
                uintptr_t scan_base = 0;

                // reached the end
                if (!safe_read_ptr((uintptr_t)swap_chain1 + base, scan_base)) {
                    break;
                }

                uintptr_t first_qword = 0;
                if (scan_base == 0 ||
                    (scan_base & (sizeof(void*) - 1)) != 0 ||
                    !safe_read_ptr(scan_base, first_qword)) {
                    continue;
                }

                if (wine && require_same_vtable) {
                    const auto nested_subobj_offset = scan_for_d3dmetal_subobject_match((void*)scan_base, command_queue, device, factory, swap_chain1, swap_chain);
                    if (nested_subobj_offset != 0) {
                        if (m_using_frame_generation_swapchain) {
                            target_swapchain = (IDXGISwapChain3*)scan_base;
                        } else {
                            m_using_proton_swapchain = true;
                        }

                        s_command_queue_offset = nested_subobj_offset;
                        s_proton_swapchain_offset = base;
                        should_break = true;

                        spdlog::info("Found nested command queue offset via Wine/D3DMetal subobject scan: 0x{:X} (base 0x{:X})", nested_subobj_offset, base);
                        break;
                    }
                }

                for (auto i = 0; i < 512 * sizeof(void*); i += sizeof(void*)) {
                    ID3D12CommandQueue* data = nullptr;

                    if (!safe_read_ptr(scan_base + i, data)) {
                        break;
                    }

                    const auto matched_by_refcount = wine && matches_refcount_probe(data, command_queue_refcount_probe, require_same_vtable);

                    if (data == command_queue || matched_by_refcount) {
                        // If we hook Streamline's Swapchain, the menu fails to render correctly/flickers
                        // So we switch out the swapchain with the internal one owned by Streamline
                        // Side note: Even though we are scanning for Proton here,
                        // this doubles as an offset scanner for the real swapchain inside Streamline (or FSR3)
                        if (m_using_frame_generation_swapchain) {
                            target_swapchain = (IDXGISwapChain3*)scan_base;
                        }

                        if (!m_using_frame_generation_swapchain) {
                            m_using_proton_swapchain = true;
                        }

                        s_command_queue_offset = i;
                        s_proton_swapchain_offset = base;
                        should_break = true;

                        spdlog::info("Proton potentially detected");
                        spdlog::info("Found command queue offset: {:x}", i);
                        break;
                    }
                }

                if (m_using_proton_swapchain || should_break) {
                    break;
                }
            }

            if (s_command_queue_offset != 0) {
                break;
            }
        }
    }

    // Wine/D3DMetal last resort: hardcoded offset reported in upstream PR #1589
    if (s_command_queue_offset == 0 && wine) {
        constexpr uint32_t WINE_D3DMETAL_CQ_OFFSET = 0x4C8;
        ID3D12CommandQueue* candidate = nullptr;

        if (safe_read_ptr((uintptr_t)swap_chain1 + WINE_D3DMETAL_CQ_OFFSET, candidate)) {
            if (has_valid_com_vtable(candidate, command_queue_refcount_probe, false)) {
                s_command_queue_offset = WINE_D3DMETAL_CQ_OFFSET;
                spdlog::warn("Wine: using hardcoded command queue offset 0x{:x} (D3DMetal fallback)", WINE_D3DMETAL_CQ_OFFSET);
            }
        }
    }

    if (s_command_queue_offset == 0) {
        spdlog::error("Failed to find command queue offset");
        if (wine) {
            static bool s_logged_swapchain_dump = false;
            if (!s_logged_swapchain_dump) {
                s_logged_swapchain_dump = true;
                for (uint32_t off = 0; off < 16 * sizeof(void*); off += sizeof(void*)) {
                    uintptr_t qword = 0;
                    if (safe_read_ptr(reinterpret_cast<uintptr_t>(swap_chain1) + off, qword)) {
                        spdlog::warn("Wine swap_chain1+0x{:02X} = 0x{:016X}", off, qword);
                    } else {
                        spdlog::warn("Wine swap_chain1+0x{:02X} = <unreadable>", off);
                        break;
                    }
                }
            }
        }
        return false;
    }

    // Wine/D3DMetal: remember how far the raw pointer stored in the swapchain is from our real queue pointer.
    // present() adds this difference back with plain arithmetic, so no COM calls are needed there.
    if (wine && s_command_queue_offset != 0) {
        const bool uses_nested_swapchain = m_using_proton_swapchain || (m_using_frame_generation_swapchain && s_proton_swapchain_offset != 0);
        uintptr_t scan_object = (uintptr_t)swap_chain1;
        if (uses_nested_swapchain) {
            uintptr_t nested = 0;
            if (safe_read_ptr((uintptr_t)swap_chain1 + s_proton_swapchain_offset, nested) && nested != 0) {
                scan_object = nested;
            }
        }

        uintptr_t raw = 0;
        if (safe_read_ptr(scan_object + s_command_queue_offset, raw)) {
            s_wine_cq_delta = (intptr_t)((uintptr_t)command_queue - raw);

            if (s_wine_cq_delta != 0) {
                spdlog::info("Wine command queue delta: 0x{:X} ({})", (uintptr_t)s_wine_cq_delta, s_wine_cq_delta);
            }
        }
    }

    //utility::ThreadSuspender suspender{};

    try {
        s_swapchain_vtable = *(void***)target_swapchain;
        s_factory_vtable = *(void***)factory;

        hook_impl();
    } catch (const std::exception& e) {
        spdlog::error("Failed to initialize hooks: {}", e.what());
        m_hooked = false;
    }

    //suspender.resume();

    return m_hooked;
}

void D3D12Hook::hook_impl() {
    spdlog::info("Initializing hooks");

    hook_streamline();

    m_present_hook.reset();
    m_swapchain_hook.reset();

    m_is_phase_1 = true;

    auto& present_fn = s_swapchain_vtable[8]; // Present
    m_present_hook = std::make_unique<PointerHook>(&present_fn, &D3D12Hook::present);
    s_original_present = m_present_hook->get_original<void*>();

    if (s_create_swapchain_hook == nullptr) {
        auto& create_swapchain_fn = s_factory_vtable[15]; // CreateSwapChainForHwnd
        s_create_swapchain_hook = std::make_unique<PointerHook>(&create_swapchain_fn, &D3D12Hook::create_swapchain);
    }

    m_hooked = true;
}

bool D3D12Hook::unhook() {
    if (!m_hooked) {
        return true;
    }

    std::unique_lock<std::recursive_mutex> lock{};
    if (g_framework != nullptr) {
        lock = std::unique_lock<std::recursive_mutex>{g_framework->get_hook_monitor_mutex()};
    }

    if (!m_hooked) {
        return true;
    }

    spdlog::info("Unhooking D3D12");

    m_present_hook.reset();
    m_swapchain_hook.reset();

    m_hooked = false;
    m_is_phase_1 = true;

    return true;
}

thread_local int32_t g_present_depth = 0;

HRESULT WINAPI D3D12Hook::present(IDXGISwapChain3* swap_chain, uint64_t sync_interval, uint64_t flags, void* r9) {
    while (g_framework == nullptr) {
        std::this_thread::yield();
    }

    HWND swapchain_wnd{nullptr};
    swap_chain->GetHwnd(&swapchain_wnd);

    // A Present for another window (an overlay's, an in-process VR runtime's preview window) reaches this hook in phase 1,
    // through the vtable all swap chains of the class share. It goes to the original without the lock, because its caller
    // may hold locks of its own that a reset holding the lock waits for (OpenXR::sync_mtx in VR::on_device_reset).
    const auto game_wnd = g_framework->get_window();

    if (game_wnd != nullptr && swapchain_wnd != game_wnd) {
        return ((decltype(D3D12Hook::present)*)s_original_present)(swap_chain, sync_interval, flags, r9);
    }

    std::scoped_lock _{g_framework->get_hook_monitor_mutex()};

    auto d3d12 = g_d3d12_hook;

    decltype(D3D12Hook::present)* present_fn{nullptr};

    if (d3d12->m_is_phase_1) {
        present_fn = d3d12->m_present_hook->get_original<decltype(D3D12Hook::present)*>();
    } else {
        present_fn = d3d12->m_swapchain_hook->get_method<decltype(D3D12Hook::present)*>(8);
    }

    if (d3d12->m_is_phase_1 && WindowFilter::get().is_filtered(swapchain_wnd)) {
        //present_fn = d3d12->m_present_hook->get_original<decltype(D3D12Hook::present)*>();
        return present_fn(swap_chain, sync_interval, flags, r9);
    }

    if (!d3d12->m_is_phase_1 && swap_chain != d3d12->m_swapchain_hook->get_instance()) {
        return present_fn(swap_chain, sync_interval, flags, r9);
    }

    if (d3d12->m_is_phase_1) {
        // Remove the present hook, we will just rely on the vtable hook below
        // because we don't want to cause any conflicts with other hooks
        // vtable hooks are the least intrusive
        // And doing a global pointer replacement seems to have
        // conflicts with Streamline's hooks, causing unexplainable crashes
        d3d12->m_present_hook.reset();

        // vtable hook the swapchain instead of global hooking
        // this seems safer for whatever reason
        // if we globally hook the vtable pointers, it causes all sorts of weird conflicts with other hooks
        // dont hook present though via this hook so other hooks dont get confused
        d3d12->m_swapchain_hook = std::make_unique<VtableHook>(swap_chain);
        //d3d12->m_swapchain_hook->hook_method(2, (uintptr_t)&D3D12Hook::release);
        d3d12->m_swapchain_hook->hook_method(8, (uintptr_t)&D3D12Hook::present);
        d3d12->m_swapchain_hook->hook_method(13, (uintptr_t)&D3D12Hook::resize_buffers);
        d3d12->m_swapchain_hook->hook_method(14, (uintptr_t)&D3D12Hook::resize_target);
        d3d12->m_is_phase_1 = false;

        present_fn = d3d12->m_swapchain_hook->get_method<decltype(D3D12Hook::present)*>(8);
    }

    d3d12->m_inside_present = true;
    d3d12->m_swap_chain = swap_chain;

    {
        Microsoft::WRL::ComPtr<ID3D12Device4> temp_device{};
        swap_chain->GetDevice(IID_PPV_ARGS(&temp_device));
        d3d12->m_device = temp_device.Get();
    }

    if (d3d12->m_using_proton_swapchain) {
        const auto real_swapchain = *(uintptr_t*)((uintptr_t)swap_chain + d3d12->s_proton_swapchain_offset);
        d3d12->m_command_queue = *(ID3D12CommandQueue**)(real_swapchain + d3d12->s_command_queue_offset);
    } else {
        d3d12->m_command_queue = *(ID3D12CommandQueue**)((uintptr_t)swap_chain + d3d12->s_command_queue_offset);
    }

    // Wine/D3DMetal: adjust the raw swapchain pointer by the delta computed in hook() (no COM calls)
    if (s_wine_cq_delta != 0) {
        d3d12->m_command_queue = (ID3D12CommandQueue*)((uintptr_t)d3d12->m_command_queue + s_wine_cq_delta);
    }

    if (is_wine_on_macos()) {
        static bool s_logged_wine_present = false;
        if (!s_logged_wine_present) {
            s_logged_wine_present = true;
            uintptr_t cq_vtable = 0;
            if (d3d12->m_command_queue != nullptr) {
                safe_read_ptr((uintptr_t)d3d12->m_command_queue, cq_vtable);
            }
            spdlog::info(
                "Wine present() active: swap_chain=0x{:X}, m_command_queue=0x{:X}, cq_vtable=0x{:X}, offset=0x{:X}, delta=0x{:X}",
                (uintptr_t)swap_chain,
                (uintptr_t)d3d12->m_command_queue,
                cq_vtable,
                d3d12->s_command_queue_offset,
                (uintptr_t)s_wine_cq_delta);
        }
    }

    if (d3d12->m_swapchain_0 == nullptr) {
        d3d12->m_swapchain_0 = swap_chain;
    } else if (d3d12->m_swapchain_1 == nullptr && swap_chain != d3d12->m_swapchain_0) {
        d3d12->m_swapchain_1 = swap_chain;
    }
    
    // Restore the original bytes
    // if an infinite loop occurs, this will prevent the game from crashing
    // while keeping our hook intact
    if (g_present_depth > 0) {
        auto original_bytes = utility::get_original_bytes(Address{present_fn});

        if (original_bytes) {
            ProtectionOverride protection_override{present_fn, original_bytes->size(), PAGE_EXECUTE_READWRITE};

            memcpy(present_fn, original_bytes->data(), original_bytes->size());

            spdlog::info("Present fixed");
        }

        if ((uintptr_t)present_fn != (uintptr_t)D3D12Hook::present && g_present_depth == 1) {
            spdlog::info("Attempting to call real present function");

            ++g_present_depth;
            const auto result = present_fn(swap_chain, sync_interval, flags, r9);
            --g_present_depth;

            if (result != S_OK) {
                spdlog::error("Present failed: {:x}", result);
            }

            return result;
        }

        spdlog::info("Just returning S_OK");
        return S_OK;
    }

    if (d3d12->m_on_present) {
        d3d12->m_on_present(*d3d12);
    }

    ++g_present_depth;

    auto result = S_OK;
    
    if (!d3d12->m_ignore_next_present) {
        result = present_fn(swap_chain, sync_interval, flags, r9);

        if (result != S_OK) {
            spdlog::error("Present failed: {:x}", result);
        }
    } else {
        d3d12->m_ignore_next_present = false;
    }

    --g_present_depth;

    if (d3d12->m_on_post_present) {
        d3d12->m_on_post_present(*d3d12);
    }

    d3d12->m_inside_present = false;
    
    return result;
}

thread_local int32_t g_resize_buffers_depth = 0;

HRESULT WINAPI D3D12Hook::resize_buffers(IDXGISwapChain3* swap_chain, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swap_chain_flags) {
    while (g_framework == nullptr) {
        std::this_thread::yield();
    }

    std::scoped_lock _{g_framework->get_hook_monitor_mutex()};

    spdlog::info("D3D12 resize buffers called");
    spdlog::info(" Parameters: buffer_count {} width {} height {} new_format {} swap_chain_flags {}", buffer_count, width, height, new_format, swap_chain_flags);

    // Walk the callstack and print out module names
    try {
        std::string callstack_str{};
        for (const auto& entry : std::stacktrace::current()) {
            //spdlog::info(" {}", entry.description());
            callstack_str += entry.description() + "\n";
        }

        spdlog::info("callstack: \n{}", callstack_str); // because this can be running on a different thread and get garbled in the middle of the log
    } catch (const std::exception& e) {
        spdlog::error("Failed to print callstack: {}", e.what());
    } catch(...) {
        spdlog::error("Failed to print callstack: unknown exception");
    }

    auto d3d12 = g_d3d12_hook;
    //auto& hook = d3d12->m_resize_buffers_hook;
    //auto resize_buffers_fn = hook->get_original<decltype(D3D12Hook::resize_buffers)*>();

    HWND swapchain_wnd{nullptr};
    swap_chain->GetHwnd(&swapchain_wnd);

    /*if (WindowFilter::get().is_filtered(swapchain_wnd)) {
        return resize_buffers_fn(swap_chain, buffer_count, width, height, new_format, swap_chain_flags);
    }*/

    auto resize_buffers_fn = d3d12->m_swapchain_hook->get_method<decltype(D3D12Hook::resize_buffers)*>(13);

    d3d12->m_display_width = width;
    d3d12->m_display_height = height;

    if (g_resize_buffers_depth > 0) {
        auto original_bytes = utility::get_original_bytes(Address{resize_buffers_fn});

        if (original_bytes) {
            ProtectionOverride protection_override{resize_buffers_fn, original_bytes->size(), PAGE_EXECUTE_READWRITE};

            memcpy(resize_buffers_fn, original_bytes->data(), original_bytes->size());

            spdlog::info("Resize buffers fixed");
        }

        if ((uintptr_t)resize_buffers_fn != (uintptr_t)&D3D12Hook::resize_buffers && g_resize_buffers_depth == 1) {
            spdlog::info("Attempting to call the real resize buffers function");

            ++g_resize_buffers_depth;
            const auto result = resize_buffers_fn(swap_chain, buffer_count, width, height, new_format, swap_chain_flags);
            --g_resize_buffers_depth;

            if (result != S_OK) {
                spdlog::error("Resize buffers failed: {:x}", result);
            }

            return result;
        } else {
            spdlog::info("Just returning S_OK");
            return S_OK;
        }
    }

    if (d3d12->m_on_resize_buffers) {
        d3d12->m_on_resize_buffers(*d3d12);
    }

    ++g_resize_buffers_depth;

    const auto result = resize_buffers_fn(swap_chain, buffer_count, width, height, new_format, swap_chain_flags);
    
    if (result != S_OK) {
        spdlog::error("Resize buffers failed: {:x}", result);
    }

    --g_resize_buffers_depth;

    return result;
}

thread_local int32_t g_resize_target_depth = 0;

HRESULT WINAPI D3D12Hook::resize_target(IDXGISwapChain3* swap_chain, const DXGI_MODE_DESC* new_target_parameters) {
    while (g_framework == nullptr) {
        std::this_thread::yield();
    }

    std::scoped_lock _{g_framework->get_hook_monitor_mutex()};

    spdlog::info("D3D12 resize target called");
    spdlog::info(" Parameters: new_target_parameters {:x}", (uintptr_t)new_target_parameters);

    // Walk the callstack and print out module names
    try {
        std::string callstack_str{};
        for (const auto& entry : std::stacktrace::current()) {
            //spdlog::info(" {}", entry.description());
            callstack_str += entry.description() + "\n";
        }

        spdlog::info("callstack: \n{}", callstack_str); // because this can be running on a different thread and get garbled in the middle of the log
    } catch (const std::exception& e) {
        spdlog::error("Failed to print callstack: {}", e.what());
    } catch(...) {
        spdlog::error("Failed to print callstack: unknown exception");
    }

    auto d3d12 = g_d3d12_hook;
    //auto resize_target_fn = d3d12->m_resize_target_hook->get_original<decltype(D3D12Hook::resize_target)*>();

    HWND swapchain_wnd{nullptr};
    swap_chain->GetHwnd(&swapchain_wnd);

    /*if (WindowFilter::get().is_filtered(swapchain_wnd)) {
        return resize_target_fn(swap_chain, new_target_parameters);
    }*/

    auto resize_target_fn = d3d12->m_swapchain_hook->get_method<decltype(D3D12Hook::resize_target)*>(14);

    d3d12->m_render_width = new_target_parameters->Width;
    d3d12->m_render_height = new_target_parameters->Height;

    // Restore the original code to the resize_buffers function.
    if (g_resize_target_depth > 0) {
        auto original_bytes = utility::get_original_bytes(Address{resize_target_fn});

        if (original_bytes) {
            ProtectionOverride protection_override{resize_target_fn, original_bytes->size(), PAGE_EXECUTE_READWRITE};

            memcpy(resize_target_fn, original_bytes->data(), original_bytes->size());

            spdlog::info("Resize target fixed");
        }

        if ((uintptr_t)resize_target_fn != (uintptr_t)&D3D12Hook::resize_target && g_resize_target_depth == 1) {
            spdlog::info("Attempting to call the real resize target function");

            ++g_resize_target_depth;
            const auto result = resize_target_fn(swap_chain, new_target_parameters);
            --g_resize_target_depth;

            if (result != S_OK) {
                spdlog::error("Resize target failed: {:x}", result);
            }

            return result;
        } else {
            spdlog::info("Just returning S_OK");
            return S_OK;
        }
    }

    if (d3d12->m_on_resize_target) {
        d3d12->m_on_resize_target(*d3d12);
    }

    ++g_resize_target_depth;

    const auto result = resize_target_fn(swap_chain, new_target_parameters);
    
    if (result != S_OK) {
        spdlog::error("Resize target failed: {:x}", result);
    }

    --g_resize_target_depth;

    return result;
}

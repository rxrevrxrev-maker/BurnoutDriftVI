#include "config.hpp"
#include "game_hooks.hpp"
#include "overlay.hpp"

#include <Windows.h>

#include <atomic>

namespace {

std::atomic<bool> g_running{false};
HMODULE g_self_module = nullptr;

DWORD WINAPI init_worker(LPVOID /*param*/) {
    // Pin module so no host can prematurely FreeLibrary() while the hook/overlay threads run.
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&init_worker), &pinned);

    burnout::hooks::init_paths(g_self_module);
    burnout::hooks::log_line("BurnoutDriftVI v1.0.0 loaded - waiting for GTA VI 1.0.2.1 image...");

    // Load saved config (if present), otherwise write default Burnout Paradise preset.
    burnout::DriftConfig cfg = burnout::make_preset(burnout::PresetId::BurnoutParadise);
    if (burnout::load_config_file(burnout::hooks::config_path(), cfg)) {
        burnout::set_active_config(cfg);
        burnout::hooks::log_line("Loaded config from %s", burnout::hooks::config_path().c_str());
    } else {
        burnout::set_active_config(cfg);
        burnout::save_config_file(burnout::hooks::config_path(), cfg);
    }

    // Start overlay thread after paths & config are loaded.
    HANDLE ov = CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
        burnout::overlay::run_loop();
        return 0;
    }, nullptr, 0, nullptr);
    if (ov) CloseHandle(ov);

    // Retry until VODKA maps game_scarlett_master.exe into memory.
    bool saw_image = false;
    while (g_running.load(std::memory_order_acquire) && !burnout::hooks::is_initialized()) {
        if (!saw_image) {
            if (burnout::hooks::try_initialize()) {
                break;
            }
            if (burnout::telemetry().image_found.load(std::memory_order_relaxed)) {
                saw_image = true;
                Sleep(1500);
            } else {
                Sleep(500);
            }
        } else {
            Sleep(1500);
            if (burnout::hooks::try_initialize()) break;
            if (burnout::telemetry().patterns_total.load(std::memory_order_relaxed) > 0 &&
                burnout::telemetry().patterns_found.load(std::memory_order_relaxed) <
                burnout::telemetry().patterns_total.load(std::memory_order_relaxed)) {
                break;
            }
        }
    }
    return 0;
}

void start_mod(HMODULE hmodule) {
    if (g_running.exchange(true)) return;
    g_self_module = hmodule;
    HANDLE th = CreateThread(nullptr, 0, init_worker, nullptr, 0, nullptr);
    if (th) CloseHandle(th);
}

void stop_mod(bool process_terminating) {
    if (!g_running.exchange(false)) return;
    burnout::overlay::request_stop();
    if (!process_terminating) {
        burnout::hooks::shutdown();
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hModule);
            start_mod(hModule);
            break;
        case DLL_PROCESS_DETACH:
            stop_mod(lpReserved != nullptr);
            break;
    }
    return TRUE;
}

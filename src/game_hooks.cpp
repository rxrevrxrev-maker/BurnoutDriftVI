#include "game_hooks.hpp"

#include "config.hpp"
#include "drift_physics.hpp"
#include "memory.hpp"

#include <Windows.h>
#include <ShlObj.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>

namespace burnout::hooks {

namespace {

// Verified GTA VI Xbox Series 1.0.2.1 input key hashes (joaat)
constexpr uint32_t kInputSteering  = 0x74D5E091u;
constexpr uint32_t kInputThrottle  = 0xEA0151DCu;
constexpr uint32_t kInputBrake     = 0x0E83633Cu;
constexpr uint32_t kInputHandbrake = 0x281E61A5u;

// Verified CVehicle / CVehicleECS offsets (1.0.2.1)
constexpr uintptr_t kVehRightOffset     = 0x40;
constexpr uintptr_t kVehForwardOffset   = 0x50;
constexpr uintptr_t kVehUpOffset        = 0x60;
constexpr uintptr_t kVehEntityType      = 0x30; // == 2 for CVehicle
constexpr uintptr_t kVehEcsHandle       = 0x9C;
constexpr uintptr_t kVehTypeOffset      = 0xFA; // VehicleType enum (0=CAR, 2=QUAD, 7=BIKE)
constexpr uintptr_t kWheelsCountOffset  = 0x94; // CVehicleECS_C32 numWheels (i32)
constexpr uintptr_t kG3fSeatMgrOffset   = 0x40; // GlobalECS_G3F CSeatManager
constexpr uintptr_t kC0cFlagsOffset     = 0xFC; // bit 5 (0x20) = ReduceGrip

struct alignas(16) Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct InputResult {
    float value = 0.0f;
    uint32_t invalid = 1;
};

using ProcessWheelsFn   = void(__fastcall*)(void* veh, void* wheelsC32, void* stepCtx, uint8_t flag, float dt);
using GetGroundedFn     = int(__fastcall*)(void* wheelsC32, int flags);
using GetComponentFn    = void*(__fastcall*)(uint32_t ecsHandle);
using GetSeatOccupantFn = void*(__fastcall*)(void* seatMgr, int internalSeatIdx);
using GetInputFn        = void(__fastcall*)(void* c0c, InputResult* out, uint64_t keyShifted);
using GetVecFn          = void(__fastcall*)(void* physComp, Vec4* out);
using SetVecFn          = void(__fastcall*)(void* physComp, const Vec4* val);

// Resolved addresses / function pointers
uintptr_t         g_local_player_ptr_addr = 0;
uintptr_t         g_timestep_addr         = 0;
GetGroundedFn     g_get_grounded          = nullptr;
GetComponentFn    g_get_g3f               = nullptr;
GetComponentFn    g_get_phys              = nullptr;
GetComponentFn    g_get_c0c               = nullptr;
GetSeatOccupantFn g_get_seat_occupant     = nullptr;
GetInputFn        g_get_input             = nullptr;
GetVecFn          g_get_linvel            = nullptr;
SetVecFn          g_set_linvel            = nullptr;
GetVecFn          g_get_angvel_local      = nullptr;
SetVecFn          g_set_angvel_world      = nullptr;

mem::InlineHook12 g_hook_process_wheels;
ProcessWheelsFn   g_orig_process_wheels   = nullptr;

std::atomic<bool> g_initialized{false};
std::atomic<bool> g_shutting_down{false};
std::mutex        g_log_mutex;
std::string       g_config_path;
std::string       g_log_path;

// Physics state (protected by spin/mutex for safety if game runs vehicle steps on worker threads)
std::mutex    g_solver_mutex;
DriftSolver   g_solver;
uintptr_t     g_grip_veh_ptr = 0;
bool          g_grip_orig_bit = false;
bool          g_grip_we_set_bit = false;
LARGE_INTEGER g_qpc_freq{};
LARGE_INTEGER g_last_qpc{};
bool          g_has_qpc = false;

std::string dirname_of(const std::string& path) {
    const size_t pos = path.find_last_of("\\/");
    return (pos == std::string::npos) ? std::string{} : path.substr(0, pos);
}

bool dir_is_writable(const std::string& dir) {
    if (dir.empty()) return false;
    const std::string probe = dir + "\\.burnout_drift_write_test";
    HANDLE h = CreateFileA(probe.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

float read_control(void* c0c, uint32_t key) noexcept {
    if (!c0c || !g_get_input) return 0.0f;
    InputResult res{};
    __try {
        g_get_input(c0c, &res, static_cast<uint64_t>(key) << 32);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0.0f;
    }
    if (res.invalid != 0 || !std::isfinite(res.value)) return 0.0f;
    return res.value;
}

void set_reduce_grip_bit(uintptr_t veh, void* c0c, bool want_on) noexcept {
    if (!c0c) return;
    const uintptr_t flags_addr = reinterpret_cast<uintptr_t>(c0c) + kC0cFlagsOffset;
    uint32_t flags = 0;
    if (!mem::read_val(flags_addr, flags)) return;

    const bool current_bit = (flags & 0x20u) != 0u;
    if (veh != g_grip_veh_ptr) {
        // Switched cars: record the new car's baseline without touching the old pointer.
        g_grip_veh_ptr = veh;
        g_grip_orig_bit = current_bit;
        g_grip_we_set_bit = false;
    }

    if (want_on) {
        if (!g_grip_we_set_bit) {
            g_grip_orig_bit = current_bit;
            g_grip_we_set_bit = true;
        }
        if (!current_bit) {
            mem::write_val<uint32_t>(flags_addr, flags | 0x20u);
        }
    } else if (g_grip_we_set_bit) {
        const uint32_t restored = g_grip_orig_bit ? (flags | 0x20u) : (flags & ~0x20u);
        if (restored != flags) {
            mem::write_val<uint32_t>(flags_addr, restored);
        }
        g_grip_we_set_bit = false;
    }
}

bool seh_read_driver_and_state(uint32_t ecs_handle, void* wheels_ptr, int& total_wheels, int& grounded_wheels,
                               void*& out_driver, void*& out_c0c, void*& out_phys,
                               Vec4& out_lin_vel, Vec4& out_ang_vel_local) noexcept {
    __try {
        void* g3f = g_get_g3f(ecs_handle);
        if (!g3f) return false;
        out_driver = g_get_seat_occupant(reinterpret_cast<uint8_t*>(g3f) + kG3fSeatMgrOffset, 0);
        if (!out_driver) return true;
        if (wheels_ptr && mem::is_readable(reinterpret_cast<uintptr_t>(wheels_ptr), 0xA0)) {
            mem::read_val(reinterpret_cast<uintptr_t>(wheels_ptr) + kWheelsCountOffset, total_wheels);
            grounded_wheels = g_get_grounded(wheels_ptr, 0);
        }
        out_c0c = g_get_c0c(ecs_handle);
        out_phys = g_get_phys(ecs_handle);
        if (!out_phys) return false;
        g_get_linvel(out_phys, &out_lin_vel);
        g_get_angvel_local(out_phys, &out_ang_vel_local);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void seh_set_linvel(void* phys, const Vec4& nv) noexcept {
    __try {
        g_set_linvel(phys, &nv);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void seh_set_angvel(void* phys, const Vec4& nw) noexcept {
    __try {
        g_set_angvel_world(phys, &nw);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void seh_read_driver_only(uint32_t ecs_handle, void*& out_driver) noexcept {
    __try {
        void* g3f = g_get_g3f(ecs_handle);
        if (g3f) {
            out_driver = g_get_seat_occupant(reinterpret_cast<uint8_t*>(g3f) + kG3fSeatMgrOffset, 0);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_driver = nullptr;
    }
}

void apply_drift_for_player_vehicle(void* veh_ptr, void* wheels_ptr, float dt_arg) noexcept {
    const uintptr_t veh = reinterpret_cast<uintptr_t>(veh_ptr);
    if (!mem::is_readable(veh, 0x100)) return;

    uint8_t entity_type = 0;
    uint32_t ecs_handle = 0;
    uint8_t veh_type = 0xFF;
    if (!mem::read_val(veh + kVehEntityType, entity_type) || entity_type != 2) return;
    if (!mem::read_val(veh + kVehEcsHandle, ecs_handle) || ecs_handle == 0) return;
    if (!mem::read_val(veh + kVehTypeOffset, veh_type)) return;

    uintptr_t local_player = 0;
    if (!mem::read_val(g_local_player_ptr_addr, local_player) || !mem::is_canonical_ptr(local_player)) {
        telemetry().in_vehicle.store(false, std::memory_order_relaxed);
        return;
    }

    // Fast driver check (skips traffic cars cleanly without touching physics/wheels/inputs).
    void* driver = nullptr;
    seh_read_driver_only(ecs_handle, driver);
    if (reinterpret_cast<uintptr_t>(driver) != local_player) {
        return; // Traffic / AI / parked / passenger vehicle — leave completely untouched.
    }

    const DriftConfig cfg = get_active_config();
    auto& tel = telemetry();
    tel.in_vehicle.store(true, std::memory_order_relaxed);
    tel.vehicle_type.store(static_cast<int>(veh_type), std::memory_order_relaxed);
    tel.vehicle_supported.store(is_vehicle_type_supported(veh_type, cfg.include_motorcycles), std::memory_order_relaxed);

    // Determine reliable delta-time (prefer engine dtArg, then g_timeStep, then QPC).
    float dt = dt_arg;
    if (!std::isfinite(dt) || dt < 0.0005f || dt > 0.1f) {
        float engine_dt = 0.0f;
        if (g_timestep_addr && mem::read_val(g_timestep_addr, engine_dt) &&
            std::isfinite(engine_dt) && engine_dt >= 0.0005f && engine_dt <= 0.1f) {
            dt = engine_dt;
        } else {
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            if (g_has_qpc && g_qpc_freq.QuadPart > 0) {
                dt = static_cast<float>(now.QuadPart - g_last_qpc.QuadPart) / static_cast<float>(g_qpc_freq.QuadPart);
            } else {
                dt = 1.0f / 60.0f;
            }
            g_last_qpc = now;
            g_has_qpc = true;
        }
    }

    // Read transform basis from CVehicle (+0x40 right, +0x50 forward, +0x60 up).
    Vec4 right4{}, fwd4{}, up4{};
    if (!mem::read_val(veh + kVehRightOffset, right4) ||
        !mem::read_val(veh + kVehForwardOffset, fwd4) ||
        !mem::read_val(veh + kVehUpOffset, up4)) {
        return;
    }

    int total_wheels = 4;
    int grounded_wheels = 0;
    void* c0c = nullptr;
    void* phys = nullptr;
    Vec4 lin_vel4{};
    Vec4 ang_vel_local4{};
    if (!seh_read_driver_and_state(ecs_handle, wheels_ptr, total_wheels, grounded_wheels,
                                   driver, c0c, phys, lin_vel4, ang_vel_local4) || !phys) {
        return;
    }

    const float steer_raw = read_control(c0c, kInputSteering);
    const float throttle_raw = read_control(c0c, kInputThrottle);
    float brake_raw = read_control(c0c, kInputBrake);
    const float handbrake_raw = read_control(c0c, kInputHandbrake);

    // Note: on some controllers, the brake trigger maps to negative throttle in RAGE.
    float throttle = std::clamp(throttle_raw, 0.0f, 1.0f);
    if (throttle_raw < -0.05f && brake_raw < 0.05f) {
        brake_raw = std::clamp(-throttle_raw, 0.0f, 1.0f);
    }
    const float brake = std::clamp(brake_raw, 0.0f, 1.0f);
    const float handbrake = std::clamp(handbrake_raw, 0.0f, 1.0f);

    DriftInput in{};
    in.vehicle_id = veh;
    in.vehicle_type = static_cast<int>(veh_type);
    in.grounded_wheels = grounded_wheels;
    in.total_wheels = total_wheels;
    in.dt = dt;
    in.right = {right4.x, right4.y, right4.z};
    in.forward = {fwd4.x, fwd4.y, fwd4.z};
    in.up = {up4.x, up4.y, up4.z};
    in.lin_vel = {lin_vel4.x, lin_vel4.y, lin_vel4.z};
    in.ang_vel_local = {ang_vel_local4.x, ang_vel_local4.y, ang_vel_local4.z};
    in.steer_raw = steer_raw;
    in.throttle = throttle;
    in.brake = brake;
    in.handbrake = handbrake;

    DriftOutput out{};
    {
        std::lock_guard<std::mutex> lock(g_solver_mutex);
        out = g_solver.step(in, cfg);
        set_reduce_grip_bit(veh, c0c, out.want_reduce_grip);
    }

    if (out.write_lin_vel) {
        seh_set_linvel(phys, {out.new_lin_vel.x, out.new_lin_vel.y, out.new_lin_vel.z, 0.0f});
    }

    if (out.write_ang_vel) {
        seh_set_angvel(phys, {out.new_ang_vel_world.x, out.new_ang_vel_world.y, out.new_ang_vel_world.z, 0.0f});
    }

    // Publish lock-free telemetry snapshot for the Right Shift menu & drift HUD pill.
    tel.grounded_wheels.store(grounded_wheels, std::memory_order_relaxed);
    tel.total_wheels.store(total_wheels, std::memory_order_relaxed);
    tel.drift_state.store(static_cast<int>(out.phase), std::memory_order_relaxed);
    tel.drift_dir.store(out.drift_dir, std::memory_order_relaxed);
    tel.detected_steer_sign.store(out.detected_steer_sign, std::memory_order_relaxed);
    tel.speed_kmh.store(out.speed_kmh, std::memory_order_relaxed);
    tel.slip_angle_deg.store(out.slip_angle_deg, std::memory_order_relaxed);
    tel.target_angle_deg.store(out.target_angle_deg, std::memory_order_relaxed);
    tel.yaw_rate_dps.store(out.yaw_rate_dps, std::memory_order_relaxed);
    tel.steer_input.store(steer_raw, std::memory_order_relaxed);
    tel.throttle_input.store(throttle, std::memory_order_relaxed);
    tel.brake_input.store(brake, std::memory_order_relaxed);
    tel.handbrake_input.store(handbrake, std::memory_order_relaxed);
    tel.drift_charge_sec.store(out.drift_charge_sec, std::memory_order_relaxed);
    tel.boost_remaining_sec.store(out.boost_remaining_sec, std::memory_order_relaxed);
    tel.blend.store(out.blend, std::memory_order_relaxed);
    tel.ticks_processed.fetch_add(1, std::memory_order_relaxed);
}

void __fastcall hook_process_wheels(void* veh, void* wheelsC32, void* stepCtx, uint8_t flag, float dt) {
    g_orig_process_wheels(veh, wheelsC32, stepCtx, flag, dt);
    if (g_shutting_down.load(std::memory_order_relaxed)) return;

    static thread_local bool s_in_hook = false;
    if (s_in_hook) return;
    s_in_hook = true;
    apply_drift_for_player_vehicle(veh, wheelsC32, dt);
    s_in_hook = false;
}

} // namespace

void init_paths(void* module_handle) {
    char buf[MAX_PATH]{};
    DWORD len = GetModuleFileNameA(static_cast<HMODULE>(module_handle), buf, MAX_PATH);
    std::string dir;
    if (len > 0 && len < MAX_PATH) {
        dir = dirname_of(std::string(buf, len));
    }

    if (!dir_is_writable(dir)) {
        char local_app[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, local_app))) {
            dir = std::string(local_app) + "\\BurnoutDriftVI";
            CreateDirectoryA(dir.c_str(), nullptr);
        }
    }

    g_config_path = dir + "\\BurnoutDriftVI.ini";
    g_log_path = dir + "\\BurnoutDriftVI.log";
}

const std::string& config_path() noexcept {
    return g_config_path;
}

const std::string& log_path() noexcept {
    return g_log_path;
}

void log_line(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_path.empty()) return;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char msg[1024]{};
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    std::ofstream out(g_log_path, std::ios::app);
    if (out) {
        char prefix[64]{};
        std::snprintf(prefix, sizeof(prefix), "[%02u:%02u:%02u.%03u] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        out << prefix << msg << "\n";
    }
}

bool try_initialize() {
    if (g_initialized.load(std::memory_order_acquire)) return true;

    QueryPerformanceFrequency(&g_qpc_freq);

    mem::ImageInfo img{};
    if (!mem::find_scarlett_image(img)) {
        telemetry().image_found.store(false, std::memory_order_relaxed);
        return false;
    }
    telemetry().image_found.store(true, std::memory_order_relaxed);
    log_line("Found GTA VI 1.0.2.1 image at 0x%llX (.text=0x%llX size=0x%zX ts=0x%08X)",
             static_cast<unsigned long long>(img.base),
             static_cast<unsigned long long>(img.text_base),
             img.text_size, img.timestamp);

    struct PatReq {
        const char* name;
        const char* pattern;
        bool unique;
        uintptr_t result;
    };

    PatReq reqs[] = {
        {"process_wheels",    "41 57 41 56 41 55 41 54 56 57 55 53 B8 28 42 00 00 E8 ? ? ? ? 48 29 C4 C5 78 29 BC 24 10 42 00 00 C5 78 29 B4 24 00 42 00 00", true, 0},
        {"get_grounded",      "41 57 41 56 41 55 41 54 56 57 55 53 48 83 EC 28 4C 63 B1 94 00 00 00 4D 85 F6 0F 8E ? ? ? ? 89 D3 48 89 CE 40 B5 01 45 31 FF 31 FF 45 31 E4", true, 0},
        {"get_g3f",           "B8 11 05 00 00 48 8D 15 ? ? ? ? C4 E2 78 F7 C1 4C 69 C0 38 02 00 00 41 8B 44 10 14 85 C0 74 41 4C 01 C2 44 0F B6 42 77 41 81 F8 FF 00 00 00 74 30", false, 0},
        {"get_phys",          "B8 11 05 00 00 48 8D 15 ? ? ? ? C4 E2 78 F7 C1 4C 69 C0 38 02 00 00 41 8B 44 10 14 85 C0 74 41 4C 01 C2 44 0F B6 42 66 41 81 F8 FF 00 00 00 74 30", true, 0},
        {"get_c0c",           "89 C8 25 00 00 3E 00 3D 00 00 04 00 75 3A 81 E1 FF FF 01 00 0F AF 0D ? ? ? ? 48 8B 05 ? ? ? ? 83 C1 0C 0F B7 04 48 48 3D FF FF 00 00", true, 0},
        {"get_seat_occupant", "83 FA 0F 77 5F 89 D0 8B 54 81 44 48 81 FA FF FF 01 00 75 03 31 C0 C3 48 8B 0D ? ? ? ? 89 D0 81 E2 00 00 FE FF 25 FF FF 01 00 4C 8B 41 28", true, 0},
        {"get_input",         "41 56 56 57 53 48 83 EC 28 48 89 D6 4C 89 C2 4C 89 C7 48 89 CB E8 ? ? ? ? 8B 4B 1C 48 8B 53 20 49 89 F8 49 89 C6 E8 ? ? ? ?", true, 0},
        {"get_linvel",        "41 57 41 56 41 55 41 54 56 57 55 53 48 81 EC F8 00 00 00 C5 F8 29 BC 24 E0 00 00 00 C5 F8 29 B4 24 D0 00 00 00 C5 FA 10 05 ? ? ? ? 48 8B 41", true, 0},
        {"set_linvel",        "56 57 48 83 EC 48 48 8B 41 08 48 89 CE 48 89 D7 48 83 E0 F0 48 8B 48 38 48 85 C9 74 18 83 79 10 00 74 12 C5 F8 28 07 48 8D 54 24 30 C5 F8 29 02 E8 ? ? ? ? C5 F8 28 07 48 8D 54 24 20 48 89 F1 C5 F8 29 02 48 8B 06 FF 90 48 01 00 00", true, 0},
        {"get_angvel_local",  "41 57 41 56 41 55 41 54 56 57 55 53 48 81 EC 88 00 00 00 C5 F8 29 74 24 70 C5 FA 10 05 ? ? ? ? 48 8B 41 08 48 83 E0 F0 48 8B 58 38", true, 0},
        {"set_angvel_world",  "56 57 48 83 EC 48 48 8B 41 08 48 89 CE 48 89 D7 48 83 E0 F0 48 8B 48 38 48 85 C9 74 18 83 79 10 00 74 12 C5 F8 28 07 48 8D 54 24 30 C5 F8 29 02 E8 ? ? ? ? C5 F8 28 07 48 8D 54 24 20 48 89 F1 C5 F8 29 02 48 8B 06 FF 90 50 01 00 00", true, 0},
        {"local_player_fn",   "48 8B 05 ? ? ? ? 48 85 C0 74 0B 8B 88 9C 00 00 00 E9 ? ? ? ? 31 C0 C3 CC CC CC CC CC CC 41 57 41 56 56 57 53 48 83 EC 20 0F B6 42 30", true, 0},
        {"vehicle_step_dt",   "C5 FA 10 BC 24 C0 00 00 00 8B AE 20 02 00 00 C5 78 28 C7 F7 C5 00 00 08 00 75 08 C5 7A 10 05 ? ? ? ? 4D 85 F6 0F 84", true, 0},
    };

    const uint32_t total = static_cast<uint32_t>(sizeof(reqs) / sizeof(reqs[0]));
    uint32_t found = 0;
    for (auto& r : reqs) {
        int hits = 0;
        r.result = mem::scan_pattern(img.text_base, img.text_size, r.pattern, r.unique, &hits);
        if (r.result != 0) {
            found++;
            log_line("  [OK] %-18s -> RVA 0x%07llX (hits=%d)", r.name,
                     static_cast<unsigned long long>(r.result - img.base), hits);
        } else {
            log_line("  [FAIL] %-16s (hits=%d)", r.name, hits);
        }
    }

    telemetry().patterns_total.store(total, std::memory_order_relaxed);
    telemetry().patterns_found.store(found, std::memory_order_relaxed);

    if (found < total) {
        set_status_message("Pattern mismatch (unsupported GTA VI build). Mod idle.");
        log_line("Aborting hook install: found %u/%u patterns.", found, total);
        return false;
    }

    g_get_grounded          = reinterpret_cast<GetGroundedFn>(reqs[1].result);
    g_get_g3f               = reinterpret_cast<GetComponentFn>(reqs[2].result);
    g_get_phys              = reinterpret_cast<GetComponentFn>(reqs[3].result);
    g_get_c0c               = reinterpret_cast<GetComponentFn>(reqs[4].result);
    g_get_seat_occupant     = reinterpret_cast<GetSeatOccupantFn>(reqs[5].result);
    g_get_input             = reinterpret_cast<GetInputFn>(reqs[6].result);
    g_get_linvel            = reinterpret_cast<GetVecFn>(reqs[7].result);
    g_set_linvel            = reinterpret_cast<SetVecFn>(reqs[8].result);
    g_get_angvel_local      = reinterpret_cast<GetVecFn>(reqs[9].result);
    g_set_angvel_world      = reinterpret_cast<SetVecFn>(reqs[10].result);
    g_local_player_ptr_addr = mem::resolve_rip_rel(reqs[11].result, 3, 7);
    g_timestep_addr         = mem::resolve_rip_rel(reqs[12].result + 27, 4, 8);

    if (!mem::is_canonical_ptr(g_local_player_ptr_addr)) {
        set_status_message("Failed to resolve local player global.");
        return false;
    }

    // Exact 12-byte prologue: push r15; r14; r13; r12; rsi; rdi; rbp; rbx
    static constexpr uint8_t kExpectedPrologue[12] = {
        0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53
    };

    if (!g_hook_process_wheels.install(reqs[0].result, reinterpret_cast<void*>(&hook_process_wheels), kExpectedPrologue)) {
        set_status_message("Failed to install physics hook (bytes changed?).");
        log_line("InlineHook12 install failed at 0x%llX", static_cast<unsigned long long>(reqs[0].result));
        return false;
    }

    g_orig_process_wheels = reinterpret_cast<ProcessWheelsFn>(g_hook_process_wheels.trampoline());
    g_initialized.store(true, std::memory_order_release);
    telemetry().hooks_ready.store(true, std::memory_order_relaxed);
    set_status_message("Active - GTA VI 1.0.2.1 hooked");
    log_line("BurnoutDriftVI initialized successfully! localPlayerPtr=0x%llX timeStep=0x%llX",
             static_cast<unsigned long long>(g_local_player_ptr_addr),
             static_cast<unsigned long long>(g_timestep_addr));
    return true;
}

bool is_initialized() noexcept {
    return g_initialized.load(std::memory_order_acquire);
}

void shutdown() noexcept {
    g_shutting_down.store(true, std::memory_order_release);
    g_hook_process_wheels.uninstall();
    g_initialized.store(false, std::memory_order_release);
    telemetry().hooks_ready.store(false, std::memory_order_relaxed);
}

} // namespace burnout::hooks

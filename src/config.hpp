#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace burnout {

enum class InitiationMode : int {
    HybridBurnout = 0, // Brake/handbrake tap OR aggressive steer+throttle
    BrakeOrHandbrake = 1,
    SteerToDrift = 2,
};

enum class SteerPolarityMode : int {
    AutoDetect = 0,
    Normal = 1,   // +steerInput turns left (+yaw around +Z)
    Inverted = 2, // -steerInput turns left (+yaw around +Z)
};

enum class UiLanguage : int {
    English = 0,
    Russian = 1,
};

enum class PresetId : int {
    BurnoutParadise = 0,
    StreetDrift = 1,
    WideSweeper = 2,
    TougeGripDrift = 3,
    ChaosArcade = 4,
    Custom = 5,
};

struct DriftConfig {
    bool enabled = true;
    int preset = static_cast<int>(PresetId::BurnoutParadise);
    int initiation_mode = static_cast<int>(InitiationMode::HybridBurnout);
    int steer_polarity = static_cast<int>(SteerPolarityMode::AutoDetect);
    int language = static_cast<int>(UiLanguage::English);

    // Core Burnout Paradise feel parameters
    float target_angle_deg = 36.0f;    // Sweet-spot drift slip angle (15..62 deg)
    float entry_aggression = 1.15f;    // How eagerly the tail kicks out (0.2..2.5)
    float yaw_stability = 1.35f;       // Anti-spinout / ditch saver strength (0.2..2.5)
    float steer_control = 1.25f;       // Mid-drift tighten/widen response (0.2..2.5)
    float speed_sustain = 0.88f;       // Keeps speed high while sliding (0.0..1.5)
    float forward_thrust = 0.65f;      // Forward arc drive assist (0.0..1.5)
    float exit_snap = 1.15f;           // Smooth straightening on exit (0.2..2.5)
    float exit_boost = 0.85f;          // Burnout surge boost after sustained drift (0.0..2.0)
    float min_speed_kmh = 34.0f;       // Minimum speed to initiate drift (15..80 km/h)
    float max_drift_kmh = 260.0f;      // Soft upper limit for thrust assist (120..360 km/h)

    // Integration & UX options
    bool use_reduce_grip_flag = true;  // Toggles CVehicleECS_C0C bit 5 while actively drifting
    bool include_motorcycles = false;  // Optional drift physics on bikes (vehicleType == 7)
    bool show_drift_hud = true;        // Minimal corner pill when drifting
    bool show_telemetry = false;       // Expanded telemetry section inside menu
};

struct DriftTelemetry {
    std::atomic<bool> image_found{false};
    std::atomic<bool> hooks_ready{false};
    std::atomic<bool> in_vehicle{false};
    std::atomic<bool> vehicle_supported{false};
    std::atomic<int> vehicle_type{-1};
    std::atomic<int> grounded_wheels{0};
    std::atomic<int> total_wheels{0};
    std::atomic<int> drift_state{0}; // 0=Grip, 1=Drifting, 2=Exiting, 3=ExitBoost, 4=CrashCooldown
    std::atomic<int> drift_dir{0};   // -1=Right, 0=None, +1=Left
    std::atomic<int> detected_steer_sign{0}; // -1, 0 (pending), +1
    std::atomic<float> speed_kmh{0.0f};
    std::atomic<float> slip_angle_deg{0.0f};
    std::atomic<float> target_angle_deg{0.0f};
    std::atomic<float> yaw_rate_dps{0.0f};
    std::atomic<float> steer_input{0.0f};
    std::atomic<float> throttle_input{0.0f};
    std::atomic<float> brake_input{0.0f};
    std::atomic<float> handbrake_input{0.0f};
    std::atomic<float> drift_charge_sec{0.0f};
    std::atomic<float> boost_remaining_sec{0.0f};
    std::atomic<float> blend{0.0f};
    std::atomic<uint64_t> ticks_processed{0};
    std::atomic<uint32_t> patterns_found{0};
    std::atomic<uint32_t> patterns_total{0};
};

DriftConfig make_preset(PresetId id) noexcept;
const char* preset_name(PresetId id, UiLanguage lang) noexcept;
DriftConfig sanitize_config(DriftConfig cfg) noexcept;

// Thread-safe shared configuration (UI thread writes, physics hook reads)
void set_active_config(const DriftConfig& cfg) noexcept;
DriftConfig get_active_config() noexcept;

// INI persistence (UTF-8 ASCII key=value)
std::string serialize_config_ini(const DriftConfig& cfg);
DriftConfig deserialize_config_ini(const std::string& text, DriftConfig base = {});
bool save_config_file(const std::string& path, const DriftConfig& cfg);
bool load_config_file(const std::string& path, DriftConfig& out_cfg);

// Global telemetry shared between physics hook and overlay
DriftTelemetry& telemetry() noexcept;

// Hook status string (written once during init, read by overlay)
void set_status_message(const std::string& msg);
std::string get_status_message();

} // namespace burnout

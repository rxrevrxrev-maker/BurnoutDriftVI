#pragma once

#include "config.hpp"

#include <cstdint>

namespace burnout {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

// Matches GTA VI 1.0.2.1 VehicleType enum (CVehicle + 0xFA).
inline bool is_vehicle_type_supported(int vehicle_type, bool include_motorcycles) noexcept {
    switch (vehicle_type) {
        case 0: // CAR (covers sedans, coupes, compacts, SUVs, muscle, sports, super, vans, pickups, emergency, etc.)
        case 2: // QUADBIKE
            return true;
        case 7: // BIKE
            return include_motorcycles;
        default:
            // Excludes planes (1), heli (5), blimp (6), bicycle (8), boat (9), canoe (10), train (12), etc.
            return false;
    }
}

enum class DriftPhase : int {
    Grip = 0,
    Drifting = 1,
    Exiting = 2,
    ExitBoost = 3,
    CrashCooldown = 4,
};

struct DriftInput {
    uint64_t vehicle_id = 0;
    int vehicle_type = 0;
    int grounded_wheels = 4;
    int total_wheels = 4;
    float dt = 1.0f / 60.0f;

    // RAGE world-space vehicle basis: right (+X), forward (+Y), up (+Z)
    Vec3 right{1.0f, 0.0f, 0.0f};
    Vec3 forward{0.0f, 1.0f, 0.0f};
    Vec3 up{0.0f, 0.0f, 1.0f};

    // World-space linear velocity (m/s) and local angular velocity (rad/s)
    Vec3 lin_vel{};
    Vec3 ang_vel_local{};

    // Raw game control inputs from CVehicleECS_C0C
    float steer_raw = 0.0f;     // [-1, +1]
    float throttle = 0.0f;      // [0, 1] (negative brake-reverse ignored for gas)
    float brake = 0.0f;         // [0, 1]
    float handbrake = 0.0f;     // [0, 1]
};

struct DriftOutput {
    bool write_lin_vel = false;
    bool write_ang_vel = false;
    bool want_reduce_grip = false;

    Vec3 new_lin_vel{};
    Vec3 new_ang_vel_world{};

    // Diagnostics / telemetry
    DriftPhase phase = DriftPhase::Grip;
    int drift_dir = 0;
    int detected_steer_sign = 0;
    float speed_kmh = 0.0f;
    float slip_angle_deg = 0.0f;
    float target_angle_deg = 0.0f;
    float yaw_rate_dps = 0.0f;
    float drift_charge_sec = 0.0f;
    float boost_remaining_sec = 0.0f;
    float blend = 0.0f;
};

class DriftSolver {
public:
    void reset() noexcept;
    DriftOutput step(const DriftInput& in, const DriftConfig& cfg) noexcept;

    bool is_drifting() const noexcept { return drifting_; }
    int drift_dir() const noexcept { return drift_dir_; }
    int steer_sign() const noexcept { return resolved_steer_sign_; }

private:
    uint64_t last_vehicle_id_ = 0;
    bool drifting_ = false;
    int drift_dir_ = 0;           // +1 = left corner (tail right, slip > 0, yaw > 0), -1 = right corner
    float blend_ = 0.0f;          // [0..1] smooth transition in/out
    float entry_speed_ = 0.0f;    // m/s when drift started
    float drift_charge_ = 0.0f;   // seconds spent in current drift
    float straight_timer_ = 0.0f; // seconds with neutral steer inside drift
    float brake_hold_timer_ = 0.0f;
    float air_timer_ = 0.0f;
    float crash_cooldown_ = 0.0f;
    float exit_cooldown_ = 0.0f;
    float boost_timer_ = 0.0f;
    float boost_strength_ = 0.0f;
    float prev_speed_ = 0.0f;
    bool has_prev_speed_ = false;

    // Auto steering polarity detector:
    // +1 means +steer_raw turns left (+wz); -1 means -steer_raw turns left (+wz).
    float polarity_score_ = 0.0f;
    int resolved_steer_sign_ = -1; // Default RAGE INPUT_VEH_MOVE_LR (-1 = left, +1 = right)
    bool polarity_locked_ = false;
};

} // namespace burnout

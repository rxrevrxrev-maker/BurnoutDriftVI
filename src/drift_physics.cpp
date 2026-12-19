#include "drift_physics.hpp"

#include <algorithm>
#include <cmath>

namespace burnout {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;
constexpr float kMpsToKmh = 3.6f;

bool is_finite_vec(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

float exp_alpha(float rate, float dt) noexcept {
    return 1.0f - std::exp(-std::max(0.0f, rate) * dt);
}

float lerp(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

Vec3 local_to_world(const Vec3& local, const Vec3& right, const Vec3& forward, const Vec3& up) noexcept {
    return {
        right.x * local.x + forward.x * local.y + up.x * local.z,
        right.y * local.x + forward.y * local.y + up.y * local.z,
        right.z * local.x + forward.z * local.y + up.z * local.z,
    };
}

} // namespace

void DriftSolver::reset() noexcept {
    last_vehicle_id_ = 0;
    drifting_ = false;
    drift_dir_ = 0;
    blend_ = 0.0f;
    entry_speed_ = 0.0f;
    drift_charge_ = 0.0f;
    straight_timer_ = 0.0f;
    brake_hold_timer_ = 0.0f;
    air_timer_ = 0.0f;
    crash_cooldown_ = 0.0f;
    exit_cooldown_ = 0.0f;
    boost_timer_ = 0.0f;
    boost_strength_ = 0.0f;
    prev_speed_ = 0.0f;
    has_prev_speed_ = false;
    // Keep auto-detected steer polarity across vehicle switches (same control mapping).
}

DriftOutput DriftSolver::step(const DriftInput& in, const DriftConfig& raw_cfg) noexcept {
    DriftOutput out{};
    const DriftConfig cfg = sanitize_config(raw_cfg);

    if (in.vehicle_id != last_vehicle_id_) {
        const float saved_pol = polarity_score_;
        const int saved_sign = resolved_steer_sign_;
        const bool saved_lock = polarity_locked_;
        reset();
        polarity_score_ = saved_pol;
        resolved_steer_sign_ = saved_sign;
        polarity_locked_ = saved_lock;
        last_vehicle_id_ = in.vehicle_id;
    }

    if (!std::isfinite(in.dt) || in.dt <= 0.0f || in.dt > 0.15f) {
        // Pause or huge hitch: reset dynamic drift state safely.
        drifting_ = false;
        drift_dir_ = 0;
        blend_ = 0.0f;
        drift_charge_ = 0.0f;
        boost_timer_ = 0.0f;
        has_prev_speed_ = false;
        return out;
    }

    if (!is_finite_vec(in.right) || !is_finite_vec(in.forward) || !is_finite_vec(in.up) ||
        !is_finite_vec(in.lin_vel) || !is_finite_vec(in.ang_vel_local)) {
        return out;
    }

    const float dt = std::clamp(in.dt, 0.001f, 0.05f);

    // Horizontal forward & right unit vectors (right x forward = +Z)
    float fx = in.forward.x;
    float fy = in.forward.y;
    const float flen = std::hypot(fx, fy);
    if (flen < 1e-4f) {
        return out;
    }
    fx /= flen;
    fy /= flen;
    const float rx = fy;
    const float ry = -fx;

    const float v_fwd = in.lin_vel.x * fx + in.lin_vel.y * fy;
    const float v_lat = in.lin_vel.x * rx + in.lin_vel.y * ry;
    const float speed = std::hypot(v_fwd, v_lat);
    const float slip = (speed > 1.5f) ? std::atan2(v_lat, v_fwd) : 0.0f;
    const float abs_slip = std::fabs(slip);
    const float wz = in.ang_vel_local.z;

    out.speed_kmh = speed * kMpsToKmh;
    out.slip_angle_deg = slip * kRadToDeg;
    out.yaw_rate_dps = wz * kRadToDeg;

    const float steer_raw = std::isfinite(in.steer_raw) ? std::clamp(in.steer_raw, -1.0f, 1.0f) : 0.0f;
    const float throttle  = std::isfinite(in.throttle)  ? std::clamp(in.throttle, 0.0f, 1.0f)   : 0.0f;
    const float brake     = std::isfinite(in.brake)     ? std::clamp(in.brake, 0.0f, 1.0f)      : 0.0f;
    const float handbrake = std::isfinite(in.handbrake) ? std::clamp(in.handbrake, 0.0f, 1.0f)  : 0.0f;

    // Resolve steering polarity (so steer_left > 0 ALWAYS means turning LEFT / +wz)
    int steer_sign = -1;
    if (cfg.steer_polarity == static_cast<int>(SteerPolarityMode::Normal)) {
        steer_sign = 1;
    } else if (cfg.steer_polarity == static_cast<int>(SteerPolarityMode::Inverted)) {
        steer_sign = -1;
    } else {
        // Auto-detect during clean normal driving turns
        if (!drifting_ && blend_ < 0.05f && in.grounded_wheels >= 2 && in.up.z > 0.7f &&
            v_fwd > 5.0f && std::fabs(steer_raw) > 0.35f && std::fabs(wz) > 0.12f && abs_slip < 0.25f) {
            const float evidence = steer_raw * wz * dt;
            polarity_score_ = std::clamp(polarity_score_ + evidence, -2.0f, 2.0f);
            if (std::fabs(polarity_score_) > 0.06f) {
                resolved_steer_sign_ = (polarity_score_ >= 0.0f) ? 1 : -1;
                polarity_locked_ = true;
            }
        }
        steer_sign = resolved_steer_sign_;
    }
    out.detected_steer_sign = polarity_locked_ ? resolved_steer_sign_ : 0;
    const float steer_left = steer_raw * static_cast<float>(steer_sign);

    // Master & vehicle-type gates
    if (!cfg.enabled || !is_vehicle_type_supported(in.vehicle_type, cfg.include_motorcycles)) {
        drifting_ = false;
        drift_dir_ = 0;
        blend_ = 0.0f;
        drift_charge_ = 0.0f;
        boost_timer_ = 0.0f;
        prev_speed_ = speed;
        has_prev_speed_ = true;
        return out;
    }

    // Impact / collision detection: a sharp sudden speed drop disengages drift cleanly.
    if (has_prev_speed_) {
        const float drop = prev_speed_ - speed;
        if (drop > 6.5f) {
            crash_cooldown_ = 0.35f;
            drifting_ = false;
            drift_dir_ = 0;
            blend_ = 0.0f;
            drift_charge_ = 0.0f;
            boost_timer_ = 0.0f;
        }
    }
    prev_speed_ = speed;
    has_prev_speed_ = true;

    if (crash_cooldown_ > 0.0f) {
        crash_cooldown_ = std::max(0.0f, crash_cooldown_ - dt);
        out.phase = DriftPhase::CrashCooldown;
        return out;
    }

    if (exit_cooldown_ > 0.0f) {
        exit_cooldown_ = std::max(0.0f, exit_cooldown_ - dt);
    }

    // Grounded & upright checks (with short grace period for curbs/bumps)
    const int min_grounded = (in.total_wheels <= 2) ? 1 : 2;
    if (in.grounded_wheels < min_grounded) {
        air_timer_ += dt;
    } else {
        air_timer_ = 0.0f;
    }

    const bool airborne_or_flipped = (air_timer_ > 0.11f) || (in.up.z < 0.55f);
    if (airborne_or_flipped || v_fwd < -1.5f) {
        drifting_ = false;
        drift_dir_ = 0;
        blend_ = 0.0f;
        drift_charge_ = 0.0f;
        boost_timer_ = 0.0f;
        return out;
    }

    // If the user is deliberately braking to stop (low throttle + sustained brake), let them stop!
    if (brake > 0.35f && throttle < 0.15f) {
        brake_hold_timer_ += dt;
    } else {
        brake_hold_timer_ = std::max(0.0f, brake_hold_timer_ - dt * 2.0f);
    }

    const float min_speed_mps = cfg.min_speed_kmh / kMpsToKmh;
    const float max_speed_mps = cfg.max_drift_kmh / kMpsToKmh;
    const float target_angle_rad = cfg.target_angle_deg * kDegToRad;
    const float abs_steer = std::fabs(steer_left);
    const auto mode = static_cast<InitiationMode>(cfg.initiation_mode);

    // Track whether the driver intends to enter a drift right now
    bool want_enter = false;
    if (speed >= min_speed_mps && v_fwd > 2.5f && brake_hold_timer_ < 0.65f) {
        const bool pedal_kick = (handbrake > 0.20f || brake > 0.20f) && abs_steer > 0.20f;
        const bool hard_steer_kick = (throttle > 0.45f) && (abs_steer > 0.70f) && (speed >= min_speed_mps * 1.25f);
        const bool natural_slide_catch = (exit_cooldown_ <= 0.0f) && (abs_slip > 11.0f * kDegToRad) && (throttle > 0.25f || abs_steer > 0.25f);
        const bool steer_to_drift_kick = (exit_cooldown_ <= 0.0f) && (throttle > 0.25f) && (abs_steer > 0.32f);

        switch (mode) {
            case InitiationMode::HybridBurnout:
                want_enter = pedal_kick || hard_steer_kick || natural_slide_catch;
                break;
            case InitiationMode::BrakeOrHandbrake:
                want_enter = pedal_kick || (abs_slip > 14.0f * kDegToRad && (handbrake > 0.15f || brake > 0.15f));
                break;
            case InitiationMode::SteerToDrift:
                want_enter = pedal_kick || steer_to_drift_kick || natural_slide_catch;
                break;
        }
    }

    // Drift state transitions
    if (!drifting_) {
        if (want_enter) {
            drifting_ = true;
            // Follow existing slip direction if the car is already sliding strongly; otherwise follow steer input.
            if (abs_slip > 11.0f * kDegToRad) {
                drift_dir_ = (slip >= 0.0f) ? 1 : -1;
            } else {
                drift_dir_ = (steer_left >= 0.0f) ? 1 : -1;
            }
            entry_speed_ = speed;
            drift_charge_ = 0.0f;
            straight_timer_ = 0.0f;
            boost_timer_ = 0.0f;
        }
    } else {
        // Keep tracking peak reasonable entry speed during fast sweeps
        entry_speed_ = std::max(entry_speed_, std::min(speed, max_speed_mps));
        drift_charge_ = std::min(drift_charge_ + dt, 3.0f);

        const float u = steer_left * static_cast<float>(drift_dir_);
        if (abs_steer < 0.14f && handbrake < 0.15f) {
            straight_timer_ += dt;
        } else {
            straight_timer_ = 0.0f;
        }

        // Allow clean transition directly into an opposite-direction drift (classic Burnout S-curve switch!)
        const bool switch_dir = (u < -0.68f) && (abs_slip < 12.0f * kDegToRad) &&
                                (handbrake > 0.20f || brake > 0.20f || mode == InitiationMode::SteerToDrift) &&
                                (speed >= min_speed_mps);
        if (switch_dir) {
            drift_dir_ = -drift_dir_;
            straight_timer_ = 0.0f;
            entry_speed_ = std::max(speed, entry_speed_ * 0.90f);
        } else {
            const bool too_slow = speed < min_speed_mps * 0.72f;
            const bool full_stop_brake = (brake_hold_timer_ >= 0.70f) && (throttle < 0.15f);
            const bool counter_exit = (u < -0.55f) && (abs_slip < 9.0f * kDegToRad) && (handbrake < 0.15f);
            const bool straight_exit = (straight_timer_ > 0.28f) && (handbrake < 0.15f);

            if (too_slow || full_stop_brake || counter_exit || straight_exit) {
                const bool grant_boost = !too_slow && !full_stop_brake &&
                                         drift_charge_ >= 0.45f &&
                                         cfg.exit_boost > 0.01f &&
                                         throttle > 0.25f;
                if (grant_boost) {
                    const float charge_norm = std::clamp((drift_charge_ - 0.35f) / 1.4f, 0.25f, 1.0f);
                    boost_timer_ = 0.40f + 0.45f * charge_norm;
                    boost_strength_ = cfg.exit_boost * (0.65f + 0.35f * charge_norm);
                }
                drifting_ = false;
                drift_charge_ = 0.0f;
                straight_timer_ = 0.0f;
                exit_cooldown_ = 0.55f;
            }
        }
    }

    // Smooth blend factor in/out (zero jarring pops!)
    if (drifting_) {
        const float entry_rate = 5.5f + 4.5f * cfg.entry_aggression;
        blend_ = std::min(1.0f, blend_ + (1.0f - blend_) * exp_alpha(entry_rate, dt));
    } else {
        const float exit_rate = 4.5f + 4.5f * cfg.exit_snap;
        blend_ = std::max(0.0f, blend_ - blend_ * exp_alpha(exit_rate, dt));
        if (blend_ < 0.01f) {
            blend_ = 0.0f;
            drift_dir_ = 0;
        }
    }

    float new_vfwd = v_fwd;
    float new_vlat = v_lat;
    float new_wz = wz;
    bool modified_lin = false;
    bool modified_ang = false;

    if (drifting_ && drift_dir_ != 0) {
        out.phase = DriftPhase::Drifting;
        out.want_reduce_grip = cfg.use_reduce_grip_flag;

        // u = +1 when steering INTO the drift, 0 neutral, -1 counter-steering OUT
        const float u = steer_left * static_cast<float>(drift_dir_);
        const float dir = static_cast<float>(drift_dir_);

        // High speeds slightly soften the target slip angle so highway drifts stay graceful & controllable.
        const float speed_t = std::clamp((speed - min_speed_mps) / 36.0f, 0.0f, 1.0f);
        const float angle_scale = lerp(1.0f, 0.84f, speed_t);

        // Steer-modulated target slip angle (Burnout signature feel!)
        const float steer_shape = 0.78f + 0.46f * u * std::clamp(0.65f + 0.35f * cfg.steer_control, 0.5f, 1.5f);
        const float min_target = 5.0f * kDegToRad;
        const float max_target = 62.0f * kDegToRad;
        const float desired_slip_mag = std::clamp(target_angle_rad * angle_scale * steer_shape, min_target, max_target);
        const float target_slip = dir * desired_slip_mag;
        out.target_angle_deg = target_slip * kRadToDeg;

        // 1. Velocity arc bending (curves the travel vector smoothly around the corner)
        const float corner_factor = 0.55f + 0.65f * std::clamp(u, -0.35f, 1.0f);
        const float speed_arc = std::clamp(22.0f / std::max(speed, 12.0f), 0.55f, 1.25f);
        const float arc_rate = (0.72f + 0.42f * cfg.steer_control) * corner_factor * speed_arc;
        const float arc_yaw = dir * std::clamp(arc_rate, 0.15f, 2.0f);

        // 2. Closed-loop yaw governor (anti-spinout / ditch saver!)
        const float slip_err = target_slip - slip;
        const float max_safe_slip = std::min(target_angle_rad * 1.38f + 0.16f, 66.0f * kDegToRad);

        float kp = 3.1f * cfg.yaw_stability;
        float desired_wz = arc_yaw + kp * slip_err;

        // Extra restoring wall if anything (bump, curb, over-enthusiastic handbrake) pushes slip past safe limit.
        if (abs_slip > max_safe_slip && (slip * dir) > 0.0f) {
            const float excess = abs_slip - max_safe_slip;
            desired_wz -= dir * (excess * (6.0f + 5.0f * cfg.yaw_stability));
        }

        // Clamp absolute yaw rate so cars never snap violently
        const float max_yaw = 2.65f;
        desired_wz = std::clamp(desired_wz, -max_yaw, max_yaw);

        const float yaw_response = (5.5f + 5.5f * cfg.yaw_stability) * std::max(0.25f, blend_);
        new_wz = lerp(wz, desired_wz, exp_alpha(yaw_response, dt));
        modified_ang = true;

        // 3. Shape horizontal velocity magnitude & direction (no stalling, no ditch fly-off!)
        float target_speed = speed;
        if (brake_hold_timer_ < 0.35f) {
            const float sustain_floor = entry_speed_ * std::clamp(0.76f + 0.18f * cfg.speed_sustain, 0.5f, 1.02f);
            if (speed < sustain_floor && throttle > 0.15f) {
                const float sustain_accel = 10.5f * cfg.speed_sustain * throttle;
                target_speed = std::min(sustain_floor, speed + sustain_accel * dt);
            }
            if (throttle > 0.15f && speed < max_speed_mps) {
                const float headroom = std::clamp((max_speed_mps - speed) / 28.0f, 0.15f, 1.0f);
                const float thrust_accel = 6.5f * cfg.forward_thrust * throttle * headroom;
                target_speed = std::min(max_speed_mps, target_speed + thrust_accel * dt);
            }
        }

        // Smoothly align travel slip angle toward target_slip while rotating with the corner arc.
        // This guarantees the car genuinely slides sideways around the turn instead of scrubbing to a halt
        // or flying straight out into the ditch!
        const float slip_follow = (3.4f + 3.4f * cfg.entry_aggression) * std::max(0.25f, blend_);
        const float shaped_slip = lerp(slip, target_slip, exp_alpha(slip_follow, dt));

        // Gently bleed a little excess sideways energy when user presses brake hard without throttle.
        if (brake > 0.5f && throttle < 0.1f) {
            target_speed = std::max(0.0f, target_speed - 7.5f * brake * dt);
        }

        new_vfwd = target_speed * std::cos(shaped_slip);
        new_vlat = target_speed * std::sin(shaped_slip);
        modified_lin = true;
    } else if (blend_ > 0.01f) {
        // Clean Burnout exit straightening: damp lateral slide & residual yaw smoothly so zero tank-slapper!
        out.phase = DriftPhase::Exiting;
        const float damp = exp_alpha(5.5f + 5.0f * cfg.exit_snap, dt);
        const float target_vfwd = std::copysign(speed, (v_fwd >= 0.0f) ? 1.0f : -1.0f);
        new_vfwd = lerp(v_fwd, target_vfwd, damp * 0.65f);
        new_vlat = lerp(v_lat, 0.0f, damp);
        new_wz = lerp(wz, 0.0f, damp * 0.70f);
        modified_lin = true;
        modified_ang = true;
    }

    // 4. Burnout Exit Boost surge (forward impulse along car nose after a clean sustained drift!)
    if (boost_timer_ > 0.0f && !drifting_) {
        boost_timer_ = std::max(0.0f, boost_timer_ - dt);
        out.phase = DriftPhase::ExitBoost;
        if (throttle > 0.2f && speed < max_speed_mps) {
            const float headroom = std::clamp((max_speed_mps - speed) / 25.0f, 0.0f, 1.0f);
            const float boost_accel = 13.0f * boost_strength_ * throttle * headroom;
            new_vfwd += boost_accel * dt;
            modified_lin = true;
        }
    }

    if (modified_lin) {
        out.write_lin_vel = true;
        out.new_lin_vel = {
            new_vfwd * fx + new_vlat * rx,
            new_vfwd * fy + new_vlat * ry,
            in.lin_vel.z, // Preserve vertical velocity (hills, bumps, suspension)
        };
    }

    if (modified_ang) {
        out.write_ang_vel = true;
        // Preserve natural pitch (x) and roll (y) from suspension & road bumps; govern only yaw (z).
        const Vec3 local_new = {in.ang_vel_local.x, in.ang_vel_local.y, new_wz};
        out.new_ang_vel_world = local_to_world(local_new, in.right, in.forward, in.up);
        out.yaw_rate_dps = new_wz * kRadToDeg;
    }

    out.drift_dir = drift_dir_;
    out.drift_charge_sec = drift_charge_;
    out.boost_remaining_sec = boost_timer_;
    out.blend = blend_;
    return out;
}

} // namespace burnout

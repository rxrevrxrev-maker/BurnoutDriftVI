#include "config.hpp"
#include "drift_physics.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace burnout;

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kRadToDeg = 180.0f / kPi;

struct SimCar {
    float heading = 0.0f; // 0 = +Y (North), +pi/2 = -X (West / left turn)
    Vec3 vel{0.0f, 22.0f, 0.0f};
    float wz = 0.0f;
    float pitch_vel = 0.12f;
    float roll_vel = -0.08f;

    Vec3 right() const { return {std::cos(heading), std::sin(heading), 0.0f}; }
    Vec3 forward() const { return {-std::sin(heading), std::cos(heading), 0.0f}; }
    Vec3 up() const { return {0.0f, 0.0f, 1.0f}; }

    DriftInput make_input(uint64_t id, int vtype, float dt, float steer_raw, float throttle, float brake, float hb, int grounded = 4) const {
        DriftInput in{};
        in.vehicle_id = id;
        in.vehicle_type = vtype;
        in.grounded_wheels = grounded;
        in.total_wheels = 4;
        in.dt = dt;
        in.right = right();
        in.forward = forward();
        in.up = up();
        in.lin_vel = vel;
        in.ang_vel_local = {pitch_vel, roll_vel, wz};
        in.steer_raw = steer_raw;
        in.throttle = throttle;
        in.brake = brake;
        in.handbrake = hb;
        return in;
    }

    void integrate(const DriftOutput& out, float dt) {
        if (out.write_lin_vel) vel = out.new_lin_vel;
        if (out.write_ang_vel) wz = out.new_ang_vel_world.z;
        heading += wz * dt;
    }
};

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
}

void test_burnout_entry_and_anti_spinout() {
    DriftSolver solver;
    DriftConfig cfg = make_preset(PresetId::BurnoutParadise);
    cfg.steer_polarity = static_cast<int>(SteerPolarityMode::Normal); // +1 = left

    SimCar car;
    car.vel = {0.0f, 25.0f, 0.0f}; // 90 km/h forward
    const float dt = 1.0f / 60.0f;

    // Kick into a left drift with handbrake + full left steer, then hold gas + steer left
    DriftOutput last{};
    float max_slip = 0.0f;
    float min_speed = 999.0f;
    bool entered = false;

    for (int i = 0; i < 180; ++i) {
        const float hb = (i < 12) ? 1.0f : 0.0f;
        DriftInput in = car.make_input(100, 0, dt, +1.0f, 1.0f, 0.0f, hb);
        last = solver.step(in, cfg);
        car.integrate(last, dt);
        if (last.phase == DriftPhase::Drifting) {
            entered = true;
            max_slip = std::max(max_slip, std::fabs(last.slip_angle_deg));
            min_speed = std::min(min_speed, last.speed_kmh);
        }
        // Verify pitch/roll velocity were preserved (not overwritten to zero!)
        if (last.write_ang_vel) {
            const float local_x = last.new_ang_vel_world.x * car.right().x + last.new_ang_vel_world.y * car.right().y;
            const float local_y = last.new_ang_vel_world.x * car.forward().x + last.new_ang_vel_world.y * car.forward().y;
            expect(std::fabs(local_x - car.pitch_vel) < 0.05f, "pitch vel preserved");
            expect(std::fabs(local_y - car.roll_vel) < 0.05f, "roll vel preserved");
        }
    }

    expect(entered, "Burnout preset enters drift on handbrake+steer");
    expect(last.phase == DriftPhase::Drifting, "Stays in smooth drift after 3 seconds");
    expect(last.drift_dir == 1, "Left steer initiates left drift (+1)");
    expect(max_slip < 66.5f, "Anti-spinout prevents spinning past safe slip angle");
    expect(last.slip_angle_deg > 20.0f && last.slip_angle_deg < 60.0f, "Holds Burnout-like sideways angle");
    expect(min_speed > 75.0f, "Maintains high speed during drift instead of stalling");
    expect(last.want_reduce_grip, "Requests ReduceGrip flag while drifting");
    std::printf("[PASS] test_burnout_entry_and_anti_spinout (slip=%.1f deg, speed=%.1f km/h)\n",
                last.slip_angle_deg, last.speed_kmh);
}

void test_spinout_recovery() {
    DriftSolver solver;
    DriftConfig cfg = make_preset(PresetId::BurnoutParadise);
    cfg.steer_polarity = static_cast<int>(SteerPolarityMode::Normal);

    // Start the car nearly spinning out into a ditch (slip = +75 deg, yaw = +4.0 rad/s!)
    SimCar car;
    const float bad_slip = 75.0f * (kPi / 180.0f);
    car.vel = {25.0f * std::sin(bad_slip), 25.0f * std::cos(bad_slip), 0.0f};
    car.wz = 4.0f;

    const float dt = 1.0f / 60.0f;
    DriftOutput last{};
    for (int i = 0; i < 60; ++i) {
        last = solver.step(car.make_input(200, 0, dt, +0.8f, 1.0f, 0.0f, 0.0f), cfg);
        car.integrate(last, dt);
    }
    expect(std::fabs(last.slip_angle_deg) < 55.0f, "Recovers severe oversteer instead of spinning into ditch");
    std::printf("[PASS] test_spinout_recovery (final slip=%.1f deg, wz=%.2f rad/s)\n",
                last.slip_angle_deg, car.wz);
}

void test_countersteer_and_exit_boost() {
    DriftSolver solver;
    DriftConfig cfg = make_preset(PresetId::BurnoutParadise);
    cfg.steer_polarity = static_cast<int>(SteerPolarityMode::Normal);

    SimCar car;
    car.vel = {0.0f, 22.0f, 0.0f};
    const float dt = 1.0f / 60.0f;

    // Sustained left drift for 1.5s
    for (int i = 0; i < 90; ++i) {
        const float hb = (i < 10) ? 1.0f : 0.0f;
        auto out = solver.step(car.make_input(300, 0, dt, +1.0f, 1.0f, 0.0f, hb), cfg);
        car.integrate(out, dt);
    }
    expect(solver.is_drifting(), "Should be drifting before straightening");
    const float speed_before_exit = std::hypot(car.vel.x, car.vel.y);

    // Release steer & keep full throttle -> clean exit + Burnout Exit Boost!
    bool saw_boost = false;
    DriftOutput end_out{};
    for (int i = 0; i < 90; ++i) {
        end_out = solver.step(car.make_input(300, 0, dt, 0.0f, 1.0f, 0.0f, 0.0f), cfg);
        car.integrate(end_out, dt);
        if (end_out.phase == DriftPhase::ExitBoost) saw_boost = true;
    }
    const float speed_after_exit = std::hypot(car.vel.x, car.vel.y);
    expect(!solver.is_drifting(), "Cleanly exits drift when straightening out");
    expect(std::fabs(end_out.slip_angle_deg) < 8.0f, "Slip angle damps cleanly straight on exit");
    expect(saw_boost, "Grants Burnout exit boost after sustained drift");
    expect(speed_after_exit > speed_before_exit, "Exit boost increases forward speed");
    std::printf("[PASS] test_countersteer_and_exit_boost (%.1f -> %.1f m/s, slip=%.1f deg)\n",
                speed_before_exit, speed_after_exit, end_out.slip_angle_deg);
}

void test_safety_gates_air_crash_exclusions() {
    DriftSolver solver;
    DriftConfig cfg = make_preset(PresetId::BurnoutParadise);
    cfg.steer_polarity = static_cast<int>(SteerPolarityMode::Normal);
    const float dt = 1.0f / 60.0f;

    // Excluded vehicle types: boat (9), plane (1), heli (5), train (12), bike (7 when disabled)
    SimCar car;
    for (int bad_type : {1, 5, 6, 7, 8, 9, 10, 12}) {
        auto out = solver.step(car.make_input(400 + bad_type, bad_type, dt, 1.0f, 1.0f, 0.0f, 1.0f), cfg);
        expect(!out.write_lin_vel && !out.write_ang_vel, "Excluded vehicle types untouched");
    }

    // Bikes enabled works
    cfg.include_motorcycles = true;
    auto bike_out = solver.step(car.make_input(500, 7, dt, 1.0f, 1.0f, 0.0f, 1.0f), cfg);
    expect(bike_out.phase == DriftPhase::Drifting, "Bike drifts when include_motorcycles=true");

    // Airborne cutoff after grace period
    DriftSolver air_solver;
    bool dropped = false;
    for (int i = 0; i < 20; ++i) {
        auto out = air_solver.step(car.make_input(600, 0, dt, 1.0f, 1.0f, 0.0f, 1.0f, 0), cfg);
        if (i > 10 && !air_solver.is_drifting() && !out.write_lin_vel) dropped = true;
    }
    expect(dropped, "Disengages drift when airborne");

    // Crash cutoff on sharp velocity drop
    DriftSolver crash_solver;
    crash_solver.step(car.make_input(700, 0, dt, 1.0f, 1.0f, 0.0f, 1.0f, 4), cfg);
    expect(crash_solver.is_drifting(), "Starts drifting before crash");
    car.vel = {0.0f, 10.0f, 0.0f}; // Sudden 12 m/s drop
    auto crash_out = crash_solver.step(car.make_input(700, 0, dt, 1.0f, 1.0f, 0.0f, 1.0f, 4), cfg);
    expect(crash_out.phase == DriftPhase::CrashCooldown, "Enters crash cooldown on hard impact");
    expect(!crash_out.write_lin_vel && !crash_out.write_ang_vel, "Does not override crash physics");

    // Reversing ignored
    car.vel = {0.0f, -8.0f, 0.0f};
    DriftSolver rev_solver;
    auto rev_out = rev_solver.step(car.make_input(800, 0, dt, 1.0f, 0.0f, 1.0f, 0.0f, 4), cfg);
    expect(!rev_out.write_lin_vel && !rev_out.write_ang_vel, "Reversing untouched");

    std::printf("[PASS] test_safety_gates_air_crash_exclusions\n");
}

void test_auto_steer_polarity_detection() {
    DriftSolver solver;
    DriftConfig cfg = make_preset(PresetId::StreetDrift); // Brake/HB only so normal turn calibrates cleanly
    cfg.steer_polarity = static_cast<int>(SteerPolarityMode::AutoDetect);
    const float dt = 1.0f / 60.0f;

    // Simulate a game whose +steerInput turns LEFT (+wz)
    SimCar car;
    car.vel = {0.0f, 18.0f, 0.0f};
    car.wz = +0.5f;
    DriftOutput out{};
    for (int i = 0; i < 30; ++i) {
        out = solver.step(car.make_input(900, 0, dt, +0.8f, 0.7f, 0.0f, 0.0f), cfg);
    }
    expect(out.detected_steer_sign == +1, "Auto-detects +1 steer polarity");

    // Now test inverted (-steerInput turns LEFT -> +wz)
    DriftSolver inv_solver;
    car.wz = +0.5f;
    for (int i = 0; i < 30; ++i) {
        out = inv_solver.step(car.make_input(901, 0, dt, -0.8f, 0.7f, 0.0f, 0.0f), cfg);
    }
    expect(out.detected_steer_sign == -1, "Auto-detects -1 steer polarity");
    std::printf("[PASS] test_auto_steer_polarity_detection\n");
}

void test_config_roundtrip_and_sanitize() {
    DriftConfig orig = make_preset(PresetId::WideSweeper);
    orig.language = static_cast<int>(UiLanguage::Russian);
    orig.include_motorcycles = true;
    orig.target_angle_deg = 48.5f;
    const std::string ini = serialize_config_ini(orig);
    DriftConfig loaded = deserialize_config_ini(ini);

    expect(loaded.preset == orig.preset, "preset roundtrip");
    expect(loaded.language == orig.language, "language roundtrip");
    expect(loaded.include_motorcycles == orig.include_motorcycles, "motorcycles roundtrip");
    expect(std::fabs(loaded.target_angle_deg - 48.5f) < 0.01f, "float roundtrip");

    // Sanitization clamps NaN / extreme values
    DriftConfig bad{};
    bad.target_angle_deg = NAN;
    bad.entry_aggression = 999.0f;
    bad.yaw_stability = -5.0f;
    bad = sanitize_config(bad);
    expect(std::isfinite(bad.target_angle_deg), "NaN sanitized");
    expect(bad.entry_aggression == 2.5f, "upper clamped");
    expect(bad.yaw_stability == 0.2f, "lower clamped");
    std::printf("[PASS] test_config_roundtrip_and_sanitize\n");
}

} // namespace

int main() {
    test_burnout_entry_and_anti_spinout();
    test_spinout_recovery();
    test_countersteer_and_exit_boost();
    test_safety_gates_air_crash_exclusions();
    test_auto_steer_polarity_detection();
    test_config_roundtrip_and_sanitize();
    std::printf("\nALL 6 BURNOUT DRIFT UNIT TESTS PASSED!\n");
    return 0;
}

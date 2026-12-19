#include "config.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>

namespace burnout {

namespace {

std::mutex g_cfg_mutex;
DriftConfig g_active_cfg = make_preset(PresetId::BurnoutParadise);

std::mutex g_status_mutex;
std::string g_status_msg = "Waiting for GTA VI (1.0.2.1)...";

DriftTelemetry g_telemetry;

float clamp_finite(float v, float lo, float hi, float fallback) noexcept {
    if (!std::isfinite(v)) return fallback;
    return std::clamp(v, lo, hi);
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n'))
        start++;
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n'))
        end--;
    return s.substr(start, end - start);
}

bool parse_bool(const std::string& v, bool fallback) {
    if (v == "1" || v == "true" || v == "TRUE" || v == "yes" || v == "on") return true;
    if (v == "0" || v == "false" || v == "FALSE" || v == "no" || v == "off") return false;
    return fallback;
}

} // namespace

DriftConfig make_preset(PresetId id) noexcept {
    DriftConfig c{};
    c.preset = static_cast<int>(id);
    switch (id) {
        case PresetId::BurnoutParadise:
            c.initiation_mode = static_cast<int>(InitiationMode::HybridBurnout);
            c.target_angle_deg = 36.0f;
            c.entry_aggression = 1.15f;
            c.yaw_stability = 1.35f;
            c.steer_control = 1.25f;
            c.speed_sustain = 0.85f;
            c.forward_thrust = 0.45f;
            c.exit_snap = 1.20f;
            c.exit_boost = 0.85f;
            c.min_speed_kmh = 34.0f;
            c.max_drift_kmh = 260.0f;
            c.use_reduce_grip_flag = true;
            break;

        case PresetId::StreetDrift:
            c.initiation_mode = static_cast<int>(InitiationMode::BrakeOrHandbrake);
            c.target_angle_deg = 30.0f;
            c.entry_aggression = 0.90f;
            c.yaw_stability = 1.45f;
            c.steer_control = 1.15f;
            c.speed_sustain = 0.65f;
            c.forward_thrust = 0.45f;
            c.exit_snap = 1.35f;
            c.exit_boost = 0.35f;
            c.min_speed_kmh = 36.0f;
            c.max_drift_kmh = 240.0f;
            c.use_reduce_grip_flag = true;
            break;

        case PresetId::WideSweeper:
            c.initiation_mode = static_cast<int>(InitiationMode::HybridBurnout);
            c.target_angle_deg = 45.0f;
            c.entry_aggression = 1.35f;
            c.yaw_stability = 1.55f;
            c.steer_control = 1.35f;
            c.speed_sustain = 1.10f;
            c.forward_thrust = 0.90f;
            c.exit_snap = 1.00f;
            c.exit_boost = 1.00f;
            c.min_speed_kmh = 30.0f;
            c.max_drift_kmh = 280.0f;
            c.use_reduce_grip_flag = true;
            break;

        case PresetId::TougeGripDrift:
            c.initiation_mode = static_cast<int>(InitiationMode::BrakeOrHandbrake);
            c.target_angle_deg = 24.0f;
            c.entry_aggression = 0.78f;
            c.yaw_stability = 1.70f;
            c.steer_control = 1.10f;
            c.speed_sustain = 0.50f;
            c.forward_thrust = 0.30f;
            c.exit_snap = 1.65f;
            c.exit_boost = 0.0f;
            c.min_speed_kmh = 40.0f;
            c.max_drift_kmh = 240.0f;
            c.use_reduce_grip_flag = false;
            break;

        case PresetId::ChaosArcade:
            c.initiation_mode = static_cast<int>(InitiationMode::SteerToDrift);
            c.target_angle_deg = 52.0f;
            c.entry_aggression = 1.75f;
            c.yaw_stability = 1.60f;
            c.steer_control = 1.55f;
            c.speed_sustain = 1.30f;
            c.forward_thrust = 1.15f;
            c.exit_snap = 0.95f;
            c.exit_boost = 1.55f;
            c.min_speed_kmh = 22.0f;
            c.max_drift_kmh = 310.0f;
            c.use_reduce_grip_flag = true;
            break;

        case PresetId::Custom:
        default:
            break;
    }
    return sanitize_config(c);
}

const char* preset_name(PresetId id, UiLanguage lang) noexcept {
    if (lang == UiLanguage::Russian) {
        switch (id) {
            case PresetId::BurnoutParadise: return "Burnout Paradise";
            case PresetId::StreetDrift:     return "Уличный дрифт";
            case PresetId::WideSweeper:     return "Широкий занос";
            case PresetId::TougeGripDrift:  return "Тоугэ / Грип";
            case PresetId::ChaosArcade:     return "Аркада хаос";
            case PresetId::Custom:          return "Свой";
        }
    }
    switch (id) {
        case PresetId::BurnoutParadise: return "Burnout Paradise";
        case PresetId::StreetDrift:     return "Street Drift";
        case PresetId::WideSweeper:     return "Wide Sweeper";
        case PresetId::TougeGripDrift:  return "Touge Grip-Drift";
        case PresetId::ChaosArcade:     return "Chaos Arcade";
        case PresetId::Custom:          return "Custom";
    }
    return "Custom";
}

DriftConfig sanitize_config(DriftConfig c) noexcept {
    c.preset = std::clamp(c.preset, 0, static_cast<int>(PresetId::Custom));
    c.initiation_mode = std::clamp(c.initiation_mode, 0, 2);
    c.steer_polarity = std::clamp(c.steer_polarity, 0, 2);
    c.language = std::clamp(c.language, 0, 1);

    c.target_angle_deg = clamp_finite(c.target_angle_deg, 15.0f, 62.0f, 36.0f);
    c.entry_aggression = clamp_finite(c.entry_aggression, 0.2f, 2.5f, 1.15f);
    c.yaw_stability    = clamp_finite(c.yaw_stability, 0.2f, 2.5f, 1.35f);
    c.steer_control    = clamp_finite(c.steer_control, 0.2f, 2.5f, 1.25f);
    c.speed_sustain    = clamp_finite(c.speed_sustain, 0.0f, 1.5f, 0.88f);
    c.forward_thrust   = clamp_finite(c.forward_thrust, 0.0f, 1.5f, 0.65f);
    c.exit_snap        = clamp_finite(c.exit_snap, 0.2f, 2.5f, 1.15f);
    c.exit_boost       = clamp_finite(c.exit_boost, 0.0f, 2.0f, 0.85f);
    c.min_speed_kmh    = clamp_finite(c.min_speed_kmh, 15.0f, 80.0f, 34.0f);
    c.max_drift_kmh    = clamp_finite(c.max_drift_kmh, 120.0f, 360.0f, 260.0f);
    return c;
}

void set_active_config(const DriftConfig& cfg) noexcept {
    DriftConfig clean = sanitize_config(cfg);
    std::lock_guard<std::mutex> lock(g_cfg_mutex);
    g_active_cfg = clean;
}

DriftConfig get_active_config() noexcept {
    std::lock_guard<std::mutex> lock(g_cfg_mutex);
    return g_active_cfg;
}

std::string serialize_config_ini(const DriftConfig& cfg) {
    const DriftConfig c = sanitize_config(cfg);
    std::ostringstream os;
    os << "[BurnoutDriftVI]\n";
    os << "enabled=" << (c.enabled ? 1 : 0) << "\n";
    os << "preset=" << c.preset << "\n";
    os << "initiation_mode=" << c.initiation_mode << "\n";
    os << "steer_polarity=" << c.steer_polarity << "\n";
    os << "language=" << c.language << "\n";
    os << "target_angle_deg=" << c.target_angle_deg << "\n";
    os << "entry_aggression=" << c.entry_aggression << "\n";
    os << "yaw_stability=" << c.yaw_stability << "\n";
    os << "steer_control=" << c.steer_control << "\n";
    os << "speed_sustain=" << c.speed_sustain << "\n";
    os << "forward_thrust=" << c.forward_thrust << "\n";
    os << "exit_snap=" << c.exit_snap << "\n";
    os << "exit_boost=" << c.exit_boost << "\n";
    os << "min_speed_kmh=" << c.min_speed_kmh << "\n";
    os << "max_drift_kmh=" << c.max_drift_kmh << "\n";
    os << "use_reduce_grip_flag=" << (c.use_reduce_grip_flag ? 1 : 0) << "\n";
    os << "include_motorcycles=" << (c.include_motorcycles ? 1 : 0) << "\n";
    os << "show_drift_hud=" << (c.show_drift_hud ? 1 : 0) << "\n";
    os << "show_telemetry=" << (c.show_telemetry ? 1 : 0) << "\n";
    return os.str();
}

DriftConfig deserialize_config_ini(const std::string& text, DriftConfig base) {
    DriftConfig c = sanitize_config(base);
    std::istringstream is(text);
    std::string line;
    while (std::getline(is, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));

        auto parse_i = [&](int fallback) -> int {
            try { return std::stoi(v); } catch (...) { return fallback; }
        };
        auto parse_f = [&](float fallback) -> float {
            try { return std::stof(v); } catch (...) { return fallback; }
        };

        if (k == "enabled") c.enabled = parse_bool(v, c.enabled);
        else if (k == "preset") c.preset = parse_i(c.preset);
        else if (k == "initiation_mode") c.initiation_mode = parse_i(c.initiation_mode);
        else if (k == "steer_polarity") c.steer_polarity = parse_i(c.steer_polarity);
        else if (k == "language") c.language = parse_i(c.language);
        else if (k == "target_angle_deg") c.target_angle_deg = parse_f(c.target_angle_deg);
        else if (k == "entry_aggression") c.entry_aggression = parse_f(c.entry_aggression);
        else if (k == "yaw_stability") c.yaw_stability = parse_f(c.yaw_stability);
        else if (k == "steer_control") c.steer_control = parse_f(c.steer_control);
        else if (k == "speed_sustain") c.speed_sustain = parse_f(c.speed_sustain);
        else if (k == "forward_thrust") c.forward_thrust = parse_f(c.forward_thrust);
        else if (k == "exit_snap") c.exit_snap = parse_f(c.exit_snap);
        else if (k == "exit_boost") c.exit_boost = parse_f(c.exit_boost);
        else if (k == "min_speed_kmh") c.min_speed_kmh = parse_f(c.min_speed_kmh);
        else if (k == "max_drift_kmh") c.max_drift_kmh = parse_f(c.max_drift_kmh);
        else if (k == "use_reduce_grip_flag") c.use_reduce_grip_flag = parse_bool(v, c.use_reduce_grip_flag);
        else if (k == "include_motorcycles") c.include_motorcycles = parse_bool(v, c.include_motorcycles);
        else if (k == "show_drift_hud") c.show_drift_hud = parse_bool(v, c.show_drift_hud);
        else if (k == "show_telemetry") c.show_telemetry = parse_bool(v, c.show_telemetry);
    }
    return sanitize_config(c);
}

bool save_config_file(const std::string& path, const DriftConfig& cfg) {
    if (path.empty()) return false;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const std::string data = serialize_config_ini(cfg);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
}

bool load_config_file(const std::string& path, DriftConfig& out_cfg) {
    if (path.empty()) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out_cfg = deserialize_config_ini(ss.str(), make_preset(PresetId::BurnoutParadise));
    return true;
}

DriftTelemetry& telemetry() noexcept {
    return g_telemetry;
}

void set_status_message(const std::string& msg) {
    std::lock_guard<std::mutex> lock(g_status_mutex);
    g_status_msg = msg;
}

std::string get_status_message() {
    std::lock_guard<std::mutex> lock(g_status_mutex);
    return g_status_msg;
}

} // namespace burnout

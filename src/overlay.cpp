#include "overlay.hpp"

#include "config.hpp"
#include "drift_physics.hpp"
#include "game_hooks.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace burnout::overlay {

namespace {

std::atomic<bool> g_stop{false};
std::atomic<bool> g_click_through{true};
HWND g_overlay_hwnd = nullptr;
ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swapchain = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
UINT g_pending_w = 0;
UINT g_pending_h = 0;

const wchar_t* kWindowClass = L"BurnoutDriftVIOverlayClass";

void cleanup_rtv() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
}

void create_rtv() {
    cleanup_rtv();
    if (!g_swapchain || !g_device) return;
    ID3D11Texture2D* back_buffer = nullptr;
    if (SUCCEEDED(g_swapchain->GetBuffer(0, IID_PPV_ARGS(&back_buffer))) && back_buffer) {
        g_device->CreateRenderTargetView(back_buffer, nullptr, &g_rtv);
        back_buffer->Release();
    }
}

bool create_d3d(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    UINT flags = 0;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 2,
        D3D11_SDK_VERSION, &sd, &g_swapchain, &g_device, &got, &g_ctx);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 2,
            D3D11_SDK_VERSION, &sd, &g_swapchain, &g_device, &got, &g_ctx);
    }
    if (FAILED(hr)) return false;

    create_rtv();
    return g_rtv != nullptr;
}

void cleanup_d3d() {
    cleanup_rtv();
    if (g_swapchain) { g_swapchain->Release(); g_swapchain = nullptr; }
    if (g_ctx) { g_ctx->Release(); g_ctx = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!g_click_through.load(std::memory_order_relaxed) && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    switch (msg) {
        case WM_NCHITTEST:
            if (g_click_through.load(std::memory_order_relaxed)) return HTTRANSPARENT;
            break;
        case WM_SIZE:
            if (g_device && wp != SIZE_MINIMIZED) {
                g_pending_w = LOWORD(lp);
                g_pending_h = HIWORD(lp);
            }
            return 0;
        case WM_SYSCOMMAND:
            if ((wp & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

struct FindWndCtx {
    DWORD pid = 0;
    HWND best = nullptr;
    LONG best_area = 0;
};

BOOL CALLBACK enum_game_windows(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<FindWndCtx*>(lp);
    if (hwnd == g_overlay_hwnd) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;

    RECT cr{};
    if (!GetClientRect(hwnd, &cr)) return TRUE;
    const LONG w = cr.right - cr.left;
    const LONG h = cr.bottom - cr.top;
    if (w < 320 || h < 200) return TRUE;
    const LONG area = w * h;
    if (area > ctx->best_area) {
        ctx->best_area = area;
        ctx->best = hwnd;
    }
    return TRUE;
}

HWND find_host_game_window() {
    FindWndCtx ctx{};
    ctx.pid = GetCurrentProcessId();
    EnumWindows(enum_game_windows, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

void set_click_through(HWND hwnd, bool click_through) {
    g_click_through.store(click_through, std::memory_order_relaxed);
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    // WS_EX_LAYERED is mandatory on Windows 10/11 for WS_EX_TRANSPARENT to actually pass mouse clicks through.
    ex |= WS_EX_LAYERED;
    if (click_through) {
        ex |= (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    } else {
        ex &= ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    }
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void apply_burnout_theme() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 10.0f;
    s.ChildRounding = 8.0f;
    s.FrameRounding = 6.0f;
    s.GrabRounding = 6.0f;
    s.PopupRounding = 6.0f;
    s.ScrollbarRounding = 6.0f;
    s.WindowPadding = ImVec2(14.0f, 12.0f);
    s.FramePadding = ImVec2(10.0f, 5.0f);
    s.ItemSpacing = ImVec2(8.0f, 7.0f);
    s.WindowBorderSize = 1.5f;
    s.FrameBorderSize = 0.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg]             = ImVec4(0.07f, 0.07f, 0.09f, 0.92f);
    c[ImGuiCol_ChildBg]              = ImVec4(0.11f, 0.11f, 0.14f, 0.72f);
    c[ImGuiCol_PopupBg]              = ImVec4(0.09f, 0.09f, 0.12f, 0.96f);
    c[ImGuiCol_Border]               = ImVec4(1.00f, 0.42f, 0.08f, 0.65f);
    c[ImGuiCol_FrameBg]              = ImVec4(0.16f, 0.16f, 0.20f, 0.92f);
    c[ImGuiCol_FrameBgHovered]       = ImVec4(0.24f, 0.21f, 0.22f, 0.95f);
    c[ImGuiCol_FrameBgActive]        = ImVec4(0.32f, 0.22f, 0.18f, 1.00f);
    c[ImGuiCol_TitleBg]              = ImVec4(0.10f, 0.08f, 0.08f, 0.98f);
    c[ImGuiCol_TitleBgActive]        = ImVec4(0.16f, 0.09f, 0.05f, 0.98f);
    c[ImGuiCol_CheckMark]            = ImVec4(1.00f, 0.48f, 0.08f, 1.00f);
    c[ImGuiCol_SliderGrab]           = ImVec4(1.00f, 0.44f, 0.06f, 1.00f);
    c[ImGuiCol_SliderGrabActive]     = ImVec4(1.00f, 0.64f, 0.18f, 1.00f);
    c[ImGuiCol_Button]               = ImVec4(0.20f, 0.18f, 0.20f, 0.95f);
    c[ImGuiCol_ButtonHovered]        = ImVec4(0.88f, 0.36f, 0.05f, 0.85f);
    c[ImGuiCol_ButtonActive]         = ImVec4(1.00f, 0.48f, 0.08f, 1.00f);
    c[ImGuiCol_Header]               = ImVec4(0.88f, 0.36f, 0.05f, 0.45f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.95f, 0.42f, 0.08f, 0.65f);
    c[ImGuiCol_HeaderActive]         = ImVec4(1.00f, 0.50f, 0.10f, 0.85f);
    c[ImGuiCol_Separator]            = ImVec4(1.00f, 0.42f, 0.08f, 0.30f);
    c[ImGuiCol_Text]                 = ImVec4(0.96f, 0.96f, 0.98f, 1.00f);
    c[ImGuiCol_TextDisabled]         = ImVec4(0.58f, 0.58f, 0.64f, 1.00f);
}

const char* vehicle_type_label(int vt, UiLanguage lang) {
    if (lang == UiLanguage::Russian) {
        switch (vt) {
            case 0: return "Авто (Car)";
            case 1: return "Самолёт (исключён)";
            case 2: return "Квадроцикл (Quad)";
            case 5: return "Вертолёт (исключён)";
            case 6: return "Дирижабль (исключён)";
            case 7: return "Мотоцикл (Bike)";
            case 8: return "Велосипед (исключён)";
            case 9: case 10: return "Лодка (исключена)";
            case 12: return "Поезд (исключён)";
            default: return "Неизвестно";
        }
    }
    switch (vt) {
        case 0: return "Car";
        case 1: return "Plane (excluded)";
        case 2: return "Quadbike";
        case 5: return "Helicopter (excluded)";
        case 6: return "Blimp (excluded)";
        case 7: return "Motorcycle";
        case 8: return "Bicycle (excluded)";
        case 9: case 10: return "Boat (excluded)";
        case 12: return "Train (excluded)";
        default: return "Unknown";
    }
}

const char* phase_label(int phase, UiLanguage lang) {
    if (lang == UiLanguage::Russian) {
        switch (phase) {
            case 1: return "ДРИФТ";
            case 2: return "ВЫХОД";
            case 3: return "БУСТ!";
            case 4: return "УДАР";
            default: return "ГРИП";
        }
    }
    switch (phase) {
        case 1: return "DRIFTING";
        case 2: return "EXITING";
        case 3: return "EXIT BOOST!";
        case 4: return "IMPACT";
        default: return "GRIP";
    }
}

void draw_drift_hud_pill(const DriftConfig& cfg, float screen_w, float screen_h) {
    if (!cfg.enabled || !cfg.show_drift_hud) return;
    const auto& tel = telemetry();
    const int phase = tel.drift_state.load(std::memory_order_relaxed);
    if (phase != 1 && phase != 3) return;

    const auto lang = static_cast<UiLanguage>(cfg.language);
    const float slip = std::fabs(tel.slip_angle_deg.load(std::memory_order_relaxed));
    const float speed = tel.speed_kmh.load(std::memory_order_relaxed);
    const float charge = tel.drift_charge_sec.load(std::memory_order_relaxed);

    ImGui::SetNextWindowPos(ImVec2(screen_w * 0.5f, screen_h - 110.0f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.76f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 18.0f);
    ImGui::PushStyleColor(ImGuiCol_Border, phase == 3 ? ImVec4(0.20f, 0.92f, 1.0f, 0.95f) : ImVec4(1.0f, 0.48f, 0.08f, 0.95f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##BurnoutDriftPill", nullptr, flags)) {
        if (phase == 3) {
            ImGui::TextColored(ImVec4(0.25f, 0.94f, 1.0f, 1.0f), "  %s  |  %.0f km/h  ",
                               phase_label(phase, lang), speed);
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.14f, 1.0f), "  %s  ", phase_label(phase, lang));
            ImGui::SameLine();
            ImGui::Text("%.0f°  |  %.0f km/h  |  %.1fs  ", slip, speed, charge);
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void draw_menu(DriftConfig& cfg, bool& dirty, bool& menu_open) {
    const auto lang = static_cast<UiLanguage>(cfg.language);
    const bool ru = (lang == UiLanguage::Russian);
    const auto& tel = telemetry();

    ImGui::SetNextWindowSize(ImVec2(460.0f, 650.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(36.0f, 48.0f), ImGuiCond_FirstUseEver);

    const char* title = ru ? "Burnout Drift VI  —  Настройка дрифта###BurnoutDriftMenu"
                           : "Burnout Drift VI  —  Drift Tuning###BurnoutDriftMenu";
    if (!ImGui::Begin(title, &menu_open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    // Header status bar + Language switcher
    const bool ready = tel.hooks_ready.load(std::memory_order_relaxed);
    const ImVec4 dot_col = ready ? ImVec4(0.22f, 0.92f, 0.36f, 1.0f) : ImVec4(1.0f, 0.68f, 0.16f, 1.0f);
    ImGui::TextColored(dot_col, "●");
    ImGui::SameLine();
    ImGui::TextUnformatted(get_status_message().c_str());

    ImGui::SameLine(ImGui::GetWindowWidth() - 96.0f);
    if (ImGui::SmallButton(ru ? "EN" : "RU")) {
        cfg.language = ru ? static_cast<int>(UiLanguage::English) : static_cast<int>(UiLanguage::Russian);
        dirty = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("[RShift]");

    ImGui::Separator();

    // Master Enable
    if (ImGui::Checkbox(ru ? "Включить Burnout-дрифт (все авто)" : "Enable Burnout Drift (All Cars)", &cfg.enabled)) {
        dirty = true;
    }
    ImGui::SameLine(ImGui::GetWindowWidth() - 185.0f);
    if (ImGui::Checkbox(ru ? "HUD заноса" : "Drift HUD Pill", &cfg.show_drift_hud)) {
        dirty = true;
    }

    // Presets grid
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.16f, 1.0f), ru ? "ПРЕСЕТЫ" : "PRESETS");
    constexpr PresetId kPresets[] = {
        PresetId::BurnoutParadise,
        PresetId::StreetDrift,
        PresetId::WideSweeper,
        PresetId::TougeGripDrift,
        PresetId::ChaosArcade,
    };
    for (int i = 0; i < 5; ++i) {
        if (i == 3) {
            // second row
        } else if (i > 0) {
            ImGui::SameLine();
        }
        const bool selected = (cfg.preset == static_cast<int>(kPresets[i]));
        if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.92f, 0.38f, 0.06f, 0.95f));
        if (ImGui::Button(preset_name(kPresets[i], lang))) {
            const int saved_lang = cfg.language;
            const bool saved_en = cfg.enabled;
            const bool saved_hud = cfg.show_drift_hud;
            const bool saved_tel = cfg.show_telemetry;
            const int saved_pol = cfg.steer_polarity;
            const bool saved_bikes = cfg.include_motorcycles;
            cfg = make_preset(kPresets[i]);
            cfg.language = saved_lang;
            cfg.enabled = saved_en;
            cfg.show_drift_hud = saved_hud;
            cfg.show_telemetry = saved_tel;
            cfg.steer_polarity = saved_pol;
            cfg.include_motorcycles = saved_bikes;
            dirty = true;
        }
        if (selected) ImGui::PopStyleColor();
    }

    ImGui::Spacing();
    ImGui::Separator();

    // Modes
    ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.16f, 1.0f), ru ? "УПРАВЛЕНИЕ И ВХОД В ЗАНОС" : "INITIATION & STEERING");
    const char* init_items_en[] = {"Hybrid (Burnout: Brake/HB or hard steer)", "Brake / Handbrake only", "Steer-to-Drift (arcade)"};
    const char* init_items_ru[] = {"Гибрид (Burnout: тормоз/ручник или руль)", "Только тормоз / ручник", "От поворота руля (аркада)"};
    if (ImGui::Combo(ru ? "Вход в дрифт" : "Initiation Mode", &cfg.initiation_mode,
                     ru ? init_items_ru : init_items_en, 3)) {
        cfg.preset = static_cast<int>(PresetId::Custom);
        dirty = true;
    }

    const char* pol_items_en[] = {"Auto-Detect (recommended)", "Normal (+ = Left)", "Inverted (- = Left)"};
    const char* pol_items_ru[] = {"Автоопределение (рекомендуется)", "Обычная (+ = Влево)", "Инверсия (- = Влево)"};
    if (ImGui::Combo(ru ? "Полярность руля" : "Steer Polarity", &cfg.steer_polarity,
                     ru ? pol_items_ru : pol_items_en, 3)) {
        dirty = true;
    }

    ImGui::Spacing();
    ImGui::Separator();

    // Physics Tuning Sliders
    ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.16f, 1.0f), ru ? "ФИЗИКА ДРИФТА" : "DRIFT PHYSICS");
    auto slider = [&](const char* label, float* val, float lo, float hi, const char* fmt, const char* tip) {
        if (ImGui::SliderFloat(label, val, lo, hi, fmt)) {
            cfg.preset = static_cast<int>(PresetId::Custom);
            dirty = true;
        }
        if (ImGui::IsItemHovered() && tip) {
            ImGui::SetTooltip("%s", tip);
        }
    };

    slider(ru ? "Целевой угол" : "Target Drift Angle", &cfg.target_angle_deg, 15.0f, 62.0f, "%.0f deg",
           ru ? "Комфортный угол заноса. 32-42° — стиль Burnout Paradise."
              : "Sweet-spot sideways angle. 32-42 deg feels like Burnout Paradise.");
    slider(ru ? "Агрессивность входа" : "Entry Aggression", &cfg.entry_aggression, 0.2f, 2.5f, "%.2fx",
           ru ? "Как быстро корма уходит в занос." : "How eagerly the tail kicks out into a drift.");
    slider(ru ? "Антиразворот (стаб.)" : "Yaw Stability (Anti-Spin)", &cfg.yaw_stability, 0.2f, 2.5f, "%.2fx",
           ru ? "Удерживает машину от разворота в кювет." : "Prevents spinning out into ditches.");
    slider(ru ? "Контроль в заносе" : "Mid-Drift Steer Control", &cfg.steer_control, 0.2f, 2.5f, "%.2fx",
           ru ? "Сильнее закручивать или выравнивать дугу рулём." : "How strongly steering tightens or widens the arc.");
    slider(ru ? "Сохранение скорости" : "Speed Sustain", &cfg.speed_sustain, 0.0f, 1.5f, "%.2f",
           ru ? "Не даёт машине терять скорость боком." : "Prevents scrubbing speed during long drifts.");
    slider(ru ? "Тяга вперёд" : "Forward Thrust Assist", &cfg.forward_thrust, 0.0f, 1.5f, "%.2f",
           ru ? "Помощь тягой для внедорожников, фур и слабых авто." : "Helps SUVs, vans, and slow cars hold huge slides.");
    slider(ru ? "Выход / выравнивание" : "Exit Snap Smoothness", &cfg.exit_snap, 0.2f, 2.5f, "%.2fx",
           ru ? "Насколько плавно машина выравнивается на выходе." : "How cleanly the car straightens out on exit.");
    slider(ru ? "Буст на выходе" : "Exit Boost Strength", &cfg.exit_boost, 0.0f, 2.0f, "%.2f",
           ru ? "Рывок в стиле Burnout после долгого дрифта." : "Burnout-style surge boost after a sustained drift.");
    slider(ru ? "Мин. скорость входа" : "Min Drift Speed", &cfg.min_speed_kmh, 15.0f, 80.0f, "%.0f km/h",
           ru ? "Минимальная скорость для начала заноса." : "Minimum speed required to start drifting.");
    slider(ru ? "Макс. скорость тяги" : "Max Assist Speed", &cfg.max_drift_kmh, 120.0f, 360.0f, "%.0f km/h",
           ru ? "Верхний предел скорости для ассистента тяги." : "Upper speed cap for thrust & exit boost.");

    ImGui::Spacing();
    if (ImGui::Checkbox(ru ? "Режим сниж. сцепления (дым шин)" : "Reduce-Grip Assist (tire smoke)", &cfg.use_reduce_grip_flag)) {
        dirty = true;
    }
    ImGui::SameLine();
    if (ImGui::Checkbox(ru ? "Мотоциклы" : "Motorcycles", &cfg.include_motorcycles)) {
        dirty = true;
    }

    ImGui::Spacing();
    ImGui::Separator();

    // Action buttons
    if (ImGui::Button(ru ? "Сохранить" : "Save Config")) {
        if (save_config_file(hooks::config_path(), cfg)) {
            hooks::log_line("Saved config to %s", hooks::config_path().c_str());
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(ru ? "Сброс (Burnout)" : "Reset Defaults")) {
        const int saved_lang = cfg.language;
        cfg = make_preset(PresetId::BurnoutParadise);
        cfg.language = saved_lang;
        dirty = true;
    }
    ImGui::SameLine();
    if (ImGui::Checkbox(ru ? "Телеметрия" : "Telemetry", &cfg.show_telemetry)) {
        dirty = true;
    }

    if (cfg.show_telemetry) {
        ImGui::BeginChild("##TelBox", ImVec2(0, 118.0f), true);
        const int vt = tel.vehicle_type.load(std::memory_order_relaxed);
        const int phase = tel.drift_state.load(std::memory_order_relaxed);
        const int ssign = tel.detected_steer_sign.load(std::memory_order_relaxed);
        ImGui::Text("%s: %s   |   %s: %d/%d",
                    ru ? "Транспорт" : "Vehicle",
                    tel.in_vehicle.load(std::memory_order_relaxed) ? vehicle_type_label(vt, lang) : (ru ? "Пешком" : "On foot"),
                    ru ? "Колёса" : "Wheels",
                    tel.grounded_wheels.load(std::memory_order_relaxed),
                    tel.total_wheels.load(std::memory_order_relaxed));
        ImGui::Text("%s: %s   |   %.0f km/h   |   %.1f° -> %.1f°",
                    ru ? "Статус" : "Phase",
                    phase_label(phase, lang),
                    tel.speed_kmh.load(std::memory_order_relaxed),
                    tel.slip_angle_deg.load(std::memory_order_relaxed),
                    tel.target_angle_deg.load(std::memory_order_relaxed));
        ImGui::Text("Steer: %+.2f  Gas: %.2f  Brake: %.2f  HB: %.2f",
                    tel.steer_input.load(std::memory_order_relaxed),
                    tel.throttle_input.load(std::memory_order_relaxed),
                    tel.brake_input.load(std::memory_order_relaxed),
                    tel.handbrake_input.load(std::memory_order_relaxed));
        ImGui::Text("Pol: %s  |  Yaw: %+.0f dps  |  Ticks: %llu  |  Sig: %u/%u",
                    ssign == 0 ? "auto..." : (ssign > 0 ? "+1" : "-1"),
                    tel.yaw_rate_dps.load(std::memory_order_relaxed),
                    static_cast<unsigned long long>(tel.ticks_processed.load(std::memory_order_relaxed)),
                    tel.patterns_found.load(std::memory_order_relaxed),
                    tel.patterns_total.load(std::memory_order_relaxed));
        ImGui::EndChild();
    }

    ImGui::End();
}

} // namespace

void request_stop() noexcept {
    g_stop.store(true, std::memory_order_release);
}

void run_loop() {
    g_stop.store(false, std::memory_order_release);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        kWindowClass,
        L"BurnoutDriftVI",
        WS_POPUP,
        0, 0, 1280, 720,
        nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        hooks::log_line("Overlay window creation failed (%lu)", GetLastError());
        UnregisterClassW(kWindowClass, wc.hInstance);
        return;
    }
    g_overlay_hwnd = hwnd;

    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    const MARGINS margins = {-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    if (!create_d3d(hwnd)) {
        hooks::log_line("Overlay D3D11 init failed");
        DestroyWindow(hwnd);
        g_overlay_hwnd = nullptr;
        UnregisterClassW(kWindowClass, wc.hInstance);
        return;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // Do not pollute working dir with imgui.ini
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    // Load Segoe UI with Cyrillic glyph support so both EN and RU render crisply.
    const char* font_path = "C:\\Windows\\Fonts\\segoeui.ttf";
    if (GetFileAttributesA(font_path) != INVALID_FILE_ATTRIBUTES) {
        io.Fonts->AddFontFromFileTTF(font_path, 16.0f, nullptr, io.Fonts->GetGlyphRangesCyrillic());
    } else {
        io.Fonts->AddFontDefault();
    }

    apply_burnout_theme();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_ctx);

    // Stay completely hidden until the game window is focused and content needs to be drawn.
    ShowWindow(hwnd, SW_HIDE);

    bool menu_open = false;
    bool prev_rshift = false;
    bool prev_esc = false;
    bool dirty = false;
    ULONGLONG last_dirty_ms = 0;
    HWND last_game_hwnd = nullptr;
    RECT last_rect{};
    bool window_shown = false;
    bool menu_shown = false;

    DriftConfig cfg = get_active_config();
    MSG msg{};

    while (!g_stop.load(std::memory_order_acquire)) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                g_stop.store(true, std::memory_order_release);
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (g_stop.load(std::memory_order_acquire)) break;

        HWND game_hwnd = find_host_game_window();
        if (game_hwnd) last_game_hwnd = game_hwnd;

        const HWND fg = GetForegroundWindow();
        const bool host_focused = game_hwnd && !IsIconic(game_hwnd) && (fg == game_hwnd || fg == hwnd);

        // Edge-triggered Right Shift toggle (only while game or menu is focused!)
        const bool rshift_down = (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
        const bool esc_down = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        bool want_toggle = false;
        if (host_focused && rshift_down && !prev_rshift) {
            want_toggle = true;
        }
        if (menu_open && fg == hwnd && esc_down && !prev_esc) {
            want_toggle = true;
        }
        prev_rshift = rshift_down;
        prev_esc = esc_down;

        const bool prev_open = menu_open;
        if (want_toggle) {
            menu_open = !menu_open;
        }

        // Track game window geometry cleanly (works in windowed & borderless fullscreen).
        if (game_hwnd && !IsIconic(game_hwnd)) {
            RECT cr{};
            POINT tl{0, 0};
            if (GetClientRect(game_hwnd, &cr) && ClientToScreen(game_hwnd, &tl)) {
                RECT wr{tl.x, tl.y, tl.x + cr.right, tl.y + cr.bottom};
                if (wr.left != last_rect.left || wr.top != last_rect.top ||
                    wr.right != last_rect.right || wr.bottom != last_rect.bottom) {
                    last_rect = wr;
                    SetWindowPos(hwnd, HWND_TOPMOST, wr.left, wr.top,
                                 std::max<LONG>(100, wr.right - wr.left),
                                 std::max<LONG>(100, wr.bottom - wr.top),
                                 SWP_NOACTIVATE);
                }
            }
        }

        if (g_pending_w != 0 && g_pending_h != 0) {
            cleanup_rtv();
            g_swapchain->ResizeBuffers(0, g_pending_w, g_pending_h, DXGI_FORMAT_UNKNOWN, 0);
            g_pending_w = 0;
            g_pending_h = 0;
            create_rtv();
        }

        const int phase = telemetry().drift_state.load(std::memory_order_relaxed);
        const bool show_pill = host_focused && cfg.enabled && cfg.show_drift_hud && (phase == 1 || phase == 3);
        const bool show_menu = host_focused && menu_open;
        const bool has_content = show_menu || show_pill;

        // Completely hide the overlay window when unfocused or idle so it can never swallow clicks.
        if (!has_content) {
            if (menu_shown || !g_click_through.load(std::memory_order_relaxed)) {
                set_click_through(hwnd, true);
                menu_shown = false;
            }
            if (window_shown) {
                ShowWindow(hwnd, SW_HIDE);
                window_shown = false;
            }
            if (prev_open && !menu_open && fg == hwnd && last_game_hwnd && IsWindow(last_game_hwnd)) {
                SetForegroundWindow(last_game_hwnd);
            }
            Sleep(16);
            continue;
        }

        if (show_menu != menu_shown) {
            menu_shown = show_menu;
            if (show_menu) {
                set_click_through(hwnd, false);
                ShowWindow(hwnd, SW_SHOW);
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
                SetForegroundWindow(hwnd);
                window_shown = true;
            } else {
                set_click_through(hwnd, true);
                if (prev_open && !menu_open && last_game_hwnd && IsWindow(last_game_hwnd)) {
                    SetForegroundWindow(last_game_hwnd);
                }
            }
        } else if (!window_shown) {
            set_click_through(hwnd, !show_menu);
            ShowWindow(hwnd, show_menu ? SW_SHOW : SW_SHOWNOACTIVATE);
            window_shown = true;
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        io.MouseDrawCursor = show_menu;

        if (show_pill) {
            draw_drift_hud_pill(cfg, io.DisplaySize.x, io.DisplaySize.y);
        }
        if (show_menu) {
            const bool open_before = menu_open;
            draw_menu(cfg, dirty, menu_open);
            if (open_before && !menu_open) {
                menu_shown = false;
                set_click_through(hwnd, true);
                if (!show_pill) {
                    ShowWindow(hwnd, SW_HIDE);
                    window_shown = false;
                }
                if (last_game_hwnd && IsWindow(last_game_hwnd)) {
                    SetForegroundWindow(last_game_hwnd);
                }
            }
        }

        if (dirty) {
            set_active_config(cfg);
            last_dirty_ms = GetTickCount64();
            dirty = false;
        }
        // Debounced auto-save after slider drags
        if (last_dirty_ms != 0 && (GetTickCount64() - last_dirty_ms) > 450) {
            save_config_file(hooks::config_path(), cfg);
            last_dirty_ms = 0;
        }

        ImGui::Render();
        const float clear_col[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear_col);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swapchain->Present(has_content ? 1 : 0, 0);
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    cleanup_d3d();
    DestroyWindow(hwnd);
    g_overlay_hwnd = nullptr;
    UnregisterClassW(kWindowClass, wc.hInstance);
}

} // namespace burnout::overlay

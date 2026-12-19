#pragma once

namespace burnout::overlay {

// Runs the external transparent D3D11 + Dear ImGui overlay loop on its own thread.
// Zero hooks on dxgi.dll / d3d12.dll — 100% compatible with DLSS FG, MFG-Unlocker, FSR FG, XeSS FG, and HDR.
// Press Right Shift in-game to toggle the settings menu.
void run_loop();
void request_stop() noexcept;

} // namespace burnout::overlay

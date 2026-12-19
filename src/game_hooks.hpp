#pragma once

#include <string>

namespace burnout::hooks {

// Resolves verified GTA VI 1.0.2.1 patterns inside the mapped image and installs the
// per-vehicle physics hook. Safe to retry until VODKA finishes mapping the title.
bool try_initialize();
bool is_initialized() noexcept;
void shutdown() noexcept;

// Path helpers (portable: beside BurnoutDriftVI.dll, falling back to %LOCALAPPDATA%\BurnoutDriftVI)
void init_paths(void* module_handle);
const std::string& config_path() noexcept;
const std::string& log_path() noexcept;
void log_line(const char* fmt, ...);

} // namespace burnout::hooks

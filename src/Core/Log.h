#pragma once

#include <string>

namespace Core::Log {

// Настраивает spdlog: консоль + файл.
// filePath — путь к файлу лога, например "logs/sham.log".
// level    — trace/debug/info/warn/error/critical.
// Вызывать один раз при старте приложения (до любых spdlog::info).
void Init(const std::string& filePath, const std::string& level);

// Принудительно сбросить буферы на диск (на случай аварийного выхода).
void Flush();

} // namespace Core::Log
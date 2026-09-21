#pragma once

#include <filesystem>

namespace Core::Platform {

// Абсолютный путь к текущему исполняемому файлу.
// Пусто, если ОС не дала его узнать (крайне редко).
std::filesystem::path ExecutablePath();

// Папка, в которой лежит exe. Если путь получить не удалось — cwd.
std::filesystem::path ExecutableDir();

} // namespace Core::Platform
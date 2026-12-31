#pragma once

#include "Core/Platform.h"

#include <string>
#include <system_error>

namespace Core {

// Проверка одиночного экземпляра приложения.
//
// Windows: создаёт именованный мьютекс "Local\\SmartHamSingleInstance".
//           Если мьютекс уже существует — другой экземпляр запущен.
// POSIX: создаёт блокировочный файл <exe_dir>/.sham.lock.
//        Если файл существует — другой экземпляр запущен.
//
// Вызывать AcquireSingleInstance() до инициализации остальных систем,
// ReleaseSingleInstance() — из Shutdown().

// Возвращает true, если экземпляр единственный и мьютекс/файл заблокирован.
// Вызывать до инициализации остальных систем.
bool AcquireSingleInstance();

// Освобождает мьютекс/файл. Вызывать из Shutdown().
void ReleaseSingleInstance();

} // namespace Core

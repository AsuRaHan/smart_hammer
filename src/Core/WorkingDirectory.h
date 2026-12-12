#pragma once

#include <filesystem>
#include <string>

#include "Core/Platform.h"

#include <nlohmann/json.hpp>

namespace Core {

// --- Управление рабочей директорией процесса (Windows: SetCurrentDirectory) ---
//
// Идея фичи: у приложения есть два уровня директорий.
//   - exeDir  — «дом» (папка со SHam.exe). Стабильный, не зависит от CWD.
//             Привязаны конфиг, чаты, логи, веб-интерфейс → не теряются при
//             смене рабочей директории.
//   - CWD     — рабочая директория агента. Изменяется в любой момент через
//             SetWorkingDirectory(). Инструменты агента (read_file, write_file,
//             list_dir и т.д.) резолвят относительные пути через
//             std::filesystem::current_path(), поэтому они автоматически
//             переключаются на другой проект.
//
// Все пути, которые мы храним в WorkingDirectory, уже резолвлены относительно
// exeDir (домашняя директория). Это значит, что даже после смены рабочей
// директории конфиг/чаты/лог/веб-интерфейс остаются на месте.

class WorkingDirectory {
public:
    WorkingDirectory() = default;

    // Путь к папке со SHam.exe. Определяется один раз — относительно текущего
    // каталога запуска и имени самого exe. Это наш «дом».
    std::filesystem::path ExeDir() const { return m_exeDir; }

    // Текущая рабочая директория процесса.
    std::filesystem::path CurrentDir() const { return std::filesystem::current_path(); }

    // Путь «дома» относительно CWD. Если мы находимся в доме — пустая строка.
    std::filesystem::path HomeRelToCurrent() const {
        try {
            return std::filesystem::absolute(m_exeDir).lexically_relative(
                std::filesystem::current_path());
        } catch (...) {
            return {};
        }
    }

    // Чтение из уже загруженного JSON-дерева (без второго чтения файла).
    // Возвращает true, если working_directory задан и успешно применён.
    bool ApplyFromConfigJson(const nlohmann::json& config,
                             const std::filesystem::path& home) const;

    // Применяет app.working_directory из конфига (если там что-то задано).
    // Возвращает true, если путь успешно применён.
    //
    // Правило дефолта: если в конфиге working_directory пуст (или ключа нет),
    // рабочая директория = CWD процесса (обычно это папка с exe = свой проект).
    bool ApplyFromConfig(const std::filesystem::path& home) const;

    // Устанавливает рабочую директорию.
    //
    // Параметры:
    //   target  — относительный путь от «дома» (например, "F:/work/myapp"),
    //             либо абсолютный путь, либо "" (вернуть CWD как было).
    //   home    — путь «дома» (exeDir).
    //
    // Возвращает true, если директория создана/существует и CWD успешно
    // изменён. Ложь — если путь пуст, не существует, выходит за пределы дома
    // (содержит "..") или не является директорией.
    bool Set(const std::string& target,
             const std::filesystem::path& home) const;

    // Возвращает строковое представление текущей рабочей директории.
    // Путь приводится к UTF-8 через std::filesystem.
    std::string ToUtf8() const;

private:
    const std::filesystem::path m_exeDir = Platform::ExecutableDir();  // «дом» приложения
};

} // namespace Core

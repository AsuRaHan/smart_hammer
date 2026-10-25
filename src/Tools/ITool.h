#pragma once

#include <string>

#include <nlohmann/json.hpp>

namespace SHam::Systems {

class ITool {
public:
    virtual ~ITool() = default;

    // Имя инструмента в вызовах модели (например, "read_file").
    virtual std::string getName() const = 0;

    // Описание «когда и зачем использовать» для модели.
    virtual std::string getDescription() const = 0;

    // JSON-схема параметров (OpenAI function-tools format).
    virtual nlohmann::json getParameters() const = 0;

    // Самище: аргументы (JSON) → строка результата.
    // TODO: снять const — у тулов в будущем может появиться кэш/состояние.
    virtual std::string execute(const nlohmann::json& args) const = 0;
};

// ---------------------------------------------------------------------------
// UTF-8-аудит.
//
// nlohmann/json 3.12 в strict mode (дефолтный dump/parse) падает с
// type_error.316 "incomplete UTF-8 string" на строке, обрыв которой стоит
// посреди многобайтового символа (например, 0xD1 без лидирующего 0xD0).
// Эти хелперы ловят обрыв ДО того, как строка попадёт в json, и показывают
// точный индекс первого некорректного байта в логе.
//
// Всё inline: функции короткие, а header уже включается в каждом туле, поэтому
// отдельного .cpp не нужно (избегаем проблем линковки/ODR между TU).
// ---------------------------------------------------------------------------

// true, если строка — валидный UTF-8/ASCII. badIndex = индекс первого
// некорректного байта (или std::string::npos, если всё ок).
inline bool IsValidUtf8(const std::string& s, std::size_t& badIndex) {
    badIndex = std::string::npos;
    std::size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);

        std::size_t bytes;
        unsigned int codepoint;
        if ((c >> 7) == 0) {                 // 0xxxxxxx — ASCII
            bytes = 1; codepoint = c;
        } else if ((c >> 5) == 0x6) {         // 110xxxxx — 2 bytes
            bytes = 2; codepoint = c & 0x1F;
        } else if ((c >> 4) == 0xE) {         // 1110xxxx — 3 bytes
            bytes = 3; codepoint = c & 0x0F;
        } else if ((c >> 3) == 0x1E) {        // 11110xxx — 4 bytes
            bytes = 4; codepoint = c & 0x07;
        } else {
            // Лидирующий байт не распознаётся — обрыв или мусор.
            badIndex = i;
            return false;
        }

        // Следующие bytes должны быть continuation (10xxxxxx).
        for (std::size_t k = 1; k < bytes; ++k) {
            if (i + k >= s.size()) { badIndex = i + k; return false; }
            unsigned char cb = static_cast<unsigned char>(s[i + k]);
            if ((cb >> 6) != 0x2) { badIndex = i + k; return false; }
        }

        // Проверка диапазона code point.
        if (bytes > 1 && codepoint > 0x10FFFF) { badIndex = i; return false; }
        if (bytes > 1 && (codepoint & 0xC0) == 0x80) { badIndex = i; return false; }  // overlong

        i += bytes;
    }
    return true;
}

// ---------------------------------------------------------------------------
// NOTE: Preview/SanitizeUtf8 намеренно НЕ вынесены сюда.
//
// Preview и SanitizeUtf8 уже определены в анонимных namespace'ах .cpp-файлов
// (LlmClient.cpp, GitHubTool.cpp, RunCommandTool.cpp, ReadFileTool.cpp),
// которые лежат в namespace SHam::Systems. Если вынести их сюда, вызов в
// этих .cpp станет неоднозначным (C2668): два определения Preview/
// SanitizeUtf8 в SHam::Systems.
//
// Здесь живёт только IsValidUtf8 — единственная UTF8-утилита, которой
// нет в других .cpp. Потребителю Preview (MemoryTool.cpp) добавлена локально.
// ---------------------------------------------------------------------------

} // namespace SHam::Systems

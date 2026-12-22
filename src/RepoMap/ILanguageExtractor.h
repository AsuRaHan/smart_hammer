#pragma once

#include <string>
#include <string_view>
#include <atomic>

namespace SHam::Systems::RepoMap {

/// Нормализует путь: все разделители слэша (/ и \) сводятся к обратному слэшу (\)
/// и удаляются дублирующиеся завершающие разделители. Это позволяет сравнивать
/// пути независимо от того, как они были записаны (Windows или Unix-стиль).
std::string NormalizePathForMatching(const std::string& path);

/// Возвращает true, если путь filePath находится в директории dir (или совпадает с ней).
/// Оба пути нормализуются к обратным слэшам. Для пустого dir — всегда true.
bool PathContainsDir(const std::string& filePath, const std::string& dir);

/// Интерфейс экстрактора содержимого одного языкового файла.
struct ILanguageExtractor {
    virtual ~ILanguageExtractor() = default;

    /// Уникальное имя экстрактора (например "cpp").
    virtual std::string name() const = 0;

    /// Рендер Aider-style в строку для указанного пути.
    /// maxTokens — грубое ограничение на число токенов (~5 символов/токен).
    virtual std::string render(const std::string& path, int maxTokens) const = 0;

    /// Отметить экстрактор как устаревший (данные нужно пересобрать).
    virtual void invalidate() = 0;

    /// true, если экстрактор валиден (данные собраны и актуальны).
    virtual bool isValid() const = 0;

    /// Число собранных записей (Entry).
    virtual size_t entryCount() const = 0;
};

inline std::string NormalizePathForMatching(const std::string& path) {
    std::string out;
    out.reserve(path.size());
    for (const char c : path) {
        if (c == '/' || c == '\\') out += '\\';
        else out += c;
    }
    while (!out.empty() && out.back() == '\\') out.pop_back();
    return out;
}

inline bool PathContainsDir(const std::string& filePath, const std::string& dir) {
    const std::string base = NormalizePathForMatching(dir);
    const std::string file = NormalizePathForMatching(filePath);
    if (base.empty()) return true;
    if (file.size() < base.size()) return false;
    if (file.compare(0, base.size(), base) != 0) return false;
    return file.size() == base.size() || file[base.size()] == '\\';
}

}  // namespace SHam::Systems::RepoMap

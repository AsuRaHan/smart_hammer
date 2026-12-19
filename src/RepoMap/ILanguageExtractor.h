#pragma once

#include <string>
#include <atomic>

namespace SHam::Systems::RepoMap {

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

}  // namespace SHam::Systems::RepoMap

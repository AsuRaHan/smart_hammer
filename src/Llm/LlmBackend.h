#pragma once

// ============================================================================
// LlmBackend.h — контракт «как говорить с моделью».
//
// LlmBackend скрывает ФОРМАТ API (OpenAI-compatible, Anthropic, generic).
// Наружу торчат только четыре операции. Всё остальное (сборка контекста,
// тримминг, парсинг SSE, запуск инструментов) — отдельные классы.
//
// TODO(impl): реализовать интерфейс в backends/*.
// TODO(impl): покрыть тестами сравнение тела запроса с эталоном из LlmClient.
// ============================================================================

#include "Llm/LlmTypes.h"

#include <string>
#include <string_view>
#include <vector>

namespace SHam::Llm {

class LlmBackend {
public:
    virtual ~LlmBackend() = default;

    // Короткое имя бэкенда для логов и конфига ("openai", "anthropic", "generic").
    virtual std::string_view Name() const = 0;

    // Стримит ответ модели. Вызывает cb для каждого Chunk.
    // Возвращает false, если поток не удалось установить (сеть/парсинг/HTTP).
    // Ошибка — в outError.
    virtual bool StreamChat(const Request&     req,
                             const StreamCallback& cb,
                             std::string&       outError) = 0;

    // Точное число токенов промпта. Для llama.cpp: POST chatPath с max_tokens=1
    // и stream=false, читаем usage.prompt_tokens.
    virtual TokenCount CountTokens(const Request& req) = 0;

    // Список доступных моделей (для UI-выбора). Пустой вектор, если эндпоинта нет.
    virtual std::vector<std::string> ListModels() = 0;
};

} // namespace SHam::Llm

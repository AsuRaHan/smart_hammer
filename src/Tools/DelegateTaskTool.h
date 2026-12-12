#pragma once

#include "Core/EventBus.h"
#include "Llm/LlmEngine.h"
#include "Llm/LlmEngineFactory.h"
#include "Tools/ITool.h"

#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

namespace SHam::Systems {

// Инструмент делегирования подзадачи изолированному субагенту («ребёнку»).
//
// Как работает:
//   1. Запускает временный LlmEngine с чистой историей (без ChatStore, чтобы
//      промежуточные шаги субагента не засоряли основной чат).
//   2. Даёт субагенту доступ ко всем локальным инструментам (включая общую
//      долговременную память MemoryTool), КРОМЕ самого delegate_task
//      (защита от бесконечной рекурсии).
//   3. Пробрасывает в EventBus события ChatToolCall / ChatToolResult (чтобы в UI
//      было видно, какие файлы читает и правит субагент), но НЕ шлёт ChatDelta
//      (чтобы текст субагента не смешивался с ответом главного агента).
//   4. Возвращает родителю только чистый финальный отчёт.
class DelegateTaskTool final : public ITool {
public:
    DelegateTaskTool(SHam::Llm::EngineConfig             baseConfig,
                      std::vector<std::shared_ptr<ITool>> sharedTools,
                      Core::EventBus*                     events,
                      std::stop_token                     stopToken,
                      const std::string&                  activeClientId,
                      const std::string&                  activeChatId);

    std::string    getName() const override;
    std::string    getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string    execute(const nlohmann::json& args) const override;

private:
    SHam::Llm::EngineConfig             m_baseConfig;
    std::vector<std::shared_ptr<ITool>> m_sharedTools;
    Core::EventBus*                     m_events = nullptr;
    std::stop_token                     m_stopToken;
    std::string                         m_activeClientId;
    std::string                         m_activeChatId;
};

} // namespace SHam::Systems

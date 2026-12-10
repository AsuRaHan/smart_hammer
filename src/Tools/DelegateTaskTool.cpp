#include "Tools/DelegateTaskTool.h"

#include <spdlog/spdlog.h>
#include <utility>

namespace SHam::Systems {

DelegateTaskTool::DelegateTaskTool(SHam::Llm::EngineConfig             baseConfig,
                                   std::vector<std::shared_ptr<ITool>> sharedTools,
                                   Core::EventBus*                     events,
                                   std::stop_token                     stopToken,
                                   const std::string*                  activeClientId,
                                   const std::string*                  activeChatId)
    : m_baseConfig(std::move(baseConfig)),
      m_sharedTools(std::move(sharedTools)),
      m_events(events),
      m_stopToken(std::move(stopToken)),
      m_activeClientId(activeClientId),
      m_activeChatId(activeChatId)
{
}

std::string DelegateTaskTool::getName() const { return "delegate_task"; }

std::string DelegateTaskTool::getDescription() const {
    return
        "Делегирует изолированную подзадачу субагенту-исполнителю с чистым контекстом.\n"
        "Субагент имеет доступ ко всем инструментам проекта (read_file, edit_file, write_file, "
        "search_text, file_glob_search, run_command, memory и др.), выполняет всю черновую работу "
        "в своём отдельном окне контекста и возвращает тебе только готовый краткий отчёт.\n"
        "\n"
        "КОГДА ИСПОЛЬЗОВАТЬ:\n"
        "  1. Нужно написать новый класс/модуль или сделать крупную правку — делегируй реализацию, "
        "чтобы не забивать свой контекст простынями кода.\n"
        "  2. После написания кода можно вызвать второго субагента с задачей: "
        "«Проверь изменения в файлах X, Y на баги и запусти сборку».\n"
        "  3. Нужно перелопатить много файлов в поисках нужной логики (разведка по коду).\n"
        "\n"
        "КАК СТАВИТЬ ЗАДАЧУ:\n"
        "  - Формулируй 'task' максимально конкретно: укажи точные пути к файлам, имена классов "
        "и ожидаемый результат.\n"
        "  - В 'context' передай важные детали из текущего диалога (субагент НЕ видит твою историю чата!).\n"
        "  - Не делегируй тривиальные действия (прочитать 1 файл быстрее самому).";
}

nlohmann::json DelegateTaskTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"task", {
                {"type", "string"},
                {"description", "Чёткое ТЗ для субагента: что именно нужно сделать, какие файлы изучить или изменить."}
            }},
            {"context", {
                {"type", "string"},
                {"description", "Опциональный контекст из основного диалога (пути, архитектурные ограничения, решения), необходимый для выполнения задачи."}
            }},
            {"max_steps", {
                {"type", "integer"},
                {"description", "Лимит шагов инструментов для субагента (1..25, по умолчанию 15)."}
            }}
        }},
        {"required", nlohmann::json::array({"task"})}
    };
}

std::string DelegateTaskTool::execute(const nlohmann::json& args) const {
    if (!args.is_object() || !args.contains("task") || !args.at("task").is_string()) {
        return "Error: 'task' parameter is required and must be a string.";
    }

    const std::string task = args.at("task").get<std::string>();
    if (task.empty()) {
        return "Error: 'task' must not be empty.";
    }

    const std::string context = args.value("context", std::string{});
    int maxSteps = args.value("max_steps", 15);
    if (maxSteps < 1) maxSteps = 1;
    if (maxSteps > 25) maxSteps = 25;

    spdlog::info("[DelegateTaskTool] Spawning sub-agent (max_steps={}): {}",
                 maxSteps, task.substr(0, 120));

    // 1. Настраиваем изолированный конфиг субагента
    SHam::Llm::EngineConfig subCfg = m_baseConfig;
    subCfg.maxToolIterations = maxSteps;
    subCfg.temperature       = std::min(subCfg.temperature, 0.35); // более сфокусированная работа
    subCfg.vision            = false;
    subCfg.loopDetectorEnabled = m_baseConfig.loopDetectorEnabled;
    subCfg.maxReasoningChars   = m_baseConfig.maxReasoningChars;
    subCfg.systemPrompt =
        "Ты — автономный субагент-исполнитель проекта Smart Hammer.\n"
        "Тебе поручена конкретная подзадача от основного агента. У тебя чистый контекст.\n"
        "ЖЁСТКИЕ ПРАВИЛА:\n"
        "  1. ЗАПРЕЩЕНО делать обзорную разведку проекта (НЕ читай config.json, agent.md, "
        "НЕ вызывай list_dir('.') и НЕ делай общий memory recall, если об этом прямо не сказано в задаче).\n"
        "  2. Выполняй ТОЛЬКО то, что указано в блоке ЗАДАЧА, за минимальное число шагов.\n"
        "  3. НЕ коммить и НЕ пушь в git.\n"
        "  4. Когда задача выполнена, сразу выдай лаконичный структурированный отчёт для основного агента.";

    // 2. Копируем инструменты, исключая сам delegate_task (защита от рекурсии)
    std::vector<std::shared_ptr<ITool>> subTools;
    subTools.reserve(m_sharedTools.size());
    for (const auto& t : m_sharedTools) {
        if (t && t->getName() != getName()) {
            subTools.push_back(t);
        }
    }

    // 3. Создаём временный движок БЕЗ ChatStore (m_store остаётся nullptr!)
    auto subEngine = SHam::Llm::LlmEngineFactory::Create(
        subCfg, std::move(subTools), /*mcpClients=*/{}, m_stopToken);

    if (!subEngine) {
        return "Error: failed to create sub-agent engine.";
    }

    // Пробрасываем вызовы инструментов в EventBus с пометкой [subagent], чтобы в UI
    // было видно прогресс, но НЕ пробрасываем ChatDelta (текст стрима).
    subEngine->SetHandlers(
        nullptr,
        [this](const Events::ChatToolCall& c) {
            if (!m_events) return;
            Events::ChatToolCall tagged = c;
            tagged.name = "subagent:" + c.name;
            m_events->Emit(std::move(tagged));
        },
        [this](const Events::ChatToolResult& r) {
            if (!m_events) return;
            Events::ChatToolResult tagged = r;
            tagged.name = "subagent:" + r.name;
            m_events->Emit(std::move(tagged));
        }
    );

    // 4. Формируем входное сообщение для субагента
    Events::ChatMessage subInput;
    subInput.clientId = m_activeClientId ? *m_activeClientId : std::string{};
    subInput.chatId   = m_activeChatId   ? *m_activeChatId   : std::string{"subagent"};
    subInput.text     = "ЗАДАЧА:\n" + task;
    if (!context.empty()) {
        subInput.text += "\n\nКОНТЕКСТ ОТ ОСНОВНОГО АГЕНТА:\n" + context;
    }

    // Запускаем синхронно с пустой историей
    const auto res = subEngine->Chat(subInput, /*history=*/{});

    spdlog::info("[DelegateTaskTool] Sub-agent finished: isError={} steps={} contentLen={}",
                 res.isError, res.tools.size(), res.content.size());

    if (res.isError) {
        return "Sub-agent failed (" + std::to_string(res.tools.size()) + " tool steps): " + res.content;
    }

    std::string report = "=== ОТЧЁТ СУБАГЕНТА (выполнено шагов: "
                       + std::to_string(res.tools.size()) + ") ===\n";
    report += res.content.empty() ? "(Субагент завершил работу без текстового ответа)" : res.content;
    return report;
}

} // namespace SHam::Systems

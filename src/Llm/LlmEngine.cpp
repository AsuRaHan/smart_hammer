#include "Llm/LlmEngine.h"
#include "Llm/LoopDetector.h"
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <exception>
#include <fstream>

namespace SHam::Llm {

LlmEngine::LlmEngine(const EngineConfig&                    cfg,
                     std::unique_ptr<LlmBackend>             backend,
                     std::vector<std::shared_ptr<ITool>>&&   tools,
                     std::vector<std::unique_ptr<McpClient>> mcpClients,
                     std::stop_token                         stop)
    : m_cfg(cfg),
      m_backend(std::move(backend)),
      m_registry(std::move(tools), std::move(mcpClients)),
      m_executor(std::make_unique<ToolExecutor>(m_registry, nullptr, nullptr)),
      m_stop(stop)
{
    spdlog::info("[LlmEngine] engine ready model='{}' backend='{}' n_ctx={}", cfg.model, m_backend ? m_backend->Name() : "none", cfg.nCtx);
}

void LlmEngine::SetHandlers(DeltaHandler delta, ToolCallHandler toolCall, ToolResultHandler toolResult) {
    m_onDelta = std::move(delta);
    m_onToolCall = std::move(toolCall);
    m_onToolResult = std::move(toolResult);
    // Переназначаем коллбэки в Executor
    m_executor = std::make_unique<ToolExecutor>(m_registry, m_onToolCall, m_onToolResult);
}

bool LlmEngine::SetAbort(bool value) { return m_abort = value; }

std::vector<ToolSpec> LlmEngine::ToolSpecs() const { return m_registry.BuildSpecs(); }
std::size_t LlmEngine::McpServersCount() const { return m_registry.McpServersCount(); }
std::vector<std::string> LlmEngine::ServerIds() const { return m_registry.ServerIds(); }

TokenCount LlmEngine::GetUsage(const Events::ChatMessage& input, const std::vector<StoredMessage>& history) const {
    if (!m_backend || !m_cfg.enabled) return TokenCount{};
    Request request = BuildRequest(input, history);
    TokenCount out = m_backend->CountTokens(request);
    out.ok = out.promptTokens > 0;
    return out;
}

LlmEngine::ThinkResult LlmEngine::Chat(const Events::ChatMessage& input, const std::vector<StoredMessage>& history) {
    ThinkResult out;
    if (!m_cfg.enabled) {
        out.content = "Эхо от SHam: " + input.text;
        return out;
    }
    if (!m_backend) {
        out.isError = true;
        out.content = "Недоступен backend для модели";
        return out;
    }

    Request request = BuildRequest(input, history);
    std::string finalContent;
    std::string finalReasoning;
    std::vector<StoredToolStep> collected;
    m_abort = false;
    m_loopDetector.reset();
    int loopCount = 0;

    std::map<int, std::size_t> prevArgSizes;   // размер аргументов по индексу (НЕ static — сбрасывается в Chat)
    if (m_executor) m_executor->ResetTurn();

    try {
        for (int iter = 0; iter < m_cfg.maxToolIterations; ++iter) {
            if (m_abort) {
                out.isError = true;
                out.content = "Прервано пользователем";
                return out;
            }

            std::string iterContent, iterReasoning;
            std::map<int, ToolCallDelta> toolCallsAcc;
            bool stopped = false;

            StreamCallback emitDelta = [&](const Chunk& c) -> bool {
                // ВАЖНО: false → обрыв HTTP-потока (кнопка «Стоп» / stop_token / loop).
                if (m_stop.stop_requested() || m_abort) { stopped = true; return false; }
                
                // 1. Отслеживаем обычный текст ответа
                if (c.kind == ChunkKind::Content) {
                    m_loopDetector.feed(c.text);
                } 
                // 2. Отслеживаем аргументы инструментов (защита от сломанного JSON)
                else if (c.kind == ChunkKind::ToolCall) {
                    // SseParser присылает ПОЛНУЮ строку аргументов в каждом чанке.
                    // Кормим детектор только дельтой (прибавкой) через prevArgSizes.
                    auto& prevSize = prevArgSizes[c.toolCall.index];
                    if (c.toolCall.arguments.size() > prevSize) {
                        std::string delta = c.toolCall.arguments.substr(prevSize);
                        m_loopDetector.feed(delta);
                        prevSize = c.toolCall.arguments.size();
                    }
                }

                // Проверяем, не зациклились ли мы
                if (m_loopDetector.is_looping()) { stopped = true; return false; }
                
                if (c.kind == ChunkKind::Content) {
                    iterContent += c.text;
                    if (m_onDelta) {
                        Events::ChatDelta d{input.clientId, input.chatId, c.text, Events::DeltaKind::Content};
                        m_onDelta(d);
                    }
                } else if (c.kind == ChunkKind::Reasoning) {
                    iterReasoning += c.text;
                    if (m_onDelta) {
                        Events::ChatDelta d{input.clientId, input.chatId, c.text, Events::DeltaKind::Reasoning};
                        m_onDelta(d);
                    }
                } else if (c.kind == ChunkKind::ToolCall) {
                    toolCallsAcc[c.toolCall.index] = c.toolCall;
                } else if (c.kind == ChunkKind::Error) {
                    stopped = true;
                    return false;   // поток закрывается после Error
                }
                return true;
            };

            std::string outError;
            bool ok = m_backend->StreamChat(request, emitDelta, outError);

            // ВАЖНО: сначала stopped, потом !ok.
            // Иначе abort по «Стоп»/loop превращается в «Ошибка модели».
            if (stopped) {
                if (m_loopDetector.is_looping()) {
                    loopCount++;
                    spdlog::warn("[LlmEngine] Loop detected ({}/3)! Aborting stream and prompting model to change approach.", loopCount);

                    // ПРЕДОХРАНИТЕЛЬ: Если зациклился 3 раза подряд — прекращаем мучения
                    if (loopCount >= 3) {
                        spdlog::error("[LlmEngine] Agent looped 3 times in a row. Hard aborting the task.");
                        out.isError = true;
                        out.content = "КРИТИЧЕСКАЯ ОШИБКА: Я зациклился 3 раза подряд и не могу выполнить задачу. Пожалуйста, разбейте задачу на более мелкие шаги или укажите точный фрагмент для изменения.";
                        out.reasoning = finalReasoning;
                        return out;
                    }

                    // ИНЖЕКЦИЯ ОТ ПОЛЬЗОВАТЕЛЯ: Заставляем модель очнуться
                    request.messages.push_back({
                        {"role", "user"}, 
                        {"content", "СТОП! Ты зациклился и повторяешь один и тот же текст в размышлениях."}
                    });
                    m_loopDetector.reset();
                    // Продолжаем цикл (следующая итерация)
                    continue; 
                }
                
                // Если просто остановили пользователем (нажата кнопка Стоп)
                out.content = finalContent;
                out.reasoning = finalReasoning;
                out.tools = std::move(collected);
                return out;
            }
            if (!ok) {
                out.isError = true;
                out.content = "Ошибка модели: " + outError;
                return out;
            }

            finalContent = iterContent;
            finalReasoning += iterReasoning;

            std::vector<ToolCallDelta> toolCalls;
            for (auto& [idx, tc] : toolCallsAcc) toolCalls.push_back(tc);

            if (stopped) {
                if (m_loopDetector.is_looping()) {
                    loopCount++;
                    spdlog::warn("[LlmEngine] Loop detected ({}/3)! Aborting stream and prompting model to change approach.", loopCount);

                    // ПРЕДОХРАНИТЕЛЬ: Если зациклился 3 раза подряд — прекращаем мучения
                    if (loopCount >= 3) {
                        spdlog::error("[LlmEngine] Agent looped 3 times in a row. Hard aborting the task.");
                        out.isError = true;
                        out.content = "КРИТИЧЕСКАЯ ОШИБКА: Я зациклился 3 раза подряд и не могу выполнить задачу. Пожалуйста, разбейте задачу на более мелкие шаги или укажите точный фрагмент для изменения.";
                        out.reasoning = finalReasoning;
                        return out;
                    }

                    // ИНЖЕКЦИЯ ОТ ПОЛЬЗОВАТЕЛЯ: Заставляем модель очнуться
                    request.messages.push_back({
                        {"role", "user"}, 
                        {"content", "СТОП! Ты зациклился и повторяешь один и тот же текст в размышлениях."}
                    });
                    m_loopDetector.reset();
                    // Продолжаем цикл (следующая итерация)
                    continue; 
                }
                
                // Если просто остановили пользователем (нажата кнопка Стоп)
                out.content = finalContent;
                out.reasoning = finalReasoning;
                out.tools = std::move(collected);
                return out;
            }

            if (toolCalls.empty()) {
                out.content = finalContent;
                out.reasoning = finalReasoning;
                out.tools = std::move(collected);
                return out;
            }

            if (!ExecuteToolCallsForIteration(input, toolCalls, iterContent, collected, request.messages)) {
                out.content = finalContent;
                out.reasoning = finalReasoning;
                out.tools = std::move(collected);
                return out;
            }
        }
        out.isError = true;
        out.content = "Превышен лимит вызовов инструментов";
    } catch (const std::exception& e) {
        out.isError = true;
        out.content = std::string("Ошибка: ") + e.what();
    }
    return out;
}

Request LlmEngine::BuildRequest(const Events::ChatMessage& input, const std::vector<StoredMessage>& history) const {
    Request request;
    std::vector<BudgetMessage> budgetHistory;

    for (const auto& m : history) {
        BudgetMessage bm;
        bm.role = m.role;
        bm.content = m.content;
        bm.reasoning = m.reasoning;
        bm.toolCallId = m.toolCallId;
        bm.hasToolCalls = m.toolCalls.is_array() && !m.toolCalls.empty();
        bm.toolCalls = m.toolCalls;
        bm.toolCallsBytes = m.toolCalls.dump().size();
        bm.attachments = m.attachments; // Исправлено: присваиваем вектор
        budgetHistory.push_back(std::move(bm));
    }

    std::size_t schemaBytes = 0;
    for (const auto& spec : m_registry.BuildSpecs()) {
        schemaBytes += spec.name.size() + spec.description.size() + spec.parameters.dump().size();
    }

    const BudgetParams params{
        (size_t)m_cfg.nCtx, (size_t)m_cfg.maxTokens, (size_t)m_cfg.safetyMargin,
        (size_t)m_cfg.recentToolResultsFull, (size_t)m_cfg.systemPrompt.size(), schemaBytes
    };
    const BudgetResult budget = ComputeBudget(budgetHistory, params);

    AssembleParams assembleParams{m_cfg.systemPrompt, m_cfg.vision, input.images};
    if (m_store) {
        assembleParams.resolveAttachment = [this](const std::string& path) {
            return m_store->DataUrlForPath(path);
        };
    }

    request.messages = AssembleMessages(budgetHistory, assembleParams, budget);
    request.tools = m_registry.BuildSpecs();
    request.model = m_cfg.model;
    request.maxTokens = m_cfg.maxTokens;
    request.temperature = m_cfg.temperature;
    // --- ЛОГИРОВАНИЕ ПРОМПТА ДЛЯ ДЕБАГА ---
    // if (spdlog::get_level() <= spdlog::level::debug) {
    //     std::ofstream dump("last_prompt.json");
    //     if (dump.is_open()) {
    //         nlohmann::json j;
    //         j["messages"] = request.messages;
            
    //         // Вручную сериализуем инструменты, так как nlohmann::json 
    //         // не умеет автоматически конвертировать std::vector<ToolSpec>
    //         nlohmann::json jTools = nlohmann::json::array();
    //         for (const auto& t : request.tools) {
    //             jTools.push_back({
    //                 {"name", t.name},
    //                 {"description", t.description},
    //                 {"parameters", t.parameters}
    //             });
    //         }
    //         j["tools"] = jTools;
            
    //         dump << j.dump(2);
    //     }
    // }
    // ---------------------------------------
    return request;
}

bool LlmEngine::ExecuteToolCallsForIteration(const Events::ChatMessage& input, const std::vector<ToolCallDelta>& acc, const std::string& iterContent, std::vector<StoredToolStep>& collected, nlohmann::json& messages) {
    constexpr std::size_t kMaxToolsPerIteration = 5;

    nlohmann::json tcArray = nlohmann::json::array();
    for (const auto& a : acc) {
        if (tcArray.size() >= kMaxToolsPerIteration) break;
        tcArray.push_back({{"id", a.id}, {"type", "function"}, {"function", {{"name", a.name}, {"arguments", a.arguments}}}});
    }

    messages.push_back({{"role", "assistant"}, {"content", iterContent.empty() ? nullptr : nlohmann::json(iterContent)}, {"tool_calls", tcArray}});

    std::vector<StoredToolStep> iterSteps;
    std::size_t executed = 0;
    bool loopDetected = false;

    for (const auto& a : acc) {
        if (m_abort || executed >= kMaxToolsPerIteration) break;

        // Используем встроенный детектор зацикливания из ToolExecutor
        if (m_executor->IsLooping(a.name, a.arguments)) {
            loopDetected = true;
            break;
        }

        ToolStep step;
        std::string result = m_executor->Execute(input, a.id, a.name, a.arguments, step);

        messages.push_back({{"role", "tool"}, {"tool_call_id", a.id}, {"content", result}});

        // 2. АВТОКОРРЕКЦИЯ: если инструмент вернул ошибку (особенно JSON),
        // подсказываем модели, что делать, чтобы она не сдалась и исправила аргументы.
        if (result.find("Error:") == 0) {
            spdlog::warn("[LlmEngine] Tool '{}' failed: {}", a.name, Preview(result, 100));

            std::string hint = "Инструмент вернул ошибку. Проанализируй её:\n" + result + "\n\n";

            // Если это ошибка JSON (ToolExecutor вернул именно такую строку)
            if (result.find("bad JSON arguments") != std::string::npos) {
                hint += "Ты сгенерировал невалидный JSON. Пожалуйста, исправь синтаксис. "
                        "Если ты пытался записать большой файл, СДЕЛАЙ ЭТО ПО ЧАСТЯМ через edit_file или write_file с меньшим содержимым.";
            } else if (result.find("old_string not found") != std::string::npos) {
                hint += "Фрагмент для замены не найден. Перечитай файл через read_file и скопируй old_string ТОЧНО, "
                        "включая все отступы и пробелы.";
            } else {
                hint += "Попробуй исправить аргументы или выбери другой подход.";
            }

            // Добавляем системную подсказку, чтобы модель увидела её в следующей итерации
            messages.push_back({
                {"role", "system"},
                {"content", "АВТОКОРРЕКЦИЯ АГЕНТА: " + hint}
            });
        }

        StoredToolStep storedStep{step.callId, step.name, step.arguments, step.result};
        collected.push_back(storedStep);
        iterSteps.push_back(storedStep);
        ++executed;
    }

    if (m_store && !iterSteps.empty()) {
        m_store->AppendToolExchange(input.chatId, iterContent, iterSteps);
    }

    return !loopDetected;
}

std::string LlmEngine::Preview(const std::string& s, std::size_t n) {
    return s.size() <= n ? s : s.substr(0, n) + "...";
}

} // namespace SHam::Llm
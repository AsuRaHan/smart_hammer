#include "Llm/LlmEngine.h"
#include "Llm/LoopDetector.h"
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <exception>
#include <fstream>

namespace SHam::Llm {

LlmEngine::LlmEngine(const EngineConfig&                    cfg,
                     std::unique_ptr<LlmBackend>             backend,
                     std::vector<std::shared_ptr<ITool>>&&   tools,
                     std::vector<std::unique_ptr<McpClient>> mcpClients,
                     std::stop_token                         stop,
                     std::vector<std::string>                 requireApproval)
    : m_cfg(cfg),
      m_backend(std::move(backend)),
      m_registry(std::move(tools), std::move(mcpClients)),
      m_executor(std::make_unique<ToolExecutor>(m_registry, nullptr, nullptr)),
      m_requireApproval(std::move(requireApproval)),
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

void LlmEngine::SetUsageHandler(UsageHandler handler) { m_onUsage = std::move(handler); }

bool LlmEngine::SetAbort(bool value) { return m_abort = value; }
bool LlmEngine::IsAborted() const { return m_abort.load(); }

std::vector<ToolSpec> LlmEngine::ToolSpecs() const { return m_registry.BuildSpecs(); }

std::vector<ToolEntry> LlmEngine::AllToolEntries() const {
    std::vector<ToolEntry> out;
    out.reserve(m_registry.AllToolEntries().size());
    for (const auto& e : m_registry.AllToolEntries()) {
        out.push_back(e);
    }
    return out;
}

void LlmEngine::SetDefaultEnabled(const std::vector<std::string>& names) {
    m_registry.SetDefaultEnabled(names);
}

void LlmEngine::ResetToDefault() {
    m_registry.ResetToDefault();
}

std::vector<std::string> LlmEngine::EnableTools(const std::vector<std::string>& names) {
    return m_registry.EnableTools(names);
}

std::vector<std::string> LlmEngine::DisableTools(const std::vector<std::string>& names) {
    return m_registry.DisableTools(names);
}

std::string LlmEngine::ListToolsSummary() const {
    return m_registry.ListToolsSummary();
}

void LlmEngine::InvalidateRepoMap() {
    m_repoMap.invalidate();
}

bool LlmEngine::IsToolEnabled(const std::string& name) const {
    return m_registry.IsToolEnabled(name);
}
std::size_t LlmEngine::McpServersCount() const { return m_registry.McpServersCount(); }
std::vector<std::string> LlmEngine::ServerIds() const { return m_registry.ServerIds(); }

TokenCount LlmEngine::GetUsage(const Events::ChatMessage& input, const std::vector<StoredMessage>& history) const {
    if (!m_backend || !m_cfg.enabled) return TokenCount{};
    Request request = BuildRequest(input, history);
    TokenCount out = m_backend->CountTokens(request);
    out.ok = out.promptTokens > 0;
    return out;
}

TokenCount LlmEngine::EstimateUsage(const Events::ChatMessage& input, const std::vector<StoredMessage>& history) const {
    // Мгновенная локальная оценка (без HTTP): точно так же, как BuildRequest,
    // строим budgetHistory и считаем бюджет — только без вызова CountTokens к бэкенду.
    std::vector<StoredMessage> snapshot = history;
    std::vector<BudgetMessage> budgetHistory;
    for (const auto& m : snapshot) {
        BudgetMessage bm;
        bm.role = m.role;
        bm.content = m.content;
        bm.reasoning = m.reasoning;
        bm.toolCallId = m.toolCallId;
        bm.hasToolCalls = m.toolCalls.is_array() && !m.toolCalls.empty();
        bm.toolCalls = m.toolCalls;
        bm.toolCallsBytes = m.toolCalls.dump().size();
        bm.attachments = m.attachments;
        budgetHistory.push_back(std::move(bm));
    }

    std::size_t schemaBytes = 0;
    for (const auto& spec : m_registry.BuildSpecs()) {
        schemaBytes += spec.name.size() + spec.description.size() + spec.parameters.dump().size();
    }
    // Репо-карта (tree-sitter): статический контекст о структуре проекта.
    if (m_repoMap.isEnabled())
        schemaBytes += static_cast<size_t>(m_repoMap.render(".").size());

    const BudgetParams params{
        (size_t)m_cfg.nCtx, (size_t)m_cfg.maxTokens, (size_t)m_cfg.safetyMargin,
        (size_t)m_cfg.recentToolResultsFull, (size_t)m_cfg.systemPrompt.size(), schemaBytes,
        m_cfg.contextEconomy
    };
    const BudgetResult budget = ComputeBudget(budgetHistory, params);

    TokenCount out{ static_cast<int>(budget.estimatedTokens), true, "" };
    out.n_ctx  = m_cfg.nCtx;
    out.used   = static_cast<int>(budget.estimatedTokens);
    out.pct    = (m_cfg.nCtx > 0) ? (out.used * 100 / m_cfg.nCtx) : 0;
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
    m_loopDetector.reset();
    int loopCount = 0;
    int overflowCount = 0; // <-- ДОБАВИТЬ: счётчик переполнений reasoning
    StopReason stopReason = StopReason::None;

    if (m_executor) m_executor->ResetTurn();

    try {
        for (int iter = 0; iter < m_cfg.maxToolIterations; ++iter) {
            // Размер аргументов по индексу — СБРАСЫВАЕТСЯ КАЖДУЮ ИТЕРАЦИЮ.
            // Лямбда emitDelta ловит prevArgSizes по ссылке и переживает несколько чанков,
            // поэтому он должен жить только внутри одной итерации (не static, не снаружи цикла).
            std::map<int, std::size_t> prevArgSizes;

            // ОБЯЗАТЕЛЬНО сбрасываем причину остановки на каждой итерации:
            // иначе после первого автопинка/ошибки stopReason залипает и на следующей
            // итерации срабатывает некорректно (тихий выход с пустым ответом).
            stopReason = StopReason::None;
            m_loopDetector.reset();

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
                // if (c.kind == ChunkKind::Content) {
                //     m_loopDetector.feed(c.text);
                // }
                // 2. Отслеживаем reasoning-канал (те же петли «Let me verify»/«OK»/«Let me check»)
                // else 
                if (c.kind == ChunkKind::Reasoning) {
                    m_loopDetector.feed(c.text);
                } 
                // 3. Отслеживаем аргументы инструментов (защита от сломанного JSON)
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

                // Проверяем, не зациклились ли мы (включается флагом конфига loopDetectorEnabled)
                if (m_cfg.loopDetectorEnabled && m_loopDetector.is_looping()) { stopped = true; stopReason = StopReason::Loop; return false; }
                
                if (c.kind == ChunkKind::Content) {
                    iterContent += c.text;
                    if (m_onDelta) {
                        Events::ChatDelta d{input.clientId, input.chatId, c.text, Events::DeltaKind::Content};
                        m_onDelta(d);
                    }
                } else if (c.kind == ChunkKind::Reasoning) {
                    if (m_cfg.reasoningOverflowEnabled &&
                        iterReasoning.size() > static_cast<std::size_t>(m_cfg.maxReasoningChars)) {
                        stopped = true;
                        stopReason = StopReason::ReasoningOverflow;
                        return false;
                    }
                    iterReasoning += c.text;
                    if (m_onDelta) {
                        Events::ChatDelta d{input.clientId, input.chatId, c.text, Events::DeltaKind::Reasoning};
                        m_onDelta(d);
                    }
                } else if (c.kind == ChunkKind::ToolCall) {
                    toolCallsAcc[c.toolCall.index] = c.toolCall;
                } else if (c.kind == ChunkKind::Usage && c.usage.is_object()) {
                    int promptTokens = c.usage.value("prompt_tokens", 0);
                    int completionTokens = c.usage.value("completion_tokens", 0);
                    int totalTokens = c.usage.value("total_tokens", promptTokens + completionTokens);
                    int used = (totalTokens > 0) ? totalTokens : promptTokens;
                    if (used > 0 && m_onUsage) {
                        Events::ChatUsage u;
                        u.clientId = input.clientId;
                        u.chatId   = input.chatId;
                        u.n_ctx    = m_cfg.nCtx;
                        u.used     = used;
                        u.pct      = (m_cfg.nCtx > 0) ? (used * 100 / m_cfg.nCtx) : 0;
                        u.ok       = true;
                        m_onUsage(u);
                    }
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
                // 1. Сначала проверяем ручную остановку пользователем (кнопка «Стоп»)
                if (m_stop.stop_requested() || m_abort.load(std::memory_order_relaxed)) {
                    out.isError = true;
                    out.content = "Прервано пользователем";
                    out.reasoning = finalReasoning;
                    out.tools = std::move(collected);
                    return out;
                }

                // 2. Автопинок — только при реальном зацикливании (детектор LoopDetector).
                //    Overflow по лимиту maxReasoningChars НЕ является loop и не триптит автопинок.
                if (stopReason == StopReason::Loop) {
                    ++loopCount;
                    constexpr int kMaxAutoKicks = 4;

                    spdlog::warn("[LlmEngine] Loop detected ({}/{}), sending auto-kick...",
                                 loopCount, kMaxAutoKicks);

                    if (loopCount > kMaxAutoKicks) {
                        out.isError = true;
                        out.content = "Автопинок сработал " + std::to_string(kMaxAutoKicks) +
                                      " раз подряд, но модель не смогла выйти из петли. Уточните или упростите задачу.";
                        out.reasoning = finalReasoning;
                        return out;
                    }

                    // Уведомляем UI в потоке размышлений, что сработал автопинок
                    if (m_onDelta) {
                        std::string notice = "\n\n⚡ [Автопинок #" + std::to_string(loopCount) +
                                             ": модель зациклилась — сбиваю петлю и заставляю продолжить...]\n\n";
                        iterReasoning += notice;
                        finalReasoning += iterReasoning;
                        Events::ChatDelta d{input.clientId, input.chatId, notice, Events::DeltaKind::Reasoning};
                        m_onDelta(d);
                    }

                    // Чистим предыдущие сообщения автопинка уже со 2-й попытки, чтобы не раздувать контекст
                    if (loopCount > 1 && request.messages.size() >= 2) {
                        request.messages.erase(request.messages.end() - 2, request.messages.end());
                    }

                    // Эскалация параметров сэмплинга для выбивания из петли
                    if (loopCount == 1) {
                        request.temperature = std::min(request.temperature, 0.25);
                    } else if (loopCount == 2) {
                        request.temperature     = 0.15;
                        request.repeatPenalty   = std::max(request.repeatPenalty, 1.18);
                        request.presencePenalty = std::max(request.presencePenalty, 0.35);
                    } else {
                        request.temperature     = 0.1;
                        request.repeatPenalty   = std::max(request.repeatPenalty, 1.25);
                        request.presencePenalty = std::max(request.presencePenalty, 0.5);
                    }

                    // Точный автопинок — модель реально зациклилась в Reasoning, а не упрёлась в лимит.
                    std::string kickText;
                    if (loopCount == 1) {
                        kickText =
                            "АВТОПИНОК: Ты зациклился в размышлениях и повторяешь одно и то же. "
                            "Прекрати рассуждать и строить планы. Прямо сейчас вызови нужный инструмент "
                            "(read_file / edit_file / write_file / run_command) или дай финальный ответ.";
                    } else if (loopCount == 2) {
                        kickText =
                            "АВТОПИНОК #2: Ты всё ещё тупишь и ходишь по кругу! "
                            "ЗАПРЕЩЕНО сомневаться и писать длинные мысли. Сделай один конкретный вызов инструмента прямо сейчас.";
                    } else {
                        kickText =
                            "СТОП РАЗМЫШЛЕНИЯМ! Не думай, сразу вызывай инструмент для выполнения задачи или отвечай пользователю.";
                    }

                    request.messages.push_back({
                        {"role", "assistant"},
                        {"content", "[мысли прерваны автопинком]"}
                    });
                    request.messages.push_back({
                        {"role", "user"},
                        {"content", kickText}
                    });

                    m_loopDetector.reset();
                    continue;
                }

                // 3. Потолок размышлений — НЕ loop, а слишком длинный Reasoning.
                //    Модель получает адекватный пинок, а в UI уходит уведомление.
                //    Работает только если reasoning_overflow_enabled = true.
                if (m_cfg.reasoningOverflowEnabled && stopReason == StopReason::ReasoningOverflow) {
                    ++overflowCount;
                    const int maxOverflows = std::max(1, m_cfg.reasoningOverflowMaxCount);

                    spdlog::warn("[LlmEngine] Reasoning overflow ({}/{}, chars={})",
                                 overflowCount, maxOverflows, iterReasoning.size());

                    finalReasoning += iterReasoning;

                    if (overflowCount > maxOverflows) {
                        out.isError = true;
                        out.content = "Лимит размышлений превышен " + std::to_string(maxOverflows) +
                                      " раз подряд — модель не смогла перейти к действию. Упростите запрос или увеличьте max_reasoning_chars.";
                        out.reasoning = finalReasoning;
                        out.tools = std::move(collected);
                        return out;
                    }

                    if (m_onDelta) {
                        std::string notice = "\n\n⏳ [Лимит размышлений #" + std::to_string(overflowCount) +
                                             ": мысли прерваны, заставляю сразу вызвать инструмент или ответить...]\n\n";
                        finalReasoning += notice;
                        Events::ChatDelta d{input.clientId, input.chatId, notice, Events::DeltaKind::Reasoning};
                        m_onDelta(d);
                    }

                    // Чистим предыдущую пару сообщений пинка, если это повторный overflow на ЭТОЙ же итерации
                    if (overflowCount > 1 && request.messages.size() >= 2) {
                        request.messages.erase(request.messages.end() - 2, request.messages.end());
                    }

                    request.temperature = std::min(request.temperature, 0.25);

                    // Сохраняем начало и хвост мыслей, чтобы модель не начинала думать с нуля
                    std::string preservedThoughts;
                    if (iterReasoning.size() <= 2000) {
                        preservedThoughts = iterReasoning;
                    } else {
                        preservedThoughts = iterReasoning.substr(0, 800) +
                                            "\n...[часть мыслей пропущена]...\n" +
                                            iterReasoning.substr(iterReasoning.size() - 1200);
                    }

                    std::string kickText =
                        "РАЗМЫШЛЕНИЯ ПРЕРВАНЫ ПО ЛИМИТУ. Твой план и выводы выше уже готовы. "
                        "НЕ рассуждай заново — прямо сейчас выполни следующее конкретное действие "
                        "(вызови нужный инструмент) или дай финальный ответ.";

                    request.messages.push_back({
                        {"role", "assistant"},
                        {"content", preservedThoughts + "\n[мысли прерваны — лимит размышлений]"}
                    });
                    request.messages.push_back({
                        {"role", "user"},
                        {"content", kickText}
                    });

                    m_loopDetector.reset();
                    continue;
                }

                // 4. Если просто остановили пользователем (нажата кнопка Стоп)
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

            // Итерация прошла успешно — сбрасываем счётчики сбоев и эскалацию сэмплинга
            loopCount               = 0;
            overflowCount           = 0;
            request.temperature     = m_cfg.temperature;
            request.repeatPenalty   = m_cfg.repeatPenalty;
            request.presencePenalty = m_cfg.presencePenalty;

            finalContent = iterContent;
            finalReasoning.clear();  // сбрасываем — мысли шага с вызовами инструментов не должны дублироваться в финальном ответе

            std::vector<ToolCallDelta> toolCalls;
            for (auto& [idx, tc] : toolCallsAcc) toolCalls.push_back(tc);

            if (toolCalls.empty()) {
                if (finalContent.empty()) {
                    out.isError = true;
                    out.content = "Модель завершила ответ без текста и без вызова инструментов.";
                } else {
                    out.content = finalContent;
                }
                finalReasoning = iterReasoning;   // мысли финального шага (плюс уведомления автопинка/лимита, если были)
                out.reasoning = finalReasoning;
                out.tools = std::move(collected);
                return out;
            }

            if (!ExecuteToolCallsForIteration(input, toolCalls, iterContent, iterReasoning, collected, request.messages)) {
                out.content = finalContent;
                out.reasoning = finalReasoning;
                out.tools = std::move(collected);
                return out;
            }
        }
        out.isError = true;
        out.content = "Превышен лимит вызовов инструментов";
        out.tools = std::move(collected); // чтобы UI и вызывающий код видели, сколько шагов реально выполнено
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

    // Исправление: если history пустая (например, вызов из DelegateTaskTool без ChatStore),
    // текущее входное сообщение input добавляем как user-сообщение, иначе его текст
    // вообще никуда не попадает и субагент не видит задачи.
    if (budgetHistory.empty() && (!input.text.empty() || !input.images.empty())) {
        BudgetMessage bm;
        bm.role    = "user";
        bm.content = input.text;
        budgetHistory.push_back(std::move(bm));
    }

    std::size_t schemaBytes = 0;
    for (const auto& spec : m_registry.BuildSpecs()) {
        schemaBytes += spec.name.size() + spec.description.size() + spec.parameters.dump().size();
    }
    // Репо-карта (tree-sitter): статический контекст о структуре проекта.
    if (m_repoMap.isEnabled())
        schemaBytes += static_cast<size_t>(m_repoMap.render(".").size());

    const BudgetParams params{
        (size_t)m_cfg.nCtx, (size_t)m_cfg.maxTokens, (size_t)m_cfg.safetyMargin,
        (size_t)m_cfg.recentToolResultsFull, (size_t)m_cfg.systemPrompt.size(), schemaBytes,
        m_cfg.contextEconomy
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
    request.topK = m_cfg.topK;
    request.topP = m_cfg.topP;
    request.minP = m_cfg.minP;
    request.repeatPenalty = m_cfg.repeatPenalty;
    request.presencePenalty = m_cfg.presencePenalty;
    request.frequencyPenalty = m_cfg.frequencyPenalty;
    request.seed = m_cfg.seed;
    request.repeatLastN = m_cfg.repeatLastN;
    request.cachePrompt = m_cfg.cachePrompt;
    request.idSlot     = m_cfg.idSlot;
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

bool LlmEngine::ExecuteToolCallsForIteration(const Events::ChatMessage& input, const std::vector<ToolCallDelta>& acc, const std::string& iterContent, const std::string& iterReasoning, std::vector<StoredToolStep>& collected, nlohmann::json& messages) {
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
        //
        // ВАЖНО (llama.cpp / Ollama на Windows): system-сообщения рендерятся как Jinja-шаблон
        // и ДОПУСКАЮТСЯ ТОЛЬКО В НАЧАЛЕ диалога. Вставлять system в середину (после tool)
        // ломает парсинг -> HTTP 500 "System message must be at the beginning". Поэтому
        // подсказку кладём в тело tool-сообщения (content), а не как отдельный system.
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

            // Подсказка дописывается в то же tool-сообщение (до следующей assistant-итерации),
            // а не как system в середину диалога — чтобы Ollama не падал с HTTP 500.
            messages.back()["content"] = result + "\n\n" + hint;
        }

        StoredToolStep storedStep{step.callId, step.name, step.arguments, step.result};
        collected.push_back(storedStep);
        iterSteps.push_back(storedStep);
        ++executed;
    }

    if (m_store && !iterSteps.empty()) {
        m_store->AppendToolExchange(input.chatId, iterContent, iterSteps, iterReasoning);
    }

    // После любого tool-вызова (включая переключение директории и правки файлов)
    // карта проекта устарела — инвалидируем, чтобы следующий рендер пересчитался.
    m_repoMap.invalidate();

    return !loopDetected;
}


std::string LlmEngine::Preview(const std::string& s, std::size_t n) {
    return s.size() <= n ? s : s.substr(0, n) + "...";
}

} // namespace SHam::Llm
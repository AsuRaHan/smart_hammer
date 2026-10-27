# src/Llm — новый LLM-слой

Прототипы интерфейсов для декомпозиции `Systems::LlmClient`.

**Реализации пока нет** — это заголовки с контрактами и TODO.
План работ: [`doc/llm-engine-decomposition.md`](../../doc/llm-engine-decomposition.md).

```
LlmTypes.h              общие структуры
LlmBackend.h            контракт протокола (StreamChat / CountTokens / ListModels)
HttpTransport.h         HTTP-слой (httplib)
ContextBudget.h         расчёт бюджета контекста — чистая функция
MessageAssembler.h      сборка массива сообщений
SseParser.h             разбор SSE → Chunk
ToolRegistry.h          реестр локальных + MCP инструментов
ToolExecutor.h          выполнение вызовов, обрезка, детект зацикливания
LlmEngine.h             оркестратор
LlmEngineFactory.h      сборка по конфигу
Backends/               OpenAiCompatBackend, GenericHttpBackend, AnthropicBackend
```

`src/Systems/LlmClient.*` не трогается — старый клиент продолжает работать.

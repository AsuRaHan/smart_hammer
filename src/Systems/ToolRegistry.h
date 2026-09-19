#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace SHam::Systems {

// Описание инструмента, который отдаётся модели.
struct ToolDef {
    std::string    name;
    std::string    description;
    nlohmann::json input_schema;   // JSON Schema (объект)
};

// Исполнитель инструмента: JSON-аргументы → строка результата.
using ToolFn = std::function<std::string(const nlohmann::json& args)>;

// Унифицированный реестр инструментов.
//   - Локальные тулы регистрируются в AgentSystem::Init (быстро, полный контроль).
//   - В ThinkStreaming MCP-тулы «конкатенируются» сюда же, но младшим приоритетом.
//
// Приоритет по имени: локальный инструмент переопределяет MCP (чтобы можно было
// дать модели свою реализацию вместо чужой).
//
// Мьютекса нет намеренно:
//   * регистрация происходит один раз в Init на основном потоке,
//   * до старта воркера (jthread создаётся после Init) — есть happens-before,
//   * MSVC при этом криво компилирует std::recursive_mutex + lock_guard (C2662).
// Если когда-нибудь добавится хот-релоад тулов из отдельного потока — надо будет
// обдуманно решить защиту (MSVC не дружит со std::recursive_mutex).
class ToolRegistry {
public:
    ToolRegistry() = default;
    ~ToolRegistry() = default;

    ToolRegistry(const ToolRegistry&) = delete;
    ToolRegistry& operator=(const ToolRegistry&) = delete;

    void Register(const ToolDef& def, ToolFn fn)
    {
        m_defs[def.name] = def;
        m_fns[def.name]  = std::move(fn);
    }

    // Есть ли исполнитель с таким именем.
    bool Has(const std::string& name) const
    {
        return m_fns.count(name) > 0;
    }

    // Все определения (в том числе и «оголённые» MCP-тулы, у которых может
    // не быть исполнителя в этом реестре — их не выполняем, а только отдаём модели).
    std::vector<ToolDef> AllDefs() const
    {
        std::vector<ToolDef> out;
        out.reserve(m_defs.size());
        for (auto& [_, d] : m_defs) out.push_back(d);
        return out;
    }

    // Выполняет инструмент или возвращает строку с ошибкой.
    std::string Execute(const std::string& name, const nlohmann::json& args) const
    {
        auto it = m_fns.find(name);
        if (it == m_fns.end()) return "Error: unknown tool '" + name + "'";
        try {
            return it->second(args);
        } catch (const std::exception& e) {
            return std::string("Error: ") + e.what();
        }
    }

private:
    std::map<std::string, ToolDef> m_defs;
    std::map<std::string, ToolFn>  m_fns;
};

} // namespace SHam::Systems

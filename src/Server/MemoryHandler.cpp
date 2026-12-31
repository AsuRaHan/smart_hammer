#include "MemoryHandler.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Systems/MemorySystem.h"
#include "Memory/IMemory.h"
#include "Memory/MemoryEntry.h"
#include "Core/SystemManager.h"

namespace SHam::Server {

void MemoryHandler::Handle(const std::string& method, const httplib::Request& req, httplib::Response& res) {
    auto* memory = m_systems->Get<SHam::Systems::MemorySystem>();
    if (!memory) {
        res.status = 500;
        res.set_content(nlohmann::json{{"error", "no_memory"}}.dump(), "application/json");
        return;
    }

    if (method == "GET") {
        // GET /api/memory
        if (!memory->Get()) {
            res.status = 200;
            res.set_content(nlohmann::json{{"available", false, "reason", "memory.enabled=false"}}.dump(), "application/json");
            return;
        }
        auto mem = memory->Get();
        auto stats = mem->stats();
        nlohmann::json out;
        out["available"] = true;
        out["stats"] = nlohmann::json{
            {"memory_count", stats.memory_count},
            {"physical_records", stats.physical_records},
            {"byte_count", stats.byte_count},
            {"category_count", stats.category_count}
        };
        res.status = 200;
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    if (method == "POST") {
        // POST /api/memory/search
        nlohmann::json body;
        try {
            body = nlohmann::json::parse(req.body);
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(nlohmann::json{{"error", "invalid_json: " + std::string(e.what())}}.dump(), "application/json");
            return;
        }
        if (!memory->Get()) {
            res.status = 200;
            res.set_content(nlohmann::json{{"available", false, "results", nlohmann::json::array()}}.dump(), "application/json");
            return;
        }
        std::string query = body.value("query", "");
        auto results = memory->Get()->recall(query);
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& e : results) {
            nlohmann::json item;
            item["id"] = e.id;
            item["text"] = e.text;
            item["category"] = e.category;
            item["created_at"] = e.created_at;
            item["updated_at"] = e.updated_at;
            item["score"] = e.score;
            arr.push_back(item);
        }
        res.status = 200;
        res.set_content(nlohmann::json{{"available", true, "results", arr}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        return;
    }

    res.status = 405;
    res.set_content(nlohmann::json{{"error", "method not allowed"}, {"path", req.path}}.dump(), "application/json");
}

} // namespace SHam::Server

#include "Systems/HttpServer.h"
#include "Core/Config.h"
#include "Systems/AgentSystem.h"
#include "Systems/MemorySystem.h"
#include "Memory/IMemory.h"
#include "Systems/ChatStore.h"
#include "Core/SystemManager.h"
#include "Systems/ChatJson.h"
#include "Systems/ChatUtils.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <cstddef>
#include <cstdlib>
#include <system_error>

namespace SHam::Systems {

// --- Определение делетера: здесь httplib::Server полный ---
void HttpServerDeleter::operator()(httplib::Server* p) const noexcept
{
    delete p;
}

HttpServer::~HttpServer()
{
    Shutdown();
}

bool HttpServer::Init(Core::SystemContext& ctx)
{
    m_systems = &ctx.systems;

    if (!ctx.config.Get<bool>("http.enabled", true)) {
        spdlog::info("[HttpServer] Disabled in config");
        return true;
    }

    m_host = ctx.config.Get<std::string>("http.host", "0.0.0.0");
    m_port = ctx.config.Get<int>("http.port", 8080);
    if (m_port <= 0 || m_port > 65535) {
        spdlog::error("[HttpServer] Invalid http.port: {}", m_port);
        return false;
    }

    const std::string rootStr = ctx.config.Get<std::string>("http.root", "web");
    std::error_code ec;
    m_root = (ctx.config.Home() / rootStr).lexically_normal();
    if (ec) {
        spdlog::error("[HttpServer::Init] Cannot resolve http.root='{}': {}", rootStr, ec.message());
        return false;
    }
    // Было: m_server = std::make_unique<httplib::Server>();
    // make_unique создаёт unique_ptr с default_delete, а нам нужен свой.
    m_server.reset(new httplib::Server());

    // Хранение указателя на конфиг для доступа из асинхронных HTTP-запросов.
    // ВАЖНО: НЕ берём реф от локального ctx в InitAll() — он умирает сразу после возврата,
    // а лямбды хендлеров живут дольше и выполняются с другой нити → dangling pointer (UB).
    // Config — это member Application. Доступ к нему из систем нельзя через SystemManager
    // (m_config приватный), поэтому берём «владный» реф один раз здесь, до возврата из InitAll:
    m_cfg = &ctx.config;

    if (!rootStr.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_directory(m_root, ec)) {
            spdlog::error("[HttpServer] Web root is not a directory: {}",
                          m_root.string());
            return false;
        }
        if (!m_server->set_mount_point("/", m_root.string())) {
            spdlog::error("[HttpServer] Failed to mount {} as /", m_root.string());
            return false;
        }
        spdlog::info("[HttpServer] Serving static from {}", m_root.string());
    } else {
        spdlog::warn("[HttpServer] http.root is empty — static serving disabled");
    }

    // --- Монтируем /uploads -> data/<chats>/uploads (картинки чатов) ---
    // Путь берём из конфига (тот же, что и у ChatStore), чтобы стороны совпадали.
    {
        std::filesystem::path uploads = (ctx.config.Home() /
                                         ctx.config.Get<std::string>("storage.chats_dir", "data/chats"))
                                          .lexically_normal() / "uploads";
        std::error_code ec;
        if (!std::filesystem::is_directory(uploads, ec)) {
            std::filesystem::create_directories(uploads, ec);   // создаём при первом хранении картинки
        }
        if (!m_server->set_mount_point("/uploads", uploads.string())) {
            spdlog::warn("[HttpServer] Failed to mount /uploads at '{}'", uploads.string());
        } else {
            spdlog::info("[HttpServer] /uploads -> {} (from config storage.chats_dir)", uploads.string());
        }
    }

    m_server->Get("/api/health", [](const httplib::Request&, httplib::Response& res) {
        nlohmann::json j = {{"status", "ok"}};
        res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                "application/json");
    });

    // --- POST /api/working-directory ---
    // Смена рабочей директории агента из UI. Путь относительный от «дома» (exeDir)
    // либо абсолютный. Работает через ту же защиту, что и в WorkingDirectory::Set.
    //
    // ВАЖНО: WorkingDirectory — это НЕ система (не наследуется от Core::System),
    // поэтому m_systems->Get<Core::WorkingDirectory>() всегда возвращает nullptr.
    //
    // ctx.workingDirectory — это ЧЛЕН ЛОКАЛЬНОЙ переменной ctx из InitAll();
    // по нему нельзя брать указатель, потому что ctx уничтожается сразу после
    // возврата из InitAll(), а запросы приходят на другой нить позже.
    // Вместо этого берём мутный реф-член SystemManager (живёт всё время работы app).
    auto wd = &m_systems->WorkingDir();
    m_server->Post("/api/working-directory", [this, wd](const httplib::Request& req, httplib::Response& res) {
        if (!wd) { res.status = 500; res.set_content("{\"error\":\"no_working_dir\"}", "application/json"); return; }

        std::string target;
        if (!req.body.empty()) {
            try {
                auto j = nlohmann::json::parse(req.body);
                target = j.value("path", "");
            } catch (...) {}
        }
        if (target.empty()) { res.status = 400; res.set_content("{\"error\":\"empty_path\"}", "application/json"); return; }

        const auto home = wd->ExeDir();
        const bool ok = wd->Set(target, home);
        if (ok) {
            res.status = 200;
            res.set_content(nlohmann::json{{"ok", true}, {"cwd", wd->ToUtf8()}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                    "application/json");
        } else {
            res.status = 400;
            res.set_content(nlohmann::json{{"ok", false}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                    "application/json");
        }
    });

    // --- GET /api/config ---
    // Возвращает весь конфиг как JSON (UTF-8). Используется модальным окном настроек,
    // чтобы отобразить текущие значения. Чтение через m_cfg — безопасно: Config живёт
    // всё время работы приложения (member Application), как и SystemContext.
    m_server->Get("/api/config", [this](const httplib::Request&, httplib::Response& res) {
        nlohmann::json j = m_cfg ? m_cfg->Raw() : nlohmann::json::object();
        res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- POST /api/config ---
    // Частичное обновление настроек из UI. Тело — объект (например
    // {"log": {"level": "info"}}). Применяется через Config::MergePatch (рекурсивный
    // merge-patch): вложенные объекты/массивы накладываются поверх существующих, а
    // скаляры перезаписываются. Так непереданные вкладки не трогаются, и пустые поля
    // из UI (api_key, web_search_api_key и т.п.) не стираются из config.json. ВАЖНО:
    // значения дерева проверялись на существование (Has/Find) до слияния, чтобы
    // не засорять дерево конфига случайными ключами из UI. Изменения записываются на
    // диск сразу; но заметьте: лог-уровень/файл и параметры LLM читались один раз при
    // старте — для их применения нужно перезапустить приложение (это честно отражено в UI).
    m_server->Post("/api/config", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_cfg) { res.status = 500; res.set_content("{\"ok\":false,\"error\":\"no_config\"}", "application/json"); return; }

        nlohmann::json body;
        if (!req.body.empty()) {
            try { body = nlohmann::json::parse(req.body); }
            catch (...) { res.status = 400; res.set_content("{\"ok\":false,\"error\":\"invalid_json\"}", "application/json"); return; }
        }
        if (!body.is_object()) { res.status = 400; res.set_content("{\"ok\":false,\"error\":\"expected_object\"}", "application/json"); return; }

        // 1) Валидация: каждый переданный ключ должен существовать в дереве конфига.
        for (auto& [key, val] : body.items()) {
            if (!m_cfg->Has(key)) {
                res.status = 400;
                res.set_content(nlohmann::json{{"ok", false}, {"error", "unknown_key_" + key}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                        "application/json");
                return;
            }
        }

        // 2) Применение: рекурсивное слияние (merge_patch) всего переданного
        // дерева. Вложенные объекты/массивы накладываются поверх существующих,
        // а скаляры перезаписываются. Так пустые/непереданные поля из UI
        // (api_key, web_search_api_key и т.п.) не стираются из config.json.
        m_cfg->MergePatch(body);

        // 3) Единая запись на диск.
        if (!m_cfg->Save()) {
            spdlog::error("[HttpServer] Config set via UI succeeded but Save() failed");
            res.status = 500;
            res.set_content("{\"ok\":false,\"error\":\"save_failed\"}", "application/json");
            return;
        }

        spdlog::info("[HttpServer] Config updated via UI: {}", body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
        res.status = 200;
        res.set_content(nlohmann::json{{"ok", true}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- GET /api/config/reset ---
    // Сбрасывает config.json в дефолты (ApplyDefaults + Save). Используется кнопкой
    // «Сбросить настройки» в UI, чтобы вернуть всё к заводским значениям.
    m_server->Get("/api/config/reset", [this](const httplib::Request&, httplib::Response& res) {
        if (!m_cfg) { res.status = 500; res.set_content("{\"ok\":false,\"error\":\"no_config\"}", "application/json"); return; }
        m_cfg->Reset();
        if (!m_cfg->Save()) {
            spdlog::error("[HttpServer] Config reset succeeded but Save() failed");
            res.status = 500;
            res.set_content("{\"ok\":false,\"error\":\"save_failed\"}", "application/json");
            return;
        }
        spdlog::info("[HttpServer] Config reset to defaults");
        res.status = 200;
        res.set_content(nlohmann::json{{"ok", true}, {"success", true}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- GET /api/config/export ---
    // Выдаёт текущий config.json как скачиваемый JSON-файл (Content-Disposition: attachment).
    m_server->Get("/api/config/export", [this](const httplib::Request&, httplib::Response& res) {
        nlohmann::json j = m_cfg ? m_cfg->Raw() : nlohmann::json::object();
        res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                "application/json");
        res.set_header("Content-Disposition", "attachment; filename=\"config.json\"");
    });

    // --- POST /api/config/import ---
    // Принимает JSON-конфиг и сохраняет его в config.json, перезаписывая текущие значения.
    m_server->Post("/api/config/import", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_cfg) { res.status = 500; res.set_content("{\"ok\":false,\"error\":\"no_config\"}", "application/json"); return; }

        nlohmann::json body;
        if (!req.body.empty()) {
            try { body = nlohmann::json::parse(req.body); }
            catch (...) { res.status = 400; res.set_content("{\"ok\":false,\"error\":\"invalid_json\"}", "application/json"); return; }
        }
        if (!body.is_object()) { res.status = 400; res.set_content("{\"ok\":false,\"error\":\"expected_object\"}", "application/json"); return; }

        // Применяем переданные ключи через Set() — те же, что и в /api/config.
        for (auto& [key, val] : body.items()) {
            m_cfg->Set(key, val);
        }
        if (!m_cfg->Save()) {
            spdlog::error("[HttpServer] Config import succeeded but Save() failed");
            res.status = 500;
            res.set_content("{\"ok\":false,\"error\":\"save_failed\"}", "application/json");
            return;
        }
        spdlog::info("[HttpServer] Config imported");
        res.status = 200;
        res.set_content(nlohmann::json{{"ok", true}, {"success", true}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- FOLDERS: GET /api/folders ---
    m_server->Get("/api/folders", [this](const httplib::Request& req, httplib::Response& res) {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; res.set_content("{\"error\":\"no_store\"}","application/json"); return; }

        // parentId: "" / "root" → корень, иначе — конкретная папка. Отсутствует → корень.
        std::string parentId = req.params.find("parentId") != req.params.end()
                              ? req.params.find("parentId")->second : "root";

        nlohmann::json arr=nlohmann::json::array();
        {
            SHam::Systems::Folder root{"root", "Корень", "", ChatUtils::NowIso(), ChatUtils::NowIso()};
            arr.push_back({{"id","root"},{"name","Корень"},{"parentId",""}, {"created_at", ""},
                {"updated_at", ChatUtils::NowIso()}});
        }
        for (const auto& f : store->ListFolders(parentId)) {
            arr.push_back({
                {"id", f.id}, {"name", f.name},
                {"parentId", (f.id == "root") ? "" : "root"},
                {"created_at", f.created_at}, {"updated_at", f.updated_at}
            });
        }
        res.set_content(nlohmann::json{{"folders", arr}}.dump(-1, ' ', false,
            nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- POST /api/folders ---
    m_server->Post("/api/folders", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
            if (!store) { res.status = 500; res.set_content("{\"error\":\"no_store\"}","application/json"); return; }

            std::string name="Новая папка";
            std::string parentId=(req.params.find("parentId")!=req.params.end())? req.params.find("parentId")->second: "";
            nlohmann::json body = nlohmann::json::object();
            if (!req.body.empty()) {
                try { body = nlohmann::json::parse(req.body); }
                catch (...) {}
            }

            std::string nm=body.value("name", name);
            // parentId: "" → root, "root" → root, иначе строка (проверяется в CreateFolder).
            std::string pid = parentId.empty() ? "root" : parentId;

            std::string id=store->CreateFolder(nm, pid);
            if (id.empty()) { res.status=400; res.set_content("{\"error\":\"create_failed\"}", "application/json"); return; }

            auto f=store->GetFolder(id);
            nlohmann::json out;
            if (f) {
                out={{"id",(*f).id},{"name",(*f).name},
                     {"parentId",( (*f).parentId=="root")?"":""+(*f).parentId},
                     {"created_at",(*f).created_at},{"updated_at",(*f).updated_at}};
            } else {
                res.status=404; res.set_content("{\"error\":\"not_found\"}", "application/json"); return;
            }
            res.status=201;
            res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        }
        catch (const std::exception& e) {
            spdlog::error("[HttpServer] POST /api/folders exception: {}", e.what());
            res.status=500;
            res.set_content(nlohmann::json{{"error","exception","message",e.what()}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
        }
        catch (...) {
            spdlog::error("[HttpServer] POST /api/folders unknown exception");
            res.status=500;
            res.set_content("{\"error\":\"unknown_exception\"}", "application/json");
        }
    });

    // --- GET /api/folders/:id ---
    m_server->Get(R"(/api/folders/([^/]+))",
        [this](const httplib::Request& req, httplib::Response& res)
    {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; res.set_content("{\"error\":\"no_store\"}","application/json"); return; }

        std::string id = req.matches[1];
        SHam::Systems::Folder rf;
        bool exists = false;
        auto fopt=store->GetFolder(id);
        if (fopt) { rf=*fopt; exists=true; }
        else if (id=="root") { exists=true; }

        if (!exists) { res.status=404; res.set_content("{\"error\":\"not_found\"}", "application/json"); return; }

        nlohmann::json out;
        if (id=="root") {
            out={"id","root","name","Корень","parentId","","created_at","","updated_at",ChatUtils::NowIso()};
        } else {
            out={"id",rf.id,"name",rf.name,"parentId",(rf.parentId=="root")?"":""+rf.parentId,"created_at",rf.created_at,"updated_at",rf.updated_at};
        }
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- DELETE /api/folders/:id ---
    m_server->Delete(R"(/api/folders/([^/]+))",
        [this](const httplib::Request& req, httplib::Response& res) {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; res.set_content("{\"error\":\"no_store\"}","application/json"); return; }

        std::string id = req.matches[1];
        if (id=="root") { res.status=400; res.set_content("{\"error\":\"cannot_delete_root\"}", "application/json"); return; }
        bool ok = store->DeleteFolder(id);
        res.status = ok ? 200 : 404;
        res.set_content(nlohmann::json{{"ok", ok}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- PATCH /api/folders/:id ---
    m_server->Patch(R"(/api/folders/([^/]+))",
        [this](const httplib::Request& req, httplib::Response& res) {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; res.set_content("{\"error\":\"no_store\"}","application/json"); return; }

        std::string id = req.matches[1];
        if (id=="root") { res.status=400; res.set_content("{\"error\":\"cannot_rename_root\"}", "application/json"); return; }

        nlohmann::json body = nlohmann::json::object();
        if (!req.body.empty()) {
            try { body = nlohmann::json::parse(req.body); }
            catch (...) {}
        }
        if (!body.contains("name")) { res.status=400; res.set_content("{\"error\":\"missing_name\"}", "application/json"); return; }

        std::string newName = body.value("name", "");
        bool ok = store->UpdateFolder(id, newName);
        res.status = ok ? 200 : 404;
        res.set_content(nlohmann::json{{"ok", ok}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- POST /api/folders/:id/moves ---
    m_server->Post(R"(/api/folders/([^/]+)/moves)",
        [this](const httplib::Request& req, httplib::Response& res) {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; res.set_content("{\"error\":\"no_store\"}","application/json"); return; }

        std::string folderId = req.matches[1];
        nlohmann::json body = nlohmann::json::object();
        if (!req.body.empty()) {
            try { body = nlohmann::json::parse(req.body); }
            catch (...) {}
        }
        if (!body.contains("chatId") || !body.contains("folderId")) {
            res.status=400; res.set_content("{\"error\":\"missing_chatId_or_folderId\"}", "application/json"); return;
        }

        std::string chatId = body.value("chatId", "");
        std::string newFolderId = body.value("folderId", "");
        if (newFolderId.empty() || newFolderId=="root") newFolderId="root";

        bool ok = store->MoveChat(chatId, newFolderId);
        res.status = ok ? 200 : 404;
        res.set_content(nlohmann::json{{"ok", ok}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- POST /api/tools/enable и /api/tools/disable ---
    // Переключение тулов по именам. Возвращает результат напрямую в HTTP-ответ (не в
    // WS-очередь). После мутации синхронизируем секцию tools.default_enabled с config.json.
    auto handleToolToggle = [this](bool enable, const httplib::Request& req, httplib::Response& res) {
        auto* agent  = m_systems ? m_systems->Get<Systems::AgentSystem>() : nullptr;
        auto* engine = agent ? agent->Engine() : nullptr;
        if (!engine) {
            res.status = 500;
            res.set_content("{\"ok\":false,\"error\":\"no_engine\"}", "application/json");
            return;
        }

        nlohmann::json body;
        try { body = nlohmann::json::parse(req.body); }
        catch (...) {
            res.status = 400;
            res.set_content("{\"ok\":false,\"error\":\"invalid_json\"}", "application/json");
            return;
        }

        if (!body.is_object() || !body.contains("tools") || !body["tools"].is_array()) {
            res.status = 400;
            res.set_content("{\"ok\":false,\"error\":\"invalid_params\"}", "application/json");
            return;
        }

        std::vector<std::string> names;
        for (const auto& item : body["tools"]) {
            if (item.is_string()) names.push_back(item.get<std::string>());
        }

        auto changed = enable ? engine->EnableTools(names) : engine->DisableTools(names);

        // Синхронизируем актуальный список включённых ЛОКАЛЬНЫХ тулов с config.json.
        // MCP-инструменты не сохраняем сюда: их состояние управляется сервером MCP,
        // а tools.default_enabled — только для локальных тулов (и только включённых).
        if (m_cfg) {
            nlohmann::json enabledArr = nlohmann::json::array();
            for (const auto& e : engine->AllToolEntries()) {
                if (e.enabled && e.kind == "local") enabledArr.push_back(e.name);
            }
            m_cfg->Set("tools.default_enabled", enabledArr);
            m_cfg->Save();
        }

        nlohmann::json out = {
            {"ok", true},
            {"payload", {
                {"success", true},
                {"action",  enable ? "enable" : "disable"},
                {"tools",   changed}
            }}
        };
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                        "application/json");
    };

    m_server->Post("/api/tools/enable",  [this, handleToolToggle](const httplib::Request& req, httplib::Response& res) {
        handleToolToggle(true, req, res);
    });
    m_server->Post("/api/tools/disable", [this, handleToolToggle](const httplib::Request& req, httplib::Response& res) {
        handleToolToggle(false, req, res);
    });

    // --- GET /api/tools ---
    // Возвращает полный список тулов (name/description/enabled/kind) для UI.
    m_server->Get("/api/tools", [this](const httplib::Request&, httplib::Response& res) {
        auto* engine = m_systems ? m_systems->Get<Systems::AgentSystem>()->Engine() : nullptr;
        if (!engine) { res.status = 500; res.set_content("{\"ok\":false,\"error\":\"no_engine\"}", "application/json"); return; }

        nlohmann::json arr = nlohmann::json::array();
        for (const auto& e : engine->AllToolEntries())
            arr.push_back({{"name", e.name}, {"description", e.description},
                {"enabled", e.enabled}, {"kind", e.kind}});

        nlohmann::json out = {{"ok", true}, {"payload", {{"tools", arr}}}};
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- GET /api/working-directory ---
    // Возвращает текущую рабочую директорию агента. Используется веб-интерфейсом,
    // чтобы сразу показать актуальный CWD при открытии страницы.
    m_server->Get("/api/working-directory", [this, wd](const httplib::Request&, httplib::Response& res) {
        if (!wd) { res.status = 500; res.set_content("{\"error\":\"no_working_dir\"}", "application/json"); return; }
        res.set_content(nlohmann::json{{"ok", true}, {"cwd", wd->ToUtf8()}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                "application/json");
    });

    // --- GET /api/chats ---
    m_server->Get("/api/chats", [this](const httplib::Request& req, httplib::Response& res) {
        spdlog::debug("[HttpServer] /api/chats handler entered, m_systems={}", m_systems ? "non-null" : "NULL");
        if (!m_systems) { res.status = 500; res.set_content("{\"error\":\"no_systems\"}", "application/json"); return; }
        auto* store = m_systems->Get<Systems::ChatStore>();
        spdlog::debug("[HttpServer] store={}", store ? "found" : "NULL");
        if (!store) { res.status = 500; res.set_content("{\"error\":\"no_store\"}", "application/json"); return; }

        nlohmann::json arr = nlohmann::json::array();
        for (const auto& s : store->List()) {
            arr.push_back({
                {"id", s.id},
                {"title", s.title},
                {"updated_at", s.updated_at},
                {"folderId", s.folderId},
                {"message_count", s.message_count}
            });
        }
        res.set_content(nlohmann::json{{"chats", arr}}.dump(-1, ' ', false,
            nlohmann::json::error_handler_t::replace), "application/json");
        spdlog::debug("[HttpServer] /api/chats response chats=", arr.size());
    });

    // --- POST /api/chats ---
    m_server->Post("/api/chats", [this](const httplib::Request& req, httplib::Response& res) {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; return; }

        std::string title = "Новый чат";
        std::string folderId = (req.params.find("folderId") != req.params.end()) ? req.params.find("folderId")->second : "";
        if (!req.body.empty()) {
            try {
                auto j = nlohmann::json::parse(req.body);
                title = j.value("title", title);
                folderId = j.value("folderId", folderId);
            } catch (...) {}
        }
        std::string id = store->Create(title, folderId.empty() ? "root" : folderId);
        auto chat = store->Get(id);
        nlohmann::json out = {{"id", id}, {"title", chat ? chat->title : title}};
        res.status = 201;
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                    "application/json");
    });

    // --- GET /api/chats/:id ---
    m_server->Get(R"(/api/chats/([^/]+))",
        [this](const httplib::Request& req, httplib::Response& res)
    {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; return; }

        std::string id = req.matches[1];
        auto chat = store->Get(id);
        if (!chat) {
            res.status = 404;
            res.set_content("{\"error\":\"not_found\"}", "application/json");
            return;
        }
        nlohmann::json msgs = nlohmann::json::array();
        for (const auto& m : chat->messages)
            msgs.push_back(MessageToJson(m, "/uploads/"));
        nlohmann::json out = {
            {"id", chat->id}, {"title", chat->title},
            {"created_at", chat->created_at}, {"updated_at", chat->updated_at},
            {"messages", msgs}
        };
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                    "application/json");
    });

    // --- GET /api/chats/:id/messages?before=&limit= ---
    // Cursor-based pagination для бесконечной прокрутки истории (загрузка старых
    // сообщений «наверх», не тащим всё в браузер сразу).
    // before — ISO-8601 timestamp (курсор «до»); limit — сколько порции.
    m_server->Get(R"(/api/chats/([^/]+)/messages)",
        [this](const httplib::Request& req, httplib::Response& res)
    {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; return; }

        std::string id = req.matches[1];
        auto chat = store->Get(id);
        if (!chat) {
            res.status = 404;
            res.set_content("{\"error\":\"not_found\"}", "application/json");
            return;
        }

        std::string before;
        std::size_t limit = 50;
        for (const auto& kv : req.params) {
            if (kv.first == "before")       before = kv.second;
            else if (kv.first == "limit") {
                limit = static_cast<std::size_t>(std::strtoull(kv.second.data(), nullptr, 10));
            }
        }
        if (limit == 0) limit = 50;
        if (limit > 500) limit = 500;

        auto msgs = store->GetPaginatedMessages(id, before, limit);
        std::size_t total = store->GetChatMessagesCount(id);
        std::size_t loaded = msgs.size();
        nlohmann::json msgArr = nlohmann::json::array();
        for (const auto& m : msgs)
            msgArr.push_back(MessageToJson(*m, "/uploads/"));

        nlohmann::json out = {
            {"id", chat->id}, {"title", chat->title},
            {"created_at", chat->created_at}, {"updated_at", chat->updated_at},
            {"total", total}, {"limit", limit},
            {"loaded", loaded},
            {"has_more", loaded < total},
            {"before", before},
            {"messages", msgArr}
        };
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                     "application/json");
     });

    // --- GET /api/chats/:id/recent?limit= ---
    // Последние N сообщений чата (быстрый просмотр без тащи полной истории).
    m_server->Get(R"(/api/chats/([^/]+)/recent)",
        [this](const httplib::Request& req, httplib::Response& res)
    {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; return; }

        std::string id = req.matches[1];
        auto chat = store->Get(id);
        if (!chat) {
            res.status = 404;
            res.set_content("{\"error\":\"not_found\"}", "application/json");
            return;
        }

        std::size_t limit = 50;
        for (const auto& kv : req.params) {
            if (kv.first == "limit") {
                limit = static_cast<std::size_t>(std::strtoull(kv.second.data(), nullptr, 10));
            }
        }
        if (limit == 0) limit = 50;
        if (limit > 500) limit = 500;

        auto msgs = store->GetRecentMessages(id, limit);
        std::size_t total = store->GetChatMessagesCount(id);
        std::size_t loaded = msgs.size();
        nlohmann::json msgArr = nlohmann::json::array();
        for (const auto& m : msgs)
            msgArr.push_back(MessageToJson(*m, "/uploads/"));

        nlohmann::json out = {
            {"id", chat->id}, {"title", chat->title},
            {"created_at", chat->created_at}, {"updated_at", chat->updated_at},
            {"total", total}, {"limit", limit},
            {"loaded", loaded},
            {"has_more", loaded < limit},
            {"messages", msgArr}
        };
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                     "application/json");
    });

    // --- DELETE /api/chats/:id ---
    m_server->Delete(R"(/api/chats/([^/]+))",
        [this](const httplib::Request& req, httplib::Response& res)
    {
        auto* store = m_systems ? m_systems->Get<Systems::ChatStore>() : nullptr;
        if (!store) { res.status = 500; return; }

        std::string id = req.matches[1];
        bool ok = store->Delete(id);
        res.status = ok ? 200 : 404;
        res.set_content(nlohmann::json{{"ok", ok}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                    "application/json");
    });
    // --- GET /api/memory ---
    // Возвращает все записи памяти. Если MemorySystem зарегистрирован — через stats()
    // и recall(). Если нет — пустой массив.
    m_server->Get("/api/memory", [this](const httplib::Request&, httplib::Response& res) {
        auto* memory = m_systems ? m_systems->Get<Systems::MemorySystem>() : nullptr;
        if (!memory) {
            res.status = 200;
            res.set_content(nlohmann::json{{"records", nlohmann::json::array()}, {"total", 0}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
            return;
        }
        auto stats = memory->Get()->stats();
        nlohmann::json recordsArr = nlohmann::json::array();
        // stats() не возвращает записи напрямую — используем recall с большим top_k,
        // чтобы получить все записи. Если recall недоступен, вернём пустой список.
        // Для совместимости используем recall("") с максимальным top_k.
        auto allRecs = memory->Get()->recall("", 0);
        for (const auto& e : allRecs) {
            nlohmann::json rec;
            rec["id"] = e.id;
            rec["text"] = e.text;
            rec["category"] = e.category;
            rec["status"] = e.status;
            rec["priority"] = e.priority;
            rec["source"] = e.source;
            rec["project"] = e.project;
            rec["branch"] = e.branch;
            rec["created_at"] = e.created_at ? std::chrono::system_clock::to_time_t(std::chrono::system_clock::from_time_t(e.created_at)) : 0;
            rec["updated_at"] = e.updated_at ? std::chrono::system_clock::to_time_t(std::chrono::system_clock::from_time_t(e.updated_at)) : 0;
            rec["tags"] = nlohmann::json::array();
            for (const auto& t : e.tags) rec["tags"].push_back(t);
            rec["references"] = nlohmann::json::array();
            for (const auto& r : e.references) rec["references"].push_back(static_cast<int64_t>(r));
            recordsArr.push_back(rec);
        }
        res.status = 200;
        res.set_content(nlohmann::json{{"records", recordsArr}, {"total", static_cast<int64_t>(recordsArr.size())}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- POST /api/memory/search ---
    // Принимает JSON body: { query, category, top_k }.
    // Если MemorySystem есть — вызвать memory->recall(query, top_k, category).
    // Если нет — вернуть { records: [], total: 0 }.
    m_server->Post("/api/memory/search", [this](const httplib::Request& req, httplib::Response& res) {
        auto* memory = m_systems ? m_systems->Get<Systems::MemorySystem>() : nullptr;
        nlohmann::json body;
        if (!req.body.empty()) {
            try { body = nlohmann::json::parse(req.body); }
            catch (...) { res.status = 400; res.set_content("{\"error\":\"invalid_json\"}", "application/json"); return; }
        }
        if (!body.is_object()) { res.status = 400; res.set_content("{\"error\":\"expected_object\"}", "application/json"); return; }

        std::string query = body.value("query", "");
        std::string category = body.value("category", "");
        int top_k = body.value("top_k", 0);
        if (top_k < 0) top_k = 0;

        if (!memory) {
            res.status = 200;
            res.set_content(nlohmann::json{{"records", nlohmann::json::array()}, {"total", 0}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
            return;
        }

        auto recs = memory->Get()->recall(query, top_k, category);
        nlohmann::json recordsArr = nlohmann::json::array();
        for (const auto& e : recs) {
            nlohmann::json rec;
            rec["id"] = e.id;
            rec["text"] = e.text;
            rec["category"] = e.category;
            rec["status"] = e.status;
            rec["priority"] = e.priority;
            rec["source"] = e.source;
            rec["project"] = e.project;
            rec["branch"] = e.branch;
            rec["created_at"] = e.created_at ? std::chrono::system_clock::to_time_t(std::chrono::system_clock::from_time_t(e.created_at)) : 0;
            rec["updated_at"] = e.updated_at ? std::chrono::system_clock::to_time_t(std::chrono::system_clock::from_time_t(e.updated_at)) : 0;
            rec["tags"] = nlohmann::json::array();
            for (const auto& t : e.tags) rec["tags"].push_back(t);
            rec["references"] = nlohmann::json::array();
            for (const auto& r : e.references) rec["references"].push_back(static_cast<int64_t>(r));
            recordsArr.push_back(rec);
        }
        res.status = 200;
        res.set_content(nlohmann::json{{"records", recordsArr}, {"total", static_cast<int64_t>(recordsArr.size())}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // --- GET /api/usage ---
    // Возвращает метрики использования. Если LlmEngine доступен через AgentSystem — получить
    // TokenCount из конфига (n_ctx, used, pct, ok, model). Если нет — заглушка.
    m_server->Get("/api/usage", [this](const httplib::Request&, httplib::Response& res) {
        auto* agent = m_systems ? m_systems->Get<Systems::AgentSystem>() : nullptr;
        nlohmann::json out;
        if (agent && agent->Engine()) {
            auto* engine = agent->Engine();
            // Используем публичный метод GetUsage с пустым ChatMessage для получения TokenCount.
            SHam::Events::ChatMessage dummy;
            SHam::Llm::TokenCount tc = engine->GetUsage(dummy, {});
            out["n_ctx"] = tc.n_ctx;
            out["used"] = tc.used;
            out["pct"] = tc.pct;
            out["ok"] = tc.ok;
            out["model"] = engine->Config().model;
            out["ts"] = SHam::Systems::ChatUtils::NowIso();
        } else {
            out["n_ctx"] = 0;
            out["used"] = 0;
            out["pct"] = 0;
            out["ok"] = false;
            out["model"] = "unknown";
            out["ts"] = SHam::Systems::ChatUtils::NowIso();
        }
        res.status = 200;
        res.set_content(out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    m_server->set_error_handler([](const httplib::Request& req, httplib::Response& res) {
        if (res.status != 404) return;

        if (req.path.starts_with("/api")) {
            nlohmann::json j = {
                {"error", "not_found"},
                {"path",  req.path}
            };
            res.set_content(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
                        "application/json");
        } else {
            res.set_content("404 Not Found: " + req.path + "\n", "text/plain");
        }
    });

    if (!m_server->bind_to_port(m_host, m_port)) {
        spdlog::error("[HttpServer] Failed to bind {}:{}", m_host, m_port);
        m_server.reset();
        return false;
    }

    m_thread = std::jthread([this](std::stop_token) {
        spdlog::info("[HttpServer] Listening on {}:{}", m_host, m_port);
        m_server->listen_after_bind();
        spdlog::info("[HttpServer] Listener stopped");
    });

    return true;
}

void HttpServer::Shutdown()
{
    if (m_server) m_server->stop();
    if (m_thread.joinable()) m_thread.join();
    m_server.reset();
}

} // namespace SHam::Systems

#include "Systems/ChatStore.h"
#include "Systems/ChatUtils.h"
#include "Core/Config.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <fstream>
#include <utility>
#include <string_view>

namespace SHam::Systems {

namespace {

constexpr const char*  kDefaultTitle    = "Новый чат";
constexpr const char*  kUploadsSubdir   = "uploads";
constexpr std::size_t  kAutoTitleMaxLen = 40;

// ─── JSON (de)serialization ────────────────────────────────────────────────

nlohmann::json ToJson(const StoredToolStep& s) {
    return { {"callId", s.callId}, {"name", s.name},
             {"arguments", s.arguments}, {"result", s.result} };
}

StoredToolStep ToolStepFromJson(const nlohmann::json& j) {
    StoredToolStep s;
    s.callId    = j.value("callId", "");
    s.name      = j.value("name", "");
    s.arguments = j.value("arguments", "");
    s.result    = j.value("result", "");
    return s;
}

nlohmann::json ToJson(const StoredMessage& m) {
    nlohmann::json j = { {"role", m.role}, {"content", m.content}, {"ts", m.ts} };
    if (!m.attachments.empty()) j["attachments"] = m.attachments;
    if (!m.reasoning.empty())   j["reasoning"]   = m.reasoning;
    if (!m.toolCallId.empty())  j["tool_call_id"] = m.toolCallId;
    if (!m.toolCalls.empty())   j["tool_calls"]   = m.toolCalls;
    if (!m.tools.empty()) {
        j["tools"] = nlohmann::json::array();
        for (const auto& s : m.tools) j["tools"].push_back(ToJson(s));
    }
    return j;
}

StoredMessage MessageFromJson(const nlohmann::json& m) {
    StoredMessage sm;
    sm.role    = m.value("role", "user");
    sm.content = m.value("content", "");
    sm.ts      = m.value("ts", "");

    if (m.contains("attachments") && m["attachments"].is_array()) {
        for (const auto& a : m["attachments"])
            if (a.is_string()) sm.attachments.push_back(a.get<std::string>());
    }
    if (m.contains("reasoning") && m["reasoning"].is_string())
        sm.reasoning = m["reasoning"].get<std::string>();
    if (m.contains("tool_call_id") && m["tool_call_id"].is_string())
        sm.toolCallId = m["tool_call_id"].get<std::string>();
    if (m.contains("tool_calls") && m["tool_calls"].is_array())
        sm.toolCalls = m["tool_calls"];
    if (m.contains("tools") && m["tools"].is_array()) {
        for (const auto& t : m["tools"])
            if (t.is_object()) sm.tools.push_back(ToolStepFromJson(t));
    }
    return sm;
}

nlohmann::json ToJson(const ChatData& c) {
    nlohmann::json j;
    j["id"]         = c.id;
    j["title"]      = c.title;
    j["created_at"] = c.created_at;
    j["updated_at"] = c.updated_at;
    j["folderId"]   = c.folderId;
    j["messages"]   = nlohmann::json::array();
    for (const auto& m : c.messages) j["messages"].push_back(ToJson(m));
    return j;
}

ChatData ChatFromJson(const nlohmann::json& j, const std::string& fallbackId) {
    ChatData c;
    c.id         = j.value("id", fallbackId);
    c.title      = j.value("title", kDefaultTitle);
    c.created_at = j.value("created_at", ChatUtils::NowIso());
    c.updated_at = j.value("updated_at", c.created_at);
    c.folderId   = j.value("folderId", "");
    if (j.contains("messages") && j["messages"].is_array()) {
        for (const auto& m : j["messages"])
            c.messages.push_back(MessageFromJson(m));
    }
    return c;
}

// Отклоняет "..", абсолютные пути и пустые компоненты — защита от
// выхода за пределы uploads/ при чтении по клиентскому пути.
bool IsSafeRelativePath(const std::string& path)
{
    if (path.empty()) return false;
    const std::filesystem::path p(path);
    if (p.is_absolute()) return false;
    for (const auto& part : p) {
        if (part == "..") return false;
        if (part == "." || part.empty()) return false;
    }
    return true;
}

} // namespace

// ─── Lifecycle ─────────────────────────────────────────────────────────────

bool ChatStore::Init(Core::SystemContext& ctx)
{
    const auto dirStr = ctx.config.Get<std::string>("storage.chats_dir", "data/chats");
    m_dir = (ctx.config.Home() / dirStr).lexically_normal();

    std::error_code ec;
    // create_directories возвращает false, если директория уже существует —
    // это не ошибка. Создаём только если её нет.
    if (!std::filesystem::exists(m_dir, ec)) {
        if (!std::filesystem::create_directories(m_dir, ec)) {
            spdlog::error("[ChatStore] Cannot create dir {}: {}", m_dir.string(), ec.message());
            return false;
        }
    }

    // Папки хранятся в data/chats/folders/ — создаём при инициализации.
    m_foldersDir = m_dir / "folders";
    std::error_code fec;
    // create_directories возвращает false, если директория уже существует —
    // это не ошибка. Создаём только если её нет.
    if (!std::filesystem::exists(m_foldersDir, fec)) {
        if (!std::filesystem::create_directories(m_foldersDir, fec)) {
            spdlog::error("[ChatStore] Cannot create folders dir {}: {}", m_foldersDir.string(), fec.message());
            return false;
        }
    }

    LoadFromDisk();
    spdlog::info("[ChatStore] Ready. dir='{}' chats={} folders={}",
                 m_dir.string(), m_chats.size(), m_folders.size());
    return true;
}

std::filesystem::path ChatStore::ChatPath(const std::string& id) const
{
    return m_dir / (id + ".json");
}

void ChatStore::LoadFromDisk()
{
    std::lock_guard lk(m_mtx);
    m_chats.clear();
    m_folders.clear();

    std::error_code ec;
    if (!std::filesystem::is_directory(m_dir, ec)) return;

    // Чаты: data/chats/<id>.json
    for (const auto& entry : std::filesystem::directory_iterator(m_dir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;

        try {
            std::ifstream in(entry.path());
            if (!in.is_open()) continue;

            nlohmann::json j;
            in >> j;

            ChatData c = ChatFromJson(j, entry.path().stem().string());
            m_chats[c.id] = std::move(c);
        } catch (const std::exception& e) {
            spdlog::warn("[ChatStore] Skip bad file '{}': {}",
                         entry.path().string(), e.what());
        }
    }

    // Папки: data/chats/folders/<id>.json
    std::error_code fec;
    if (!std::filesystem::is_directory(m_foldersDir, fec)) return;

    for (const auto& entry : std::filesystem::directory_iterator(m_foldersDir, fec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;

        try {
            std::ifstream in(entry.path());
            if (!in.is_open()) continue;

            nlohmann::json j;
            in >> j;

            Folder f;
            f.id         = j.value("id", "");
            f.name       = j.value("name", "");
            f.parentId   = j.value("parentId", "");
            f.created_at = j.value("created_at", ChatUtils::NowIso());
            f.updated_at = j.value("updated_at", f.created_at);
            m_folders[f.id] = std::move(f);
        } catch (const std::exception& e) {
            spdlog::warn("[ChatStore] Skip bad folder file '{}': {}",
                         entry.path().string(), e.what());
        }
    }
}

// ─── Persist ───────────────────────────────────────────────────────────────

bool ChatStore::SaveChatLocked(const ChatData& c) const
{
    const auto path = ChatPath(c.id);
    const auto tmp  = std::filesystem::path(path.string() + ".tmp");

    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out.is_open()) {
            spdlog::error("[ChatStore] Cannot write '{}'", tmp.string());
            return false;
        }
        out << ToJson(c).dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        if (!out.good()) {
            spdlog::error("[ChatStore] Write failed for '{}'", tmp.string());
            return false;
        }
    }

    // Атомарная подмена: не оставляем полу-записанный JSON на диске.
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        spdlog::error("[ChatStore] Rename '{}' -> '{}' failed: {}",
                      tmp.string(), path.string(), ec.message());
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

// ─── CRUD ──────────────────────────────────────────────────────────────────

std::string ChatStore::Create(const std::string& title, const std::string& folderId)
{
    std::lock_guard lk(m_mtx);

    ChatData c;
    c.id         = ChatUtils::GenerateId("c");
    c.title      = title.empty() ? kDefaultTitle : title;
    c.created_at = ChatUtils::NowIso();
    c.updated_at = c.created_at;
    c.folderId   = folderId;

    m_chats[c.id] = c;
    SaveChatLocked(c);
    return c.id;
}

bool ChatStore::Delete(const std::string& id)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(id);
    if (it == m_chats.end()) return false;

    std::error_code ec;
    std::filesystem::remove(ChatPath(id), ec);
    m_chats.erase(it);
    return true;
}

std::optional<ChatData> ChatStore::Get(const std::string& id) const
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(id);
    if (it == m_chats.end()) return std::nullopt;
    return it->second;
}

// ─── Cursor-based pagination ─────────────────────────────────────────────────
// ts хранится как фикс-ширинная ISO8601 строка с UTC → сравнение «как строка»
// эквивалентно хронологическому. append-only → порядок не ломается.

std::size_t ChatStore::GetChatMessagesCount(const std::string& id) const
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(id);
    return (it == m_chats.end()) ? 0u : it->second.messages.size();
}

std::vector<std::shared_ptr<const StoredMessage>> ChatStore::GetPaginatedMessages(
        const std::string& id, const std::string& before, std::size_t limit) const
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(id);
    if (it == m_chats.end()) return {};

    const auto& messages = it->second.messages;
    // ts — фикс-ширинная ISO8601 UTC → сравнение как строка = хронологическое.
    // Собираем все сообщения строго СТАРШЕ курсора (m.ts < before) в порядке появления,
    // затем берём последние `limit` из них и разворачиваем — чтобы вернуть хронологический
    // порядок «наверх» (новые старше курсора идут раньше в выводе).
    std::vector<std::shared_ptr<const StoredMessage>> older;
    older.reserve(messages.size());
    for (const auto& m : messages) {
        if (!before.empty() && !(m.ts < before)) continue;  // проходим те, что ≤ курсора
        older.push_back(std::make_shared<const StoredMessage>(m));
    }
    if (older.size() > limit) older.erase(older.begin(), older.begin() + (older.size() - limit));
    return older;
}

std::vector<std::shared_ptr<const StoredMessage>> ChatStore::GetRecentMessages(
        const std::string& id, std::size_t limit) const
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(id);
    if (it == m_chats.end()) return {};

    const auto& messages = it->second.messages;
    if (messages.empty() || limit == 0) return {};
    std::size_t take = std::min(limit, messages.size());
    // Последние `take` сообщений в обратном порядке (самое новое последним).
    std::vector<std::shared_ptr<const StoredMessage>> recent;
    recent.reserve(take);
    for (std::size_t i = messages.size(); i-- > messages.size() - take; ) {
        recent.push_back(std::make_shared<const StoredMessage>(messages[i]));
    }
    return recent;
}

std::vector<ChatSummary> ChatStore::List() const
{
    std::lock_guard lk(m_mtx);

    std::vector<ChatSummary> out;
    out.reserve(m_chats.size());
    for (const auto& [_, c] : m_chats)
        out.push_back({ c.id, c.title, c.updated_at, c.folderId, c.messages.size() });

    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.updated_at > b.updated_at; });
    return out;
}

// ─── Append ────────────────────────────────────────────────────────────────

bool ChatStore::AppendStoredMessageLocked(const std::string& chatId, StoredMessage m)
{
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;

    it->second.messages.push_back(std::move(m));
    it->second.updated_at = ChatUtils::NowIso();
    SaveChatLocked(it->second);
    return true;
}

bool ChatStore::AppendMessage(const std::string& chatId,
                              const std::string& role,
                              const std::string& content,
                              const std::vector<std::string>& attachments)
{
    std::lock_guard lk(m_mtx);

    StoredMessage m;
    m.role        = role;
    m.content     = content;
    m.ts          = ChatUtils::NowIso();
    m.attachments = attachments;
    return AppendStoredMessageLocked(chatId, std::move(m));
}

// Сохраняет весь обмен одного tool-вызова одним блоком:
//   1) assistant-сообщение с массивом tool_calls (в формате OpenAI);
//   2) по одному tool-сообщению на каждый вызов с результатом.
// Так гарантируется, что assistant/tool всегда идут парой — модель поймёт цепочку.
bool ChatStore::AppendToolExchange(const std::string& chatId,
                                   const std::string& assistantContent,
                                   const std::vector<StoredToolStep>& steps,
                                   const std::string& reasoning)
{
    // AppendStoredMessageLocked НЕ берёт m_mtx (вызывается под уже удерживаемым lock),
    // поэтому держим один общий lock на всё время обмена — иначе дедлок.
    std::lock_guard lk(m_mtx);

    {
        StoredMessage m;
        m.role    = "assistant";
        m.content = assistantContent;    // может быть пустым — это нормально
        m.ts      = ChatUtils::NowIso();
        m.reasoning = reasoning;         // мысли модели перед этим шагом инструмента
        m.tools   = steps;               // для UI

        m.toolCalls = nlohmann::json::array();
        for (const auto& s : steps) {
            m.toolCalls.push_back({
                {"id",   s.callId},
                {"type", "function"},
                {"function", {{"name", s.name}, {"arguments", s.arguments}}}
            });
        }
        if (!AppendStoredMessageLocked(chatId, std::move(m))) return false;
    }

    // 2. Сохраняем по одному tool-сообщению на каждый вызов.
    for (const auto& s : steps) {
        StoredMessage m;
        m.role        = "tool";
        m.toolCallId  = s.callId;
        m.content     = s.result;
        m.ts          = ChatUtils::NowIso();
        if (!AppendStoredMessageLocked(chatId, std::move(m))) return false;
    }
    return true;
}

// Финальное assistant-сообщение turn'а: content + опциональный reasoning.
bool ChatStore::AppendAssistantMessage(const std::string& chatId,
                                       const std::string& content,
                                       const std::string& reasoning,
                                       const std::vector<StoredToolStep>& tools)
{
    std::lock_guard lk(m_mtx);

    StoredMessage m;
    m.role      = "assistant";
    m.content   = content;
    m.reasoning = reasoning;
    m.tools     = tools;
    m.ts        = ChatUtils::NowIso();
    return AppendStoredMessageLocked(chatId, std::move(m));
}

// ─── Assistant message / JSON export ────────────────────────────────────────

// ─── Attachments ───────────────────────────────────────────────────────────

std::string ChatStore::SaveAttachment(const std::string& chatId, const std::string& dataUrl)
{
    auto parsed = ChatUtils::ParseDataUrl(dataUrl);
    if (!parsed) {
        spdlog::warn("[ChatStore] SaveAttachment: not a data-URL ({} bytes)", dataUrl.size());
        return "";
    }

    std::error_code ec;
    auto chatDir = m_dir / kUploadsSubdir / chatId;
    std::filesystem::create_directories(chatDir, ec);
    if (ec) {
        spdlog::warn("[ChatStore] SaveAttachment: mkdir '{}' failed: {}",
                     chatDir.string(), ec.message());
        return "";
    }

    const std::string id   = ChatUtils::GenerateId("a");
    const auto        path = chatDir / (id + ".txt");

    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            spdlog::warn("[ChatStore] SaveAttachment: cannot write '{}'", path.string());
            return "";
        }
        out << dataUrl;
        if (!out.good()) {
            spdlog::warn("[ChatStore] SaveAttachment: write failed for '{}'", path.string());
            return "";
        }
    }

    spdlog::info("[ChatStore] Saved data-URL {} bytes -> '{}'",
                 dataUrl.size(), path.string());

    // Относительный путь от data/<chats>/uploads — URL = "/uploads/<chatId>/<id>.txt".
    return chatId + "/" + id + ".txt";
}

std::string ChatStore::DataUrlForPath(const std::string& path)
{
    if (!IsSafeRelativePath(path)) {
        spdlog::warn("[ChatStore] DataUrlForPath: rejected unsafe path '{}'", path);
        return "";
    }

    const std::filesystem::path p = (m_dir / kUploadsSubdir) / path;

    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec)) {
        spdlog::warn("[ChatStore] DataUrlForPath: not a file '{}' (ec={})",
                     p.string(), ec.message());
        return "";
    }

    std::ifstream f(p, std::ios::binary);
    if (!f) {
        spdlog::warn("[ChatStore] DataUrlForPath: cannot open '{}'", p.string());
        return "";
    }

    std::string s((std::istreambuf_iterator<char>(f)),
                   std::istreambuf_iterator<char>());
    if (s.empty()) {
        spdlog::warn("[ChatStore] DataUrlForPath: empty file '{}'", p.string());
        return "";
    }

    // Обрезаем возможные \r\n/табы/пробелы по краям — data-URL должен быть одной строкой.
    const auto b = s.find_first_not_of("\r\n\t ");
    if (b == std::string::npos) return "";
    const auto e = s.find_last_not_of("\r\n\t ");
    return s.substr(b, e - b + 1);
}

// ─── Title ─────────────────────────────────────────────────────────────────

bool ChatStore::SetTitle(const std::string& chatId, const std::string& title)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;

    it->second.title      = title;
    it->second.updated_at = ChatUtils::NowIso();
    SaveChatLocked(it->second);
    return true;
}

bool ChatStore::AutoTitle(const std::string& chatId, const std::string& firstMessage)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;

    auto& title = it->second.title;
    if (!title.empty() && title != kDefaultTitle) return false;

    std::string t = firstMessage;
    if (auto nl = t.find('\n'); nl != std::string::npos) t.resize(nl);
    if (t.size() > kAutoTitleMaxLen) t = t.substr(0, kAutoTitleMaxLen) + "…";
    if (t.empty()) t = kDefaultTitle;

    title = t;
    it->second.updated_at = ChatUtils::NowIso();
    SaveChatLocked(it->second);
    return true;
}

// ─── Папки (folder tree) ────────────────────────────────────────────────────

std::filesystem::path ChatStore::FolderPath(const std::string& id) const
{
    return m_foldersDir / (id + ".json");
}

bool ChatStore::SaveFolderLocked(const Folder& f) const
{
    const auto path = FolderPath(f.id);
    const auto tmp  = std::filesystem::path(path.string() + ".tmp");

    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out.is_open()) {
            spdlog::error("[ChatStore] Cannot write '{}'", tmp.string());
            return false;
        }
        out << nlohmann::json{
            {"id",         f.id},
            {"name",       f.name},
            {"parentId",   f.parentId},
            {"created_at", f.created_at},
            {"updated_at", f.updated_at},
        }.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        if (!out.good()) {
            spdlog::error("[ChatStore] Write failed for '{}'", tmp.string());
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        spdlog::error("[ChatStore] Rename '{}' -> '{}' failed: {}",
                      tmp.string(), path.string(), ec.message());
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

std::string ChatStore::CreateFolder(const std::string& name, const std::string& parentId)
{
    std::lock_guard lk(m_mtx);

    // parentId "root" допустим; иначе должно существовать уже созданная папка.
    if (parentId != "root") {
        auto p = m_folders.find(parentId);
        if (p == m_folders.end()) return "";
    }

    // имя не пустое, уникальное среди сестёр根.
    const std::string nm = name.empty() ? "Новая папка" : name;
    for (const auto& [_, f] : m_folders)
        if (f.parentId == parentId && f.name == nm) return "";

    Folder f;
    f.id         = ChatUtils::GenerateId("f");
    f.name       = nm;
    f.parentId   = parentId;
    f.created_at = ChatUtils::NowIso();
    f.updated_at = f.created_at;

    m_folders[f.id] = f;
    if (!SaveFolderLocked(f)) return "";
    return f.id;
}

std::optional<Folder> ChatStore::GetFolder(const std::string& id) const
{
    std::lock_guard lk(m_mtx);
    auto it = m_folders.find(id);
    if (it == m_folders.end()) return std::nullopt;
    return it->second;
}

std::vector<Folder> ChatStore::ListFolders(const std::string& parentId) const
{
    std::lock_guard lk(m_mtx);

    std::vector<Folder> out;
    out.reserve(m_folders.size());
    for (const auto& [_, f] : m_folders)
        if (f.parentId == parentId) out.push_back(f);

    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.updated_at > b.updated_at; });
    return out;
}

bool ChatStore::UpdateFolder(const std::string& id, const std::string& name)
{
    std::lock_guard lk(m_mtx);
    auto it = m_folders.find(id);
    if (it == m_folders.end()) return false;

    it->second.name      = name;
    it->second.updated_at = ChatUtils::NowIso();
    return SaveFolderLocked(it->second);
}

bool ChatStore::DeleteFolder(const std::string& id)
{
    std::lock_guard lk(m_mtx);
    auto it = m_folders.find(id);
    if (it == m_folders.end()) return false;

    // Рекурсивное удаление всех папок-на потомках, затем папки.
    std::vector<std::string> toDelete;
    std::vector<std::string> stack{ id };
    while (!stack.empty()) {
        const std::string cur = stack.back();
        stack.pop_back();
        toDelete.push_back(cur);
        for (const auto& [_, f] : m_folders)
            if (f.parentId == cur) stack.push_back(f.id);
    }
    // Удаляем от самых глубоких к самым внешним.
    std::sort(toDelete.begin(), toDelete.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    for (const auto& delId : toDelete) {
        m_folders.erase(delId);
        std::error_code ec;
        std::filesystem::remove(FolderPath(delId), ec);
    }
    return true;
}

bool ChatStore::MoveChat(const std::string& chatId, const std::string& folderId)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;

    // Папка корня всегда допустима; иначе проверяем существование.
    if (folderId != "root" && m_folders.find(folderId) == m_folders.end()) return false;

    it->second.folderId = folderId;
    it->second.updated_at = ChatUtils::NowIso();
    SaveChatLocked(it->second);
    return true;
}

} // namespace SHam::Systems
#include "Systems/ChatStore.h"
#include "Core/Config.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>

namespace SHam::Systems {

namespace {
constexpr const char* kDefaultTitle = "Новый чат";
}

std::string ChatStore::NowIso()
{
    auto now = std::chrono::system_clock::now();
    auto t   = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

std::string ChatStore::GenerateId()
{
    static thread_local std::mt19937_64 rng{ std::random_device{}() };
    static const char* hex = "0123456789abcdef";
    std::string id = "c";
    for (int i = 0; i < 12; ++i) id += hex[rng() % 16];
    return id;
}

std::filesystem::path ChatStore::ChatPath(const std::string& id) const
{
    return m_dir / (id + ".json");
}

bool ChatStore::Init(Core::SystemContext& ctx)
{
    const auto dirStr = ctx.config.Get<std::string>("storage.chats_dir", "data/chats");
    m_dir = std::filesystem::absolute(dirStr).lexically_normal();

    std::error_code ec;
    std::filesystem::create_directories(m_dir, ec);
    if (ec) {
        spdlog::error("[ChatStore] Cannot create dir {}: {}",
                      m_dir.string(), ec.message());
        return false;
    }

    LoadFromDisk();
    spdlog::info("[ChatStore] Ready. dir='{}' chats={}",
                 m_dir.string(), m_chats.size());
    return true;
}

void ChatStore::LoadFromDisk()
{
    std::lock_guard lk(m_mtx);
    m_chats.clear();

    std::error_code ec;
    if (!std::filesystem::is_directory(m_dir, ec)) return;

    for (auto& entry : std::filesystem::directory_iterator(m_dir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != ".json") continue;

        std::ifstream in(entry.path());
        if (!in.is_open()) continue;

        try {
            nlohmann::json j;
            in >> j;
            ChatData c;
            c.id         = j.value("id", entry.path().stem().string());
            c.title      = j.value("title", kDefaultTitle);
            c.created_at = j.value("created_at", NowIso());
            c.updated_at = j.value("updated_at", c.created_at);
            if (j.contains("messages") && j["messages"].is_array()) {
                for (auto& m : j["messages"]) {
                    StoredMessage sm;
                    sm.role    = m.value("role", "user");
                    sm.content = m.value("content", "");
                    sm.ts      = m.value("ts", "");
                    c.messages.push_back(std::move(sm));
                }
            }
            m_chats[c.id] = std::move(c);
        } catch (const std::exception& e) {
            spdlog::warn("[ChatStore] Skip bad file '{}': {}",
                         entry.path().string(), e.what());
        }
    }
}

bool ChatStore::SaveChatLocked(const ChatData& c) const
{
    nlohmann::json j;
    j["id"]         = c.id;
    j["title"]      = c.title;
    j["created_at"] = c.created_at;
    j["updated_at"] = c.updated_at;
    j["messages"]   = nlohmann::json::array();
    for (auto& m : c.messages) {
        j["messages"].push_back({
            {"role", m.role},
            {"content", m.content},
            {"ts", m.ts}
        });
    }

    auto path = ChatPath(c.id);
    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open()) {
        spdlog::error("[ChatStore] Cannot write '{}'", path.string());
        return false;
    }
    out << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    return out.good();
}

std::string ChatStore::Create(const std::string& title)
{
    std::lock_guard lk(m_mtx);
    ChatData c;
    c.id         = GenerateId();
    c.title      = title.empty() ? kDefaultTitle : title;
    c.created_at = NowIso();
    c.updated_at = c.created_at;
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

std::vector<ChatSummary> ChatStore::List() const
{
    std::lock_guard lk(m_mtx);
    std::vector<ChatSummary> out;
    out.reserve(m_chats.size());
    for (auto& [_, c] : m_chats) {
        out.push_back({ c.id, c.title, c.updated_at, c.messages.size() });
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) {
        return a.updated_at > b.updated_at;
    });
    return out;
}

bool ChatStore::AppendMessage(const std::string& chatId,
                              const std::string& role,
                              const std::string& content)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;

    StoredMessage m;
    m.role    = role;
    m.content = content;
    m.ts      = NowIso();
    it->second.messages.push_back(std::move(m));
    it->second.updated_at = NowIso();
    SaveChatLocked(it->second);
    return true;
}

bool ChatStore::SetTitle(const std::string& chatId, const std::string& title)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;
    it->second.title = title;
    it->second.updated_at = NowIso();
    SaveChatLocked(it->second);
    return true;
}

bool ChatStore::AutoTitle(const std::string& chatId, const std::string& firstMessage)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;
    if (!it->second.title.empty() && it->second.title != kDefaultTitle) return false;

    std::string t = firstMessage;
    if (auto nl = t.find('\n'); nl != std::string::npos) t = t.substr(0, nl);
    if (t.size() > 40) t = t.substr(0, 40) + "…";
    if (t.empty()) t = kDefaultTitle;

    it->second.title = t;
    it->second.updated_at = NowIso();
    SaveChatLocked(it->second);
    return true;
}

} // namespace SHam::Systems
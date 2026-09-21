#include "Systems/ChatStore.h"
#include "Core/Config.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>

#ifdef _WIN32
#include <windows.h>   // GetFileSizeEx — для проверки tellg()
#endif

namespace SHam::Systems {

// Реализация здесь, а не в анонимном namespace, потому что именно тут
// определяются методы класса ChatStore (в анонимном namespace их нельзя).
constexpr const char* kDefaultTitle = "Новый чат";

// --- base64 + data-URL для картинок ---
std::string Base64Decode(const std::string& in)
{
    static const int8_t TAB[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    };
    std::string out;
    int val = 0, bits = -8;
    for (unsigned char c : in) {
        int d = TAB[c];
        if (d < 0) continue;   // пропускаем служебные символы (\n, \r и т.п.)
        val = (val << 6) + d;
        if (val > 0xFFFFu) val &= 0xFFFFu;   // держим 16 бит — не даём int переполниться на больших файлах
        bits += 6;
        if (bits >= 0) { out += static_cast<char>((val >> bits) & 0xFF); bits -= 8; }
    }
    return out;
}

// Парсит "data:image/png;base64,<payload>" -> mime, ext, чистый base64.
std::string ParseDataUrl(const std::string& dataUrl,
                         std::string& mime, std::string& ext, std::string& base64)
{
    auto comma = dataUrl.find(',');
    if (comma == std::string::npos) return "";   // не data-URL

    std::string prefix = dataUrl.substr(0, comma);
    std::string payload = dataUrl.substr(comma + 1);

    if (prefix.rfind("data:", 0) == 0) {
        std::string m = prefix.substr(5);           // "image/png;base64"
        auto semi = m.find(';');
        mime = (semi == std::string::npos) ? m : m.substr(0, semi);
    }

    if (mime.find("png") != std::string::npos)         ext = "png";
    else if (mime.find("jpeg") != std::string::npos || mime.find("jpg") != std::string::npos) ext = "jpg";
    else if (mime.find("webp") != std::string::npos)   ext = "webp";
    else if (mime.find("gif") != std::string::npos)    ext = "gif";
    else                                                ext = "bin";

    if (payload.compare(0, 7, "base64,") == 0) payload = payload.substr(7);
    else if (payload.compare(0, 6, "base64") == 0) payload = payload.substr(6);

    base64 = payload;
    return base64;
}

std::string GuessMime(const std::string& ext)
{
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "webp") return "image/webp";
    if (ext == "gif") return "image/gif";
    return "image/jpeg";
}

std::string Base64Encode(const std::string& input)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < input.size(); i += 3) {
        unsigned int b0 = static_cast<unsigned int>(static_cast<unsigned char>(input[i]));
        unsigned int b1 = (i + 1 < input.size()) ? static_cast<unsigned int>(static_cast<unsigned char>(input[i + 1])) : 0;
        unsigned int b2 = (i + 2 < input.size()) ? static_cast<unsigned int>(static_cast<unsigned char>(input[i + 2])) : 0;
        unsigned int n = (b0 << 16) | (b1 << 8) | b2;
        out += T[(n >> 18) & 0x3F];
        out += T[(n >> 12) & 0x3F];
        if (i + 1 < input.size()) out += T[(n >> 6) & 0x3F];
        if (i + 2 < input.size()) out += T[n & 0x3F];
    }
    size_t mod = input.size() % 3;
    if (mod == 1) out += "==";    // 1 остаточный байт -> 2 char + "=="
    else if (mod == 2) out += "=";   // 2 остаточных байта -> 3 char + "="
    return out;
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
                    if (m.contains("attachments") && m["attachments"].is_array()) {
                        for (auto& a : m["attachments"]) if (a.is_string()) sm.attachments.push_back(a.get<std::string>());
                    }
                    if (m.contains("reasoning") && m["reasoning"].is_string()) sm.reasoning = m["reasoning"].get<std::string>();
                    if (m.contains("tools") && m["tools"].is_array()) {
                        for (auto& t : m["tools"]) {
                            if (t.is_object()) {
                                StoredToolStep st;
                                st.callId       = t.value("callId", "");
                                st.name         = t.value("name", "");
                                st.arguments    = t.value("arguments", "");
                                st.result       = t.value("result", "");
                                sm.tools.push_back(std::move(st));
                            }
                        }
                    }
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
        nlohmann::json mobj = { {"role", m.role}, {"content", m.content}, {"ts", m.ts} };
        if (!m.attachments.empty()) mobj["attachments"] = m.attachments;   // пути -> /uploads
        if (!m.reasoning.empty())   mobj["reasoning"]   = m.reasoning;
        if (!m.tools.empty()) {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& s : m.tools)
                arr.push_back({ {"callId", s.callId}, {"name", s.name}, {"arguments", s.arguments}, {"result", s.result} });
            mobj["tools"] = arr;
        }
        j["messages"].push_back(mobj);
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
                              const std::string& content,
                              const std::vector<std::string>& attachments)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;

    StoredMessage m;
    m.role    = role;
    m.content = content;
    m.ts      = NowIso();
    m.attachments = attachments;   // дефолт {} — обычный текстовый тёрн
    it->second.messages.push_back(std::move(m));
    it->second.updated_at = NowIso();
    SaveChatLocked(it->second);
    return true;
}

bool ChatStore::AppendReasoning(const std::string& chatId, const std::string& reasoning)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;
    if (reasoning.empty()) return false;

    StoredMessage m;
    m.role    = "reasoning";
    m.content = reasoning;
    m.ts      = NowIso();
    it->second.messages.push_back(std::move(m));
    it->second.updated_at = NowIso();
    SaveChatLocked(it->second);
    return true;
}

bool ChatStore::AppendToolStep(const std::string& chatId, const StoredToolStep& step)
{
    std::lock_guard lk(m_mtx);
    auto it = m_chats.find(chatId);
    if (it == m_chats.end()) return false;

    StoredMessage m;
    m.role    = "tool_call";
    m.content = step.name;
    m.ts      = NowIso();
    m.tools   = { step };
    it->second.messages.push_back(std::move(m));
    it->second.updated_at = NowIso();
    SaveChatLocked(it->second);
    return true;
}
std::string ChatStore::SaveAttachment(const std::string& chatId, const std::string& dataUrl)
{
    std::string mime, ext, base64, decoded;
    // Сначала разбираем data-URL -> mime/ext/base64 (раньше строка вызова отсутствовала:
    // base64 был пустой по умолчанию, и проверка base64.empty() тут же уходила "" — картинки терялись).
    if (ParseDataUrl(dataUrl, mime, ext, base64).empty() || base64.empty()) return "";
    decoded = Base64Decode(base64);
    if (decoded.empty()) return "";

    spdlog::trace("[ChatStore] SaveAttachment: base64={} bytes -> decoded={} bytes (mime={}, ext={})",
                  base64.size(), decoded.size(), mime, ext);

    std::error_code ec;
    auto uploads = m_dir / "uploads";        // data/<chats>/uploads
    auto chatDir = uploads / chatId;
    std::filesystem::create_directories(chatDir, ec);
    if (ec) {
        spdlog::warn("[ChatStore] SaveAttachment: cannot create '{}': {}", chatDir.string(), ec.message());
        return "";
    }

    std::string id = GenerateId();
    auto path = chatDir / (id + "." + ext);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        spdlog::warn("[ChatStore] SaveAttachment: cannot write '{}'", path.string());
        return "";
    }
    out << decoded;
    out.close();
    if (!out) {
        spdlog::warn("[ChatStore] SaveAttachment: write failed for '{}'", path.string());
        return "";
    }

    spdlog::info("[ChatStore] Saved image {} bytes -> '{}'", decoded.size(), path.string());
    // Относительный путь от data/<chats>/uploads, чтобы URL стал "/uploads/<chatId>/<id>.<ext>".
    return chatId + "/" + id + "." + ext;
}

std::string ChatStore::DataUrlForPath(const std::string& path)
{
    spdlog::trace("[ChatStore] DataUrlForPath ENTRY: input path arg bytes={} content='{}'",
                  path.size(), path);
    if (path.empty()) {
        spdlog::warn("[ChatStore::DataUrlForPath] empty path arg -> returning \"\"");
        return "";
    }

    std::error_code ec;
    // Путь из SaveAttachment относительный к data/<chats>/uploads — восстанавливаем тот же префикс.
    std::filesystem::path p = (m_dir / "uploads") / path;
    spdlog::trace("[ChatStore] DataUrlForPath: resolved path full='{}'", p.string());
    if (!std::filesystem::is_regular_file(p, ec)) {
        spdlog::warn("[ChatStore::DataUrlForPath] not a regular file (ec='{}') for '{}'", ec.message(), p.string());
        return "";
    }

    // Сначала получаем реальный размер через Win32 API, чтобы сразу отличить
    // memory corruption (tellg() врёт) от genuinely большого файла.
    std::streamsize winBytes = 0;
    #ifdef _WIN32
    {
        HANDLE h = ::CreateFileW(p.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ,
                                 nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER winSize;
            winSize.QuadPart = 0;
            if (GetFileSizeEx(h, &winSize)) {
                winBytes = (static_cast<std::streamsize>(winSize.HighPart) << 32) + winSize.LowPart;
            }
            ::CloseHandle(h);
        }
    }
    #endif

    std::ifstream f(p, std::ios::binary);
    if (!f) {
        spdlog::warn("[ChatStore::DataUrlForPath] DataUrlForPath: cannot open '{}'", p.string());
        return "";
    }

    std::streamsize size;
    f.seekg(0, std::ios::end);
    size = f.tellg();
    f.seekg(0, std::ios::beg);
    spdlog::trace("[ChatStore] DataUrlForPath: ifstream tellg()={} bytes, Win32={} bytes (path={})",
                  size, winBytes, p.string());

    // Если tellg() не совпадает с реальным размером файла — это memory corruption
    // или артефакт, а не большой файл. Не пытаемся читать гигантский буфер.
    if (size != winBytes) {
        spdlog::warn("[ChatStore::DataUrlForPath] SIZE MISMATCH! tellg()={} ({} bytes) vs Win32 GetFileSizeEx={} ({} bytes) for '{}'. Not reading — treating as corrupt.",
                     size, size, winBytes, winBytes, p.string());
        return "";
    }
    if (size <= 0) {
        spdlog::warn("[ChatStore::DataUrlForPath] zero/negative size={} for '{}'", size, p.string());
        return "";
    }

    std::vector<char> buf(static_cast<size_t>(size));
    f.read(buf.data(), size);
    if (!f) {
        spdlog::warn("[ChatStore::DataUrlForPath] read failed for '{}'", p.string());
        return "";
    }

    return "data:" + GuessMime(p.extension().string()) + ";base64," + Base64Encode(std::string(buf.data(), buf.size()));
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
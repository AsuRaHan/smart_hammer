#pragma once

#include "Core/System.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <mutex>
#include <optional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace SHam::Systems {

// Шаг выполнения инструмента: вызов модели + результат.
struct StoredToolStep {
    std::string callId;     // id вызова, присланный моделью
    std::string name;       // имя инструмента
    std::string arguments;  // JSON-строка аргументов
    std::string result;     // результат выполнения
};

inline bool operator==(const StoredToolStep& a, const StoredToolStep& b) {
    return a.callId == b.callId && a.name == b.name &&
           a.arguments == b.arguments && a.result == b.result;
}
inline bool operator!=(const StoredToolStep& a, const StoredToolStep& b) { return !(a == b); }

struct StoredMessage {
    std::string role;          // "user" | "assistant" | "tool" | "system"
    std::string content;
    std::string ts;            // ISO8601 UTC
    std::vector<std::string> attachments;   // относительные пути: "<chatId>/<uuid>.txt"
    std::string reasoning;     // final reasoning, идущее вместе с финальным ответом

    // НОВОЕ: для role=="tool" — id вызова, на который отвечает этот результат
    std::string toolCallId;

    // НОВОЕ: для role=="assistant" с tool_calls — массив в формате OpenAI:
    //   [{"id":..., "type":"function", "function":{"name":..., "arguments":...}}, ...]
    nlohmann::json toolCalls = nlohmann::json::array();

    // Старое поле — для UI-отображения. НЕ используется при отправке в модель.
    std::vector<StoredToolStep> tools;
};

inline bool operator==(const StoredMessage& a, const StoredMessage& b) {
    return a.role == b.role && a.content == b.content && a.ts == b.ts &&
           a.attachments == b.attachments && a.reasoning == b.reasoning &&
           a.tools == b.tools;
}
inline bool operator!=(const StoredMessage& a, const StoredMessage& b) { return !(a == b); }

struct ChatData {
    std::string id;
    std::string title;
    std::string created_at;
    std::string updated_at;
    std::string folderId;
    std::vector<StoredMessage> messages;
};

struct ChatSummary {
    std::string id;
    std::string title;
    std::string updated_at;
    std::string folderId;
    std::size_t message_count = 0;
};

// Виртуальная папка-корень с id "root". Не хранится на диске — всегда доступна.
struct Folder {
    std::string id;          // "root" для корня, иначе UUID
    std::string name;        // отображаемое имя
    std::string parentId;    // "" или id родительской папки; "root" для корня
    std::string created_at;  // ISO8601 UTC
    std::string updated_at;  // ISO8601 UTC
};

// Потокобезопасное хранилище чатов. Пишет per-chat JSON в data/chats/.
// Вложения хранятся как текст data-URL в data/chats/uploads/<chatId>/<id>.txt.
class ChatStore final : public Core::System {
public:
    std::string_view Name() const override { return "ChatStore"; }

    bool Init(Core::SystemContext& ctx) override;
    void Shutdown() override {}

    std::string              Create(const std::string& title, const std::string& folderId = "root");
    bool                     Delete(const std::string& id);
    std::optional<ChatData>  Get(const std::string& id) const;
    std::vector<ChatSummary> List() const;

    // Cursor-based pagination (для бесконечной прокрутки истории чата).
    // `before` — ISO-8601 timestamp; возвращает `limit` сообщений СТАРШЕ него
    // (т.е. более ранних, «наверх»). Возвращает shared_ptr на константные
    // копии сообщений, сделанных под m_mtx — вызывающий читает вне lock,
    // lifetime гарантируется счётчиком ссылок.
    std::size_t GetChatMessagesCount(const std::string& id) const;

    // Последние N сообщений чата (новые в конце). Для быстрого открытия длинной
    // истории без тащи всего на диск/в браузер. Хронологический порядок (старое -> новое).
    std::vector<std::shared_ptr<const StoredMessage>> GetRecentMessages(const std::string& id,
                                                             std::size_t limit) const;
    std::vector<std::shared_ptr<const StoredMessage>> GetPaginatedMessages(const std::string& id,
                                                           const std::string& before,
                                                           std::size_t limit) const;

    bool AppendMessage(const std::string& chatId,
                       const std::string& role,
                       const std::string& content,
                       const std::vector<std::string>& attachments = {});

    // Финальное assistant-сообщение turn'а: content + опциональный reasoning.
    // Единый атомарный append (reasoning уже в поле сообщения, без отдельной записи).
    bool AppendAssistantMessage(const std::string& chatId,
                                const std::string& content,
                                const std::string& reasoning = "",
                                const std::vector<StoredToolStep>& tools = {});

    // Один шаг инструмента: вызов модели + результат + reasoning модели (мысли перед этим шагом).
    bool AppendToolExchange(const std::string& chatId,
                            const std::string& assistantContent,
                            const std::vector<StoredToolStep>& steps,
                            const std::string& reasoning = "");

    // Сохраняет data-URL картинки как текст в data/chats/uploads/<chatId>/<uuid>.txt.
    // Возвращает относительный путь "<chatId>/<uuid>.txt" для mount /uploads,
    // или "" при ошибке.
    std::string SaveAttachment(const std::string& chatId, const std::string& dataUrl);

    // Читает сохранённый data-URL по относительному пути и возвращает его как есть.
    // "" при ошибке чтения.
    std::string DataUrlForPath(const std::string& path);

    bool SetTitle(const std::string& chatId, const std::string& title);

    // Ставит заголовок из первого сообщения, если он ещё дефолтный.
    bool AutoTitle(const std::string& chatId, const std::string& firstMessage);

    // ─── Папки (folder tree) ────────────────────────────────────────────────
    // Папки хранятся в data/chats/folders/<id>.json. Корень — виртуальный id "root".
    std::string CreateFolder(const std::string& name, const std::string& parentId);
    std::optional<Folder> GetFolder(const std::string& id) const;
    std::vector<Folder> ListFolders(const std::string& parentId) const;
    bool UpdateFolder(const std::string& id, const std::string& name);
    bool DeleteFolder(const std::string& id);
    bool MoveChat(const std::string& chatId, const std::string& folderId);

private:
    std::filesystem::path ChatPath(const std::string& id) const;
    std::filesystem::path FolderPath(const std::string& id) const;

    // Общий путь добавления сообщения: проверяет существование чата,
    // пишет в память, ставит updated_at и сохраняет на диск. Вызывается под m_mtx.
    bool AppendStoredMessageLocked(const std::string& chatId, StoredMessage m);

    bool SaveChatLocked(const ChatData& c) const;
    void LoadFromDisk();
    bool SaveFolderLocked(const Folder& f) const;

    mutable std::mutex                        m_mtx;
    std::filesystem::path                     m_dir;
    std::filesystem::path                     m_foldersDir;
    std::unordered_map<std::string, ChatData> m_chats;
    std::unordered_map<std::string, Folder>   m_folders;
};

} // namespace SHam::Systems
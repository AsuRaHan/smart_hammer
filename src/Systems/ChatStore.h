#pragma once

#include "Core/System.h"

#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace SHam::Systems {

// Шаг выполнения инструмента: одна модель-вызов + его результат.
struct StoredToolStep {
    std::string callId;       // id вызова, присланный моделью
    std::string name;         // имя инструмента
    std::string arguments;    // JSON-строка аргументов
    std::string result;       // результат выполнения
};

inline bool operator==(const StoredToolStep& a, const StoredToolStep& b) {
    return a.callId == b.callId && a.name == b.name &&
           a.arguments == b.arguments && a.result == b.result;
}

inline bool operator!=(const StoredToolStep& a, const StoredToolStep& b) {
    return !(a == b);
}

struct StoredMessage {
    std::string role;          // "user" | "assistant" | "reasoning" | "tool_call" | "tool_result"
    std::string content;
    std::string ts;            // ISO8601 UTC
    std::vector<std::string> attachments;   // относительные пути: "<chatId>/<uuid>.<ext>"
    // Размышления агента (final reasoning, идущее вместе с финальным ответом).
    std::string reasoning;
    // Выполненные шаги инструментов: [{callId, name, arguments, result}].
    std::vector<StoredToolStep> tools;
};

inline bool operator==(const StoredMessage& a, const StoredMessage& b) {
    return a.role == b.role && a.content == b.content && a.ts == b.ts &&
           a.attachments == b.attachments && a.reasoning == b.reasoning &&
           a.tools == b.tools;
}

inline bool operator!=(const StoredMessage& a, const StoredMessage& b) {
    return !(a == b);
}

struct ChatData {
    std::string id;
    std::string title;
    std::string created_at;
    std::string updated_at;
    std::vector<StoredMessage> messages;
};

struct ChatSummary {
    std::string id;
    std::string title;
    std::string updated_at;
    std::size_t message_count = 0;
};

// Потокобезопасное хранилище чатов. Пишет per-chat JSON в data/chats/.
// Все методы можно звать из любых потоков.
class ChatStore final : public Core::System {
public:
    std::string_view Name() const override { return "ChatStore"; }

    bool Init(Core::SystemContext& ctx) override;
    void Shutdown() override {}

    std::string                Create(const std::string& title = "Новый чат");
    bool                       Delete(const std::string& id);
    std::optional<ChatData>    Get(const std::string& id) const;
    std::vector<ChatSummary>   List() const;

    bool AppendMessage(const std::string& chatId,
                        const std::string& role,
                        const std::string& content,
                        const std::vector<std::string>& attachments = {});

    // Размышления агента (final reasoning, идущее вместе с финальным ответом).
    bool AppendReasoning(const std::string& chatId, const std::string& reasoning);

    // Один шаг инструмента: модель-вызов + результат выполнения.
    bool AppendToolStep(const std::string& chatId, const StoredToolStep& step);

    // Декодирует data-URL картинки, сохраняет bytes на диск в data/<chats>/uploads/<chatId>/,
    // возвращает относительный путь "<chatId>/<uuid>.<ext>" для mount /uploads (или "" при ошибке).
    std::string SaveAttachment(const std::string& chatId, const std::string& dataUrl);

    // Читает bytes из относительного пути к картинке и возвращает data-URL
    // "data:<mime>;base64,..." (mime по расширению). Возвращает "" при ошибке чтения.
    std::string DataUrlForPath(const std::string& path);

    bool SetTitle(const std::string& chatId, const std::string& title);

    // Ставит заголовок из первого сообщения, если он ещё дефолтный.
    bool AutoTitle(const std::string& chatId, const std::string& firstMessage);

private:
    std::filesystem::path ChatPath(const std::string& id) const;
    static std::string    NowIso();
    static std::string    GenerateId();
    bool                  SaveChatLocked(const ChatData& c) const;
    void                  LoadFromDisk();

    mutable std::mutex                          m_mtx;
    std::filesystem::path                       m_dir;
    std::unordered_map<std::string, ChatData>   m_chats;
};

} // namespace SHam::Systems

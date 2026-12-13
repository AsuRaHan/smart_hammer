#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
using SshSocket = SOCKET;
constexpr SshSocket kInvalidSshSocket = INVALID_SOCKET;
#else
using SshSocket = int;
constexpr SshSocket kInvalidSshSocket = -1;
#endif

struct _LIBSSH2_SESSION;
typedef struct _LIBSSH2_SESSION LIBSSH2_SESSION;

namespace SHam::Systems {

struct SshConnectOptions {
    std::string host;
    int         port = 22;
    std::string user;
    std::string password;       // пароль для входа (если не используется ключ или как fallback)
    std::string keyPath;        // путь к приватному ключу (например, C:/Users/User/.ssh/id_ed25519)
    std::string keyPassphrase;  // парольная фраза для ключа (если зашифрован)
    int         connectTimeoutSec = 10;
};

struct SshExecResult {
    std::string output;          // объединённый stdout + stderr
    int         exitCode  = -1;
    bool        timedOut  = false;
    bool        truncated = false;
    std::string error;           // пусто = команда выполнилась (даже если exitCode != 0)
};

// RAII-обёртка над libssh2 сессией.
// Потоконебезопасна для одного экземпляра (синхронизация делается на уровне SshTool).
class SshSession final {
public:
    SshSession() = default;
    ~SshSession();

    SshSession(const SshSession&) = delete;
    SshSession& operator=(const SshSession&) = delete;

    SshSession(SshSession&& other) noexcept;
    SshSession& operator=(SshSession&& other) noexcept;

    // Устанавливает TCP-соединение, выполняет SSH handshake и авторизацию.
    bool Connect(const SshConnectOptions& opts, std::string& outError);

    // Корректно закрывает сессию и сокет.
    void Disconnect();

    // Проверяет, жива ли сессия (TCP-сокет не закрыт удалённой стороной).
    bool IsConnected() const;

    // Выполняет команду на удалённом сервере.
    // Если useSudo == true и sudoPassword не пуст — оборачивает в `sudo -S -p "" sh -c ...`
    // и передаёт пароль через stdin канала.
    SshExecResult Execute(const std::string& command,
                          int                timeoutSec = 30,
                          bool               useSudo = false,
                          const std::string& sudoPassword = "",
                          std::size_t        maxOutputBytes = 32 * 1024);

private:
    // Ожидание готовности сокета с учётом направления libssh2 (read/write) и дедлайна.
    int WaitSocket(int timeoutMs) const;

    // Безопасное экранирование команды для передачи в sh -c '...'
    static std::string ShellEscapeSingleQuotes(const std::string& cmd);

    // Санитизация вывода для защиты nlohmann::json от битого UTF-8
    static std::string SanitizeUtf8(const std::string& in);

private:
    SshSocket        m_sock    = kInvalidSshSocket;
    LIBSSH2_SESSION* m_session = nullptr;
};

} // namespace SHam::Systems

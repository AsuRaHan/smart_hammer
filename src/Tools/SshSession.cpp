#include "Tools/SshSession.h"

#include <libssh2.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#ifndef _WIN32
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

namespace SHam::Systems {

namespace {

// Однократная глобальная инициализация Winsock и libssh2 на процесс.
bool EnsureLibSsh2Initialized() {
    static std::once_flag flag;
    static bool ok = false;

    std::call_once(flag, []() {
#ifdef _WIN32
        WSADATA wsaData{};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
            spdlog::error("[SshSession] WSAStartup failed");
            return;
        }
#endif
        if (libssh2_init(0) != 0) {
            spdlog::error("[SshSession] libssh2_init failed");
            return;
        }
        ok = true;
    });

    return ok;
}

void CloseSocketRaw(SshSocket s) {
    if (s == kInvalidSshSocket) return;
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

// Хелпер для callback'а keyboard-interactive (передаёт пароль из userData).
thread_local const std::string* tl_kbdPassword = nullptr;

void KeyboardInteractiveCallback(const char* /*name*/, int /*name_len*/,
                                 const char* /*instruction*/, int /*instruction_len*/,
                                 int num_prompts,
                                 const LIBSSH2_USERAUTH_KBDINT_PROMPT* /*prompts*/,
                                 LIBSSH2_USERAUTH_KBDINT_RESPONSE* responses,
                                 void** /*abstract*/) {
    if (!tl_kbdPassword || num_prompts <= 0) return;
    for (int i = 0; i < num_prompts; ++i) {
#ifdef _WIN32
        responses[i].text = _strdup(tl_kbdPassword->c_str());
#else
        responses[i].text = strdup(tl_kbdPassword->c_str());
#endif
        responses[i].length = static_cast<unsigned int>(tl_kbdPassword->size());
    }
}

std::string LastSshError(LIBSSH2_SESSION* session) {
    if (!session) return "no session";
    char* msg = nullptr;
    int len = 0;
    libssh2_session_last_error(session, &msg, &len, 0);
    return (msg && len > 0) ? std::string(msg, static_cast<std::size_t>(len)) : "unknown libssh2 error";
}

} // namespace

// ============================================================================
// Жизненный цикл и перемещение
// ============================================================================

SshSession::~SshSession() {
    Disconnect();
}

SshSession::SshSession(SshSession&& other) noexcept
    : m_sock(other.m_sock), m_session(other.m_session) {
    other.m_sock = kInvalidSshSocket;
    other.m_session = nullptr;
}

SshSession& SshSession::operator=(SshSession&& other) noexcept {
    if (this != &other) {
        Disconnect();
        m_sock = other.m_sock;
        m_session = other.m_session;
        other.m_sock = kInvalidSshSocket;
        other.m_session = nullptr;
    }
    return *this;
}

void SshSession::Disconnect() {
    if (m_session) {
        // Возвращаем блокирующий режим на короткий disconnect или шлём bye
        libssh2_session_set_blocking(m_session, 1);
        libssh2_session_disconnect(m_session, "Normal Shutdown");
        libssh2_session_free(m_session);
        m_session = nullptr;
    }
    if (m_sock != kInvalidSshSocket) {
        CloseSocketRaw(m_sock);
        m_sock = kInvalidSshSocket;
    }
}

bool SshSession::IsConnected() const {
    if (m_sock == kInvalidSshSocket || !m_session) return false;

    // Проверяем сокет через select с нулевым таймаутом на предмет разрыва (EOF)
    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(m_sock, &readfds);
    timeval tv{0, 0};

#ifdef _WIN32
    int rc = select(0, &readfds, nullptr, nullptr, &tv);
#else
    int rc = select(m_sock + 1, &readfds, nullptr, nullptr, &tv);
#endif
    if (rc > 0 && FD_ISSET(m_sock, &readfds)) {
        char buf = 0;
        int peeked = recv(m_sock, &buf, 1, MSG_PEEK);
        if (peeked <= 0) {
            return false; // сокет закрыт или ошибка сети
        }
    }
    return true;
}

// ============================================================================
// Подключение и авторизация
// ============================================================================

bool SshSession::Connect(const SshConnectOptions& opts, std::string& outError) {
    Disconnect();

    if (!EnsureLibSsh2Initialized()) {
        outError = "Failed to initialize libssh2 / Winsock";
        return false;
    }

    if (opts.host.empty() || opts.user.empty()) {
        outError = "SSH host and user are required";
        return false;
    }

    // 1. Резолв DNS и TCP-подключение с таймаутом
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* res = nullptr;
    const std::string portStr = std::to_string(opts.port > 0 ? opts.port : 22);
    if (getaddrinfo(opts.host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        outError = "DNS resolution failed for host: " + opts.host;
        return false;
    }

    SshSocket sock = kInvalidSshSocket;
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
        sock = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (sock == kInvalidSshSocket) continue;

        // Переводим в неблокирующий режим для контролируемого connect() по таймауту
#ifdef _WIN32
        u_long mode = 1;
        ioctlsocket(sock, FIONBIO, &mode);
#else
        int flags = fcntl(sock, F_GETFL, 0);
        fcntl(sock, F_SETFL, flags | O_NONBLOCK);
#endif

        int connRc = connect(sock, p->ai_addr, static_cast<int>(p->ai_addrlen));
        bool connected = (connRc == 0);

        if (!connected) {
            fd_set writefds, errfds;
            FD_ZERO(&writefds);
            FD_ZERO(&errfds);
            FD_SET(sock, &writefds);
            FD_SET(sock, &errfds);

            timeval tv{};
            tv.tv_sec = std::max(1, opts.connectTimeoutSec);
            tv.tv_usec = 0;

#ifdef _WIN32
            int sel = select(0, nullptr, &writefds, &errfds, &tv);
#else
            int sel = select(sock + 1, nullptr, &writefds, &errfds, &tv);
#endif
            if (sel > 0 && FD_ISSET(sock, &writefds) && !FD_ISSET(sock, &errfds)) {
                int soError = 0;
                socklen_t len = sizeof(soError);
                if (getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soError), &len) == 0 && soError == 0) {
                    connected = true;
                }
            }
        }

        if (connected) {
            // Возвращаем блокирующий режим на время handshake/auth (таймаут зададим в libssh2)
#ifdef _WIN32
            u_long blockMode = 0;
            ioctlsocket(sock, FIONBIO, &blockMode);
#else
            int flags = fcntl(sock, F_GETFL, 0);
            fcntl(sock, F_SETFL, flags & ~O_NONBLOCK);
#endif
            break;
        }

        CloseSocketRaw(sock);
        sock = kInvalidSshSocket;
    }

    freeaddrinfo(res);

    if (sock == kInvalidSshSocket) {
        outError = "TCP connection failed to " + opts.host + ":" + portStr;
        return false;
    }

    m_sock = sock;

    // 2. Инициализация SSH-сессии и Handshake
    m_session = libssh2_session_init();
    if (!m_session) {
        outError = "libssh2_session_init failed";
        Disconnect();
        return false;
    }

    libssh2_session_set_timeout(m_session, (std::max(1, opts.connectTimeoutSec)) * 1000L);
    libssh2_session_set_blocking(m_session, 1);

    if (libssh2_session_handshake(m_session, m_sock) != 0) {
        outError = "SSH handshake failed: " + LastSshError(m_session);
        Disconnect();
        return false;
    }

    // 3. Проверка доступных методов аутентификации на сервере
    const char* userauthList = libssh2_userauth_list(
        m_session, opts.user.c_str(), static_cast<unsigned int>(opts.user.size()));
    const std::string methods = userauthList ? userauthList : "";

    bool authenticated = false;

    // 3a. Авторизация по приватному ключу (приоритет, если указан keyPath)
    if (!opts.keyPath.empty() && methods.find("publickey") != std::string::npos) {
        const char* pass = opts.keyPassphrase.empty() ? nullptr : opts.keyPassphrase.c_str();
        int rc = libssh2_userauth_publickey_fromfile(
            m_session, opts.user.c_str(), nullptr, opts.keyPath.c_str(), pass);
        if (rc == 0) {
            authenticated = true;
            spdlog::debug("[SshSession] Authenticated via publickey ({})", opts.keyPath);
        } else {
            spdlog::warn("[SshSession] Publickey auth failed ({}): {}", opts.keyPath, LastSshError(m_session));
        }
    }

    // 3b. Авторизация по обычному паролю
    if (!authenticated && !opts.password.empty() && methods.find("password") != std::string::npos) {
        int rc = libssh2_userauth_password(
            m_session, opts.user.c_str(), opts.password.c_str());
        if (rc == 0) {
            authenticated = true;
            spdlog::debug("[SshSession] Authenticated via password");
        }
    }

    // 3c. Авторизация через keyboard-interactive (часто используется вместо password на Ubuntu/Debian)
    if (!authenticated && !opts.password.empty() && methods.find("keyboard-interactive") != std::string::npos) {
        tl_kbdPassword = &opts.password;
        int rc = libssh2_userauth_keyboard_interactive(
            m_session, opts.user.c_str(), &KeyboardInteractiveCallback);
        tl_kbdPassword = nullptr;
        if (rc == 0) {
            authenticated = true;
            spdlog::debug("[SshSession] Authenticated via keyboard-interactive");
        }
    }

    if (!authenticated) {
        outError = "SSH authentication failed for user '" + opts.user + "' (server methods: " + methods + ")";
        Disconnect();
        return false;
    }

    // Переводим сессию в неблокирующий режим для безопасного выполнения команд с таймаутами
    libssh2_session_set_blocking(m_session, 0);
    return true;
}

// ============================================================================
// Выполнение команды (неблокирующий режим + поддержка sudo)
// ============================================================================

int SshSession::WaitSocket(int timeoutMs) const {
    if (m_sock == kInvalidSshSocket || !m_session) return -1;
    fd_set readfds, writefds;
    FD_ZERO(&readfds);
    FD_ZERO(&writefds);
    const int dir = libssh2_session_block_directions(m_session);
    if (dir & LIBSSH2_SESSION_BLOCK_INBOUND)  FD_SET(m_sock, &readfds);
    if (dir & LIBSSH2_SESSION_BLOCK_OUTBOUND) FD_SET(m_sock, &writefds);
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
#ifdef _WIN32
    return select(0, &readfds, &writefds, nullptr, &tv);
#else
    return select(m_sock + 1, &readfds, &writefds, nullptr, &tv);
#endif
}

SshExecResult SshSession::Execute(const std::string& command,
                                  int                timeoutSec,
                                  bool               useSudo,
                                  const std::string& sudoPassword,
                                  std::size_t        maxOutputBytes) {
    SshExecResult res;
    if (!m_session || m_sock == kInvalidSshSocket) {
        res.error = "SSH session is not connected";
        return res;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::max(1, timeoutSec));
    auto isExpired = [&]() { return std::chrono::steady_clock::now() >= deadline; };

    // 1. Открываем канал (в non-blocking режиме может возвращать EAGAIN)
    LIBSSH2_CHANNEL* channel = nullptr;
    while ((channel = libssh2_channel_open_session(m_session)) == nullptr) {
        if (libssh2_session_last_errno(m_session) == LIBSSH2_ERROR_EAGAIN) {
            if (isExpired()) {
                res.timedOut = true;
                res.error = "Timeout opening SSH channel";
                return res;
            }
            WaitSocket(100);
            continue;
        }
        res.error = "Failed to open SSH channel: " + LastSshError(m_session);
        return res;
    }

    // RAII-очистка канала при любом выходе из функции
    struct ChannelGuard {
        LIBSSH2_CHANNEL* ch;
        LIBSSH2_SESSION* sess;
        ~ChannelGuard() {
            if (ch && sess) {
                // Даём короткое время на закрытие канала
                for (int i = 0; i < 10; ++i) {
                    if (libssh2_channel_close(ch) != LIBSSH2_ERROR_EAGAIN) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                libssh2_channel_free(ch);
            }
        }
    } guard{channel, m_session};

    // 2. Формируем итоговую команду (с обёрткой sudo -S при необходимости)
    std::string finalCmd = command;
    const bool sendSudoPass = useSudo && !sudoPassword.empty();
    if (useSudo) {
        if (sendSudoPass) {
            // -S: читать пароль из stdin; -p "": не выводить промпт "[sudo] password..."
            finalCmd = "sudo -S -p \"\" sh -c '" + ShellEscapeSingleQuotes(command) + "'";
        } else {
            finalCmd = "sudo -n sh -c '" + ShellEscapeSingleQuotes(command) + "'";
        }
    }

    // 3. Запускаем команду на сервере
    int rc = 0;
    while ((rc = libssh2_channel_exec(channel, finalCmd.c_str())) == LIBSSH2_ERROR_EAGAIN) {
        if (isExpired()) {
            res.timedOut = true;
            return res;
        }
        WaitSocket(100);
    }
    if (rc != 0) {
        res.error = "libssh2_channel_exec failed: " + LastSshError(m_session);
        return res;
    }

    // 4. Если нужен пароль для sudo — пишем его в stdin канала и закрываем EOF на запись
    if (sendSudoPass) {
        const std::string payload = sudoPassword + "\n";
        std::size_t written = 0;
        while (written < payload.size()) {
            ssize_t w = libssh2_channel_write(
                channel, payload.data() + written, payload.size() - written);
            if (w > 0) {
                written += static_cast<std::size_t>(w);
            } else if (w == LIBSSH2_ERROR_EAGAIN) {
                if (isExpired()) {
                    res.timedOut = true;
                    return res;
                }
                WaitSocket(100);
            } else {
                res.error = "Failed to write sudo password to stdin: " + LastSshError(m_session);
                return res;
            }
        }
        while (libssh2_channel_send_eof(channel) == LIBSSH2_ERROR_EAGAIN) {
            if (isExpired()) break;
            WaitSocket(50);
        }
    }

    // 5. Читаем stdout (streamId = 0) и stderr (streamId = SSH_EXTENDED_DATA_STDERR = 1)
    char buf[4096];
    bool eof = false;
    auto drainStream = [&](int streamId) -> bool {
        for (;;) {
            ssize_t n = libssh2_channel_read_ex(channel, streamId, buf, sizeof(buf));
            if (n > 0) {
                const std::size_t bytes = static_cast<std::size_t>(n);
                if (res.output.size() + bytes > maxOutputBytes) {
                    const std::size_t take = maxOutputBytes - res.output.size();
                    res.output.append(buf, take);
                    res.truncated = true;
                    return false; // прерываем чтение по достижении лимита
                }
                res.output.append(buf, bytes);
            } else if (n == LIBSSH2_ERROR_EAGAIN) {
                break; // данных пока нет, ждём через select
            } else if (n == 0) {
                eof = true;
                break;
            } else {
                res.error = "SSH channel read error: " + LastSshError(m_session);
                return false;
            }
        }
        return true;
    };

    while (!eof) {
        if (!drainStream(0)) break;                          // stdout
        if (!drainStream(SSH_EXTENDED_DATA_STDERR)) break;   // stderr
        if (libssh2_channel_eof(channel) == 1) {
            // Дочитываем остатки после получения флага EOF
            drainStream(0);
            drainStream(SSH_EXTENDED_DATA_STDERR);
            break;
        }
        if (isExpired()) {
            res.timedOut = true;
            break;
        }
        WaitSocket(100);
    }

    // 6. Получаем код возврата удалённого процесса
    if (!res.timedOut && !res.truncated && res.error.empty()) {
        while (libssh2_channel_close(channel) == LIBSSH2_ERROR_EAGAIN) {
            if (isExpired()) break;
            WaitSocket(50);
        }
        res.exitCode = libssh2_channel_get_exit_status(channel);
    }

    res.output = SanitizeUtf8(res.output);
    return res;
}

// ============================================================================
// Вспомогательные методы
// ============================================================================

std::string SshSession::ShellEscapeSingleQuotes(const std::string& cmd) {
    // В POSIX sh внутри одинарных кавычек '...' единственный спецсимвол — сама кавычка '.
    // Она экраниется закрытием кавычки, вставкой '\' и открытием снова: '\''
    std::string out;
    out.reserve(cmd.size() + 16);
    for (char c : cmd) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string SshSession::SanitizeUtf8(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    std::size_t i = 0, n = in.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        std::size_t len = 0;
        if      (c < 0x80)              len = 1;
        else if ((c & 0xE0) == 0xC0 && c != 0xC0 && c != 0xC1) len = 2;  // 0xC0/0xC1 — невалидные lead-байты
        else if ((c & 0xF0) == 0xE0)    len = 3;
        else if ((c & 0xF8) == 0xF0)    len = 4;
        else { out.push_back('?'); ++i; continue; }
        if (i + len > n) { out.push_back('?'); ++i; continue; }
        bool ok = true;
        for (std::size_t k = 1; k < len; ++k) {
            if ((static_cast<unsigned char>(in[i + k]) & 0xC0) != 0x80) { ok = false; break; }
        }
        if (!ok) { out.push_back('?'); ++i; continue; }
        out.append(in, i, len);
        i += len;
    }
    return out;
}

} // namespace SHam::Systems

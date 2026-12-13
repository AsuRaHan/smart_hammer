#include "Tools/SshTool.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace SHam::Systems {

SshTool::SshTool(Core::Config* cfg)
    : m_config(cfg) {}

std::string SshTool::getName() const {
    return "ssh";
}

std::map<std::string, SshTool::ServerProfile> SshTool::LoadProfiles() const {
    std::map<std::string, SshTool::ServerProfile> result;
    if (!m_config) return result;

    const auto& raw = m_config->Raw();
    if (!raw.contains("ssh") || !raw["ssh"].is_object()) return result;

    const auto& sshNode = raw["ssh"];
    const std::string defaultKey = sshNode.value("default_key", std::string{});

    if (!sshNode.contains("servers") || !sshNode["servers"].is_object()) return result;

    for (const auto& [id, node] : sshNode["servers"].items()) {
        if (!node.is_object()) continue;

        ServerProfile p;
        p.id            = id;
        p.host          = node.value("host", std::string{});
        p.port          = node.value("port", 22);
        p.user          = node.value("user", std::string{"root"});
        p.password      = node.value("password", std::string{});
        p.keyPath       = node.value("key", defaultKey);
        p.keyPassphrase = node.value("key_passphrase", std::string{});
        p.sudoPassword  = node.value("sudo_password", std::string{});
        p.description   = node.value("description", std::string{});

        if (!p.host.empty() && p.port > 0) {
            result[id] = std::move(p);
        }
    }
    return result;
}

std::string SshTool::getDescription() const {
    std::string desc =
        "Выполняет shell-команду на удалённом Linux-сервере по SSH (нативный клиент на libssh2).\n"
        "Повторные вызовы к одному серверу переиспользуют открытую SSH-сессию.\n"
        "\n"
        "ПАРАМЕТРЫ:\n"
        "  - server (обязателен): имя сервера из списка доступных ниже.\n"
        "  - command (обязателен): shell-команда для выполнения на сервере.\n"
        "  - sudo (bool, по умолчанию false): выполнить команду от имени root через sudo.\n"
        "  - timeout_sec (int, 1..600, по умолчанию 30): максимальное время ожидания.\n"
        "\n"
        "ПРАВИЛА БЕЗОПАСНОСТИ:\n"
        "  1. Не запускай бесконечные интерактивные команды (tail -f, top, watch) без флагов ограничения (tail -n 50).\n"
        "  2. Для пакетных менеджеров передавай флаг неинтерактивности (apt-get install -y).\n"
        "  3. Перед деструктивными изменениями (rm, перезагрузка, остановка сервисов) сначала проверь статус.\n"
        "\n"
        "ДОСТУПНЫЕ СЕРВЕРЫ (из config.json -> ssh.servers):\n";

    const auto profiles = LoadProfiles();
    if (profiles.empty()) {
        desc += "  (список пуст — попроси пользователя добавить серверы в config.json в секцию ssh.servers)\n";
    } else {
        for (const auto& [id, p] : profiles) {
            desc += "  - \"" + id + "\" (" + p.user + "@" + p.host + ":" + std::to_string(p.port) + ")";
            if (!p.description.empty()) {
                desc += " — " + p.description;
            }
            desc += "\n";
        }
    }

    return desc;
}

nlohmann::json SshTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"server", {
                {"type", "string"},
                {"description", "Алиас (ID) сервера из секции ssh.servers в config.json."}
            }},
            {"command", {
                {"type", "string"},
                {"description", "Shell-команда для выполнения на удалённом сервере."}
            }},
            {"sudo", {
                {"type", "boolean"},
                {"description", "Выполнить команду с правами root (через sudo). По умолчанию false."}
            }},
            {"timeout_sec", {
                {"type", "integer"},
                {"description", "Таймаут выполнения в секундах (1..600). По умолчанию 30."}
            }}
        }},
        {"required", nlohmann::json::array({"server", "command"})}
    };
}

std::shared_ptr<SshTool::PooledSession> SshTool::GetPoolEntry(const std::string& serverId) const {
    std::lock_guard lock(m_poolMtx);
    auto& entry = m_pool[serverId];
    if (!entry) {
        entry = std::make_shared<PooledSession>();
    }
    return entry;
}

std::string SshTool::execute(const nlohmann::json& args) const {
    if (!m_config) {
        return "Error: SshTool is not initialized with Config.";
    }

    if (!m_config->Get<bool>("ssh.enabled", true)) {
        return "Error: SSH tool is disabled in config.json (ssh.enabled = false).";
    }

    if (!args.is_object()
        || !args.contains("server") || !args["server"].is_string()
        || !args.contains("command") || !args["command"].is_string()) {
        return "Error: 'server' and 'command' string parameters are required.";
    }

    const std::string serverId = args["server"].get<std::string>();
    const std::string command  = args["command"].get<std::string>();
    if (serverId.empty() || command.empty()) {
        return "Error: 'server' and 'command' must not be empty.";
    }

    const bool useSudo = args.value("sudo", false);

    int defaultTimeout = m_config->Get<int>("ssh.timeout_sec", 30);
    int timeoutSec = args.value("timeout_sec", defaultTimeout);
    timeoutSec = std::clamp(timeoutSec, 1, 600);

    // Загружаем актуальный профиль сервера (подхватывает правки config.json без перезапуска)
    const auto profiles = LoadProfiles();
    auto it = profiles.find(serverId);
    if (it == profiles.end()) {
        std::string available;
        for (const auto& [id, _] : profiles) {
            if (!available.empty()) available += ", ";
            available += id;
        }
        return "Error: unknown server '" + serverId + "'. Available servers: "
             + (available.empty() ? "(none)" : available);
    }

    const ServerProfile& profile = it->second;
    auto poolEntry = GetPoolEntry(serverId);

    // Блокируем только конкретный сервер: параллельные запросы к разным серверам не мешают друг другу.
    std::lock_guard sessionLock(poolEntry->mtx);

    // Проверяем жива ли закэшированная сессия; если умерла — переподключаемся.
    if (!poolEntry->session || !poolEntry->session->IsConnected()) {
        spdlog::info("[SshTool] Connecting to '{}' ({}@{}:{})...",
                     serverId, profile.user, profile.host, profile.port);

        auto newSession = std::make_unique<SshSession>();
        SshConnectOptions opts;
        opts.host              = profile.host;
        opts.port              = profile.port;
        opts.user              = profile.user;
        opts.password          = profile.password;
        opts.keyPath           = profile.keyPath;
        opts.keyPassphrase     = profile.keyPassphrase;
        opts.connectTimeoutSec = 10;

        std::string connErr;
        if (!newSession->Connect(opts, connErr)) {
            poolEntry->session.reset();
            spdlog::warn("[SshTool] Connection to '{}' failed: {}", serverId, connErr);
            return "Error: SSH connection to '" + serverId + "' failed: " + connErr;
        }

        poolEntry->session = std::move(newSession);
    }

    spdlog::info("[SshTool] Exec on '{}' (sudo={}, timeout={}s): {}",
                 serverId, useSudo, timeoutSec, command);

    const auto t0 = std::chrono::steady_clock::now();
    SshExecResult res = poolEntry->session->Execute(
        command, timeoutSec, useSudo, profile.sudoPassword);

    // Если при выполнении произошла транспортная ошибка или таймаут — сбрасываем сессию,
    // чтобы следующий вызов установил чистое соединение.
    if (!res.error.empty() || res.timedOut) {
        poolEntry->session->Disconnect();
        poolEntry->session.reset();
    }

    if (!res.error.empty()) {
        spdlog::warn("[SshTool] Execution error on '{}': {}", serverId, res.error);
        return "Error: " + res.error;
    }

    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    const double elapsedSec = static_cast<double>(elapsedMs) / 1000.0;

    char header[160];
    if (res.timedOut) {
        std::snprintf(header, sizeof(header), "[%s | timeout after %ds, %.2fs]",
                      serverId.c_str(), timeoutSec, elapsedSec);
    } else {
        std::snprintf(header, sizeof(header), "[%s | exit=%d, %.2fs]",
                      serverId.c_str(), res.exitCode, elapsedSec);
    }

    std::string out;
    out.reserve(res.output.size() + 200);
    out.append(header);
    out.push_back('\n');
    out.append(res.output);
    if (!res.output.empty() && res.output.back() != '\n') {
        out.push_back('\n');
    }
    if (res.truncated) {
        out.append("[... output truncated at 32 KB. Narrow the command output (head/tail/grep).]\n");
    }

    return out;
}

} // namespace SHam::Systems

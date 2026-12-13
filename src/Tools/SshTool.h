#pragma once

#include "Core/Config.h"
#include "Tools/ITool.h"
#include "Tools/SshSession.h"

#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace SHam::Systems {

class SshTool final : public ITool {
public:
    explicit SshTool(Core::Config* cfg = nullptr);
    ~SshTool() override = default;

    void SetConfig(Core::Config* cfg) { m_config = cfg; }

    std::string    getName() const override;
    std::string    getDescription() const override;
    nlohmann::json getParameters() const override;
    std::string    execute(const nlohmann::json& args) const override;

private:
    struct ServerProfile {
        std::string id;
        std::string host;
        int         port = 22;
        std::string user = "root";
        std::string password;
        std::string keyPath;
        std::string keyPassphrase;
        std::string sudoPassword;
        std::string description;
    };

    struct PooledSession {
        std::mutex                  mtx;
        std::unique_ptr<SshSession> session;
    };

    // Загружает профили серверов из config.json ("ssh.servers").
    std::map<std::string, ServerProfile> LoadProfiles() const;

    // Получает или создаёт запись пула для конкретного сервера.
    std::shared_ptr<PooledSession> GetPoolEntry(const std::string& serverId) const;

private:
    Core::Config* m_config = nullptr;

    mutable std::mutex                                          m_poolMtx;
    mutable std::map<std::string, std::shared_ptr<PooledSession>> m_pool;
};

} // namespace SHam::Systems

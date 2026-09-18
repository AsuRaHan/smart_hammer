#pragma once

#include "Core/System.h"

#include <filesystem>
#include <memory>
#include <string>
#include <thread>

namespace httplib { class Server; }

namespace SHam::Systems {

// Делетер, определённый в .cpp. Именно за счёт этого
// unique_ptr работает с неполным типом httplib::Server.
struct HttpServerDeleter {
    void operator()(httplib::Server* p) const noexcept;
};

class HttpServer final : public Core::System {
public:
    HttpServer() = default;
    ~HttpServer() override;

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    std::string_view Name() const override { return "HttpServer"; }

    bool Init(Core::SystemContext& ctx) override;
    void Shutdown() override;

    const std::string& Host() const { return m_host; }
    int                Port() const { return m_port; }

private:
    Core::SystemManager* m_systems = nullptr;
    std::unique_ptr<httplib::Server, HttpServerDeleter> m_server;
    std::jthread                                        m_thread;
    std::filesystem::path                               m_root;
    std::string                                         m_host;
    int                                                 m_port = 0;
};

} // namespace SHam::Systems
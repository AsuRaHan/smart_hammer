#pragma once

#include "Core/System.h"
#include "Server/HttpConfig.h"
#include "Server/HttpRouter.h"

#include <memory>
#include <string>
#include <thread>

#include <httplib.h>

namespace SHam::Server {

// HTTP-сервер. Декомпозированная замена Systems::HttpServer.
//
// Отвечает за:
//   - чтение конфига (HttpConfig),
//   - монтирование статических файлов,
//   - регистрацию эндпоинтов через HttpRouter,
//   - жизненный цикл (bind, thread, shutdown).
//
// Функционально идентичен Systems::HttpServer, но решения по SOLID
// вынесены в отдельные классы: HttpConfig, HttpRouter, HttpHandler.
class HttpServer final : public Core::System {
public:
    HttpServer() = default;
    ~HttpServer() override;

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    std::string_view Name() const override { return "HttpServer"; }

    bool Init(Core::SystemContext& ctx) override;
    void Shutdown() override;

    const std::string& Host() const { return m_cfgParsed.host; }
    int                Port() const { return m_cfgParsed.port; }

private:
    // Валидные указатели на long-lived объекты SystemManager и Config.
    // Не храним SystemContext* — это локальная переменная в SystemManager::InitAll(),
    // которая уничтожается после возврата → use-after-free.
    Core::SystemManager* m_systems = nullptr;
    Core::Config*        m_cfg     = nullptr;
    HttpConfig          m_cfgParsed;
    struct HttpServerDeleter {
        void operator()(httplib::Server* p) const noexcept;
    };
    std::unique_ptr<httplib::Server, HttpServerDeleter> m_server;
    std::jthread                                        m_thread;
    std::shared_ptr<HttpRouter> m_router;
};

} // namespace SHam::Server

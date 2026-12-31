#pragma once

#include <functional>
#include <memory>
#include <string>

#include "Core/System.h"
#include "Core/SystemManager.h"
#include "Server/HttpConfig.h"
#include "HttpRouter.h"

#include <nlohmann/json.hpp>
#include <httplib.h>

namespace SHam::Server {

// Базовый класс хендлера. Все хендлеры получают доступ к системам и конфигу.
// Каждый хендлер реализует Handle(method, req, res) — там парсит запрос и пишет ответ.
// Хранит валидные указатели на long-lived объекты (SystemManager, Config), а не
// на локальную переменную SystemContext из InitAll() — иначе use-after-free.
class HttpHandler {
public:
    HttpHandler(Core::SystemContext& ctx) : m_systems(&ctx.systems), m_cfg(&ctx.config) {}
    virtual ~HttpHandler() = default;

    HttpHandler(const HttpHandler&) = delete;
    HttpHandler& operator=(const HttpHandler&) = delete;

    Core::SystemManager* systems() const { return m_systems; }
    Core::Config*        cfg() const { return m_cfg; }

    // Основной метод обработчика. Подпись фиксирована — все хендлеры реализуют её.
    // method — HTTP-метод запроса (GET/POST/PATCH/DELETE), req — тело запроса,
    // res — объект ответа. Метод должен установить res.status и res.set_content.
    virtual void Handle(const std::string& method,
                        const httplib::Request& req,
                        httplib::Response& res) = 0;

protected:
    // Валидные указатели на long-lived объекты SystemManager и Config.
    Core::SystemManager* m_systems;
    Core::Config*        m_cfg;
};

// Фабрика хендлеров. Создаёт все хендлеры и возвращает их как shared_ptr.
// HttpRouter передан во внешнюю функцию, чтобы CreateHandlers мог
// зарегистрировать маршруты непосредственно через router.Get/Post/...
std::vector<std::shared_ptr<HttpHandler>> CreateHandlers(Core::SystemContext& ctx, HttpRouter& router);

} // namespace SHam::Server

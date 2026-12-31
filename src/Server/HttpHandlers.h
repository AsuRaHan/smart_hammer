#pragma once

#include <functional>
#include <memory>
#include <string>

#include "Core/System.h"
#include "Server/HttpConfig.h"
#include "HttpHandler.h"

#include <nlohmann/json.hpp>
#include <httplib.h>

namespace SHam::Server {

// Фабрика хендлеров. Создаёт все хендлеры и возвращает их как shared_ptr.
// HttpRouter передан во внешнюю функцию, чтобы CreateHandlers мог
// зарегистрировать маршруты непосредственно через router.Get/Post/...
std::vector<std::shared_ptr<HttpHandler>> CreateHandlers(Core::SystemContext& ctx, HttpRouter& router);

} // namespace SHam::Server

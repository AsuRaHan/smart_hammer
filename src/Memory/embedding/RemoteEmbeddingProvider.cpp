#include "RemoteEmbeddingProvider.h"

#include "Core/Log.h"

#include <spdlog/spdlog.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace SHam::Memory {

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::string join_keys(const nlohmann::json& j) {
    std::string out;
    for (const auto& it : j.items()) {
        out += it.key() + (out.empty() ? "" : ",");
    }
    return out;
}

// Извлекает вектор float из произвольного json-фрагмента:
// — массив [1,2,3] → vector<float>
// — число 2.5      → vector<float>{2.5}
// — объект {"embedding":[...]} → берёт поле "embedding"
std::vector<float> extract_float_array(const nlohmann::json& j) {
    std::vector<float> out;
    if (j.is_array()) {
        for (const auto& v : j) {
            if (v.is_number()) out.push_back(static_cast<float>(v.get<double>()));
            else if (v.is_array()) {
                // Вложенный формат [[...вектор...]] — некоторые серверы
                // оборачивают вектор в ещё один массив.
                for (const auto& nv : v)
                    if (nv.is_number()) out.push_back(static_cast<float>(nv.get<double>()));
            } else {
                out.push_back(0.0f);
            }
        }
        return out;
    }
    if (j.is_number()) {
        out.push_back(static_cast<float>(j.get<double>()));
        return out;
    }
    if (j.is_object()) {
        // Пробуем ключи по приоритету (разные API возвращают разные имена).
        for (const auto& key : nlohmann::json::array_t{"embedding", "embeddings", "result", "output", "vector", "values", "data"}) {
            if (auto it = j.find(key); it != j.end() && it->is_array()) {
                std::vector<float> v;
                for (const auto& e : it->get<nlohmann::json::array_t>()) {
                    if (e.is_number()) v.push_back(static_cast<float>(e.get<double>()));
                    else if (e.is_array()) {
                        for (const auto& nv : e)
                            if (nv.is_number()) v.push_back(static_cast<float>(nv.get<double>()));
                    }
                }
                if (!v.empty()) return v;  // первый непустой кандидат
            }
        }
    }
    return {};
}

std::string trim(const std::string& s) {
    std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    std::size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

} // namespace

RemoteEmbeddingProvider::RemoteEmbeddingProvider(std::string base_url,
                                                 std::string api_key,
                                                 std::string model,
                                                 int timeout_sec)
    : base_url_(std::move(base_url)),
      api_key_(std::move(api_key)),
      model_(std::move(model)),
      timeout_sec_(timeout_sec) {
    // Разбираем base_url на схему+хост+порт и путь эндпоинта.
    // Так оба варианта конфига работают: и «http://localhost:8080»,
    // и «http://localhost:8080/v1/embeddings».
    parse_base_url();

    // Определяем размерность эмбеддинга по модели (приблизительно).
    const auto m = to_lower(model_);
    if (m.find("nomic") != std::string::npos) dim_ = 768;
    else if (m.find("bge") != std::string::npos) dim_ = 768;
    else if (m.find("e5") != std::string::npos) dim_ = 768;
    else if (m.find("all-minilm") != std::string::npos) dim_ = 384;
    else dim_ = 768;

    SPDLOG_INFO("[RemoteEmbedding] constructed model='{}' base_url='{}' timeout={}s expected_dim={}",
                model_, base_url_, timeout_sec_, dim_);

    client_ = std::make_unique<httplib::Client>(base_url_);
    if (client_) {
        client_->set_connection_timeout(timeout_sec_, 0);
        available_ = true;
        SPDLOG_INFO("[RemoteEmbedding] http client created OK for base_url='{}'", base_url_);
    } else {
        SPDLOG_WARN("[RemoteEmbedding] FAILED to create http client for base_url='{}'", base_url_);
    }
}

// Разбирает base_url на часть для httplib::Client (схема+хост+порт) и
// относительный путь эндпоинта.
// — «http://localhost:8080»       → host="http://localhost:8080", endpoint_path_="/embeddings"
// — «http://localhost:8080/v1/e»  → host="http://localhost:8080", endpoint_path_="/v1/e"
// — «http://localhost:8080»      → endpoint_path_="/embeddings" (по умолчанию)
void RemoteEmbeddingProvider::parse_base_url() {
    if (base_url_.ends_with('/')) base_url_.pop_back();
    const auto scheme_end = base_url_.find("://");
    const std::size_t search_from = (scheme_end == std::string::npos) ? 0 : scheme_end + 3;
    const auto slash = base_url_.find('/', search_from);
    if (slash == std::string::npos) {
        endpoint_path_ = "/v1/embeddings";
        return;
    }
    endpoint_path_ = base_url_.substr(slash);
    if (endpoint_path_.empty() || endpoint_path_[0] == '?') {
        endpoint_path_ = "/v1/embeddings";
    }
    base_url_.erase(slash);
}


std::vector<float> RemoteEmbeddingProvider::embed(const std::string& text) const {
    if (!available_ || client_ == nullptr || text.empty()) {
        return {};
    }

    SPDLOG_INFO("[RemoteEmbedding] embed text='{}' base_url='{}' -> {} {}",
                text, base_url_, endpoint_path_, api_key_.empty() ? "" : " (auth)");

    httplib::Headers headers;
    if (!api_key_.empty()) {
        headers.emplace("Authorization", "Bearer " + api_key_);
        SPDLOG_TRACE("[RemoteEmbedding] sent Authorization header");
    }

    nlohmann::json body;
    body["model"] = model_;
    body["input"] = text;
    SPDLOG_TRACE("[RemoteEmbedding] request body: {}", body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));

    auto res = client_->Post(endpoint_path_, headers, body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    SPDLOG_INFO("[RemoteEmbedding] response status={} body_size={} body_prefix='{}'",
                res ? std::to_string(res->status) : "no-response",
                res ? static_cast<int>(res->body.size()) : -1,
                res && res->body.size() > 120 ? res->body.substr(0, 120) : res ? res->body : "(none)");
    if (!res || res->status != 200) {
        spdlog::warn("[RemoteEmbedding] embed failed: status={}",
                     res ? std::to_string(res->status) : "no response");
        return {};
    }

    try {
        auto j = nlohmann::json::parse(res->body);
        SPDLOG_INFO("[RemoteEmbedding] parsed json top-level type={} size={} keys={}",
                    j.is_array() ? "array" : (j.is_object() ? "object" : "other"),
                    j.size(),
                    j.is_object() ? "[" + (j.empty() ? "" : join_keys(j)) + "]" : "");

        // Embedder может возвращать голый массив [...] или объект {"data":[...]}.
        std::vector<float> vec;
        if (j.is_array()) {
            SPDLOG_INFO("[RemoteEmbedding] top-level array, first element type={}",
                        j[0].is_array() ? "array" : (j[0].is_number() ? "number" : "other"));
            vec = j[0].is_array() ? j[0].get<std::vector<float>>()
                                  : extract_float_array(j[0]);
        } else {
            const auto& data = j.at("data");
            SPDLOG_INFO("[RemoteEmbedding] data type={} size={}",
                        data.is_array() ? "array" : "not_array",
                        data.is_array() ? static_cast<int>(data.size()) : -1);
            if (!data.is_array() || data.empty()) {
                spdlog::warn("[RemoteEmbedding] data missing or empty (type={})",
                             data.is_array() ? "empty_array" : "not_array");
                return {};
            }
            // Вложенный формат {"data":[[...вектор...]]} — часто ломает парсер.
            const auto& d0 = data[0];
            SPDLOG_INFO("[RemoteEmbedding] data[0] type={} ",
                        d0.is_array() ? "array" : (d0.is_number() ? "number" : "other"));
            vec = d0.is_array() ? d0.get<std::vector<float>>() : extract_float_array(d0);
            if (vec.empty()) {
                spdlog::warn("[RemoteEmbedding] data[0] yielded empty vector");
                return {};
            }
        }
        SPDLOG_INFO("[RemoteEmbedding] extracted raw vector size={} first3={}",
                    static_cast<int>(vec.size()),
                    vec.size() > 3 ? std::to_string(vec[0]) + "," + std::to_string(vec[1]) + "," + std::to_string(vec[2]) : "(<3 elems)");
        if (vec.empty()) {
            spdlog::warn("[RemoteEmbedding] embedding vector empty");
            return {};
        }

        // Вектор уже извлечён (либо как массив, либо как скаляр через extract_float_array).
        std::vector<float> out = std::move(vec);
        // Нормализуем L2, чтобы InnerProduct = косинусное сходство.
        float n = 0.0f;
        for (float x : out) n += x * x;
        n = std::sqrt(n);
        if (n > 0.0f) {
            for (float& x : out) x /= n;
        }

        dim_ = out.size();
        return out;
    } catch (const std::exception& e) {
        spdlog::warn("[RemoteEmbedding] parse error: {}", e.what());
        return {};
    }
}

} // namespace SHam::Memory
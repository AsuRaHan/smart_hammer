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
    // Определяем размерность эмбеддинга по модели (приблизительно).
    const auto m = to_lower(model_);
    if (m.find("nomic") != std::string::npos) dim_ = 768;
    else if (m.find("bge") != std::string::npos) dim_ = 768;
    else if (m.find("e5") != std::string::npos) dim_ = 768;
    else if (m.find("all-minilm") != std::string::npos) dim_ = 384;
    else dim_ = 768;

    client_ = std::make_unique<httplib::Client>(base_url_);
    if (client_) {
        client_->set_connection_timeout(timeout_sec_, 0);
        available_ = true;
    }
}

std::vector<float> RemoteEmbeddingProvider::embed(const std::string& text) const {
    if (!available_ || client_ == nullptr || text.empty()) {
        return {};
    }

    httplib::Headers headers;
    if (!api_key_.empty()) {
        headers.emplace("Authorization", "Bearer " + api_key_);
    }

    nlohmann::json body;
    body["model"] = model_;
    body["input"] = text;

    auto res = client_->Post("/embeddings", headers, body.dump(), "application/json");
    if (!res || res->status != 200) {
        spdlog::warn("[RemoteEmbedding] embed failed: status={}",
                     res ? std::to_string(res->status) : "no response");
        return {};
    }

    try {
        auto j = nlohmann::json::parse(res->body);
        const auto& data = j.at("data");
        if (data.empty()) return {};

        const auto& vec = data[0].at("embedding");
        std::vector<float> out;
        out.reserve(vec.size());
        for (const auto& v : vec) {
            out.push_back(static_cast<float>(v.get<double>()));
        }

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
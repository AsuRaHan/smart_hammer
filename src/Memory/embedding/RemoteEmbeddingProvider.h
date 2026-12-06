#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "../IEmbeddingProvider.h"

#include <httplib.h>

namespace SHam::Memory {

// Удалённый провайдер эмбеддингов через HTTP (Ollama / совместимый API).
class RemoteEmbeddingProvider : public IEmbeddingProvider {
public:
    RemoteEmbeddingProvider(std::string base_url, std::string api_key,
                            std::string model, int timeout_sec);

    // Разбирает base_url на host (для httplib::Client) и относительный путь эндпоинта.
    void parse_base_url();

    std::vector<float> embed(const std::string& text) const override;
    std::size_t dimension() const override { return dim_; }
    bool available() const override { return available_; }

private:
    std::string base_url_;
    std::string api_key_;
    std::string model_;
    int timeout_sec_;
    std::string endpoint_path_ = "/v1/embeddings";

    mutable std::size_t dim_ = 0;
    mutable bool available_ = false;
    mutable std::unique_ptr<httplib::Client> client_;
};

} // namespace SHam::Memory
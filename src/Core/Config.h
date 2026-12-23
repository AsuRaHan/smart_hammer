#pragma once

#include <filesystem>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace Core {

class Config {
public:
    // Путь к файлу. Если файла нет — будет создан с дефолтами при Load().
    explicit Config(std::filesystem::path path);

    bool Load();
    bool Save() const;

    // Точечный путь: "http.port", "realtime.tick_hz", "app.name".
    // Если ключа нет — вернёт defaultValue и запишет его в дерево.
    // Если тип не совпал — предупредит и тоже вернёт defaultValue.
    template <typename T>
    T Get(const std::string& key, const T& defaultValue);

    template <typename T>
    void Set(const std::string& key, const T& value);

    // Проверка наличия ключа. Ничего не создаёт.
    bool Has(const std::string& key) const;

    // Рекурсивное слияние JSON-фрагмента (RFC 7386 merge-patch):
    // вложенные объекты/массивы из patch накладываются поверх существующего
    // дерева, а скаляры в patch перезаписывают соответствующие значения.
    // Не переданные в patch узлы остаются нетронутыми — поэтому пустые поля
    // из UI (api_key, web_search_api_key и т.п.) не стираются из config.json.
    void MergePatch(const nlohmann::json& patch);

    // Прямой доступ к дереву — для нетривиальных случаев.
    nlohmann::json&       Raw()       { return m_data; }
    const nlohmann::json& Raw() const { return m_data; }

    const std::filesystem::path& Path() const { return m_path; }

    // Путь «дома» приложения (папка со SHam.exe). Используется как база для
    // конфига/чатов/логов/веб-интерфейса, чтобы они не терялись при смене
    // рабочей директории агента. Доступен только после инициализации Application.
    const std::filesystem::path& Home() const { return m_home; }

    // Сбрасывает дерево конфига в значения по умолчанию (публичный обёрточный метод
    // для ApplyDefaults(), который приватный). Используется HTTP-эндпоинтом
    // /api/config/reset для возврата к заводским настройкам.
    void Reset();

private:
    // Заполняет m_data значениями по умолчанию.
    void ApplyDefaults();

    // Ищет узел по точечному пути. nullptr, если не найден.
    const nlohmann::json* Find(const std::string& key) const;

    // Ищет или создаёт узел по точечному пути. Промежуточные объекты создаются.
    nlohmann::json& Resolve(const std::string& key);

private:
    // std::mutex для потокобезопасности доступа к дереву конфига (m_data):
    // HTTP-эндпоинты (GET/POST /reset /tools/enable) и воркер-поток агента могут
    // читать/писать конфиг одновременно. mutable — методы ниже const, но управляют
    // внутренним состоянием, поэтому mutex должен быть mutable.
    mutable std::recursive_mutex m_mtx;
    std::filesystem::path m_path;
    nlohmann::json        m_data;
    std::filesystem::path m_home;
};

// --- Реализации шаблонов ---

template <typename T>
T Config::Get(const std::string& key, const T& defaultValue)
{
    std::lock_guard lk(m_mtx);
    if (const auto* node = Find(key)) {
        try {
            return node->get<T>();
        } catch (const nlohmann::json::exception& e) {
            spdlog::warn("[Config] Key '{}' has wrong type: {}. Using default.",
                         key, e.what());
        }
    } else {
        spdlog::debug("[Config] Key '{}' missing. Writing default.", key);
    }

    Resolve(key) = defaultValue;
    return defaultValue;
}

template <typename T>
void Config::Set(const std::string& key, const T& value)
{
    std::lock_guard lk(m_mtx);
    Resolve(key) = value;
}

} // namespace Core

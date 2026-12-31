#include "Core/Log.h"

#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <filesystem>
#include <memory>
#include <vector>

namespace Core::Log {

void Init(const std::string& filePath, const std::string& level)
{
    try {
        // --- Создаём папку под лог, если её нет ---
        std::filesystem::path p(filePath);
        if (p.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(p.parent_path(), ec);
        }

        // --- Sink'и ---
        std::vector<spdlog::sink_ptr> sinks;

        // Консоль с цветом.
        auto consoleSink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
        consoleSink->set_pattern("[%H:%M:%S.%e] [%^%l%$] [t:%t] %v");
        sinks.push_back(consoleSink);

        // Файл без цвета, с датой/временем и потоком.
        auto fileSink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
            filePath, /*truncate=*/true);
        fileSink->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] [t:%t] %v");
        sinks.push_back(fileSink);

        // --- Создаём logger со всеми sink'ами ---
        auto logger = std::make_shared<spdlog::logger>(
            "sham", sinks.begin(), sinks.end());

        // Уровень.
        auto lvl = spdlog::level::from_str(level);
        logger->set_level(lvl);
        logger->flush_on(spdlog::level::info);   // info и выше — сразу на диск (требуется для диагностики аварий)
        spdlog::flush_every(std::chrono::seconds(2)); // остальное — раз в 2 сек

        // Регистрируем как default — все spdlog::info() пойдут сюда.
        spdlog::set_default_logger(logger);

        spdlog::info("[Log] Initialized. level='{}' file='{}'", level, filePath);
    } catch (const std::exception& e) {
        // Если файл не открылся — откатываемся на дефолтный консольный лог.
        spdlog::set_default_logger(
            std::make_shared<spdlog::logger>("sham",
                std::make_shared<spdlog::sinks::stdout_color_sink_mt>()));
        spdlog::error("[Log] Failed to init file logging: {}", e.what());
    }
}

void Flush()
{
    if (auto logger = spdlog::default_logger()) {
        logger->flush();
    }
}

} // namespace Core::Log
#include "Core/Application.h"

#include "Systems/ChatStore.h"
#include "Server/HttpServer.h"
#include "Systems/WebSocketServer.h"
#include "Systems/AgentSystem.h"
#include "Systems/MemorySystem.h"
#include "Core/Log.h"
#include "Core/SingleInstance.h"

#include <spdlog/spdlog.h>

#include <csignal>
#include <exception>
#include <thread>

#ifdef _WIN32
// #define NOMINMAX
#include <windows.h>
#endif

namespace Core {

// Глобальный указатель на текущий экземпляр приложения, устанавливаемый в Init().
// Позволяет сигнальному обработчику (SIGINT/SIGTERM/Ctrl_C) выключать
// m_running извне, не дожидаясь выхода из цикла.
static Application* g_appInstance = nullptr;

// POSIX-обработчик сигналов (SIGINT/SIGTERM).
void OnInterrupt(int signum)
{
    (void)signum;
    if (g_appInstance) {
        g_appInstance->m_running.store(false, std::memory_order_relaxed);
    }
}

#ifdef _WIN32
BOOL WINAPI OnConsoleCtrl(DWORD /*dwCtrlType*/)
{
    if (g_appInstance) {
        g_appInstance->m_running.store(false, std::memory_order_relaxed);
    }
    return TRUE;
}
#endif

Application::Application(std::vector<std::string> args)
    : m_args(std::move(args))
{
    spdlog::trace("[TRACE] Application::Application() entered");
}
Application::~Application() = default;

bool Application::ParseCommandLine(const std::vector<std::string>& args)
{
    std::filesystem::path positional;
    bool haveOption = false;

    for (size_t i = 0; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg.empty()) continue;

        // Вариант с '=': -wd="D:\work\proj" или --working-directory="D:\work\proj"
        if (arg.rfind("-wd=", 0) == 0) {
            positional = arg.substr(4);
            haveOption = true;
            break;
        }
        if (arg.rfind("--working-directory=", 0) == 0) {
            positional = arg.substr(20);
            haveOption = true;
            break;
        }

        // Вариант с отдельным следующим аргументом: -wd "D:\work\proj"
        if (arg == "-wd" || arg == "--working-directory") {
            if (i + 1 < args.size() && !args[i + 1].empty()) {
                positional = args[i + 1];
                haveOption = true;
            }
            break;
        }

        // Игнорируем любые другие неизвестные флаги, начинающиеся с '-'
        if (arg.front() == '-') {
            continue;
        }

        // Позиционный аргумент (папка без флага): SHam.exe "D:\work\proj"
        positional = arg;
        break;
    }

    if (positional.empty()) return false;

    // Приводим путь к UTF-8 (u8string() универсально работает на Windows и POSIX)
    const auto u8 = positional.u8string();
    std::string wd(reinterpret_cast<const char*>(u8.data()), u8.size());

    if (haveOption) {
        spdlog::info("[Core] CLI working directory: {}", wd);
    } else {
        spdlog::info("[Core] CLI positional working directory: {}", wd);
    }

    const auto home = m_workingDir.ExeDir();
    if (m_workingDir.Set(wd, home)) {
        return true;
    }

    spdlog::warn("[Core] CLI working directory refused: {}", wd);
    return false;
}

bool Application::Init()
{
    // Устанавливаем глобальный указатель на текущий экземпляр ДО запуска Run(),
    // чтобы сигнальный обработчик мог выключить m_running извне (Ctrl_C / SIGINT / SIGTERM).
    g_appInstance = this;

    // Обработка сигналов прерывания (POSIX: Ctrl_C/SIGINT/SIGTERM).
#ifdef _WIN32
    // На Windows Ctrl_C генерирует SIGINT, поэтому регистрируем SIGINT.
    SetConsoleCtrlHandler(OnConsoleCtrl, TRUE);
#else
    signal(SIGINT,  OnInterrupt);
    signal(SIGTERM, OnInterrupt);
#endif

    if (m_initialized) return true;

    // --- Командная строка ---
    // Если в argv указана папка (positionally или через -wd/--working-directory),
    // переключаем рабочую директорию процесса на неё. Приоритет над конфигом.
    if (ParseCommandLine(m_args)) {
        spdlog::info("[TRACE] Application::Init: working directory set from CLI = {}", m_workingDir.CurrentDir().string());
    }

    // --- Config ---
    // Путь к конфиг-файлу всегда относительно «дома», а не CWD, иначе при
    // смене рабочей директории агента конфиг мог бы исчезнуть.
    m_config = std::make_unique<Config>(m_workingDir.ExeDir() / "config.json");
    if (!m_config->Load()) {
        spdlog::critical("[TRACE] Application::Init: Config load failed");
        return false;
    }
    spdlog::info("[Core] Home = {}", m_config->Home().string());

    // --- Log level ---
    try {
        const auto level = m_config->Get<std::string>("log.level", "info");
        const auto file  = m_config->Get<std::string>("log.file",  "logs/sham.log");
        Core::Log::Init((m_config->Home() / file).lexically_normal().string(), level);
        spdlog::info("[TRACE] Application::Init: log level='{}' file='{}'", level, file);
    } catch (const std::exception& e) {
        spdlog::warn("[TRACE] Application::Init: Invalid log.level: {}", e.what());
    }

    // --- Рабочая директория агента ---
    // Читаем уже загруженное дерево конфига (m_config->Raw()), а не открываем
    // config.json второй раз — ApplyFromConfig читает файл с диска.
    if (!m_workingDir.ApplyFromConfigJson(m_config->Raw(), m_config->Home())) {
        spdlog::info("[TRACE] Application::Init: Working directory = CWD = {}",
                     m_workingDir.CurrentDir().string());
    } else {
        spdlog::info("[TRACE] Application::Init: Working directory = {}", m_workingDir.CurrentDir().string());
    }

    // --- Realtime ---
    // Проверяем одиночный экземпляр: если другой процесс SHam уже запущен,
    // не продолжаем инициализацию — сообщим пользователю.
    if (!Core::AcquireSingleInstance()) {
        spdlog::critical("[Core] Another instance of Smart Hammer is already running. Please close it or use 'request admin to restart'.");
        return false;
    }
    const int tickHz = m_config->Get<int>("realtime.tick_hz", 60);
    if (tickHz <= 0) {
        spdlog::error("[TRACE] Application::Init: Invalid realtime.tick_hz: {}", tickHz);
        return false;
    }
    kFixedDt = 1.0 / tickHz;

    const int maxFrameMs = m_config->Get<int>("realtime.max_frame_ms", 250);
    kMaxFrameTime = maxFrameMs / 1000.0;

    // --- Systems ---
    m_systems = std::make_unique<SystemManager>(*m_config, m_events, m_workingDir);

    m_systems->Add<SHam::Systems::ChatStore>();       // <-- первым
    m_systems->Add<SHam::Server::HttpServer>();
    m_systems->Add<SHam::Systems::WebSocketServer>();




    // Память: конфиг из config.json (memory.enabled / memory.dir / memory.embedder...).
    // Регистрируем до AgentSystem — агенту нужен доступ к MemorySystem для тула memory.
    {
        const bool memoryEnabled = m_config->Get<bool>("memory.enabled", false);
        if (!memoryEnabled) {
            spdlog::info("[Core] memory.enabled=false — MemorySystem не регистрируется.");
        }
        SHam::Memory::MemoryConfig memCfg;
        memCfg.enabled            = memoryEnabled;
        const auto rawMemDir = m_config->Get<std::string>("memory.dir", memCfg.dir);
        memCfg.dir           = (m_config->Home() / rawMemDir).lexically_normal().string();
        memCfg.default_category   = m_config->Get<std::string>("memory.default_category",
                                                                memCfg.default_category);
        memCfg.max_memory_bytes   = m_config->Get<std::size_t>("memory.max_memory_bytes",
                                                                memCfg.max_memory_bytes);
        memCfg.compaction.min_records = m_config->Get<std::size_t>("memory.compact_min_records",
                                                                 memCfg.compaction.min_records);
        memCfg.compaction.ratio      = m_config->Get<double>("memory.compact_ratio",
                                                           memCfg.compaction.ratio);
        memCfg.embedder.base_url  = m_config->Get<std::string>("memory.embedder.base_url",
                                                                memCfg.embedder.base_url);
        memCfg.embedder.api_key   = m_config->Get<std::string>("memory.embedder.api_key",
                                                                memCfg.embedder.api_key);
        memCfg.embedder.model     = m_config->Get<std::string>("memory.embedder.model",
                                                                memCfg.embedder.model);
        memCfg.embedder.timeout_sec = m_config->Get<int>("memory.embedder.timeout_sec",
                                                           memCfg.embedder.timeout_sec);
        auto& hnsw = memCfg.hnsw;
        hnsw.M              = m_config->Get<int>("memory.hnsw.M", hnsw.M);
        hnsw.ef_construction = m_config->Get<int>("memory.hnsw.ef_construction", hnsw.ef_construction);
        hnsw.ef_search     = m_config->Get<int>("memory.hnsw.ef_search", hnsw.ef_search);
        auto& hybrid = memCfg.hybrid;
        hybrid.enabled        = m_config->Get<bool>("memory.hybrid.enabled", hybrid.enabled);
        hybrid.keyword_weight = m_config->Get<double>("memory.hybrid.keyword_weight",
                                                       hybrid.keyword_weight);
        m_systems->Add<SHam::Systems::MemorySystem>(memCfg);
    }

    m_systems->Add<SHam::Systems::AgentSystem>();

    if (!m_systems->InitAll()) {
        spdlog::critical("[Core] Systems init failed");
        return false;
    }

    m_running.store(true, std::memory_order_relaxed);
    m_frameCount  = 0;
    m_initialized = true;


    spdlog::info("[Core] Ready. tick_hz={} max_frame_ms={} systems={}",
                 tickHz, maxFrameMs, m_systems->Count());
    return true;
}

int Application::Run()
{
    spdlog::info("[TRACE] Application::Run() entered. m_running={}", m_running.load(std::memory_order_relaxed));
    if (!m_initialized) {
        spdlog::error("[TRACE] Application::Run: called before Init()");
        return 1;
    }

    using clock = std::chrono::steady_clock;

    auto   prev        = clock::now();
    double accumulator = 0.0;
    const auto startTime = clock::now();
    spdlog::info("[TRACE] Application::Run: tick_hz={} max_frame_ms={} frame_time={:.3f}s",
                 static_cast<int>(1.0/kFixedDt), static_cast<int>(kMaxFrameTime*1000), kFixedDt);

    std::uint64_t tick = 0;
    while (m_running.load(std::memory_order_relaxed)) {
        const auto now = clock::now();
        double frameTime = std::chrono::duration<double>(now - prev).count();
        prev = now;

        if (frameTime > kMaxFrameTime) frameTime = kMaxFrameTime;
        accumulator += frameTime;

        while (accumulator >= kFixedDt) {
            ++tick;
            Tick(kFixedDt);
            accumulator -= kFixedDt;
            if (!m_running.load(std::memory_order_relaxed)) break;
        }

        Render();
        ++m_frameCount;
        // if (tick % 30 == 0) {
        //     spdlog::info("[TRACE] Application::Run: heartbeat tick={} m_running={} frames={} acc={:.3f}",
        //                  tick, m_running.load(std::memory_order_relaxed), m_frameCount, accumulator);
        // }
    }

    spdlog::info("[TRACE] Application::Run: exiting. m_running={}, frames={}, ticks={}",
                 m_running.load(std::memory_order_relaxed), m_frameCount, tick);
    Shutdown();
    return 0;
}

void Application::Tick(double dt)
{
    // spdlog::info("[TRACE] Application::Tick entered, dt={:.6f}", dt);
    Core::Log::Flush();

    // 1. Сначала разгребаем события — возможно, какое-то из них уже просит
    //    систему выключиться, а мы ещё даже не тикнули.
    // spdlog::info("[TRACE] Tick: before m_events.Dispatch()");
    // Core::Log::Flush();
    m_events.Dispatch();
    // spdlog::info("[TRACE] Tick: after m_events.Dispatch()");
    // Core::Log::Flush();

    // spdlog::info("[TRACE] Tick: before m_systems->TickAll()");
    // Core::Log::Flush();
    // if (m_systems) {
    //     m_systems->TickAll(dt);
    // } else {
    //     spdlog::critical("[TRACE] Tick: m_systems is null!");
    // }
    // spdlog::info("[TRACE] Tick: after m_systems->TickAll()");
    // Core::Log::Flush();

    // spdlog::info("[TRACE] Application::Tick exited");
    // Core::Log::Flush();
}

void Application::Render()
{
    // if (m_frameCount % 6000 == 0) {
    //     const auto uptime = std::chrono::duration<double>(
    //         std::chrono::steady_clock::now() - m_startTime).count();
    //     spdlog::info("[Core] frame {}  uptime {:.2f} s", m_frameCount, uptime);
    // }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void Application::Shutdown()
{
    spdlog::info("[TRACE] Application::Shutdown() entered");
    Core::Log::Flush();

    if (!m_initialized) {
        spdlog::info("[TRACE] Application::Shutdown: not initialized, skip");
        m_running.store(false, std::memory_order_relaxed);
        g_appInstance = nullptr;
        m_initialized = false;
        spdlog::info("[TRACE] Application::Shutdown() exited");
        Core::Log::Flush();
        return;
    }

    spdlog::info("[TRACE] Application::Shutdown: freeing m_systems");
    Core::Log::Flush();
    if (m_systems) {
        m_systems->ShutdownAll();
        spdlog::info("[TRACE] Application::Shutdown: ShutdownAll() done, frames={}", m_frameCount);
    } else {
        spdlog::critical("[TRACE] Application::Shutdown: m_systems is null!");
    }

    m_running.store(false, std::memory_order_relaxed);
    g_appInstance = nullptr;
    m_initialized = false;

    // Освобождаем одиночный экземпляр (mutex/lock file).
    Core::ReleaseSingleInstance();

    spdlog::info("[TRACE] Application::Shutdown() exited");
    Core::Log::Flush();
}

} // namespace Core

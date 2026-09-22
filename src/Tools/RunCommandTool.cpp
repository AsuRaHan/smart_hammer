#include "Tools/RunCommandTool.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <signal.h>
#  include <sys/select.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

namespace SHam::Systems {

namespace fs = std::filesystem;

namespace {

// ============================================================================
// Результат запуска процесса.
// ============================================================================
struct ExecResult {
    std::string output;       // stdout + stderr (смешаны)
    int         exitCode = -1;
    bool        timedOut = false;
    bool        truncated = false;
    std::string error;        // пусто = запуск удался (даже если команда вернула != 0)
};

// Вспомогательная функция для Windows: конвертирует ANSI/OEM кодировку в UTF-8
#ifdef _WIN32
std::string WinCustomToUtf8(const std::string& in, UINT codePage) {
    if (in.empty()) return {};
    
    // 1. Узнаем размер буфера для WideChar
    int wlen = MultiByteToWideChar(codePage, 0, in.data(), static_cast<int>(in.size()), nullptr, 0);
    if (wlen <= 0) return in; // Если совсем всё плохо, возвращаем как есть

    std::wstring wstr(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(codePage, 0, in.data(), static_cast<int>(in.size()), wstr.data(), wlen);

    // 2. Конвертируем из WideChar в UTF-8
    int u8len = WideCharToMultiByte(CP_UTF8, 0, wstr.data(), wlen, nullptr, 0, nullptr, nullptr);
    if (u8len <= 0) return in;

    std::string u8str(static_cast<std::size_t>(u8len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr.data(), wlen, u8str.data(), u8len, nullptr, nullptr);

    return u8str;
}
#endif

// ============================================================================
// Умная санитизация и автодетекция кодировки
// ============================================================================
std::string SanitizeUtf8(const std::string& in) {
    if (in.empty()) return {};

    // Шаг 1: Проверяем, является ли строка валидным UTF-8
    bool isValidUtf8 = true;
    std::size_t i = 0, n = in.size();
    
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        std::size_t len = 0;
        
        if      (c < 0x80)              len = 1;
        else if ((c & 0xE0) == 0xC0)    len = 2;
        else if ((c & 0xF0) == 0xE0)    len = 3;
        else if ((c & 0xF8) == 0xF0)    len = 4;
        else { isValidUtf8 = false; break; }

        if (i + len > n) { isValidUtf8 = false; break; }

        for (std::size_t k = 1; k < len; ++k) {
            if ((static_cast<unsigned char>(in[i + k]) & 0xC0) != 0x80) { 
                isValidUtf8 = false; 
                break; 
            }
        }
        if (!isValidUtf8) break;
        i += len;
    }

    // Если это чистый UTF-8 (как и должно быть благодаря манифесту) — отдаем без изменений
    if (isValidUtf8) {
        return in;
    }

#ifdef _WIN32
    // Шаг 2 (Только для Windows): Если строка НЕ валидный UTF-8, значит прилетел OEM/ANSI.
    // Пробуем CP_OEMCP (обычно это CP866 для русской Windows — консоль по умолчанию).
    std::string converted = WinCustomToUtf8(in, GetOEMCP());
    
    // Если после конвертации получилась каша (например, утилита выдала CP1251 вместо CP866),
    // можно сделать вторую попытку с CP_ACP (системная ANSI страница Windows):
    // Примечание: для 95% консольных утилит GetOEMCP() будет достаточно.
    return converted;
#else
    // Для Linux/macOS, если прилетел не UTF-8 (что редкость), заменяем битые байты на символ заполнитель 
    std::string out;
    out.reserve(in.size());
    i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        std::size_t len = 0;
        if      (c < 0x80)              len = 1;
        else if ((c & 0xE0) == 0xC0)    len = 2;
        else if ((c & 0xF0) == 0xE0)    len = 3;
        else if ((c & 0xF8) == 0xF0)    len = 4;
        else { out.append(""); ++i; continue; }

        if (i + len > n) { out.append(""); ++i; continue; }

        bool ok = true;
        for (std::size_t k = 1; k < len; ++k) {
            if ((static_cast<unsigned char>(in[i + k]) & 0xC0) != 0x80) { ok = false; break; }
        }
        if (!ok) { out.append(""); ++i; continue; }

        out.append(in, i, len);
        i += len;
    }
    return out;
#endif
}


// ============================================================================
// Windows: Job Object + CREATE_SUSPENDED. Job Object убивает всех потомков
// (даже "внуков": cmd -> cl.exe -> link.exe), когда мы его закрываем или
// вызываем TerminateJobObject.
// ============================================================================
#ifdef _WIN32

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, s.data(),
                                         static_cast<int>(s.size()), nullptr, 0);
    if (wlen <= 0) return {};
    std::wstring w(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        w.data(), wlen);
    return w;
}

// Вспомогательный RAII для HANDLE: не забыть CloseHandle.
struct ScopedHandle {
    HANDLE h = nullptr;
    ScopedHandle() = default;
    explicit ScopedHandle(HANDLE x) : h(x) {}
    ~ScopedHandle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ScopedHandle(ScopedHandle&& o) noexcept : h(o.h) { o.h = nullptr; }
    ScopedHandle& operator=(ScopedHandle&& o) noexcept {
        if (this != &o) { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); h = o.h; o.h = nullptr; }
        return *this;
    }
    HANDLE get() const { return h; }
    explicit operator bool() const { return h && h != INVALID_HANDLE_VALUE; }
};

ExecResult SpawnWin(const std::string& command,
                    const fs::path&    cwd,
                    int                timeoutSec,
                    std::size_t        maxOutputBytes)
{
    ExecResult r;

    // ---- Job Object ----
    // KILL_ON_JOB_CLOSE: когда последний HANDLE на job закроется (у нас это
    // произойдёт в конце функции через деструктор ScopedHandle), все процессы
    // в job будут убиты. Это и есть автоматическая зачистка "внуков".
    ScopedHandle job(CreateJobObjectW(nullptr, nullptr));
    if (!job) {
        r.error = "CreateJobObject failed (" + std::to_string(GetLastError()) + ")";
        return r;
    }

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
    jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.get(),
                                 JobObjectExtendedLimitInformation,
                                 &jeli, sizeof(jeli)))
    {
        // Не фатально: без KILL_ON_JOB_CLOSE всё равно сможем TerminateJobObject.
        spdlog::warn("[RunCommandTool] SetInformationJobObject failed ({})",
                     GetLastError());
    }

    // ---- Pipes ----
    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;

    ScopedHandle hRead, hWrite;
    {
        HANDLE rd = INVALID_HANDLE_VALUE, wr = INVALID_HANDLE_VALUE;
        if (!CreatePipe(&rd, &wr, &sa, 0)) {
            r.error = "CreatePipe failed (" + std::to_string(GetLastError()) + ")";
            return r;
        }
        hRead  = ScopedHandle(rd);
        hWrite = ScopedHandle(wr);
    }
    // Read-конец не должен наследоваться ребёнком — иначе не получим EOF.
    SetHandleInformation(hRead.get(), HANDLE_FLAG_INHERIT, 0);

    // ---- STARTUPINFO ----
    STARTUPINFOW si{};
    si.cb          = sizeof(si);
    si.dwFlags     = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput   = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput  = hWrite.get();
    si.hStdError   = hWrite.get();

    std::wstring wcmd = L"cmd.exe /c \"" + Utf8ToWide(command) + L"\"";
    // Ключ: PowerShell по умолчанию печатает в CP866 → кириллица идёт мусором.
    // Принудительно ставим UTF-8 в начале команды, чтобы вывод стал читаемым.
    // ([System.Text.Encoding]::UTF8 — заглавные; lowercase "utf-8" не разрешён .NET).
    // std::wstring wcmd = L"powershell.exe -NoProfile -NonInteractive [Console]::OutputEncoding = [System.Text.Encoding]::UTF8; " +
    //                     Utf8ToWide(command);
    // Заставляем саму сессию PowerShell жестко интерпретировать всё как UTF-8 на входе и выходе
// std::wstring wcmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "
//                     L"\"[Console]::InputEncoding = [System.Text.Encoding]::UTF8; "
//                     L"[Console]::OutputEncoding = [System.Text.Encoding]::UTF8; "
//                     L"$OutputEncoding = [System.Text.Encoding]::UTF8; "
//                     // Оборачиваем команду агента в ScriptBlock, чтобы внутренние ошибки не ломали сессию
//                     L"Invoke-Expression -Command (inline-quiz:load?)\"" + Utf8ToWide(command) + L"\"";

    std::vector<wchar_t> cmdBuf(wcmd.begin(), wcmd.end());
    cmdBuf.push_back(L'\0');

    const std::wstring wcwd = cwd.wstring();

    // ---- Создаём процесс в suspended ----
    // CREATE_SUSPENDED нужен, чтобы успеть положить процесс в job ДО того,
    // как он породит детей. Иначе "внуки" не попадут в job и не будут убиты.
    PROCESS_INFORMATION pi{};
    const DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;

    if (!CreateProcessW(nullptr, cmdBuf.data(),
                        nullptr, nullptr,
                        TRUE,                // bInheritHandles
                        flags,
                        nullptr, wcwd.c_str(),
                        &si, &pi))
    {
        const DWORD err = GetLastError();
        r.error = "CreateProcess failed (" + std::to_string(err) + ")";
        return r;
    }

    ScopedHandle hProcess(pi.hProcess);
    ScopedHandle hThread(pi.hThread);

    // ---- Помещаем в Job ----
    // На Windows 8+ вложенные job'ы разрешены, ошибка маловероятна.
    // На Windows 7 процесс мог уже быть в родительском job (CI, отладчик) —
    // тогда AssignProcessToJobObject упадёт. Не фатально: убиваем только
    // прямого ребёнка через TerminateProcess, "внуки" могут выжить.
    bool inJob = false;
    if (AssignProcessToJobObject(job.get(), hProcess.get())) {
        inJob = true;
    } else {
        spdlog::warn("[RunCommandTool] AssignProcessToJobObject failed ({}), "
                     "grandchildren won't be killed on timeout",
                     GetLastError());
    }

    // ---- Понеслась ----
    if (ResumeThread(hThread.get()) == static_cast<DWORD>(-1)) {
        const DWORD err = GetLastError();
        r.error = "ResumeThread failed (" + std::to_string(err) + ")";
        return r;
    }

    // Свой write-конец закрываем: иначе не получим EOF при выходе ребёнка.
    hWrite = ScopedHandle{};

    auto start = std::chrono::steady_clock::now();
    bool done  = false;

    while (!done) {
        // 1. Дочитываем всё, что накопилось.
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(hRead.get(), nullptr, 0, nullptr, &avail, nullptr)) break;
            if (avail == 0) break;

            char  buf[4096];
            DWORD toRead = (std::min)(static_cast<DWORD>(sizeof(buf)), avail);
            DWORD got    = 0;
            if (!ReadFile(hRead.get(), buf, toRead, &got, nullptr) || got == 0) break;

            if (r.output.size() + got > maxOutputBytes) {
                const std::size_t take = maxOutputBytes - r.output.size();
                r.output.append(buf, take);
                r.truncated = true;
                // Убиваем всю job-группу.
                if (inJob) TerminateJobObject(job.get(), 1);
                else       TerminateProcess(hProcess.get(), 1);
                WaitForSingleObject(hProcess.get(), 2000);
                done = true;
                break;
            }
            r.output.append(buf, got);
        }
        if (done) break;

        // 2. Процесс завершился?
        if (WaitForSingleObject(hProcess.get(), 0) == WAIT_OBJECT_0) { done = true; break; }

        // 3. Таймаут?
        auto elapsed = std::chrono::steady_clock::now() - start;
        if (elapsed > std::chrono::seconds(timeoutSec)) {
            if (inJob) TerminateJobObject(job.get(), 1);
            else       TerminateProcess(hProcess.get(), 1);
            WaitForSingleObject(hProcess.get(), 2000);
            r.timedOut = true;
            done = true;
            break;
        }

        Sleep(20);
    }

    // Финальный дренаж.
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(hRead.get(), nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail == 0) break;
        char  buf[4096];
        DWORD toRead = (std::min)(static_cast<DWORD>(sizeof(buf)), avail);
        DWORD got    = 0;
        if (!ReadFile(hRead.get(), buf, toRead, &got, nullptr) || got == 0) break;
        if (r.output.size() + got > maxOutputBytes) {
            const std::size_t take = maxOutputBytes - r.output.size();
            r.output.append(buf, take);
            r.truncated = true;
            break;
        }
        r.output.append(buf, got);
    }

    DWORD ec = 0;
    if (GetExitCodeProcess(hProcess.get(), &ec))
        r.exitCode = static_cast<int>(ec);
    else
        r.exitCode = -1;

    if (r.timedOut) r.exitCode = -1;

    // ScopedHandle'ы сами закроют job/process/thread/pipe.
    // KILL_ON_JOB_CLOSE добьёт всё, что осталось в job.
    return r;
}

#else  // ============================ POSIX ============================

ExecResult SpawnPosix(const std::string& command,
                      const fs::path&    cwd,
                      int                timeoutSec,
                      std::size_t        maxOutputBytes)
{
    ExecResult r;

    int pipefd[2];
    if (pipe(pipefd) != 0) { r.error = "pipe failed"; return r; }

    const pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]); close(pipefd[1]);
        r.error = "fork failed";
        return r;
    }

    if (pid == 0) {
        // --- Child ---
        // Ключевая строка: создаём собственную группу процессов. Тогда
        // killpg(-pgid, SIGKILL) из родителя убьёт и нас, и всех наших
        // потомков (даже "внуков", порождённых через fork/exec).
        setpgid(0, 0);

        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);

        if (chdir(cwd.c_str()) != 0) _exit(127);
        execl("/bin/sh", "sh", "-c", command.c_str(), nullptr);
        _exit(127);
    }

    // --- Parent ---
    close(pipefd[1]);

    auto start = std::chrono::steady_clock::now();
    bool done  = false;
    char buf[4096];

    while (!done) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(pipefd[0], &fds);
        timeval tv{0, 100'000};   // 100 ms
        const int sel = select(pipefd[0] + 1, &fds, nullptr, nullptr, &tv);

        if (sel > 0 && FD_ISSET(pipefd[0], &fds)) {
            const ssize_t n = read(pipefd[0], buf, sizeof(buf));
            if (n > 0) {
                if (r.output.size() + static_cast<std::size_t>(n) > maxOutputBytes) {
                    const std::size_t take = maxOutputBytes - r.output.size();
                    r.output.append(buf, take);
                    r.truncated = true;
                    // Убиваем всю группу — и саму команду, и её потомков.
                    killpg(pid, SIGKILL);
                    waitpid(pid, nullptr, 0);
                    done = true;
                    break;
                }
                r.output.append(buf, static_cast<std::size_t>(n));
            }
        }

        int status = 0;
        const pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            // Дочитываем оставшееся из pipe.
            ssize_t n;
            while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) {
                if (r.output.size() + static_cast<std::size_t>(n) > maxOutputBytes) {
                    const std::size_t take = maxOutputBytes - r.output.size();
                    r.output.append(buf, take);
                    r.truncated = true;
                    break;
                }
                r.output.append(buf, static_cast<std::size_t>(n));
            }
            if (WIFEXITED(status))        r.exitCode = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) r.exitCode = 128 + WTERMSIG(status);
            else                          r.exitCode = -1;
            done = true;
            break;
        }

        auto elapsed = std::chrono::steady_clock::now() - start;
        if (elapsed > std::chrono::seconds(timeoutSec)) {
            killpg(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
            r.timedOut = true;
            r.exitCode = -1;
            done = true;
            break;
        }
    }

    close(pipefd[0]);
    return r;
}

#endif

} // namespace

// ============================================================================
// Метаданные
// ============================================================================

std::string RunCommandTool::getName() const { return "run_command"; }

std::string RunCommandTool::getDescription() const {
    return
        "Выполняет shell-команду в корне проекта и возвращает exit code + "
        "объединённый вывод stdout/stderr. На Windows — cmd.exe /c, "
        "на Unix — через /bin/sh -c.\n"
        "\n"
        "ИСПОЛЬЗУЙ ТОЛЬКО ДЛЯ:\n"
        "  - сборки и тестов (cmake --build, make, ctest, build.bat)\n"
        "  - git (status, diff, log, add, commit — но не push --force)\n"
        "  - запуска бинарников/скриптов проекта\n"
        "  - диагностики окружения (where, which, echo %PATH%)\n"
        "НЕ ИСПОЛЬЗУЙ ДЛЯ:\n"
        "  - чтения файлов — есть read_file\n"
        "  - записи/правки файлов — есть write_file, edit_file\n"
        "  - навигации по директориям — есть list_dir\n"
        "  - удаления файлов проекта — есть delete_dir\n"
        "\n"
        "ОСТОРОЖНО: это настоящий shell. Не выполняй деструктивные команды "
        "(rm -rf, del /s, format, shutdown), не трогай файлы вне проекта, "
        "не делай сетевых операций без явной просьбы пользователя.\n"
        "\n"
        "Формат ответа:\n"
        "  [exit=<код>, <время>s]\n"
        "  <объединённый вывод>\n"
        "Если команда не завершилась за timeout_sec — процесс (и все его "
        "дочерние процессы) убивается, в ответе будет [timeout after Ns]. "
        "Если вывод превысил лимит — обрезается, в конце добавляется "
        "[... output truncated].";
}

nlohmann::json RunCommandTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"command", {
                {"type", "string"},
                {"description", "Shell-команда. Примеры: \"cmake --build build\", "
                                "\"git status\", \"ctest --test-dir build\"."}
            }},
            {"timeout_sec", {
                {"type", "integer"},
                {"description", "Максимальное время выполнения в секундах (1..600). "
                                "По умолчанию 30. Для сборки поставь 300."}
            }},
            {"cwd", {
                {"type", "string"},
                {"description", "Рабочая директория относительно корня проекта. "
                                "По умолчанию корень. Пример: \"build\"."}
            }}
        }},
        {"required", nlohmann::json::array({"command"})}
    };
}

// ============================================================================
// Выполнение
// ============================================================================

std::string RunCommandTool::execute(const nlohmann::json& args) const {
    // --- command ---
    std::string command;
    if (args.is_object() && args.contains("command") && args.at("command").is_string())
        command = args.at("command").get<std::string>();
    if (command.empty())
        return "Error: 'command' is required";

    // --- timeout ---
    int timeoutSec = 30;
    if (args.is_object() && args.contains("timeout_sec") && args.at("timeout_sec").is_number_integer())
        timeoutSec = args.at("timeout_sec").get<int>();
    timeoutSec = std::clamp(timeoutSec, 1, 600);

    // --- cwd ---
    const fs::path root = fs::current_path();
    fs::path absCwd = root;
    if (args.is_object() && args.contains("cwd") && args.at("cwd").is_string()) {
        const std::string rel = args.at("cwd").get<std::string>();
        if (!rel.empty() && rel != ".") {
            absCwd = (root / rel).lexically_normal();
            const fs::path relPath = absCwd.lexically_relative(root);
            if (!relPath.empty() && *relPath.begin() == "..")
                return "Error: cwd escapes the project root: '" + rel + "'";
            std::error_code ec;
            if (!fs::is_directory(absCwd, ec))
                return "Error: cwd is not a directory: " + absCwd.string();
        }
    }

    // Жёсткий лимит вывода — чтобы длинный build log не разнёс контекст модели.
    constexpr std::size_t kMaxOutputBytes = 32 * 1024;

    spdlog::info("[RunCommandTool] cwd='{}' timeout={}s cmd='{}'",
                 absCwd.string(), timeoutSec, command);

    const auto t0 = std::chrono::steady_clock::now();

#ifdef _WIN32
    ExecResult res = SpawnWin(command, absCwd, timeoutSec, kMaxOutputBytes);
#else
    ExecResult res = SpawnPosix(command, absCwd, timeoutSec, kMaxOutputBytes);
#endif

    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0).count();
    const double elapsedSec = static_cast<double>(elapsedMs) / 1000.0;

    if (!res.error.empty()) {
        spdlog::warn("[RunCommandTool] spawn failed: {}", res.error);
        return "Error: " + res.error;
    }

    std::string out = SanitizeUtf8(res.output);

    char header[128];
    if (res.timedOut)
        std::snprintf(header, sizeof(header), "[timeout after %ds, %.2fs]",
                      timeoutSec, elapsedSec);
    else
        std::snprintf(header, sizeof(header), "[exit=%d, %.2fs]",
                      res.exitCode, elapsedSec);

    std::string result;
    result.reserve(out.size() + 160);
    result.append(header);
    result.push_back('\n');
    result.append(out);
    if (!out.empty() && out.back() != '\n') result.push_back('\n');
    if (res.truncated) result.append("[... output truncated]\n");

    spdlog::info("[RunCommandTool] done: exit={} timeout={} bytes={}",
                 res.exitCode, res.timedOut, result.size());

    return result;
}

} // namespace SHam::Systems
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
// #  define WIN32_LEAN_AND_MEAN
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

#ifdef _WIN32
// ============================================================================
// Кодировки
// ============================================================================

// Конвертирует ANSI/OEM кодировку в UTF-8.
std::string WinCustomToUtf8(const std::string& in, UINT codePage) {
    if (in.empty()) return {};

    int wlen = MultiByteToWideChar(codePage, 0, in.data(),
                                   static_cast<int>(in.size()), nullptr, 0);
    if (wlen <= 0) return in;

    std::wstring wstr(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(codePage, 0, in.data(), static_cast<int>(in.size()),
                        wstr.data(), wlen);

    int u8len = WideCharToMultiByte(CP_UTF8, 0, wstr.data(), wlen,
                                    nullptr, 0, nullptr, nullptr);
    if (u8len <= 0) return in;

    std::string u8str(static_cast<std::size_t>(u8len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr.data(), wlen,
                        u8str.data(), u8len, nullptr, nullptr);
    return u8str;
}
#endif

// ============================================================================
// Умная санитизация и автодетекция кодировки
// ============================================================================
std::string SanitizeUtf8(const std::string& in) {
    if (in.empty()) return {};

    // Шаг 1: является ли строка валидным UTF-8?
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
                isValidUtf8 = false; break;
            }
        }
        if (!isValidUtf8) break;
        i += len;
    }

    if (isValidUtf8) return in;

#ifdef _WIN32
    // Если это не UTF-8 — вероятно, OEM-кодировка консоли.
    return WinCustomToUtf8(in, GetOEMCP());
#else
    // Для Linux/macOS — заменяем битые байты на U+FFFD.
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
        else { out.append("\xEF\xBF\xBD"); ++i; continue; }

        if (i + len > n) { out.append("\xEF\xBF\xBD"); ++i; continue; }
        bool ok = true;
        for (std::size_t k = 1; k < len; ++k) {
            if ((static_cast<unsigned char>(in[i + k]) & 0xC0) != 0x80) { ok = false; break; }
        }
        if (!ok) { out.append("\xEF\xBF\xBD"); ++i; continue; }
        out.append(in, i, len);
        i += len;
    }
    return out;
#endif
}

#ifdef _WIN32
// ============================================================================
// Определение shell: Git Bash (если есть) или cmd.exe
// ============================================================================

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

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int u8len = WideCharToMultiByte(CP_UTF8, 0,
                                          w.data(), static_cast<int>(w.size()),
                                          nullptr, 0, nullptr, nullptr);
    if (u8len <= 0) return {};
    std::string out(static_cast<std::size_t>(u8len), '\0');
    WideCharToMultiByte(CP_UTF8, 0,
                        w.data(), static_cast<int>(w.size()),
                        out.data(), u8len, nullptr, nullptr);
    return out;
}

bool FileExistsW(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

// Один раз за процесс ищем Git Bash.
// Порядок: стандартные пути установки -> через PATH (where git.exe) -> пусто.
struct ShellInfo {
    std::wstring bashPath;   // пусто = Git Bash не найден
    bool         hasBash = false;
};

const ShellInfo& GetShellInfo() {
    static ShellInfo info = [] {
        ShellInfo s;

        // 1. Стандартные пути установки Git for Windows.
        const wchar_t* candidates[] = {
            L"C:\\Program Files\\Git\\bin\\bash.exe",
            L"C:\\Program Files (x86)\\Git\\bin\\bash.exe",
            L"C:\\Program Files\\Git\\usr\\bin\\bash.exe",
            L"C:\\Program Files (x86)\\Git\\usr\\bin\\bash.exe",
        };
        for (const wchar_t* p : candidates) {
            if (FileExistsW(p)) {
                s.bashPath = p;
                s.hasBash  = true;
                spdlog::info("[RunCommandTool] Git Bash detected: {}", WideToUtf8(s.bashPath));
                return s;
            }
        }

        // 2. Ищем git.exe в PATH и выводим путь к bash.exe относительно него.
        wchar_t gitPath[MAX_PATH] = {0};
        if (SearchPathW(nullptr, L"git.exe", nullptr, MAX_PATH, gitPath, nullptr) > 0) {
            std::wstring gp(gitPath);
            auto pos = gp.find_last_of(L"\\/");
            if (pos != std::wstring::npos) {
                std::wstring dir = gp.substr(0, pos);
                std::wstring candidates2[] = {
                    dir + L"\\..\\bin\\bash.exe",
                    dir + L"\\..\\usr\\bin\\bash.exe",
                    dir + L"\\bash.exe",
                };
                for (const auto& c : candidates2) {
                    wchar_t full[MAX_PATH];
                    DWORD r = GetFullPathNameW(c.c_str(), MAX_PATH, full, nullptr);
                    if (r > 0 && r < MAX_PATH && FileExistsW(full)) {
                        s.bashPath = full;
                        s.hasBash  = true;
                        spdlog::info("[RunCommandTool] Git Bash detected via PATH: {}", WideToUtf8(s.bashPath));
                        return s;
                    }
                }
            }
        }

        spdlog::warn("[RunCommandTool] Git Bash not found — falling back to cmd.exe");
        return s;
    }();
    return info;
}

// Экранирование аргумента для bash: внутри двойных кавычек в CreateProcessW
// нужно экранировать \ и ".
std::wstring EscapeForBash(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() * 2);
    for (wchar_t c : s) {
        if (c == L'"' || c == L'\\') out.push_back(L'\\');
        out.push_back(c);
    }
    return out;
}

// Собираем командную строку для CreateProcessW.
std::wstring BuildWindowsCommandLine(const std::string& command) {
    const ShellInfo& si = GetShellInfo();
    if (si.hasBash && !si.bashPath.empty()) {
        const std::wstring wcmd = Utf8ToWide(command);
        return L"\"" + si.bashPath + L"\" -c \"" + EscapeForBash(wcmd) + L"\"";
    }
    return L"cmd.exe /c \"" + Utf8ToWide(command) + L"\"";
}

// ============================================================================
// Windows: Job Object + CREATE_SUSPENDED
// ============================================================================

// RAII для HANDLE.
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
    SetHandleInformation(hRead.get(), HANDLE_FLAG_INHERIT, 0);

    // ---- STARTUPINFO ----
    STARTUPINFOW si{};
    si.cb          = sizeof(si);
    si.dwFlags     = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput   = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput  = hWrite.get();
    si.hStdError   = hWrite.get();

    // ---- Командная строка ----
    // Если есть Git Bash — используем его; иначе cmd.exe /c.
    std::wstring wcmd = BuildWindowsCommandLine(command);

    std::vector<wchar_t> cmdBuf(wcmd.begin(), wcmd.end());
    cmdBuf.push_back(L'\0');

    const std::wstring wcwd = cwd.wstring();

    // ---- Создаём процесс в suspended ----
    PROCESS_INFORMATION pi{};
    const DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;

    if (!CreateProcessW(nullptr, cmdBuf.data(),
                        nullptr, nullptr,
                        TRUE,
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
    bool inJob = false;
    if (AssignProcessToJobObject(job.get(), hProcess.get())) {
        inJob = true;
    } else {
        spdlog::warn("[RunCommandTool] AssignProcessToJobObject failed ({}), "
                     "grandchildren won't be killed on timeout",
                     GetLastError());
    }

    if (ResumeThread(hThread.get()) == static_cast<DWORD>(-1)) {
        const DWORD err = GetLastError();
        r.error = "ResumeThread failed (" + std::to_string(err) + ")";
        return r;
    }

    // Свой write-конец закрываем: иначе не получим EOF.
    hWrite = ScopedHandle{};

    auto start = std::chrono::steady_clock::now();
    bool done  = false;

    while (!done) {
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
                if (inJob) TerminateJobObject(job.get(), 1);
                else       TerminateProcess(hProcess.get(), 1);
                WaitForSingleObject(hProcess.get(), 2000);
                done = true;
                break;
            }
            r.output.append(buf, got);
        }
        if (done) break;

        if (WaitForSingleObject(hProcess.get(), 0) == WAIT_OBJECT_0) { done = true; break; }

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
        setpgid(0, 0);

        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);

        if (chdir(cwd.c_str()) != 0) _exit(127);
        execl("/bin/sh", "sh", "-c", command.c_str(), nullptr);
        _exit(127);
    }

    close(pipefd[1]);

    auto start = std::chrono::steady_clock::now();
    bool done  = false;
    char buf[4096];

    while (!done) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(pipefd[0], &fds);
        timeval tv{0, 100'000};
        const int sel = select(pipefd[0] + 1, &fds, nullptr, nullptr, &tv);

        if (sel > 0 && FD_ISSET(pipefd[0], &fds)) {
            const ssize_t n = read(pipefd[0], buf, sizeof(buf));
            if (n > 0) {
                if (r.output.size() + static_cast<std::size_t>(n) > maxOutputBytes) {
                    const std::size_t take = maxOutputBytes - r.output.size();
                    r.output.append(buf, take);
                    r.truncated = true;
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
        "объединённый вывод stdout/stderr.\n"
        "\n"
        "КАКОЙ SHELL ИСПОЛЬЗУЕТСЯ (Windows):\n"
        "  - Если установлен Git for Windows — команда идёт в Git Bash "
        "(bash.exe -c). Доступны: ls, cat, head, tail, grep, sed, awk, "
        "find, wc, pipes |, redirects > >>, &&, $(), и т.д.\n"
        "  - Если Git Bash нет — используется cmd.exe /c. Тогда Unix-утилит "
        "(head, tail, cat, grep) НЕТ. Работают только dir, type, find, findstr, "
        "copy, del, echo, set.\n"
        "  - На Linux/macOS всегда используется /bin/sh -c.\n"
        "\n"
        "КАК ПИСАТЬ КОМАНДЫ:\n"
        "  1. Сначала попробуй одну команду. Если она дала ошибку — НЕ повторяй "
        "её много раз подряд. Проанализируй ошибку и поменяй подход.\n"
        "  2. Если shell — bash: пиши Unix-синтаксис, пути через / (src/main.cpp). "
        "Пример: `git log --oneline | head -20`.\n"
        "  3. Если shell — cmd: без Unix-пайпов вроде `| head`, без $(). "
        "Пример: `git log --oneline > tmp.txt` и потом читай файл через read_file.\n"
        "  4. Кириллица на Windows:\n"
        "       bash: обычно всё ок, вывод в UTF-8.\n"
        "       cmd : в начало команды добавь `chcp 65001 >nul && `.\n"
        "\n"
        "ДЛЯ ЧЕГО ИСПОЛЬЗОВАТЬ:\n"
        "  - Сборка и тесты: cmake --build build, make, ctest, build.bat\n"
        "  - Git: git status, git diff, git log --oneline -10, git add, git commit\n"
        "  - Запуск скриптов/бинарников проекта\n"
        "  - Диагностика: where cmake, which python, echo $PATH, date\n"
        "НЕ ИСПОЛЬЗУЙ ДЛЯ:\n"
        "  - чтения файлов — есть read_file\n"
        "  - поиска текста — есть search_text\n"
        "  - поиска файлов по имени — есть file_glob_search\n"
        "  - удаления файлов проекта — есть delete_dir\n"
        "\n"
        "ОСТОРОЖНО: это настоящий shell. Не выполняй деструктивные команды "
        "(rm -rf, del /s, format, shutdown), не трогай файлы вне проекта, "
        "не делай сетевых операций без явной просьбы пользователя.\n"
        "\n"
        "ФОРМАТ ОТВЕТА:\n"
        "  [exit=<код>, <время>s]\n"
        "  <объединённый вывод>\n"
        "При timeout — [timeout after Ns]. При превышении лимита вывода "
        "(32 КБ) — [... output truncated].\n"
        "Если видишь `[... output truncated]` или пустой вывод — СУЗЬ команду "
        "(меньше строк через head/grep, конкретный файл вместо всего проекта).";
}

nlohmann::json RunCommandTool::getParameters() const {
    return {
        {"type", "object"},
        {"properties", {
            {"command", {
                {"type", "string"},
                {"description", "Shell-команда. Примеры: \"cmake --build build\", "
                                "\"git status\", \"git log --oneline | head -20\"."}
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
    if (res.truncated)
        result.append("[... output truncated at 32 KB. Narrow the command "
                      "(head/grep/specific file) or redirect to a file and use read_file.]\n");

    spdlog::info("[RunCommandTool] done: exit={} timeout={} bytes={} truncated={}",
                 res.exitCode, res.timedOut, result.size(), res.truncated);

    return result;
}

} // namespace SHam::Systems
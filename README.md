# Smart Hammer (SHam)

🌐 **Language:** **English** | [Русский](README_RU.md)

**Smart Hammer (SHam)** is a high-performance framework for building local autonomous AI agents. It combines a streaming LLM inference engine, graph-based Long-Term Memory (LTM), and a modular tool architecture.

**Author:** Ivan Petrovich Kolotilkin

---

## 🚀 Key Features

- **LlmEngine** — Streaming responses, multi-step tool calling chains, and context window management.
- **Long-Term Memory (LTM)** — Graph-structured memory with metadata, automatic categorization, lifecycle management, and HNSW vector search.
- **RepoMap** — Static code structure analysis (classes, functions, concepts) powered by Tree-sitter (C++, JavaScript, PHP, Markdown).
- **Multi-Agent & EventBus** — Loosely coupled event-driven architecture supporting isolated sub-agents with custom contexts and toolsets.
- **Built-in Tools & Web UI** — Integrated SSH client (`libssh2`), local HTTP/WebSocket server, and a lightweight real-time web interface.

---

## 🛠 Tech Stack

- **Core:** C++20 (`std::jthread`, `std::stop_token`, `std::filesystem`)
- **Networking:** `cpp-httplib` (HTTP/WebSocket), `OpenSSL`, `libssh2`
- **Parsing & Vector Search:** `tree-sitter`, `hnswlib`
- **Data & Logging:** `nlohmann/json`, `spdlog`

---

## 🚦 Quick Start

### 1. Build
Ensure you have CMake (3.16+), OpenSSL, and a C++20 compiler (MSVC, GCC, or Clang) installed.

```bash
cmake -S . -B build
cmake --build build --config Release
```
*(On Windows, you can also run `build.bat`)*

### 2. Configuration & Run
Copy `config.example.json` to `config.json` (or let the application generate defaults on first launch) and run the binary from the project root:

```bash
./SHam      # Linux / macOS
SHam.exe    # Windows
```

### 3. Interfaces
- **Web UI (HTTP):** `http://localhost:8090/` (default port `8090`)
- **Real-time API (WebSocket):** `ws://localhost:8091/ws` (default port `8091`)

---

## 📁 Project Structure

- `src/Core` — EventBus, configuration, and application lifecycle.
- `src/Llm` — LLM client, streaming parser, and tool execution engine.
- `src/Memory` — Graph LTM and HNSW vector storage.
- `src/Tools` — SSH client, file operations, and Tree-sitter RepoMap tools.
- `web/` — Frontend static files (HTML/JS/CSS).
- `external/` — Third-party open-source dependencies.

---

## ⚖️ License & Usage Terms

This project is licensed under a custom **Noncommercial & Ethical License** (see the [LICENSE](LICENSE.md) file for full details).

- **✅ Free for Individuals:** You are free to use, study, modify, and fork this software for personal, educational, and peaceful noncommercial projects.
- **⛔ Strictly Prohibited:** Any military, defense, surveillance, or human rights-violating use is strictly forbidden.
- **💼 Commercial Use:** Use by companies, commercial organizations, or integration into paid products requires a separate Commercial License.
  - **Contact:** [logic@xaker.ru](mailto:logic@xaker.ru) | Telegram: [@asurahan](https://t.me/asurahan)

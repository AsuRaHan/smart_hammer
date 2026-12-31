/**
 * Схема настроек: вкладки → группы → поля. Ориентир — config.example.json и
 * web/js/settings-page.js. Пути точечные ('memory.embedder.model'); значения
 * читаются/пишутся через getPath/setPath (utils/configForm.js).
 *
 * Типы полей: text, password, number, checkbox, select, textarea, readonly,
 * stringList (массив строк), sshServers (объект-справочник серверов), mcpServers (массив {id,url}).
 */

const f = (path, label, type, extra = {}) => ({ path, label, type, ...extra });

export const SETTINGS_SCHEMA = [
  {
    id: 'app',
    title: 'Приложение',
    icon: 'user',
    groups: [
      {
        title: 'Общее',
        fields: [
          f('app.name', 'Имя приложения', 'text'),
          f('app.version', 'Версия', 'readonly'),
          f('app.working_directory', 'Рабочая директория по умолчанию', 'text', { placeholder: 'пусто = корень проекта', hint: 'Путь относительно папки программы или абсолютный.' }),
        ],
      },
      {
        title: 'Веб-поиск',
        fields: [
          f('core.web_search_api_key', 'API-ключ web search', 'password', { hint: 'Ключ для инструментов поиска в интернете. Пусто — поиск недоступен.' }),
        ],
      },
    ],
  },
  {
    id: 'llm',
    title: 'Модель',
    icon: 'spark',
    groups: [
      {
        title: 'Подключение',
        fields: [
          f('llm.enabled', 'Включить LLM', 'checkbox'),
          f('llm.backend', 'Backend', 'text', { hint: 'openai | anthropic | generic' }),
          f('llm.base_url', 'Base URL', 'text', { placeholder: 'http://localhost:8080' }),
          f('llm.model', 'Модель', 'text', { placeholder: 'MiniCPM5-15B-A2.5B' }),
          f('llm.api_key', 'API-ключ', 'password'),
          f('llm.auth_header', 'Заголовок авторизации', 'text', { placeholder: 'Authorization' }),
          f('llm.auth_prefix', 'Префикс авторизации', 'text', { placeholder: 'Bearer ' }),
          f('llm.timeout_sec', 'Таймаут, сек', 'number', { min: 1, max: 3600, step: 1 }),
        ],
      },
      {
        title: 'Генерация',
        fields: [
          f('llm.temperature', 'Temperature', 'number', { min: 0, max: 2, step: 0.01, hint: 'Случайность ответа: ниже — предсказуемее.' }),
          f('llm.top_p', 'Top p', 'number', { min: 0, max: 1, step: 0.01 }),
          f('llm.top_k', 'Top k', 'number', { min: 0, max: 100, step: 1 }),
          f('llm.min_p', 'Min p', 'number', { min: 0, max: 1, step: 0.01, hint: 'Для MiniCPM5 рекомендуется 0.' }),
          f('llm.repeat_penalty', 'Repeat penalty', 'number', { min: 0, max: 2, step: 0.01 }),
          f('llm.repeat_last_n', 'Repeat last n', 'number', { min: 0, max: 100, step: 1 }),
          f('llm.presence_penalty', 'Presence penalty', 'number', { min: -2, max: 2, step: 0.01 }),
          f('llm.frequency_penalty', 'Frequency penalty', 'number', { min: -2, max: 2, step: 0.01 }),
          f('llm.seed', 'Seed', 'number', { min: -1, max: 1000000000, step: 1, hint: '-1 — случайно.' }),
          f('llm.max_tokens', 'Max tokens', 'number', { min: 0, max: 1000000, step: 1 }),
          f('llm.n_ctx', 'Размер контекста (n_ctx)', 'number', { min: 1, max: 10000000, step: 1, hint: 'Должен совпадать с --ctx-size сервера модели.' }),
          f('llm.safety_margin', 'Safety margin', 'number', { min: 0, max: 1, step: 0.01 }),
          f('llm.max_tool_iterations', 'Макс. вызовов инструментов за ход', 'number', { min: 0, max: 1000, step: 1 }),
          f('llm.recent_tool_results_full', 'Полных результатов инструментов в контексте', 'number', { min: 0, max: 100, step: 1 }),
        ],
      },
      {
        title: 'Размышления и защита',
        fields: [
          f('llm.loop_detector_enabled', 'Защита от зацикливания', 'checkbox'),
          f('llm.max_reasoning_chars', 'Макс. символов размышлений', 'number', { min: 0, max: 100000, step: 1 }),
          f('llm.reasoning_overflow_enabled', 'Пинок при переполнении размышлений', 'checkbox'),
          f('llm.reasoning_overflow_max_count', 'Макс. пинков за ход', 'number', { min: 0, max: 100, step: 1 }),
        ],
      },
      {
        title: 'Сервер модели (llama.cpp)',
        fields: [
          f('llm.vision', 'Поддержка изображений (vision)', 'checkbox'),
          f('llm.cache_prompt', 'Удерживать KV-кэш промпта', 'checkbox'),
          f('llm.context_economy', 'Экономия контекста', 'checkbox', { hint: 'Сжимать старые результаты инструментов при заполнении окна > 75%.' }),
          f('llm.id_slot', 'ID слота KV-кэша', 'number', { min: -1, max: 64, step: 1, hint: '-1 — автовыбор; субагенты используют id_slot + 1.' }),
        ],
      },
      {
        title: 'Системный промпт',
        fields: [
          f('llm.system_prompt', 'System prompt', 'textarea', { rows: 8 }),
        ],
      },
    ],
  },
  {
    id: 'memory',
    title: 'Память',
    icon: 'copy',
    groups: [
      {
        title: 'Долговременная память',
        fields: [
          f('memory.enabled', 'Включить память', 'checkbox'),
          f('memory.dir', 'Папка хранения', 'text', { placeholder: 'data/ltm' }),
          f('memory.dim', 'Размерность вектора', 'number', { min: 1, max: 100000, step: 1 }),
          f('memory.default_category', 'Категория по умолчанию', 'text'),
          f('memory.recall_k', 'Заметок при поиске (recall_k)', 'number', { min: 0, max: 100, step: 1 }),
          f('memory.max_memory_bytes', 'Макс. размер заметки, байт', 'number', { min: 0, max: 100000000, step: 1 }),
          f('memory.compact_min_records', 'Минимум записей перед сжатием', 'number', { min: 0, max: 100000, step: 1 }),
          f('memory.compact_ratio', 'Compact ratio', 'number', { min: 0, max: 1, step: 0.01 }),
        ],
      },
      {
        title: 'Embedder',
        fields: [
          f('memory.embedder.mode', 'Режим', 'text', { placeholder: 'remote' }),
          f('memory.embedder.model', 'Модель эмбеддингов', 'text'),
          f('memory.embedder.base_url', 'Base URL', 'text', { placeholder: 'http://localhost:8080/v1/embeddings' }),
          f('memory.embedder.api_key', 'API-ключ', 'password'),
          f('memory.embedder.dim', 'Размерность вектора', 'number', { min: 1, max: 100000, step: 1, hint: 'Должна совпадать с memory.dim.' }),
          f('memory.embedder.timeout_sec', 'Таймаут, сек', 'number', { min: 1, max: 3600, step: 1 }),
        ],
      },
      {
        title: 'HNSW-индекс',
        fields: [
          f('memory.hnsw.M', 'M', 'number', { min: 1, max: 100, step: 1 }),
          f('memory.hnsw.ef_construction', 'ef_construction', 'number', { min: 1, max: 1000, step: 1 }),
          f('memory.hnsw.ef_search', 'ef_search', 'number', { min: 1, max: 1000, step: 1 }),
        ],
      },
      {
        title: 'Гибридный поиск',
        fields: [
          f('memory.hybrid.enabled', 'Включить hybrid', 'checkbox'),
          f('memory.hybrid.keyword_weight', 'Вес ключевых слов', 'number', { min: 0, max: 1, step: 0.01 }),
        ],
      },
    ],
  },
  {
    id: 'tools',
    title: 'Инструменты и MCP',
    icon: 'wrench',
    groups: [
      {
        title: 'Списки инструментов',
        fields: [
          f('tools.default_enabled', 'Включены по умолчанию', 'stringList', { hint: 'Обычно управляется на странице «Инструменты» — там переключатели синхронизируют этот список.' }),
          f('tools.disabled', 'Полностью запрещены', 'stringList', { hint: 'Жёсткий бан: такие инструменты не регистрируются.' }),
        ],
      },
      {
        title: 'MCP-серверы',
        fields: [
          f('mcp.enabled', 'Включить MCP', 'checkbox'),
          f('mcp.servers', 'Серверы', 'mcpServers'),
        ],
      },
    ],
  },
  {
    id: 'network',
    title: 'Сеть',
    icon: 'globe',
    groups: [
      {
        title: 'HTTP-сервер (веб-интерфейс и API)',
        fields: [
          f('http.enabled', 'Включить HTTP-сервер', 'checkbox'),
          f('http.host', 'Host', 'text', { placeholder: '0.0.0.0' }),
          f('http.port', 'Port', 'number', { min: 1, max: 65535, step: 1 }),
          f('http.root', 'Корень статики', 'text', { placeholder: 'web или frontend/dist', hint: 'Папка с файлами интерфейса. Для Vue-интерфейса — frontend/dist.' }),
        ],
      },
      {
        title: 'WebSocket (живой канал чата)',
        fields: [
          f('ws.enabled', 'Включить WebSocket', 'checkbox'),
          f('ws.host', 'Host', 'text', { placeholder: '0.0.0.0' }),
          f('ws.port', 'Port', 'number', { min: 1, max: 65535, step: 1 }),
          f('ws.path', 'Path', 'text', { placeholder: '/ws' }),
        ],
      },
    ],
  },
  {
    id: 'ssh',
    title: 'SSH',
    icon: 'folder',
    groups: [
      {
        title: 'Подключения',
        fields: [
          f('ssh.enabled', 'Включить SSH', 'checkbox'),
          f('ssh.timeout_sec', 'Таймаут, сек', 'number', { min: 1, max: 600, step: 1 }),
          f('ssh.default_key', 'Ключ по умолчанию', 'text'),
          f('ssh.servers', 'Серверы', 'sshServers'),
        ],
      },
    ],
  },
  {
    id: 'misc',
    title: 'Прочее',
    icon: 'info',
    groups: [
      {
        title: 'Логирование',
        fields: [
          f('log.level', 'Уровень', 'select', { options: ['trace', 'debug', 'info', 'warn', 'error', 'critical'], hint: 'trace — всё подряд, critical — только самое важное.' }),
          f('log.file', 'Файл', 'text', { placeholder: 'log.txt' }),
        ],
      },
      {
        title: 'Хранилище',
        fields: [f('storage.chats_dir', 'Папка чатов', 'text', { placeholder: 'data/chats' })],
      },
      {
        title: 'Realtime',
        fields: [
          f('realtime.tick_hz', 'Частота тиков, Гц', 'number', { min: 0, max: 1000, step: 1 }),
          f('realtime.max_frame_ms', 'Макс. длительность кадра, мс', 'number', { min: 0, max: 10000, step: 1 }),
        ],
      },
    ],
  },
];

/** Значение по умолчанию для поля нового элемента (для редакторов списков). */
export const EMPTY_SSH_SERVER = { description: '', host: '', port: 22, user: 'root', key: '', password: '', sudo_password: '' };
export const EMPTY_MCP_SERVER = { id: '', url: '' };

/** Поля карточки SSH-сервера. */
export const SSH_SERVER_FIELDS = [
  { key: 'description', label: 'Описание', type: 'text' },
  { key: 'host', label: 'Host', type: 'text', placeholder: '192.168.1.100' },
  { key: 'port', label: 'Port', type: 'number', min: 1, max: 65535, step: 1 },
  { key: 'user', label: 'User', type: 'text', placeholder: 'root' },
  { key: 'key', label: 'Файл ключа', type: 'text', placeholder: '~/.ssh/id_ed25519' },
  { key: 'password', label: 'Пароль', type: 'password' },
  { key: 'sudo_password', label: 'Пароль sudo', type: 'password' },
];

// store.js — единственный источник истины: DOM-рефы, конфиг, состояние.

export const $  = (s, root = document) => root.querySelector(s);
export const $$ = (s, root = document) => Array.from(root.querySelectorAll(s));

export const app              = $('.app');
export const chatListEl       = $('#chat-list');
export const chatSearchEl     = $('#chat-search');
export const messagesEl       = $('#messages');
export const inputEl          = $('#input');
export const sendBtn          = $('#btn-send');
export const connEl           = $('#conn');
export const chatTitleEl      = $('#chat-title');
export const composerAttachEl = $('#composer-attachments');
export const dropzone         = $('#dropzone');
export const fileInput        = $('#file-input');

export const btnNewChat = $('#btn-new-chat');
export const btnClear   = $('#btn-clear');
export const btnExport  = $('#btn-export');
export const btnToggle  = $('#btn-toggle-sidebar');

export const settingsPageMainEl = $('#settings-page-body-main');
export const settingsPageStatusEl = $('#settings-page-status');

export const toolsPageMainEl = $('#tools-page-main');
export const toolsPageStatusEl = $('#tools-page-status');

export const btnStop            = $('#btn-stop');
export const btnScrollBottom   = $('#btn-scroll-bottom');
export const scrollBottomBadge = $('#scroll-bottom-badge');
export const usageEl           = $('#usage');
export const usageBarEl        = $('#usage-bar');
export const usageTextEl       = $('#usage-text');
export const WD_INPUT   = $('#wd-input');
export const WD_GO      = $('#wd-go');
export const WD_HINT    = $('#wd-hint');

export const WS_PORT = 8091;
export const WS_PATH = '/ws';
export const WS_URL = `${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.hostname}:${WS_PORT}${WS_PATH}`;

export const state = {
    chats: [],
    activeChatId: null,
    activeMessages: [],
    pendingImages: [],

    // Текущий «живой» ход ассистента:
    // { msgEl, bodyEl, partsEl, current, toolEls: Map }
    streaming: null,

    ws: null,
    reconnectDelay: 1000,
    reconnectTimer: null,

    // Флаг видимости функции прикрепления картинок в UI.
    // Источник: llm.vision в config.json (через /api/config).
    // true  → пользователь может прикреплять картинки.
    // false → прикрепление картинок заблокировано (UI скрыта/отключена).
    visionEnabled: true,

    // Drag & drop: идентификатор чата, который перетаскивают.
    // Один источник истины для чата→чата и чата→папку.
    dragChatId: null,

    // Флаг перемещения чата в папку (для UI feedback).
    movingChatToFolder: false,

    // Список инструментов (из broadcast tools_list).
    toolsList: [],

    // Папки (tree)
    folders: [],
    selectedFolderId: null,
};
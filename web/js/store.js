// store.js — источник истины: состояние приложения, конфиг и рефы DOM.
// Ни одного side-effect, кроме мгновенного захвата узлов при загрузке модуля.
// Все остальные слои держат здесь один объект `state` + фабрику `$`.

export const $ = s => document.querySelector(s);

export const app = $('.app');
export const chatList = $('#chat-list');
export const chatSearch = $('#chat-search');
export const messagesEl = $('#messages');
export const inputEl = $('#input');
export const sendBtn = $('#btn-send');
export const connEl = $('#conn');
export const chatTitleEl = $('#chat-title');
export const composerAttachments = $('#composer-attachments');
export const dropzone = $('#dropzone');

export const btnNewChat = $('#btn-new-chat');
export const btnClear = $('#btn-clear');
export const btnExport = $('#btn-export');
export const btnToggle = $('#btn-toggle-sidebar');

export const WS_PORT = 8091;
export const WS_PATH = '/ws';
export const WS_URL = `${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.hostname}:${WS_PORT}${WS_PATH}`;

export const state = {
    chats: [],
    activeChatId: null,
    activeMessages: [],
    streamingMsg: null,
    streamingReasoningEl: null,
    pendingImages: [],
    pendingToolCalls: [],
    ws: null,
    reconnectDelay: 1000,
    reconnectTimer: null,
};

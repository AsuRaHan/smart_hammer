<script setup>
/**
 * MessageList — прокручиваемая область сообщений активного чата.
 *
 * Автоматически держит низ списка, пока пользователь не прокрутил вверх;
 * тогда появляется кнопка «вниз» со счётчиком новых сообщений.
 */
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from 'vue';
import { useChatStore } from '../stores/chats.js';
import { useConfigStore } from '../stores/config.js';
import MessageTurn from './MessageTurn.vue';
import Icon from './Icon.vue';

const emit = defineEmits(['suggest']);

const chatStore = useChatStore();
const configStore = useConfigStore();

const scroller = ref(null);
const inner = ref(null);
const stick = ref(true);
const newBelow = ref(0);
let observer = null;
let lastHeight = 0;

const messages = computed(() => chatStore.activeMessages);
const meta = computed(() => chatStore.activeMeta);
const showWelcome = computed(
  () => !chatStore.historyLoading && !meta.value.loading && !messages.value.length,
);

const suggestions = [
  'Что ты умеешь и какие инструменты доступны?',
  'Составь план рефакторинга текущего проекта',
  'Покажи карту кодовой базы (RepoMap)',
];

function isNearBottom() {
  const el = scroller.value;
  if (!el) return true;
  return el.scrollHeight - el.scrollTop - el.clientHeight < 96;
}

let pinnedScrollTop = -1;  // scrollTop после нашей прокрутки к низу
let pendingFrame = null;

// Прокрутка к низу «по нашей инициативе». Scroll-события браузер доставляет
// отложенно — уже после того, как контент снова вырос; отличаем их от действий
// пользователя по позиции: если scrollTop совпадает с нашей последней установкой,
// значит это не пользователь «уехал вверх», а контент вырос снизу — держим низ.
function pinToBottom() {
  const el = scroller.value;
  if (!el) return;
  el.scrollTop = el.scrollHeight;
  pinnedScrollTop = el.scrollTop;
  if (pendingFrame) cancelAnimationFrame(pendingFrame);
  pendingFrame = requestAnimationFrame(() => {
    pendingFrame = null;
    if (!stick.value) return;
    el.scrollTop = el.scrollHeight;
    pinnedScrollTop = el.scrollTop;
  });
}

function scrollToBottom(smooth = false) {
  const el = scroller.value;
  if (!el) return;
  stick.value = true;
  newBelow.value = 0;
  if (smooth) el.scrollTo({ top: el.scrollHeight, behavior: 'smooth' });
  else pinToBottom();
}

/** Пользователь явно прокрутил (колесо, палец, клавиши) — перестаём держать низ. */
function onUserScrollIntent(e) {
  if (e.type === 'keydown' && !['PageUp', 'PageDown', 'ArrowUp', 'ArrowDown', 'Home', 'End', ' '].includes(e.key)) return;
  if (isNearBottom() && ['ArrowDown', 'PageDown', 'End', ' '].includes(e.key)) return;
  stick.value = false;
}

function onScroll() {
  const el = scroller.value;
  if (!el) return;
  if (stick.value && Math.abs(el.scrollTop - pinnedScrollTop) < 2) {
    // Позиция наша — контент мог вырасти снизу уже после установки; доводим до низа.
    if (el.scrollHeight - el.scrollTop - el.clientHeight > 0) pinToBottom();
    return;
  }
  stick.value = isNearBottom();
  if (stick.value) newBelow.value = 0;
}

function onGrow() {
  const el = inner.value;
  if (!el) return;
  const h = el.scrollHeight;
  const grew = h > lastHeight + 2;
  lastHeight = h;
  if (!grew) return;
  if (stick.value) pinToBottom();
  else newBelow.value += 1;
}

function onDecide({ callId, decision }) {
  chatStore.decideApproval(chatStore.activeChatId, callId, decision);
}

onMounted(() => {
  if (inner.value && typeof ResizeObserver !== 'undefined') {
    lastHeight = inner.value.scrollHeight;
    observer = new ResizeObserver(onGrow);
    observer.observe(inner.value);
  }
  scrollToBottom();
});

onUnmounted(() => {
  observer?.disconnect();
  if (pendingFrame) cancelAnimationFrame(pendingFrame);
});

// При смене чата — всегда к низу и сброс счётчика.
watch(() => chatStore.activeChatId, async () => {
  newBelow.value = 0;
  lastHeight = 0;
  await nextTick();
  scrollToBottom();
});
</script>

<template>
  <div class="messages-wrap">
    <section
      ref="scroller"
      class="messages"
      tabindex="-1"
      @scroll.passive="onScroll"
      @wheel.passive="onUserScrollIntent"
      @touchmove.passive="onUserScrollIntent"
      @keydown="onUserScrollIntent"
    >
      <div ref="inner" class="messages__inner">
        <div v-if="meta.hasMore" class="messages__older">
          <button
            class="btn btn--ghost btn--xs"
            type="button"
            :disabled="meta.loadingOlder"
            @click="chatStore.loadOlder()"
          >
            <Icon name="arrowUp" :size="14" />
            {{ meta.loadingOlder ? 'Загрузка…' : 'Более ранние сообщения' }}
          </button>
        </div>

        <div v-if="chatStore.historyLoading && !messages.length" class="messages__state">
          <span class="spinner"></span> Загрузка истории…
        </div>

        <div v-else-if="showWelcome" class="welcome">
          <div class="welcome__logo">S</div>
          <h1 class="welcome__title">Привет, я {{ configStore.appName }}</h1>
          <p class="welcome__text">
            Локальный агент для работы с кодом: читает и правит файлы, запускает команды,
            помнит контекст. Укажите рабочую директорию слева и опишите задачу.
          </p>
          <div class="welcome__chips">
            <button v-for="s in suggestions" :key="s" class="chip" type="button" @click="emit('suggest', s)">
              {{ s }}
            </button>
          </div>
        </div>

        <MessageTurn
          v-for="turn in messages"
          :key="turn.id"
          :turn="turn"
          @decide="onDecide"
        />
      </div>
    </section>

    <button
      v-if="!stick"
      class="scroll-bottom"
      type="button"
      title="Прокрутить вниз"
      @click="scrollToBottom(true)"
    >
      <Icon name="arrowDown" :size="18" />
      <span v-if="newBelow" class="scroll-bottom__badge">{{ newBelow }}</span>
    </button>
  </div>
</template>

<script setup>
/**
 * ConnectionPill — индикатор соединения с бэкендом (WebSocket).
 */
import { computed } from 'vue';
import Icon from './Icon.vue';

const props = defineProps({
  status: { type: String, default: 'disconnected' },
});
const emit = defineEmits(['retry']);

const label = computed(() => {
  switch (props.status) {
    case 'open': return 'Онлайн';
    case 'connecting': return 'Подключение…';
    default: return 'Нет связи';
  }
});
const offline = computed(() => props.status !== 'open' && props.status !== 'connecting');
</script>

<template>
  <button
    class="conn"
    :class="`conn--${status}`"
    type="button"
    :title="offline ? 'Нажмите, чтобы переподключиться' : 'Соединение с сервером'"
    @click="offline ? emit('retry') : null"
  >
    <span class="conn__dot"></span>
    <span class="conn__text">{{ label }}</span>
    <Icon v-if="offline" name="refresh" :size="13" />
  </button>
</template>

<script setup>
/**
 * ReasoningBlock — свёрнутый блок «Размышления» (reasoning модели).
 * Пока идёт стрим — раскрыт, по завершении хода сворачивается (как в web/).
 */
import { computed, ref, watch } from 'vue';
import Icon from './Icon.vue';

const props = defineProps({
  text: { type: String, default: '' },
  live: { type: Boolean, default: false },
});

const open = ref(props.live);
watch(() => props.live, (v) => { open.value = v; });

const lines = computed(() => (props.text || '').split('\n').filter((l) => l.trim()).length);
const preview = computed(() => (props.text || '').replace(/\s+/g, ' ').trim().slice(0, 90));
</script>

<template>
  <details class="reasoning" :open="open">
    <summary class="reasoning__summary" @click.prevent="open = !open">
      <Icon name="spark" :size="14" />
      <span class="reasoning__title">Размышления</span>
      <span class="reasoning__meta">{{ lines ? lines + ' стр.' : '' }}<template v-if="live"> · думает…</template></span>
      <Icon name="chevron" :size="14" class="reasoning__chevron" :class="{ 'reasoning__chevron--open': open }" />
    </summary>
    <div v-if="open" class="reasoning__body">{{ text }}</div>
    <div v-else class="reasoning__preview">{{ preview }}</div>
  </details>
</template>

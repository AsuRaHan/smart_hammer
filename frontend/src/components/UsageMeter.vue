<script setup>
/**
 * UsageMeter — заполнение окна модели (WS type="usage": used / n_ctx).
 */
import { computed } from 'vue';
import { formatTokens } from '../utils/format.js';

const props = defineProps({
  usage: { type: Object, required: true },
});

const pct = computed(() => Math.max(0, Math.min(100, Number(props.usage.pct) || 0)));
const level = computed(() => (pct.value >= 90 ? 'danger' : pct.value >= 70 ? 'warn' : 'ok'));
const title = computed(() => {
  const u = props.usage;
  if (!u.ok && !u.used) return 'Заполнение окна модели: нет данных';
  return `Контекст: ${formatTokens(u.used)} из ${formatTokens(u.n_ctx)} токенов (${pct.value}%)`;
});
</script>

<template>
  <div class="usage" :class="`usage--${level}`" :title="title">
    <div class="usage__bar" role="progressbar" :aria-valuenow="pct" aria-valuemin="0" aria-valuemax="100">
      <div class="usage__fill" :style="{ width: pct + '%' }"></div>
    </div>
    <span class="usage__text">{{ pct }}%</span>
  </div>
</template>

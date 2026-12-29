/**
 * Компонент: UsageMeter.
 *
 * Визуальная метрика заполнения окна модели (context usage).
 * Цвет бара: зелёный <50%, жёлтый 50-90%, красный >90%.
 * Показывает n_ctx, used, pct.
 */
<script>
import { computed } from 'vue';
import { useUsageStore } from '../stores/usage.js';

export default {
  name: 'UsageMeter',
  setup() {
    const usageStore = useUsageStore();

    const pct = computed(() => {
      const v = usageStore.usage?.pct;
      return typeof v === 'number' ? v : 0;
    });

    const color = computed(() => {
      const p = pct.value;
      if (p > 90) return 'usage-meter__bar--red';
      if (p >= 50) return 'usage-meter__bar--yellow';
      return 'usage-meter__bar--green';
    });

    const n_ctx = computed(() => usageStore.usage?.n_ctx ?? 0);
    const used = computed(() => usageStore.usage?.used ?? 0);

    return { pct, color, n_ctx, used };
  },
};
</script>

<template>
  <div class="usage-meter">
    <div class="usage-meter__head">
      <span class="usage-meter__label">Контекст</span>
      <span class="usage-meter__value">
        {{ n_ctx }} / {{ Math.round((used / n_ctx) * 100) || 0 }}%
      </span>
    </div>
    <div class="usage-meter__bar">
      <div class="usage-meter__fill" :class="color" :style="{ width: pct + '%' }"></div>
    </div>
    <div class="usage-meter__sub">
      {{ Math.round(pct) }}% ({{ used }}/{{ n_ctx }})
    </div>
  </div>
</template>

<style scoped>
.usage-meter {
  width: 100%;
  font-family: var(--font, system-ui, sans-serif);
}
.usage-meter__head {
  display: flex;
  justify-content: space-between;
  font-size: 12px;
  color: var(--text-muted, #888);
  margin-bottom: 4px;
}
.usage-meter__value {
  font-weight: 600;
  color: var(--text, #222);
}
.usage-meter__bar {
  height: 8px;
  border-radius: 4px;
  background: #eee;
  overflow: hidden;
}
.usage-meter__fill {
  height: 100%;
  border-radius: 4px;
  transition: width 0.2s ease;
}
.usage-meter__bar--green { background: #22c55e; }
.usage-meter__bar--yellow { background: #facc15; }
.usage-meter__bar--red { background: #ef4444; }
.usage-meter__sub {
  font-size: 11px;
  color: var(--text-muted, #888);
  margin-top: 2px;
}
</style>
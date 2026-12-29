<script setup>
/**
 * Icon — инлайновые SVG-иконки (stroke, 24×24), без внешних зависимостей.
 * Использование: <Icon name="send" :size="18" />
 */
defineProps({
  name: { type: String, required: true },
  size: { type: [Number, String], default: 18 },
});

const PATHS = {
  menu: ['M3 6h18M3 12h18M3 18h18'],
  plus: ['M12 5v14M5 12h14'],
  send: ['M22 2 11 13', 'M22 2 15 22l-4-9-9-4 20-7z'],
  stop: ['M6 6h12v12H6z'],
  trash: ['M3 6h18', 'M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2', 'M19 6 18 20a2 2 0 0 1-2 2H8a2 2 0 0 1-2-2L5 6'],
  search: ['M11 11m-7 0a7 7 0 1 0 14 0a7 7 0 1 0-14 0', 'm20 20-3.5-3.5'],
  sun: ['M12 4a4 4 0 1 0 0 8a4 4 0 1 0 0-8z', 'M12 2v2M12 20v2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M2 12h2M20 12h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4'],
  moon: ['M21 12.8A9 9 0 1 1 11.2 3a7 7 0 0 0 9.8 9.8z'],
  folder: ['M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z'],
  paperclip: ['m21.4 11.05-9.19 9.19a6 6 0 0 1-8.49-8.49l9.19-9.19a4 4 0 0 1 5.66 5.66l-9.2 9.19a2 2 0 0 1-2.83-2.83l8.49-8.48'],
  x: ['M18 6 6 18M6 6l12 12'],
  arrowDown: ['M12 5v14', 'm5 12 7 7 7-7'],
  arrowUp: ['M12 19V5', 'm5 12 7-7 7 7'],
  check: ['m5 12 5 5L20 7'],
  alert: ['M12 9v4', 'M12 17h.01', 'M10.3 3.9 1.8 18a2 2 0 0 0 1.7 3h17a2 2 0 0 0 1.7-3L13.7 3.9a2 2 0 0 0-3.4 0z'],
  chevron: ['m9 18 6-6-6-6'],
  wrench: ['M14.7 6.3a4 4 0 0 1 5.6 5.6L13 18l-5-5 5.6-5.6 1.1 1.1z', 'M6 12H3M12 6l1.5 1.5'],
  shield: ['M12 22s8-4 8-10V5l-8-3-8 3v7c0 6 8 10 8 10z'],
  copy: ['M9 9h11v11H9z', 'M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1'],
  refresh: ['M21 12a9 9 0 1 1-2.64-6.36', 'M21 3v6h-6'],
  image: ['M3 5a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z', 'M8.5 11a1.5 1.5 0 1 0 0-3a1.5 1.5 0 0 0 0 3z', 'm21 15-5-5L5 21'],
  user: ['M12 8a4 4 0 1 0 0-8a4 4 0 0 0 0 8z', 'M4 21a8 8 0 0 1 16 0'],
  spark: ['M12 3v3M12 18v3M3 12h3M18 12h3M5.6 5.6l2.1 2.1M16.3 16.3l2.1 2.1M5.6 18.4l2.1-2.1M16.3 7.7l2.1-2.1'],
  info: ['M12 22a10 10 0 1 0 0-20a10 10 0 0 0 0 20z', 'M12 16v-4', 'M12 8h.01'],
};
</script>

<template>
  <svg
    class="icon"
    :width="size" :height="size" viewBox="0 0 24 24" fill="none" stroke="currentColor"
    stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"
  >
    <path v-for="(d, i) in PATHS[name] || []" :key="i" :d="d" />
  </svg>
</template>

import { defineConfig } from 'vite';
import vue from '@vitejs/plugin-vue';

// Vite-конфиг для фронтенда SHam.
// Бэкенд: HTTP на 8090, WebSocket на 8091 (port/path из config.json).
export default defineConfig({
  plugins: [vue()],
  server: {
    port: 5173,
    // Проксируем API и WS к бэкенду во время разработки.
    proxy: {
      '/api': {
        target: 'http://localhost:8090',
        changeOrigin: true,
      },
      '/ws': {
        target: 'ws://localhost:8091',
        changeOrigin: true,
        ws: true,
      },
    },
  },
});

import { resolve } from 'node:path';
import { defineConfig } from 'vite';
import { svelte } from '@sveltejs/vite-plugin-svelte';

// waveOD's interface, `$studio` in the imports: WAVEOD_DIR, else ../waveod. tsconfig.json has the folder beside only.
const ui = resolve(import.meta.dirname, process.env.WAVEOD_DIR || '../waveod', 'studio/ui');

export default defineConfig(({ mode }) => ({
  plugins: [svelte()],
  base: './',
  resolve: {
    alias: { $studio: resolve(ui, 'src') },
    dedupe: ['svelte'],                       // this folder's, for the interface's files too: the page must have only one
  },
  build: {
    outDir: mode === 'desktop' ? process.env.WEB_OUT_DIR || 'build/desktop' : 'build/web',
    emptyOutDir: true,
    target: 'es2022',
  },
  server: { port: 5173, strictPort: true, fs: { allow: ['.', ui] } },
}));

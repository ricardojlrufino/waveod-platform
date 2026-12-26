import { resolve } from 'node:path';
import { defineConfig, type Plugin } from 'vite';
import { svelte } from '@sveltejs/vite-plugin-svelte';

// waveOD's interface, `$studio` in the imports: WAVEOD_DIR, else ../waveod. tsconfig.json has the folder beside only.
const ui = resolve(import.meta.dirname, process.env.WAVEOD_DIR || '../waveod', 'studio/ui');

/** the published page is one plain script: a browser does not load modules from a file, and the ZIP opens with a double click */
const plainScript: Plugin = {
  name: 'plain-script',
  transformIndexHtml: { order: 'post', handler: (html) => html.replace(/<script type="module" crossorigin/g, '<script defer')
    .replace(/<link rel="stylesheet" crossorigin/g, '<link rel="stylesheet"') },
};

/** the page is the window of the program */
const programTitle: Plugin = {
  name: 'program-title',
  transformIndexHtml: (html) => html.replace(/<title>.*?<\/title>/, '<title>WaveBOX</title>'),
};

export default defineConfig(({ mode, command }) => ({
  plugins: [svelte(), mode === 'desktop' && programTitle, command === 'build' && mode !== 'desktop' && plainScript],
  base: './',
  // files the program's page takes as they are (the pictures of the pedals): the program's build names their folder
  publicDir: mode === 'desktop' && !!process.env.WEB_ASSETS_DIR && resolve(process.env.WEB_ASSETS_DIR),
  resolve: {
    alias: { $studio: resolve(ui, 'src') },
    dedupe: ['svelte'],                       // this folder's, for the interface's files too: the page must have only one
  },
  build: {
    outDir: mode === 'desktop' ? process.env.WEB_OUT_DIR || 'build/desktop' : 'build/web',
    emptyOutDir: true,
    target: 'es2022',
    ...(mode !== 'desktop' && {
      cssCodeSplit: false,                    // a style sheet beside the script, not inside it
      modulePreload: false,
      chunkSizeWarningLimit: 2500,
      license: { fileName: 'licenses/packages.md' },
      rolldownOptions: { output: { format: 'iife' as const, codeSplitting: false }, checks: { emptyImportMeta: false } },
    }),
  },
  server: { port: 5173, strictPort: true, fs: { allow: ['.', ui] } },
}));

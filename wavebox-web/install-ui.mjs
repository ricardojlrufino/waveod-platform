// npm ci in waveOD's interface (WAVEOD_DIR, else ../waveod), after this folder's own: its files are compiled where they are, and its
// tsconfig.json and svelte.config.js look for their packages there.
import { spawnSync } from 'node:child_process';
import { resolve } from 'node:path';

const ui = resolve(import.meta.dirname, process.env.WAVEOD_DIR || '../waveod', 'studio/ui');
process.exit(spawnSync('npm ci --no-audit --no-fund', { cwd: ui, stdio: 'inherit', shell: true }).status ?? 1);

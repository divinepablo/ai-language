#!/usr/bin/env node
// `npm run dev`: Starlight's development server, and the pages made anew when a document
// changes. A change to content-map.yaml that moves pages needs a restart.

import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const www = path.resolve(import.meta.dirname, '..');
const root = path.dirname(www);
const sync = () => spawnSync(process.execPath, [path.join(www, 'scripts/sync-content.mjs')], { stdio: 'inherit' }).status;

if (sync()) process.exit(1);
let timer;
const changed = (_, name) => {
  if (!/\.(md|mdx|yaml|def|anv)$/.test(name ?? '')) return;
  clearTimeout(timer);
  timer = setTimeout(sync, 150);
};
for (const directory of ['.', 'docs', 'self-host', 'stdlib/std', 'tests/bootstrap', 'www', 'www/content',
  'compiler/include/anvil/diagnostics'])
  fs.watch(path.join(root, directory), changed);

const astro = path.join(www, 'node_modules/astro/bin/astro.mjs');
spawn(process.execPath, [astro, 'dev', ...process.argv.slice(2)], { cwd: www, stdio: 'inherit' })
  .on('exit', (code) => process.exit(code ?? 0));

#!/usr/bin/env node
// `npm run build`: the pages, then the site. Arguments go to sync-content.mjs.

import { spawnSync } from 'node:child_process';
import path from 'node:path';

const www = path.resolve(import.meta.dirname, '..');
const run = (...args) => {
  const { status } = spawnSync(process.execPath, args, { cwd: www, stdio: 'inherit' });
  if (status) process.exit(status);
};
run('scripts/sync-content.mjs', ...process.argv.slice(2));
// --force: what Astro remembers of a page includes the name of a stylesheet that may have changed.
run('node_modules/astro/bin/astro.mjs', 'build', '--force');

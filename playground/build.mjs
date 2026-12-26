#!/usr/bin/env node
// Makes what compiler.js needs, with a compiler that runs here:
//   anvilc1.wasm   the compiler written in Anvil
//   library.json   the standard library, path -> source
//
// Usage: node build.mjs <anvilc1> <directory>

import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(import.meta.dirname, '..');

/// What makes a module fit for runtime.js: a megabyte of stack below everything else, so
/// that overflowing it is an error.
export const wasmFlags = ['--target=wasm32-unknown-unknown', '-Xlink', '-z', '-Xlink',
  'stack-size=1048576', '-Xlink', '--stack-first', '-Xlink', '--strip-all'];

/// Compiler options for the sources of anvilc1, and the environment they need.
export const selfHost = path.join(root, 'self-host/main.anv');
export const selfHostEnv = { ...process.env, ANVIL_PATH: path.join(root, 'self-host/platform/browser') };

export function standardLibrary() {
  const library = {}, directory = path.join(root, 'stdlib');
  for (const name of fs.readdirSync(directory, { recursive: true }).sort())
    if (name.endsWith('.anv'))
      library[name.replaceAll('\\', '/')] = fs.readFileSync(path.join(directory, name), 'utf8');
  return library;
}

export function build(anvilc1, directory) {
  fs.mkdirSync(directory, { recursive: true });
  execFileSync(anvilc1, [selfHost, '-O2', ...wasmFlags, '-o', path.join(directory, 'anvilc1.wasm')],
    { env: selfHostEnv, stdio: ['ignore', 'inherit', 'inherit'] });
  fs.writeFileSync(path.join(directory, 'library.json'), JSON.stringify(standardLibrary()));
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const [anvilc1, directory] = process.argv.slice(2);
  if (!directory) {
    console.error('usage: node build.mjs <anvilc1> <directory>');
    process.exit(2);
  }
  build(path.resolve(anvilc1), directory);
}

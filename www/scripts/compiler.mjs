// Runs the Anvil compiler for the site: examples to WebAssembly, and its error messages.

import { execFile, execFileSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { promisify } from 'node:util';
import { build, wasmFlags } from '../../playground/build.mjs';
import { run } from '../../playground/runtime.js';

const exec = promisify(execFile);
const cache = path.resolve(import.meta.dirname, '../.cache/run');

const flags = ['-O1', '--checks', ...wasmFlags];

const files = ['fopen', 'fread', 'fwrite', 'remove', 'getchar'];

/// { anvil, anvilc, anvilc1, id }, or null when there is no compiler. `id` changes with the compiler.
export function findCompiler(root) {
  const suffix = process.platform === 'win32' ? '.exe' : '';
  const directory = path.resolve(process.env.ANVIL_BIN ?? path.join(root, 'build/compiler'));
  const [anvil, anvilc, anvilc1] = ['anvil', 'anvilc', 'anvilc1'].map((name) => path.join(directory, name + suffix));
  if (![anvil, anvilc, anvilc1].every((file) => fs.existsSync(file))) return null;
  const { size, mtimeMs } = fs.statSync(anvilc);
  return { anvil, anvilc, anvilc1, id: `${size} ${mtimeMs} ${flags}` };
}

/// Compiles programs from markdown.mjs, runs each once, and checks what it prints. Returns
/// those that work in a browser, with the `id` of the module in the cache.
export async function compilePrograms(programs, compiler, document, problems) {
  fs.mkdirSync(cache, { recursive: true });
  const results = await Promise.all(programs.map((program) => limited(async () => {
    const id = crypto.createHash('sha256')
      .update(JSON.stringify([compiler.id, program.files, program.root, program.output ?? null]))
      .digest('hex').slice(0, 16);
    const module = path.join(cache, `${id}.wasm`), unfit = path.join(cache, `${id}.skip`);
    if (fs.existsSync(unfit)) return null;
    if (!fs.existsSync(module)) {
      const work = fs.mkdtempSync(path.join(os.tmpdir(), 'anvil-www-'));
      try {
        for (const [name, text] of Object.entries(program.files)) {
          const file = path.resolve(work, name);
          if (!file.startsWith(work + path.sep)) throw new Error(`'${name}' is outside of the example`);
          fs.mkdirSync(path.dirname(file), { recursive: true });
          fs.writeFileSync(file, text);
        }
        await exec(compiler.anvilc, [program.root, '-o', 'program.wasm', ...flags], { cwd: work });
        const wasm = fs.readFileSync(path.join(work, 'program.wasm'));
        const imports = WebAssembly.Module.imports(await WebAssembly.compile(wasm)).map((i) => i.name);
        let printed = '';
        const decoder = new TextDecoder();
        const { problem } = await run(wasm, (bytes) => { printed += decoder.decode(bytes, { stream: true }); });
        // The browser has neither files nor every function of the C library.
        if (imports.some((name) => files.includes(name)) || /not available in the playground/.test(problem)) {
          fs.writeFileSync(unfit, '');
          return null;
        }
        if (problem) throw new Error(`it stops with: ${problem}`);
        if (program.output !== undefined && printed !== program.output)
          throw new Error(`it prints:\n${printed}`);
        fs.writeFileSync(module, wasm);
      } catch (error) {
        problems.push(`${document}: the example ${program.root} does not work: ${error.stderr || error.message}`);
        return null;
      } finally {
        fs.rmSync(work, { recursive: true, force: true });
      }
    }
    return { ...program, id };
  })));
  return results.filter(Boolean);
}

/// Makes the compiler that the playground page downloads, and gives its files.
export function browserCompiler(compiler) {
  const directory = path.resolve(import.meta.dirname, '../.cache/compiler');
  build(compiler.anvilc1, directory);
  return ['anvilc1.wasm', 'library.json'].map((name) => path.join(directory, name));
}

let running = 0;
const waiting = [];
async function limited(job) {
  if (running >= os.availableParallelism()) await new Promise((resolve) => waiting.push(resolve));
  running++;
  try {
    return await job();
  } finally {
    running--;
    waiting.shift()?.();
  }
}

/// What the compiler says about a program, without the count and the hint at the end.
export function diagnose(compiler, program) {
  const work = fs.mkdtempSync(path.join(os.tmpdir(), 'anvil-www-'));
  try {
    fs.writeFileSync(path.join(work, 'example.anv'), program);
    execFileSync(compiler.anvilc, ['--check', 'example.anv'], { cwd: work, stdio: 'pipe', encoding: 'utf8' });
    return '';
  } catch (error) {
    return `${error.stdout}${error.stderr}`.replace(/\n\n\d+ errors? generated\.[\s\S]*$/, '').trimEnd();
  } finally {
    fs.rmSync(work, { recursive: true, force: true });
  }
}

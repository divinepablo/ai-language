// Compiles away from the page, which stays usable and can stop it. Gets a program, and
// answers with what compile() returns, or { failed } when there is no compiler.
import { compile } from './compiler.js';

const get = async (file) => {
  const response = await fetch(new URL(file, import.meta.url));
  if (!response.ok) throw new Error(`${file}: ${response.status}`);
  return response;
};
const compiler = get('anvilc1.wasm').then((response) => response.arrayBuffer())
  .then((bytes) => WebAssembly.compile(bytes));
const library = get('library.json').then((response) => response.json());

self.onmessage = async ({ data }) => {
  try {
    self.postMessage(await compile(data, await compiler, await library));
  } catch (error) {
    self.postMessage({ failed: error.message });
  }
};

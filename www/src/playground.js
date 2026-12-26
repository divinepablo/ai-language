// <anvil-playground>: the playground's editor with a compiler that runs in the browser. The
// files in run/ come from scripts/sync-content.mjs.

import { play } from '../../playground/play.js';
import '../../playground/play.css';

const files = new URL(`${import.meta.env.BASE_URL.replace(/\/$/, '')}/run/`, location.href);
const file = (name) => new URL(name, files);

let worker = null;
const start = () => (worker ??= new Worker(file('compile-worker.js'), { type: 'module' }));

function compile(source, signal) {
  return new Promise((resolve, reject) => {
    const compiler = start();
    const fail = () => {
      compiler.terminate();
      worker = null;
      reject(new Error('no compiler'));
    };
    signal.addEventListener('abort', () => { if (compiler.onmessage) fail(); });
    compiler.onerror = fail;
    compiler.onmessage = ({ data }) => {
      compiler.onmessage = null;
      if (data.failed === undefined) resolve(data);
      else fail();
    };
    compiler.postMessage(source);
  });
}

class AnvilPlayground extends HTMLElement {
  async connectedCallback() {
    const response = await fetch(file('examples.json'));
    start(); // so that the compiler is there by the time someone wants it
    play(this, {
      compile, examples: await response.json(), worker: file('worker.js'),
      explain: (code) => `${import.meta.env.BASE_URL.replace(/\/$/, '')}/errors/${code}/`,
    });
  }
}

customElements.define('anvil-playground', AnvilPlayground);

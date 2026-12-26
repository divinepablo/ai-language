// The page of server.py: play.js with the compiler on the server.
import { play } from './play.js';

play(document.querySelector('main'), {
  examples: await (await fetch('examples.json')).json(),
  worker: 'worker.js',
  async compile(source, signal) {
    const response = await fetch('compile', { method: 'POST', body: source, signal });
    return response.ok ? { wasm: await response.arrayBuffer() } : { errors: await response.text() };
  },
});

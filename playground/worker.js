// Runs one program away from the page, so that the page can stop it.
import { run } from './runtime.js';

self.onmessage = async ({ data }) => {
  const decoder = new TextDecoder();
  const print = (bytes) => self.postMessage({ text: decoder.decode(bytes, { stream: true }) });
  self.postMessage({ done: await run(data, print) });
};

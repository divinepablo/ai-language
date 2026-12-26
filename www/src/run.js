// <anvil-run src="….wasm">: a Run button for the example above it. The program was compiled
// when the site was built; playground/runtime.js runs it in a worker, as the playground does.

const Seconds = 10;

class AnvilRun extends HTMLElement {
  connectedCallback() {
    if (this.button) return;
    this.button = document.createElement('button');
    this.button.type = 'button';
    this.button.addEventListener('click', () => (this.stop ? this.stop('Stopped.') : this.start()));
    this.output = document.createElement('pre');
    this.output.hidden = true;
    this.output.tabIndex = 0;
    this.output.setAttribute('role', 'region');
    this.output.setAttribute('aria-label', 'Output of the program');
    this.output.setAttribute('aria-live', 'polite');
    const bar = document.createElement('div');
    bar.append(this.button);
    if (this.hasAttribute('play')) {
      const link = document.createElement('a');
      link.href = this.getAttribute('play');
      link.textContent = 'Edit in the playground';
      bar.append(link);
    }
    this.append(bar, this.output);
    this.label('Run');
  }

  disconnectedCallback() {
    this.stop?.();
  }

  label(text) {
    this.button.textContent = text;
    this.toggleAttribute('running', text === 'Stop');
  }

  print(text, kind) {
    const part = document.createElement('span');
    if (kind) part.className = kind;
    part.textContent = text;
    this.output.append(part);
  }

  async start() {
    this.output.hidden = false;
    this.output.replaceChildren();
    let worker, timer;
    const stop = this.stop = (note, kind = 'note') => {
      if (this.stop !== stop) return;
      clearTimeout(timer);
      worker?.terminate();
      this.stop = null;
      this.label('Run again');
      if (note) this.print(note, kind);
    };
    this.label('Stop');
    try {
      const response = await fetch(this.getAttribute('src'));
      if (!response.ok) throw new Error();
      const wasm = await response.arrayBuffer();
      if (this.stop !== stop) return;
      worker = new Worker(new URL('worker.js', response.url), { type: 'module' });
      worker.onmessage = ({ data }) => {
        if (data.text) return this.print(data.text);
        if (data.done.problem) stop(data.done.problem, 'bad');
        else stop(data.done.code ? `Exit code ${data.done.code}` : '');
      };
      worker.onerror = () => stop('The program could not be started.', 'bad');
      timer = setTimeout(() => stop(`Stopped after ${Seconds} seconds.`), Seconds * 1000);
      worker.postMessage(wasm);
    } catch {
      stop('The program could not be loaded.', 'bad');
    }
  }
}

customElements.define('anvil-run', AnvilRun);

if (document.querySelector('anvil-playground')) import('./playground.js');

// Error codes are written in capitals, but nobody should have to know.
const code = location.pathname.match(/^(.*\/errors\/)(e\d{4})\/?$/);
if (code) location.replace(`${code[1]}${code[2].toUpperCase()}/`);

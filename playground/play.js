// The playground: an editor, a Run button and the output. server.py's page and the website
// both use it, each with its own way to compile. play.css has the looks.

const RunSeconds = 10;
const Draft = 'anvil-program'; // what was typed, for coming back to the page

const Markup = `
<div class="bar">
  <button type="button" class="run" title="Ctrl+Enter">Run</button>
  <select class="examples" aria-label="Examples"><option value="">Examples</option></select>
  <button type="button" class="share">Copy link</button>
</div>
<div class="editor">
  <pre class="lines" aria-hidden="true"></pre>
  <div class="text">
    <pre class="code" aria-hidden="true"></pre>
    <textarea aria-label="Program" title="Shift+Tab leaves the editor" spellcheck="false"
              autocapitalize="off" autocomplete="off" wrap="off"></textarea>
  </div>
</div>
<pre class="output" role="region" tabindex="0" aria-live="polite" aria-label="Output"></pre>`;

// Colours only. What a program means is the compiler's business.
const Tokens = /(#.*)|("(?:\\.|[^"\\\n])*"?|'(?:\\.|[^'\\\n])*'?)|\b(module|use|pub(?=[ \t]+\w)|fn|struct|choice|extern|if|else|while|for|in|match|return|break|continue|cast|sizeof|true|false|bool|str|[iu](?:8|16|32|64|size)|f32|f64)\b/g;
const escape = (text) => text.replace(/[&<>]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;' })[c]);

// A link carries the whole program, so nothing is stored anywhere.
const pack = (text) => btoa(String.fromCharCode(...new TextEncoder().encode(text)))
  .replaceAll('+', '-').replaceAll('/', '_').replace(/=+$/, '');
const unpack = (text) => new TextDecoder('utf-8', { fatal: true }).decode(
  Uint8Array.from(atob(text.replaceAll('-', '+').replaceAll('_', '/')), (c) => c.charCodeAt(0)));

/// Fills `root`. `compile(source, signal)` gives { wasm } or { errors }; `examples` are
/// { title, code }, the first of which is there at the start; `worker` is the address of
/// worker.js; `explain(code)` is the address of what there is to read about an error.
export function play(root, { compile, examples, worker: workerFile, explain }) {
  root.classList.add('play');
  root.innerHTML = Markup;
  const $ = (selector) => root.querySelector(selector);
  const source = $('textarea'), output = $('.output'), runButton = $('.run');

  function paint(badLines = new Set()) {
    let html = '', at = 0;
    for (const match of source.value.matchAll(Tokens)) {
      const tag = match[1] ? 'i' : match[2] ? 'u' : 'b';
      html += escape(source.value.slice(at, match.index)) + `<${tag}>${escape(match[0])}</${tag}>`;
      at = match.index + match[0].length;
    }
    $('.code').innerHTML = html + escape(source.value.slice(at)) + '\n';
    $('.lines').innerHTML = source.value.split('\n').map((_, i) =>
      badLines.has(i + 1) ? `<span class="bad">${i + 1}</span>` : i + 1).join('\n');
  }

  function setSource(text) {
    source.value = text;
    paint();
  }

  function insert(text) {
    // Unlike assigning to value, this keeps undo working.
    if (!document.execCommand('insertText', false, text)) source.setRangeText(text);
  }

  function goTo(line, column) {
    const before = source.value.split('\n').slice(0, line - 1).join('\n').length + (line > 1);
    source.focus();
    source.setSelectionRange(before + column - 1, before + column - 1);
  }

  source.addEventListener('input', () => {
    paint();
    sessionStorage.setItem(Draft, source.value);
  });
  source.addEventListener('keydown', (event) => {
    if (event.key === 'Enter' && !event.ctrlKey && !event.metaKey && !event.isComposing) {
      const start = source.value.lastIndexOf('\n', source.selectionStart - 1) + 1;
      const line = source.value.slice(start, source.selectionStart);
      event.preventDefault();
      insert('\n' + line.match(/^ */)[0] + (/\{\s*$/.test(line) ? '    ' : ''));
    } else if (event.key === '}') {
      const start = source.value.lastIndexOf('\n', source.selectionStart - 1) + 1;
      if (/^ {4,}$/.test(source.value.slice(start, source.selectionStart)))
        source.selectionStart -= 4;
    } else if (event.key === 'Tab' && !event.shiftKey && source.selectionStart === source.selectionEnd) {
      event.preventDefault(); // Shift+Tab still leaves the editor
      insert('    ');
    }
  });

  // --- Running ----------------------------------------------------------------------------

  let stop = null; // ends what is running

  function print(text, kind = '') {
    const part = document.createElement('span');
    part.className = kind;
    part.textContent = text;
    output.append(part);
  }

  function printLink(text, href) {
    const link = document.createElement('a');
    link.href = href;
    link.textContent = text;
    output.append(link);
    return link;
  }

  /// Compiler messages, with their positions as links into the program.
  function printErrors(text) {
    const bad = new Set();
    let at = 0;
    if (explain) text = text.replace(/^For more about an error, run 'anvilc explain.*\n/m, '');
    for (const match of text.matchAll(/program\.anv:(\d+):(\d+)|(?<=^error\[)E\d{4}(?=\])/gm)) {
      if (!match[1] && !explain) continue;
      print(text.slice(at, match.index));
      if (match[1]) {
        printLink(`line ${match[1]}, column ${match[2]}`, '#').onclick = (event) => {
          event.preventDefault();
          goTo(+match[1], +match[2]);
        };
      } else {
        printLink(match[0], explain(match[0])).target = '_blank';
      }
      at = match.index + match[0].length;
    }
    print(text.slice(at));
    for (const [, line] of text.matchAll(/^error.*\n +--> program\.anv:(\d+)/gm)) bad.add(+line);
    paint(bad);
  }

  async function compileAndRun() {
    const request = new AbortController();
    let worker = null, timer = 0;
    const finish = (note, kind = 'note') => {
      if (stop !== cancel) return;
      clearTimeout(timer);
      worker?.terminate();
      request.abort();
      stop = null;
      runButton.textContent = 'Run';
      if (note) print(note, kind);
    };
    const cancel = () => finish('\nStopped.');
    stop = cancel;
    runButton.textContent = 'Stop';
    output.replaceChildren();
    paint();
    try {
      const { wasm, errors } = await compile(source.value, request.signal);
      if (stop !== cancel) return;
      if (errors) {
        printErrors(errors);
        return finish('');
      }
      worker = new Worker(workerFile, { type: 'module' });
      worker.onmessage = ({ data }) => {
        if (stop !== cancel) return;
        if (data.text) return printErrors(data.text);
        if (data.done.problem) finish(`\n${data.done.problem}`, 'bad');
        else finish(`\nExit code ${data.done.code}`);
      };
      worker.onerror = () => finish('\nThe program could not be started.', 'bad');
      timer = setTimeout(() => finish(`\nStopped after ${RunSeconds} seconds.`), RunSeconds * 1000);
      worker.postMessage(wasm);
    } catch {
      finish('The compiler cannot be reached.', 'bad');
    }
  }

  runButton.onclick = () => (stop ? stop() : compileAndRun());
  root.addEventListener('keydown', (event) => {
    if (event.key === 'Enter' && (event.ctrlKey || event.metaKey)) {
      event.preventDefault();
      stop?.();
      compileAndRun();
    }
  });

  // --- Examples and links -----------------------------------------------------------------

  $('.share').onclick = async () => {
    history.replaceState(null, '', '#code=' + pack(source.value));
    let label = 'Copied';
    try {
      await navigator.clipboard.writeText(location.href);
    } catch {
      label = 'Link is in the address bar';
    }
    $('.share').textContent = label;
    setTimeout(() => ($('.share').textContent = 'Copy link'), 2000);
  };

  for (const [index, { title }] of examples.entries()) $('.examples').add(new Option(title, index));
  $('.examples').onchange = ({ target }) => {
    if (target.value !== '') setSource(examples[target.value].code);
    sessionStorage.removeItem(Draft);
    target.value = '';
    history.replaceState(null, '', location.pathname);
  };

  function open() {
    const shared = location.hash.match(/^#code=(.+)/);
    try {
      if (shared) return setSource(unpack(shared[1]));
    } catch {
      print('This link is damaged.\n', 'bad');
    }
    if (!source.value) setSource(sessionStorage.getItem(Draft) ?? examples[0].code);
  }
  addEventListener('hashchange', open);
  open();
}

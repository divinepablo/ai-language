const $ = (id) => document.getElementById(id);
const source = $('source'), output = $('output'), runButton = $('run');
const RunSeconds = 10;

// --- Editor -----------------------------------------------------------------------------

// Colours only. What a program means is the compiler's business.
const Tokens = /(#.*)|("(?:\\.|[^"\\\n])*"?|'(?:\\.|[^'\\\n])*'?)|\b(module|use|fn|struct|choice|extern|if|else|while|for|in|match|return|break|continue|cast|sizeof|true|false|bool|str|[iu](?:8|16|32|64|size)|f32|f64)\b/g;
const escape = (text) => text.replace(/[&<>]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;' })[c]);

function paint(badLines = new Set()) {
  let html = '', at = 0;
  for (const match of source.value.matchAll(Tokens)) {
    const tag = match[1] ? 'i' : match[2] ? 'u' : 'b';
    html += escape(source.value.slice(at, match.index)) + `<${tag}>${escape(match[0])}</${tag}>`;
    at = match.index + match[0].length;
  }
  $('code').innerHTML = html + escape(source.value.slice(at)) + '\n';
  $('lines').innerHTML = source.value.split('\n').map((_, i) =>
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

source.addEventListener('input', () => paint());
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

/// Compiler messages, with their positions as links into the program.
function printErrors(text) {
  const bad = new Set();
  let at = 0;
  for (const match of text.matchAll(/program\.anv:(\d+):(\d+)/g)) {
    print(text.slice(at, match.index));
    const link = document.createElement('a');
    link.href = '#';
    link.textContent = `line ${match[1]}, column ${match[2]}`;
    link.onclick = (event) => {
      event.preventDefault();
      goTo(+match[1], +match[2]);
    };
    output.append(link);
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
    const response = await fetch('compile', {
      method: 'POST', body: source.value, signal: request.signal,
    });
    if (!response.ok) {
      printErrors(await response.text());
      return finish('');
    }
    const wasm = await response.arrayBuffer();
    if (stop !== cancel) return;
    worker = new Worker('worker.js', { type: 'module' });
    worker.onmessage = ({ data }) => {
      if (stop !== cancel) return;
      if (data.text) return printErrors(data.text);
      if (data.done.problem) finish(`\n${data.done.problem}`, 'bad');
      else finish(`\nExit code ${data.done.code}`);
    };
    worker.onerror = () => finish('\nThe program could not be started.', 'bad');
    timer = setTimeout(() => finish(`\nStopped after ${RunSeconds} seconds.`), RunSeconds * 1000);
    worker.postMessage(wasm);
  } catch (error) {
    finish('The playground server cannot be reached.', 'bad');
  }
}

runButton.onclick = () => (stop ? stop() : compileAndRun());
addEventListener('keydown', (event) => {
  if (event.key === 'Enter' && (event.ctrlKey || event.metaKey)) {
    event.preventDefault();
    stop?.();
    compileAndRun();
  }
});

// --- Examples and links -----------------------------------------------------------------

// A link carries the whole program, so nothing is stored anywhere.
const pack = (text) => btoa(String.fromCharCode(...new TextEncoder().encode(text)))
  .replaceAll('+', '-').replaceAll('/', '_').replace(/=+$/, '');
const unpack = (text) => new TextDecoder('utf-8', { fatal: true }).decode(
  Uint8Array.from(atob(text.replaceAll('-', '+').replaceAll('_', '/')), (c) => c.charCodeAt(0)));

$('share').onclick = async () => {
  history.replaceState(null, '', '#code=' + pack(source.value));
  let label = 'Copied';
  try {
    await navigator.clipboard.writeText(location.href);
  } catch {
    label = 'Link is in the address bar';
  }
  $('share').textContent = label;
  setTimeout(() => ($('share').textContent = 'Copy link'), 2000);
};

const examples = await (await fetch('examples.json')).json();
for (const [index, { title }] of examples.entries()) $('examples').add(new Option(title, index));
$('examples').onchange = ({ target }) => {
  if (target.value !== '') setSource(examples[target.value].code);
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
  if (!source.value) setSource(examples[0].code);
}
addEventListener('hashchange', open);
open();

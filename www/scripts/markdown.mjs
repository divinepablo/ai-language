// What the sync layer needs to know about Markdown: where code is, what headings are
// called, and which program each code block belongs to. Nothing here is about Anvil's
// documents in particular.

/// Splits text into code blocks and what is between them.
/// Returns [{ type: 'text', text }] and [{ type: 'code', lang, meta, body, line }].
export function blocks(markdown) {
  const parts = [];
  let text = [];
  const flush = () => {
    if (text.length) parts.push({ type: 'text', text: text.join('\n') });
    text = [];
  };
  const lines = markdown.split('\n');
  for (let i = 0; i < lines.length; i++) {
    const open = lines[i].match(/^(\s*)(`{3,})(\S*)\s*(.*)$/);
    if (!open) {
      text.push(lines[i]);
      continue;
    }
    const [, indent, fence, lang, meta] = open;
    const start = i;
    const body = [];
    while (++i < lines.length && lines[i].trim() !== fence) body.push(lines[i].slice(indent.length));
    if (i === lines.length) throw new Error(`code block opened on line ${start + 1} is never closed`);
    flush();
    parts.push({ type: 'code', indent, lang, meta, body: body.join('\n'), line: start + 1 });
  }
  flush();
  return parts;
}

export const fence = ({ indent = '', lang = '', meta = '', body }) => {
  const ticks = '`'.repeat(Math.max(3, ...[...body.matchAll(/`{3,}/g)].map((m) => m[0].length + 1)));
  return [ticks + [lang, meta].filter(Boolean).join(' '), ...body.split('\n'), ticks]
    .map((line) => (line ? indent + line : line)).join('\n');
};

export const join = (parts) =>
  parts.map((part) => (part.type === 'code' ? fence(part) : part.text)).join('\n');

/// Heading text without its markup.
export const plain = (text) => text
  .replace(/!?\[([^\]]*)\]\([^)]*\)/g, '$1').replace(/<[^>]+>/g, '')
  .replace(/`([^`]*)`/g, '$1').replace(/\*\*([^*]+)\*\*/g, '$1').trim();

/// The anchor GitHub gives a heading, and Astro too. `seen` counts repeats on a page.
export function slug(text, seen = new Map()) {
  const base = plain(text).toLowerCase().replace(/[^\p{L}\p{M}\p{N}\p{Pc}\- ]/gu, '').replace(/ /g, '-');
  const count = seen.get(base) ?? 0;
  seen.set(base, count + 1);
  return count ? `${base}-${count}` : base;
}

/// Applies `change` to the headings of `markdown`: ({ level, text }) => line or null.
export function mapHeadings(markdown, change) {
  return join(blocks(markdown).map((part) => part.type === 'code' ? part : {
    ...part,
    text: part.text.split('\n').flatMap((line) => {
      const heading = line.match(/^(#{1,6}) +(.*?)\s*#*$/);
      if (!heading) return [line];
      return change({ level: heading[1].length, text: heading[2] }) ?? line;
    }).join('\n'),
  }));
}

/// Cuts a document at its headings of `level`: what comes before the first one, then
/// { heading, body } for each.
export function split(markdown, level) {
  const marker = '\u0000';
  const cut = mapHeadings(markdown, (heading) =>
    heading.level === level ? `${marker}${heading.text}` : null);
  const [before, ...rest] = cut.split(new RegExp(`^${marker}`, 'm'));
  const tidy = (text) => text.replace(/\n---\s*$/, '\n').trim() + '\n';
  return {
    before: tidy(before),
    sections: rest.map((text) => {
      const end = (text + '\n').indexOf('\n');
      return { heading: text.slice(0, end), body: tidy(text.slice(end)) };
    }),
  };
}

/// The first paragraph as a description, cut at a sentence or a word.
export function summary(markdown, limit = 160) {
  const text = blocks(markdown).filter((p) => p.type === 'text').map((p) => p.text).join('\n\n');
  const paragraph = text.split(/\n\s*\n/).map((p) => p.trim())
    .find((p) => p && !/^(#|\||>|<|[-*] |\d+\. |\*\*Status|\*Implemented|---)/.test(p)) ?? '';
  const words = plain(paragraph.replace(/\s+/g, ' ')).replace(/\*([^*]+)\*/g, '$1');
  if (words.length <= limit) return words.replace(/:$/, '.');
  const cut = words.slice(0, limit);
  const sentence = cut.lastIndexOf('. ');
  return sentence > 50 ? cut.slice(0, sentence + 1) : cut.slice(0, cut.lastIndexOf(' ')) + '…';
}

/// Every complete program in a document, by the rules of tests/docs/guide_examples_test.py:
/// a block that starts with `module` on its own, or the `file=` blocks under one heading
/// together, or those with the same `project=`. Programs that take arguments are left out,
/// as they need more than a button. Returns [{ files, root, output, at }]; `at` is the index in `parts` of the
/// block that holds `main`.
export function programs(parts) {
  const found = [];
  const projects = {};
  let group = null, last = null;
  parts.forEach((part, at) => {
    if (part.type === 'text') {
      if (/^#{1,6} /m.test(part.text)) group = null;
      return;
    }
    if (part.lang === 'text' && /^output\b/.test(part.meta)) {
      if (last) last.output = part.body + '\n';
      if (last && part.meta.includes('args=')) found.splice(found.indexOf(last), 1);
      return;
    }
    if (part.lang !== 'anvil') return;
    last = null;
    if (/\b(should_fail|sketch)\b/.test(part.meta)) return;
    const file = part.meta.match(/file=(\S+)/)?.[1];
    const main = /^main ::/m.test(part.body);
    if (file) {
      const project = part.meta.match(/project=(\S+)/)?.[1];
      const files = project ? (projects[project] ??= {}) : (group ??= {});
      files[file] = part.body + '\n';
      if (main) found.push(last = { files: { ...files }, root: file, at });
    } else if (/^\s*module /.test(part.body) && main) {
      const root = `${part.body.match(/^\s*module (\S+)/)[1].split('.').pop()}.anv`;
      found.push(last = { files: { [root]: part.body + '\n' }, root, at });
    }
  });
  return found;
}

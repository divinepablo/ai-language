// One page for every error code, from the compiler's own registry (codes.def), which is
// also what `anvilc explain` prints. The driver.explain test compiles the examples.

const registry = 'compiler/include/anvil/diagnostics/codes.def';

/// Text written for a terminal, as Markdown that shows the same characters.
const escaped = (text) => text.replace(/[\\`*_{}[\]<>#|~]/g, '\\$&');

/// 'code' in single quotes, as the compiler writes it, marked as code.
const quoted = (text) => escaped(text).replace(/(^|[\s(])'([^'\n]+)'(?=[\s.,;:)]|$)/gm,
  (_, before, code) => `${before}\`${code.replace(/\\(.)/g, '$1')}\``);

function prose(text) {
  return text.split(/\n\n+/).map((block) => block.startsWith('    ')
    ? '```anvil\n' + block.replace(/^ {4}/gm, '') + '\n```'
    : quoted(block)).join('\n\n');
}

export function errorPages(read, { route, title, description }) {
  const entry = /^ANVIL_DIAG\(\w+, (\d+), "((?:[^"\\]|\\.)*)",\s*((?:R"\([\s\S]*?\)"|"")),\s*((?:R"\([\s\S]*?\)"|"")),\s*((?:R"\([\s\S]*?\)"|""))\)/gm;
  const raw = (text) => text.replace(/^R"\(\n?|\)"$/g, '').replace(/^""$/, '').trimEnd();
  const text = read(registry);
  const codes = [...text.matchAll(entry)].map(([, number, name, ...rest]) => {
    const [explanation, wrong, right] = rest.map(raw);
    return { code: `E${number.padStart(4, '0')}`, name, explanation, wrong, right };
  });
  if (codes.length !== text.match(/^ANVIL_DIAG\(/gm).length)
    throw new Error(`gen-errors: cannot read every entry of ${registry}`);

  const ranges = [...read('DIAGNOSTICS.md').matchAll(/^\| E(\d{4})-E(\d{4}) \| (.*?) \|$/gm)]
    .map(([, from, to, label]) => ({ from, to, label: label.replace(/`/g, '').replace(/:.*/, '').replace(/ \(.*/, '') }));
  const groupOf = ({ code }) => {
    const range = ranges.find(({ from, to }) => code.slice(1) >= from && code.slice(1) <= to);
    if (!range) throw new Error(`gen-errors: ${code} is in none of the ranges in DIAGNOSTICS.md`);
    return range.label;
  };

  const pages = codes.map((entry) => {
    const { code, name, explanation, wrong, right } = entry;
    const parts = [prose(explanation)];
    if (wrong) {
      parts.push('## Wrong', '```anvil should_fail=' + code + '\n' + wrong + '\n```');
      parts.push('```text diagnostics\n```');
      parts.push('## Right', '```anvil\n' + right + '\n```');
    }
    const related = codes.filter((other) => other !== entry && groupOf(other) === groupOf(entry));
    if (related.length)
      parts.push('## Related codes', related.map((r) => `- ${r.code}: ${quoted(r.name)}`).join('\n'));
    return {
      route: `${route}/${code}`, title: `${code}: ${name}`, label: `${code} ${name}`, place: code,
      description: explanation.split('\n\n')[0].replace(/\s+/g, ' ').slice(0, 200),
      group: groupOf(entry), body: parts.join('\n\n') + '\n', edit: registry,
      frontmatter: { tableOfContents: false },
    };
  });

  const groups = Map.groupBy(codes, groupOf);
  const index = [
    'Every error has a code that never changes. The compiler prints it with the message, and\n' +
    '`anvil explain E0300` shows the same explanation as the page here. The compiler gives no\n' +
    'warnings yet.',
    ...[...groups].map(([label, list]) => `## ${label}\n\n` +
      '| Code | Meaning |\n| --- | --- |\n' +
      list.map((c) => `| ${c.code} | ${quoted(c.name)} |`).join('\n')),
  ].join('\n\n') + '\n';
  return [{ route, title, label: 'All codes', description, body: index, edit: registry }, ...pages];
}

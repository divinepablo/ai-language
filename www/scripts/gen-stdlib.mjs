// The standard library's reference: what `anvil doc --std` writes, as one page a module.
// The tool decides what is documented and how comments read; this only takes its page apart.

import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const text = (html) => html.replace(/<[^>]+>/g, '').replaceAll('&lt;', '<').replaceAll('&gt;', '>')
  .replaceAll('&quot;', '"').replaceAll('&amp;', '&');

export function stdlibPages({ route, title, description }, compiler, root) {
  const index = { route, title, label: 'Overview', description, edit: 'stdlib/README.md', place: 'stdlib/std' };
  if (!compiler)
    return [{ ...index, body: 'This reference is made by the compiler, which was not built for this copy of the site.\n' }];

  const out = fs.mkdtempSync(path.join(os.tmpdir(), 'anvil-doc-'));
  let page;
  try {
    execFileSync(compiler.anvil, ['doc', '--std', '-o', out], { cwd: root, stdio: ['ignore', 'ignore', 'inherit'] });
    page = fs.readFileSync(path.join(out, 'index.html'), 'utf8');
  } finally {
    fs.rmSync(out, { recursive: true, force: true });
  }

  // 'std.io.print' -> the page of std.io, at `print`. The tool's anchors are unique.
  const place = (anchor) => {
    const [, module, name] = anchor.match(/^(std\.\w+)(?:\.(\w+))?$/);
    return `/${route}/${module.slice(4)}/${name ? `#${name.toLowerCase()}` : ''}`;
  };
  // HTML in Markdown must not contain blank lines.
  const prose = (html) => html.replace(/<pre>([\s\S]*?)<\/pre>\n?/g, (_, code) => `\n\n\`\`\`anvil\n${text(code)}\n\`\`\`\n\n`)
    .replace(/href="#([^"]+)"/g, (_, anchor) => `href="${place(anchor)}"`).trim();
  const item = /<div class="item" id="std\.\w+\.(\w+)"><pre class="sig">([\s\S]*?)<\/pre>\n([\s\S]*?)<\/div>\n/g;
  const signature = (html) => '```anvil\n' + text(html) + '\n```';

  const modules = [...page.matchAll(/<section id="(std\.\w+)">[\s\S]*?<\/section>/g)].map(([section, name]) => {
    const [, intro] = section.match(/<div class="intro">([\s\S]*?)<\/div>/);
    const [documented, others = ''] = section.split(/<details[^>]*>/);
    const parts = [prose(intro), '```anvil\nuse ' + name + '\n```'];
    for (const [, entry, code, doc] of documented.matchAll(item))
      parts.push(`## ${entry}`, signature(code), prose(doc));
    const rest = [...others.matchAll(item)];
    if (rest.length)
      parts.push('## Without documentation', 'These may change without notice.',
        ...rest.flatMap(([, entry, code]) => [`### ${entry}`, signature(code)]));
    const first = text(intro.match(/<p>([\s\S]*?)<\/p>/)?.[1] ?? '').split(/(?<=\.) /)[0];
    return {
      route: `${route}/${name.slice(4)}`, title: name, label: name, description: first,
      body: parts.join('\n\n') + '\n', edit: `stdlib/std/${name.slice(4)}.anv`,
      place: `stdlib/std/${name.slice(4)}.anv`,
    };
  });
  if (!modules.length || modules.some(({ body }) => !body.includes('\n## ')))
    throw new Error("gen-stdlib: cannot read the page that 'anvil doc' wrote");
  index.body = 'The standard library is small on purpose: enough to write real programs, on top of the\n' +
    'C library. It is written in Anvil, and these pages come from the comments in its source.\n' +
    '`anvil doc` writes the same reference for your own project.\n\n' +
    '| Module | |\n| --- | --- |\n' +
    modules.map((m) => `| [${m.title}](/${m.route}/) | ${m.description} |`).join('\n') + '\n';
  return [index, ...modules];
}

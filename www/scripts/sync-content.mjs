#!/usr/bin/env node
// Turns the repository's Markdown into the pages of the site, following content-map.yaml.
//
// The documents stay plain Markdown that reads well on GitHub. This adds what the site
// needs (front matter, routes, navigation), cuts long documents into pages and points
// links at them. It fails on a link to something that does not exist. Running it twice
// gives the same files.
//
//   node scripts/sync-content.mjs [--require-compiler]
//
// The standard library's reference, compiler output on the error pages and the Run buttons
// need a built compiler (build/compiler, or the directory in ANVIL_BIN). Without one they
// are left out, unless --require-compiler makes that an error.

import fs from 'node:fs';
import path from 'node:path';
import { parse, stringify } from 'yaml';
import * as md from './markdown.mjs';
import { errorPages } from './gen-errors.mjs';
import { stdlibPages } from './gen-stdlib.mjs';
import { browserCompiler, compilePrograms, diagnose, findCompiler } from './compiler.mjs';
import { base, href, origin, repository } from '../site.mjs';

const www = path.resolve(import.meta.dirname, '..');
const root = path.dirname(www);
const pagesDir = path.join(www, 'src/content/docs');
const read = (file) => fs.readFileSync(path.join(root, file), 'utf8').replaceAll('\r\n', '\n');

const version = read('CMakeLists.txt').match(/VERSION (\d+\.\d+\.\d+)/)[1];

const compiler = findCompiler(root);
if (!compiler) {
  const message = 'no compiler in build/compiler or ANVIL_BIN: leaving out the standard ' +
    'library, compiler output and Run buttons';
  if (process.argv.includes('--require-compiler')) throw new Error(message);
  console.warn(`sync: ${message}`);
}

const map = parse(fs.readFileSync(path.join(www, 'content-map.yaml'), 'utf8'));

// --- Collecting pages -------------------------------------------------------------------

/// { route, title, label, description, body, edit, trail, extension }
const pages = [];
/// Where a document, or a heading in it, ended up: 'docs/TOUR.md#1-hello' -> 'learn/tour/hello'.
const places = new Map();
const problems = [];

/// Rewrites prose but not code: `link` gets the target of every link, `text` everything
/// that is neither a link, code nor HTML.
function mapProse(markdown, { link, text = (t) => t, code = (c) => c }) {
  const special = /(`+)(?!`)[\s\S]*?[^`]\1(?!`)|<!--[\s\S]*?-->|(!?\[(?:`[^`]*`|\[[^\]]*\]|[^[\]])*\]\()([^()\s]*(?:\([^()]*\)[^()\s]*)*)(\))|<[a-zA-Z/][^>]*>|https?:\/\/[^\s)]+/g;
  const prose = (chunk) => {
    let out = '', at = 0;
    for (const match of chunk.matchAll(special)) {
      out += text(chunk.slice(at, match.index), chunk, match.index);
      if (match[2]) out += match[2] + link(match[3]) + match[4];
      else if (match[1]) out += code(match[0]);
      else out += match[0].replace(/\b(href|src)="([^"]*)"/g, (_, name, to) => `${name}="${link(to)}"`);
      at = match.index + match[0].length;
    }
    return out + text(chunk.slice(at));
  };
  return md.join(md.blocks(markdown).map((part) => part.type === 'code' ? part : {
    ...part,
    // Headings keep their words, so that their anchors stay what GitHub makes of them.
    text: part.text.split(/^(#{1,6} .*)$/m).map((chunk, i) =>
      i % 2 ? mapProse.heading(chunk, link) : prose(chunk)).join(''),
  }));
}
mapProse.heading = (line, link) =>
  line.replace(/(\]\()([^)\s]+)(\))/g, (_, open, to, close) => open + link(to) + close);

/// '6.4' -> anchor, for documents that number their sections.
function numbered(source) {
  const headings = new Map(), seen = new Map();
  md.mapHeadings(read(source), ({ text }) => {
    const anchor = md.slug(text, seen);
    const number = text.match(/^(\d+(?:\.\d+)*)\.? /);
    if (number) headings.set(number[1], anchor);
    return null;
  });
  return headings;
}
const brief = 'docs/PROJECT_BRIEF.md';

/// A document with links as `repo:<path>#<anchor>`, so that parts of it can move.
function load(source) {
  let text = read(source);
  const headings = numbered(source);
  const absolute = (target) => {
    if (/^([a-z]+:|\/)/.test(target)) return target;
    const [file, anchor] = target.split('#');
    const full = file ? path.posix.normalize(path.posix.join(path.posix.dirname(source), file)) : source;
    return `repo:${full}${anchor ? `#${anchor}` : ''}`;
  };
  const sections = (chunk) => chunk.replace(/(charter,?\s+)?§(\d+(?:\.\d+)*)(?! of )/g, (all, charter, number) => {
    if (charter) return `${charter}[§${number}](repo:${brief}#${numbered(brief).get(number)})`;
    const anchor = headings.get(number);
    return anchor ? `[§${number}](repo:${source}#${anchor})` : all;
  });
  text = mapProse(text, { link: absolute, text: source.startsWith('www/') ? undefined : sections });
  return text.replace(/^# .*\n+/, '').replace(/^<!-- include (\S+)#(\S+) -->$/gm, (_, file, anchor) =>
    include(source, file, anchor));
}

const titleOf = (source) => md.plain(read(source).match(/^# (.*)$/m)?.[1] ?? source);

/// The body of one section of another document. Links to it lead to the page it is on.
const included = [];
function include(into, file, anchor) {
  const text = load(file);
  for (const { heading, body } of md.split(text, 2).sections) {
    if (md.slug(heading) !== anchor) continue;
    included.push({ into, file, anchor, body });
    return body;
  }
  throw new Error(`${into}: ${file} has no section '#${anchor}'`);
}

function addPage(page) {
  pages.push(page);
  return { label: page.label ?? page.title, route: page.route };
}

/// Remembers where each heading of `body` can be found.
function placeHeadings(source, body, route, seen) {
  const onPage = new Map();
  md.mapHeadings(body, ({ text }) => {
    places.set(`${source}#${md.slug(text, seen)}`, `${route}#${md.slug(text, onPage)}`);
    return null;
  });
}

function wholeDocument(entry, trail) {
  const body = load(entry.source);
  const extension = path.extname(entry.source);
  places.set(entry.source, entry.route);
  places.set(`${entry.source}#${md.slug(titleOf(entry.source))}`, entry.route);
  placeHeadings(entry.source, body, entry.route, new Map());
  // Pages written for the site have front matter of their own.
  const front = body.match(/^---\n([\s\S]*?)\n---\n/);
  const { title, description, ...frontmatter } = front ? parse(front[1])
    : { title: titleOf(entry.source), description: md.summary(body) };
  return addPage({
    title, description, frontmatter, ...entry,
    body: front ? body.slice(front[0].length) : body, edit: entry.source, trail, extension,
  });
}

/// One page for each second-level heading, and one for what comes before them.
function splitDocument(entry, trail) {
  const { before, sections } = md.split(load(entry.source), 2);
  const seen = new Map();
  md.slug(titleOf(entry.source), seen);
  places.set(entry.source, entry.route);
  const inside = [...trail, { label: entry.label, route: entry.route }];
  const links = [];
  links.push(addPage({
    title: entry.title ?? titleOf(entry.source), description: entry.description ?? md.summary(before),
    body: before, route: entry.route, label: 'Overview', edit: entry.source, trail,
  }));
  for (const { heading, body } of sections) {
    const decision = heading.match(/^(D-\d{4}) — (.*?)(?: \((\d{4}-\d\d-\d\d)\))?$/);
    const name = heading.replace(/^\d+\. |^Appendix [A-Z] — /, '');
    const anchor = md.slug(heading, seen);
    const { skip, ...override } = entry.pages?.[anchor] ?? {};
    if (skip) continue;
    const route = override.route ?? `${entry.route}/${decision ? decision[1] : md.slug(name)}`;
    places.set(`${entry.source}#${anchor}`, route);
    placeHeadings(entry.source, body, route, seen);
    if (decision) places.set(decision[1], route);
    const raise = !/^## /m.test(body);
    let text = raise ? md.mapHeadings(body, (h) => `${'#'.repeat(h.level - 1)} ${h.text}`) : body;
    let title = entry.numbers ? heading : name;
    if (decision) {
      title = `${decision[1]}: ${decision[2][0].toUpperCase()}${decision[2].slice(1)}`;
      if (decision[3]) text = `*Decided ${decision[3]}*\n\n${text}`;
    }
    const link = addPage({
      title: md.plain(title), description: md.summary(body), body: text, edit: entry.source,
      label: decision ? `${decision[1].slice(2)} ${md.plain(title).slice(8)}` : md.plain(title),
      ...override, route, trail: inside, decision: decision?.[1],
    });
    if (override.route === undefined) links.push(link);
    else entry.moved = [...(entry.moved ?? []), link];
  }
  if (entry.list) {
    const index = pages.find((page) => page.route === entry.route);
    index.body += '\n' + links.slice(1).map(({ label, route }) =>
      `- [${label.replace(/^(\d{4}) /, 'D-$1: ')}](/${route}/)`).join('\n') + '\n';
  }
  return links;
}

const generators = {
  errors: (entry) => errorPages(read, entry),
  stdlib: (entry) => stdlibPages(entry, compiler, root),
};

function generated(entry, trail) {
  const made = generators[entry.generate](entry);
  const inside = [...trail, { label: entry.label, route: entry.route }];
  const links = [];
  for (const page of made) {
    const link = addPage({ ...page, trail: page.route === entry.route ? trail : inside });
    if (page.place) places.set(page.place, page.route);
    if (!page.group) links.push(link);
    else {
      let group = links.find((l) => l.label === page.group);
      if (!group) links.push(group = { label: page.group, items: [], collapsed: true });
      group.items.push(link);
    }
  }
  return links;
}

const sidebar = [];
for (const section of map.sections) {
  const trail = [{ label: section.label, route: section.route }];
  const items = [];
  for (const entry of section.pages) {
    if (entry.source && !entry.split) {
      items.push(wholeDocument(entry, entry.route === section.route ? [] : trail));
      continue;
    }
    const atTop = entry.route === section.route;
    const links = entry.source ? splitDocument(entry, atTop ? [] : trail) : generated(entry, atTop ? [] : trail);
    // A document that is the whole section needs no group of its own.
    if (atTop) items.push(...links);
    else items.push({ label: entry.label, items: links, collapsed: entry.collapsed ?? false });
    items.push(...(entry.moved ?? []));
  }
  sidebar.push({ label: section.label, route: section.route, items });
}
for (const entry of map.unlisted) wholeDocument(entry, []);
for (const { into, file, anchor, body } of included) {
  const route = places.get(into);
  places.set(`${file}#${anchor}`, route);
  placeHeadings(file, body, route, new Map());
}
for (const [from, to] of Object.entries(map.links)) places.set(from, to);

// A page has breadcrumbs to pages only.
const routes = new Set(pages.map((page) => page.route));

// --- Finishing them ---------------------------------------------------------------------

function siteLink(target, page) {
  if (target.startsWith('/')) {
    const route = target.slice(1).split('#')[0].replace(/\/$/, '');
    if (!routes.has(route) && !fs.existsSync(path.join(www, 'public', route)))
      problems.push(`${page.edit}: no page at ${target}`);
    return href(target);
  }
  if (!target.startsWith('repo:')) return target;
  const wanted = target.slice(5).replace(/\/$/, '');
  const [file, anchor] = wanted.split('#');
  const place = places.get(wanted) ?? (anchor && map.links[file] ? places.get(file) : undefined);
  if (place !== undefined) return href(place);
  if (places.has(file) && anchor) problems.push(`${page.edit}: ${file} has no heading '#${anchor}'`);
  const full = path.join(root, file);
  if (!fs.existsSync(full)) {
    problems.push(`${page.edit}: ${file} does not exist`);
    return target;
  }
  const kind = fs.statSync(full).isDirectory() ? 'tree' : 'blob';
  return `${repository}/${kind}/main/${file}${anchor ? `#${anchor}` : ''}`;
}

const mentioned = (id, page) => {
  const route = places.get(id);
  return route && route !== page.route ? href(route) : null;
};

/// Shell commands without their prompts, so that copying one gives something to run.
function withoutPrompts(part) {
  const lines = part.body.split('\n');
  if (part.lang !== 'console' || !lines.every((line) => line.startsWith('$ '))) return part;
  return { ...part, lang: 'sh', body: lines.map((line) => line.slice(2)).join('\n') };
}

const pack = (text) => Buffer.from(text).toString('base64url');

const before = (parts, at) => parts.slice(0, at).findLast((part) => part.type === 'code').body + '\n';

async function finish(page) {
  let body = mapProse(page.body, {
    link: (target) => siteLink(target, page),
    text: (text) => text.replace(/\b(D-\d{4}|[EW]\d{4})\b(?!-)/g, (id) => {
      const to = mentioned(id, page);
      return to ? `[${id}](${to})` : id;
    }),
    code: (code) => {
      const to = mentioned(code.slice(1, -1), page);
      return to && /^`[DE]-?\d{4}`$/.test(code) ? `[${code}](${to})` : code;
    },
  });
  const parts = md.blocks(body);
  const runs = new Map();
  if (compiler)
    for (const program of await compilePrograms(md.programs(parts), compiler, page.edit, problems))
      runs.set(program.at, program);
  body = parts.map((part, at) => {
    if (part.type === 'text') return part.text;
    let { lang, meta } = part;
    // Filled in with what the compiler says about the program above.
    if (lang === 'text' && meta === 'diagnostics') {
      if (!compiler) return '';
      const body = diagnose(compiler, before(parts, at));
      return md.fence({ lang, meta: 'title="What the compiler says"', body });
    }
    const file = meta.match(/file=(\S+)/)?.[1];
    const fails = meta.match(/should_fail=(\w+)/)?.[1];
    if (file) meta = `title="${file}"`;
    else if (fails) meta = `title="Does not compile: ${fails}"`;
    else if (lang === 'text' && /^output\b/.test(meta)) meta = 'title="Output"';
    else if (lang === 'anvil') meta = meta.replace(/\bsketch\b/, '').trim();
    const block = md.fence({ ...withoutPrompts({ ...part, lang }), meta });
    const run = runs.get(at);
    if (!run) return block;
    const single = Object.keys(run.files).length === 1;
    const open = single ? ` play="${href('playground')}#code=${pack(part.body + '\n')}"` : '';
    return `${block}\n\n<anvil-run src="${href(`run/${run.id}.wasm`)}"${open}></anvil-run>\n`;
  }).join('\n');

  const crumbs = page.trail.filter(({ route }) => route !== page.route)
    .map(({ label, route }) => ({ label, href: routes.has(route) ? href(route) : undefined }));
  const front = {
    title: page.title, description: page.description, slug: page.route,
    editUrl: `${repository}/edit/main/${page.edit}`, crumbs,
    ...(/^## /m.test(body) ? {} : { tableOfContents: false }),
    ...page.frontmatter,
  };
  const comment = `# Generated by scripts/sync-content.mjs from ${page.edit}. Do not edit.`;
  return `---\n${comment}\n${stringify(front)}---\n\n${body.trim().replaceAll('%VERSION%', version)}\n`;
}

/// The single-file programs of the tour, as playground/server.py finds them.
function tourExamples() {
  return read('docs/TOUR.md').split(/^## \d+\. /m).slice(1).flatMap((section) => {
    const program = section.match(/^```anvil\n(module [^]*?)^```/m);
    return program ? [{ title: section.slice(0, section.indexOf('\n')), code: program[1] }] : [];
  });
}

// --- Writing ----------------------------------------------------------------------------

const written = new Set();
function write(file, contents) {
  const full = path.join(www, file);
  written.add(full);
  fs.mkdirSync(path.dirname(full), { recursive: true });
  // Leaving equal files alone keeps the development server from reloading them.
  if (!fs.existsSync(full) || fs.readFileSync(full, 'utf8') !== contents) fs.writeFileSync(full, contents);
}

const finished = await Promise.all(pages.map(finish));
pages.forEach((page, i) =>
  write(`src/content/docs/${page.route || 'index'}${page.extension ?? '.md'}`, finished[i]));

const items = (list) => list.map((item) => item.items
  ? { label: item.label, collapsed: item.collapsed, items: items(item.items) }
  : { label: item.label, slug: item.route });
write('src/generated/site.json', JSON.stringify({
  version,
  sections: sidebar.map(({ label, route }) => ({ label, href: href(route) })),
  sidebar: sidebar.map(({ label, items: list }) => ({ label, items: items(list) })),
}, null, 2) + '\n');

// For tools that read documentation: an index, and everything in one file.
const listed = (list) => list.flatMap((item) => item.items ? listed(item.items) : [item.route]);
const byRoute = new Map(pages.map((page, i) => [page.route, { ...page, text: finished[i] }]));
const about = '# Anvil\n\n> A statically typed, compiled systems programming language: manual memory, ' +
  'pointers and C interop,\n> with its own syntax. Files end in `.anv`; `anvilc` compiles them.\n';
write('public/llms.txt', `${about}\nEverything in one file: ${origin}${href('llms-full.txt')}\n` +
  sidebar.map(({ label, items: list }) => `\n## ${label}\n\n` + listed(list).map((route) => {
    const { title, description } = byRoute.get(route);
    return `- [${title}](${origin}${href(route)})${description ? `: ${description}` : ''}`;
  }).join('\n') + '\n').join(''));
write('public/llms-full.txt', about + sidebar.flatMap(({ items: list }) => listed(list)).map((route) => {
  const page = byRoute.get(route);
  const text = page.text.replace(/^---\n[\s\S]*?\n---\n/, '').replace(/^<(anvil-run|div><anvil-playground|noscript).*\n/gm, '');
  return `\n# ${page.title}\n\nSource: ${origin}${href(route)}\n${text}`;
}).join(''));
write('public/robots.txt', `User-agent: *\nAllow: /\n\nSitemap: ${origin}${href('sitemap-index.xml')}\n`);

// The playground, and what the Run buttons share with it.
for (const name of ['worker.js', 'runtime.js', 'compile-worker.js', 'compiler.js', 'codegen.js', 'mir.js'])
  write(`public/run/${name}`, read(`playground/${name}`));
write('public/run/examples.json', JSON.stringify(tourExamples()));
if (compiler) {
  for (const file of browserCompiler(compiler)) {
    const copy = path.join(www, 'public/run', path.basename(file));
    fs.copyFileSync(file, copy);
    written.add(copy);
  }
  const cache = path.join(www, '.cache/run');
  for (const id of new Set(finished.flatMap((text) => [...text.matchAll(/\/run\/(\w+)\.wasm/g)].map((m) => m[1])))) {
    const file = path.join(www, 'public/run', `${id}.wasm`);
    if (!fs.existsSync(file)) fs.copyFileSync(path.join(cache, `${id}.wasm`), file);
    written.add(file);
  }
}
for (const directory of [pagesDir, path.join(www, 'public/run')])
  for (const entry of fs.readdirSync(directory, { recursive: true, withFileTypes: true })) {
    const file = path.join(entry.parentPath, entry.name);
    if (entry.isFile() && !written.has(file)) fs.rmSync(file);
  }

if (problems.length) {
  console.error([...new Set(problems)].map((problem) => `sync: ${problem}`).join('\n'));
  process.exit(1);
}
console.log(`sync: ${pages.length} pages${base ? ` under ${base}/` : ''}`);

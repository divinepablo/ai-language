#!/usr/bin/env node
// Follows every link in the finished site, anchors included. Links to other sites are not
// fetched, except that those into this repository have to name a file that exists.

import fs from 'node:fs';
import path from 'node:path';
import { base, origin, repository } from '../site.mjs';

const dist = path.resolve(import.meta.dirname, '../dist');
const root = path.resolve(import.meta.dirname, '../..');
const pages = new Map(); // address -> { ids, links }
const decode = (text) => text.replaceAll('&amp;', '&').replaceAll('&#38;', '&').replaceAll('&quot;', '"');

for (const file of fs.readdirSync(dist, { recursive: true })) {
  if (!file.endsWith('.html')) continue;
  const html = fs.readFileSync(path.join(dist, file), 'utf8').replace(/<script[\s\S]*?<\/script>/g, '');
  const attributes = (name) => [...html.matchAll(new RegExp(`\\s${name}=(?:"([^"]*)"|([^\\s>"]+))`, 'g'))]
    .map((match) => decode(match[1] ?? match[2]));
  const address = `/${file.split(path.sep).join('/')}`.replace(/index\.html$/, '');
  pages.set(address, { ids: new Set(attributes('id')), links: [...attributes('href'), ...attributes('src')] });
}

const problems = new Set();
let checked = 0;
for (const [address, { links }] of pages) {
  for (const link of links) {
    const url = new URL(link, `${origin}${base}${address}`);
    if (address === '/404.html' && url.pathname === `${base}/404/`) continue; // its canonical address
    const bad = (why) => problems.add(`${address}: ${link} ${why}`);
    if (url.href.startsWith(`${repository}/`)) {
      const file = url.pathname.match(/\/(?:blob|tree|edit)\/main\/(.*)$/)?.[1];
      checked++;
      if (file && !fs.existsSync(path.join(root, decodeURI(file)))) bad('is not in the repository');
    }
    if (url.origin !== origin) continue;
    checked++;
    if (url.pathname !== base && !url.pathname.startsWith(`${base}/`)) {
      bad(`is outside of ${base}/`);
      continue;
    }
    const target = decodeURI(url.pathname.slice(base.length)) || '/';
    const page = pages.get(target);
    const file = path.join(dist, target);
    if (!page && !(fs.existsSync(file) && fs.statSync(file).isFile())) bad('does not exist');
    else if (page && url.hash && !page.ids.has(decodeURIComponent(url.hash.slice(1)))) bad('has no such anchor');
  }
}
if (!pages.size) problems.add('dist/ is empty; run `npm run build` first');
if (problems.size) {
  console.error([...problems].map((problem) => `check: ${problem}`).join('\n'));
  process.exit(1);
}
console.log(`check: ${checked} links on ${pages.size} pages lead somewhere`);

#!/usr/bin/env node
// Opens the finished site in Chrome: Lighthouse's scores have to stay above a minimum, search
// has to find exact names, and a Run button has to run its program,
// and the playground has to compile.
//
// Uses the Chrome on this machine, or the one in CHROME_PATH.

import path from 'node:path';
import { preview } from 'astro';
import { Launcher } from 'chrome-launcher';
import lighthouse, { desktopConfig } from 'lighthouse';
import puppeteer from 'puppeteer-core';
import { base } from '../site.mjs';

const minimum = { performance: 90, accessibility: 100, 'best-practices': 95, seo: 95 };
const pages = ['/', '/learn/tour/choices/', '/reference/grammar/', '/errors/E0403/', '/playground/'];

/// What someone types, and a page that has to be among the first results.
const searches = {
  E0203: '/errors/E0203/',
  sizeof: '/reference/language/',
  print_i32: '/reference/stdlib/io/',
  alloc_zeroed: '/reference/stdlib/mem/',
  match: '/errors/E0403/',
};

const problems = [];
const server = await preview({ root: path.resolve(import.meta.dirname, '..'), logLevel: 'error', server: { port: 4499 } });
const site = `http://localhost:${server.port}${base}`;
const browser = await puppeteer.launch({
  executablePath: process.env.CHROME_PATH ?? Launcher.getFirstInstallation(),
  args: ['--no-sandbox'],
});
try {
  const page = await browser.newPage();
  page.on('pageerror', (error) => problems.push(`${page.url()}: ${error.message}`));

  await page.goto(`${site}/learn/tour/hello/`);
  await page.click('anvil-run button');
  await page.waitForFunction(() => document.querySelector('anvil-run pre').textContent, { timeout: 10_000 })
    .catch(() => {});
  const printed = await page.$eval('anvil-run pre', (output) => output.textContent);
  if (printed !== 'Hello from Anvil!\n') problems.push(`Run on the tour's first page gives '${printed}'`);

  // The playground has to compile and run what the example's link carries, and find mistakes.
  const play = async () => {
    await page.click('.play .run');
    await page.waitForFunction(() => document.querySelector('.play .run').textContent === 'Run', { timeout: 15_000 });
    return page.$eval('.play .output', (output) => output.textContent);
  };
  await Promise.all([page.waitForNavigation(), page.click('anvil-run a')]);
  await page.waitForSelector('.play .run');
  const played = await play();
  if (played !== 'Hello from Anvil!\n\nExit code 0') problems.push(`the playground gives '${played}'`);
  await page.$eval('.play textarea', (source) => { source.value = source.value.replace('io.println', 'io.printn'); });
  const refused = await play();
  if (!/^error\[E\d+\].*no member 'printn'/.test(refused)) problems.push(`the playground says '${refused}' to a mistake`);

  for (const [words, wanted] of Object.entries(searches)) {
    const found = await page.evaluate(async (base, words) => {
      const pagefind = await import(`${base}/pagefind/pagefind.js`);
      const { results } = await pagefind.search(words);
      return Promise.all(results.slice(0, 5).map(async (result) => (await result.data()).url));
    }, base, words);
    if (!found.some((url) => url.startsWith(base + wanted)))
      problems.push(`searching for '${words}' does not find ${wanted}, but ${found.join(', ') || 'nothing'}`);
  }

  await page.goto(`${site}/errors/e0300/`);
  await page.waitForFunction(() => location.pathname.endsWith('/E0300/'), { timeout: 5000 })
    .catch(() => problems.push('/errors/e0300/ does not lead to /errors/E0300/'));

  await page.setViewport({ width: 360, height: 740 });
  for (const address of [...pages, '/learn/from-c/', '/reference/language/statements-and-expressions/', '/reference/cli/']) {
    await page.goto(site + address);
    const over = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    if (over > 0) problems.push(`${address} is ${over} pixels too wide for a phone`);
  }

  for (const [device, config] of [['phone', undefined], ['desktop', desktopConfig]])
    for (const address of pages) {
      const { lhr } = await lighthouse(site + address, {
        port: Number(new URL(browser.wsEndpoint()).port), logLevel: 'error',
        onlyCategories: Object.keys(minimum),
      }, config);
      const scores = Object.entries(lhr.categories).map(([name, { score }]) => [name, Math.round(score * 100)]);
      console.log(`${device.padEnd(8)}${address.padEnd(24)}${scores.map(([n, s]) => `${n} ${s}`).join('  ')}`);
      for (const [name, score] of scores) {
        if (score >= minimum[name]) continue;
        const failed = lhr.categories[name].auditRefs.map(({ id }) => lhr.audits[id])
          .filter((audit) => audit.score !== null && audit.score < 0.9).map((audit) => audit.title);
        problems.push(`${address} on a ${device}: ${name} is ${score}, below ${minimum[name]} (${failed.join('; ')})`);
      }
    }
} finally {
  await browser.close();
  await server.stop();
}
if (problems.length) {
  console.error(problems.map((problem) => `audit: ${problem}`).join('\n'));
  process.exit(1);
}

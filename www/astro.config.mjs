import fs from 'node:fs';
import starlight from '@astrojs/starlight';
import { defineConfig } from 'astro/config';
import { base, href, origin, repository } from './site.mjs';
import site from './src/generated/site.json' with { type: 'json' };

const read = (path) => JSON.parse(fs.readFileSync(new URL(path, import.meta.url), 'utf8'));

// The grammar of the VS Code extension, so that there is one definition of the colours.
const anvil = {
  ...read('../tools/vscode-anvil/syntaxes/anvil.tmLanguage.json'),
  name: 'anvil', displayName: 'Anvil', aliases: ['anv'],
};
const title = 'Anvil';
const card = `${origin}${href('card.png')}`;

export default defineConfig({
  site: origin,
  base: base || '/',
  trailingSlash: 'always',
  integrations: [
    starlight({
      title,
      logo: { src: './src/assets/logo.svg', alt: '' },
      favicon: '/favicon.svg',
      social: [{ icon: 'github', label: 'GitHub', href: repository }],
      sidebar: site.sidebar,
      routeMiddleware: './src/sections.mjs',
      customCss: [
        '@fontsource-variable/archivo/standard.css',
        '@fontsource-variable/jetbrains-mono/wght.css',
        './src/styles/site.css',
      ],
      components: {
        Head: './src/components/Head.astro',
        Header: './src/components/Header.astro',
        PageTitle: './src/components/PageTitle.astro',
      },
      head: [
        { tag: 'meta', attrs: { property: 'og:image', content: card } },
        { tag: 'meta', attrs: { property: 'og:image:alt', content: 'Anvil, a systems programming language' } },
        { tag: 'meta', attrs: { name: 'twitter:image', content: card } },
      ],
      expressiveCode: {
        themes: [read('./src/styles/code-dark.json'), read('./src/styles/code-light.json')],
        shiki: { langs: [anvil, read('./src/styles/ebnf.json')] },
        styleOverrides: {
          borderRadius: '6px',
          borderColor: 'var(--sl-color-hairline-light)',
          codeFontFamily: 'var(--__sl-font-mono)',
          codeFontSize: '0.875rem',
          codeBackground: 'var(--code-background)',
          frames: {
            shadowColor: 'transparent',
            editorTabBarBackground: 'var(--code-background)',
            editorActiveTabBackground: 'var(--code-background)',
            editorActiveTabIndicatorTopColor: 'transparent',
            editorActiveTabIndicatorBottomColor: 'transparent',
            editorActiveTabBorderColor: 'transparent',
            editorTabBarBorderBottomColor: 'transparent',
            terminalBackground: 'var(--code-background)',
            terminalTitlebarBackground: 'var(--code-background)',
            terminalTitlebarBorderBottomColor: 'transparent',
          },
        },
        // Terminal windows with three grey dots say nothing that `$` does not.
        defaultProps: { overridesByLang: { 'console,sh,powershell': { frame: 'none' } } },
      },
    }),
  ],
});

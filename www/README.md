# The website

Anvil's documentation as a website, made with [Starlight](https://starlight.astro.build) from
the Markdown in this repository. Nothing here is a copy: change `docs/TOUR.md`, and the tour
on the site changes.

## See it on your machine

You need Node 22.23.4 or later.

```console
$ cd www
$ npm install
$ npm run dev
```

It prints an address to open. The page reloads when you save a document.

If there is a compiler in `build/compiler/`, or in the directory that `ANVIL_BIN` names, the
site also gets the standard library's reference, the compiler's output on the error pages, and
Run buttons. Without one those are left out.

`npm run build` writes the finished site to `dist/`, and `npm run preview` serves it. Search
works only there, because its index is made last.

## Where things are

| | |
| --- | --- |
| `content-map.yaml` | which document becomes which page, and the order in the sidebar |
| `content/` | the few pages that exist only on the site, such as the landing page |
| `site.mjs` | the site's address |
| `scripts/sync-content.mjs` | makes the pages: front matter, splitting, links |
| `scripts/gen-errors.mjs`, `gen-stdlib.mjs` | error pages from `codes.def`, the library's reference from `anvil doc` |
| `scripts/compiler.mjs` | compiles the examples to WebAssembly for the Run buttons |
| `src/components/`, `src/styles/` | how it looks |
| `src/content/docs/`, `src/generated/`, `public/run/`, `public/*.txt` | generated, ignored by Git |

## Add a page

Write a document in `docs/`, as Markdown that also reads well on GitHub. Add a line for it to
`content-map.yaml`. Link to other documents by their path in the repository. The links become
links between pages, and one that leads nowhere stops the build. So does a link to a heading
that does not exist.

Mentions of an error such as `E0300` or a decision such as `D-0018` become links by
themselves.

[CONTRIBUTING.md](../CONTRIBUTING.md#change-the-documentation) says how code blocks are
tested.

## Checks

GitHub runs these for every pull request, and puts the site online when `main` changes:

| | |
| --- | --- |
| `npm run lint` | the Markdown |
| `npm run build` | every link between documents, and every example with a Run button |
| `npm run check` | every link and anchor in the finished site |
| `npm run audit` | speed, accessibility and search, in a browser |

## Putting it online

The *Website* workflow deploys to GitHub Pages. The repository needs **Settings → Pages →
Source: GitHub Actions**. Two variables under **Settings → Secrets and variables → Actions →
Variables** change what it builds:

| | |
| --- | --- |
| `SITE_URL` | the address, if it is not `https://divinepablo.github.io/ai-language` |
| `PLAYGROUND_URL` | a [playground server](../playground/README.md) that visitors can reach; examples then get a link that opens them there |

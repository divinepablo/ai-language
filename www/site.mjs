// Where the site lives. Everything that needs an address takes it from here.

const url = new URL(process.env.SITE_URL || 'https://divinepablo.github.io/ai-language');

export const origin = url.origin;
export const base = url.pathname.replace(/\/$/, '');
export const repository = 'https://github.com/divinepablo/ai-language';

/// A playground server that visitors can reach (playground/README.md). When there is one,
/// examples get a link that opens them in it.
export const playground = process.env.PLAYGROUND_URL?.replace(/\/$/, '') ?? '';

/// A route such as `/learn/` or `learn/tour/#x`, as an address on this site.
export function href(route) {
  const [path, anchor] = route.replace(/^\//, '').split('#');
  const file = /\.\w+$/.test(path);
  const clean = path.replace(/\/$/, '');
  return `${base}/${clean}${clean && !file ? '/' : ''}${anchor ? `#${anchor}` : ''}`;
}

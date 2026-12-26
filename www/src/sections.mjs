import { defineRouteMiddleware } from '@astrojs/starlight/route-data';
import site from './generated/site.json';

const current = (entry) => entry.type === 'link' ? entry.isCurrent : entry.entries.some(current);

// The sidebar shows the section you are in, and the others as links to their first page.
export const onRequest = defineRouteMiddleware(({ locals }) => {
  const route = locals.starlightRoute;
  route.sidebar = route.sidebar.flatMap((group, i) => {
    if (current(group)) return [{ ...group, collapsed: false }];
    const { label, href } = site.sections[i];
    return [{ type: 'link', label, href, isCurrent: false, badge: undefined, attrs: {} }];
  });
});

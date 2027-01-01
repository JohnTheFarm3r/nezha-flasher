// Small building blocks of the page.

export function h(tag, props = {}, ...children) {
  const e = document.createElement(tag);
  for (const [name, value] of Object.entries(props)) {
    if (value === undefined || value === null || value === false) continue;
    if (name.startsWith('on')) e.addEventListener(name.slice(2), value);
    else if (name === 'class') e.className = value;
    else if (name in e && name !== 'list') e[name] = value;
    else e.setAttribute(name, value === true ? '' : value);
  }
  e.append(...children.flat(3).filter((c) => c !== null && c !== undefined && c !== false && c !== ''));
  return e;
}

const PATHS = {
  bell: 'M6 16V11a6 6 0 0 1 12 0v5l2 2H4zM10 21h4',
  bolt: 'M13 3 5 13.5h6L10 21l9-11.5h-6.5z', home: 'M4 11 12 4l8 7v9h-5v-6H9v6H4z', download: 'M12 4v11m-5-5 5 5 5-5M5 20h14',
  chip: 'M7 7h10v10H7zM10 3v4m4-4v4m-4 10v4m4-4v4M3 10h4m-4 4h4m10-4h4m-4 4h4', power: 'M12 3v9M6.5 7a8 8 0 1 0 11 0', save: 'M5 4h11l3 3v13H5zM8 4v5h7V4M8 20v-6h8v6',
  heart: 'M12 20 4.5 12.3a4.6 4.6 0 0 1 6.5-6.5l1 1 1-1a4.6 4.6 0 0 1 6.5 6.5z', settings: 'M4 7h9m5 0h2M4 17h2m5 0h9M15.5 4.5v5M8.5 14.5v5', phone: 'M7 3h10v18H7zM11 18h2',
  usb: 'M12 3v14M9 6l3-3 3 3M7 10v3l5 3m5-7v3l-5 2M12 17a2 2 0 1 0 .01 0', check: 'm5 12.5 4.5 4.5L19 7.5', cross: 'm6 6 12 12M18 6 6 18', refresh: 'M19 8a8 8 0 1 0 1 6M20 4v5h-5',
  folder: 'M3 6h6l2 2h10v11H3z', warning: 'M12 4 2.5 20h19zM12 10v4m0 3v.1', info: 'M12 3a9 9 0 1 0 .01 0M12 11v5m0-8v.1', copy: 'M9 9h11v11H9zM5 15H4V4h11v1', chevron: 'm9 5 7 7-7 7',
  repair: 'M14 6a4.5 4.5 0 0 1 6 5.5L17 9l-2 2 2.5 3A4.5 4.5 0 0 1 12 10L5 19l-2-2 9-7a4.5 4.5 0 0 1 2-4', layers: 'm12 3 9 5-9 5-9-5zM3 12.5l9 5 9-5M3 17l9 5 9-5',
  document: 'M6 3h8l4 4v14H6zM14 3v4h4M9 12h6m-6 4h6', erase: 'M5 7h14M9 7V4h6v3M7 7l1 13h8l1-13', package: 'm12 3 8 4.5v9L12 21l-8-4.5v-9zM4 7.5l8 4.5 8-4.5M12 12v9',
};

export function icon(name) {
  const s = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  s.setAttribute('viewBox', '0 0 24 24');
  s.setAttribute('aria-hidden', 'true');
  const p = document.createElementNS('http://www.w3.org/2000/svg', 'path');
  p.setAttribute('d', PATHS[name]);
  s.append(p);
  return s;
}

export const button = (text, onclick, { kind = '', enabled = true, glyph, id } = {}) =>
  h('button', { type: 'button', class: kind, disabled: !enabled, onclick, id }, glyph && icon(glyph), text);
export const link = (text, onclick) => h('button', { type: 'button', class: 'link', onclick }, text);
export const site = (text, href, kind = '') => h('a', { href, target: '_blank', rel: 'noopener', class: 'button ' + kind }, text);
export const pill = (text, tone = '') => text && h('span', { class: 'pill ' + tone }, text);
export const banner = (glyph, text, tone = '') => h('p', { class: 'banner ' + tone, role: tone ? 'status' : undefined }, icon(glyph), h('span', {}, text));
export const card = (...children) => h('section', { class: 'card' }, children);
export const label = (text) => h('h3', { class: 'label' }, text);
export const sub = (text, tone = '') => text && h('p', { class: 'sub ' + tone }, text);
export const gap = (...children) => h('div', { class: 'stack' }, children);

export const header = (title, text, ...actions) => h('header', { class: 'page' }, h('div', {}, h('h1', {}, title), sub(text)), actions);
export const numbered = (n, title, right) => h('div', { class: 'numbered' }, h('b', {}, n), h('h2', {}, title), right && h('span', { class: 'sub' }, right));

export const segmented = (name, options, value, onpick) => h('div', { class: 'segmented', role: 'group', 'aria-label': name },
  options.map(([v, text]) => h('button', { type: 'button', 'aria-pressed': String(v === value), class: v === value ? 'on' : '', onclick: () => onpick(v) }, text)));

export const choice = (title, text, on, onclick, badge) =>
  h('button', { type: 'button', class: 'choice' + (on ? ' on' : ''), 'aria-pressed': String(on), onclick }, h('i'), h('span', {}, h('strong', {}, title), h('small', {}, text)), pill(badge, 'accent'));

export const listRow = ({ title, text, on, enabled = true, badge, tone, onclick }) =>
  h('button', { type: 'button', class: 'row' + (on ? ' on' : ''), 'aria-pressed': String(!!on), disabled: !enabled, onclick }, h('i'), h('span', {}, h('strong', {}, title), h('small', {}, text)), pill(badge, tone));

export const linkRow = ({ glyph, title, text, badge, tone, onclick }) =>
  h('button', { type: 'button', class: 'row link-row', onclick }, h('em', {}, icon(glyph)), h('span', {}, h('strong', {}, title), h('small', {}, text)), pill(badge, tone), icon('chevron'));

export const toggle = (title, text, on, onchange, danger = false) =>
  h('label', { class: 'toggle' + (danger ? ' danger' : '') }, h('span', {}, h('strong', {}, title), text && h('small', {}, text)),
    h('input', { type: 'checkbox', role: 'switch', checked: on, onchange: (e) => onchange(e.target.checked, e.target) }));

export const details = (rows, mono = []) => h('dl', {}, rows.map(([name, value]) => h('div', {}, h('dt', {}, name), h('dd', { class: mono.includes(name) ? 'mono' : '' }, value || 'Unknown'))));
export const table = (rows) => rows.length > 0 && h('dl', { class: 'table' }, rows.map(([name, value]) => h('div', {}, h('dt', {}, name), h('dd', {}, value))));

// Opens a dialog and resolves with the value of the button, '' for the first one and Escape.
// check() tells whether the last button can be used. escape: false when the dialog has to be answered.
export function dialog({ glyph, title, text, danger, wide, body = [], cancel, ok, okKind = 'primary', check, escape = true, onopen }) {
  return new Promise((resolve) => {
    const done = (value) => {
      d.close();
      d.remove();
      dialog.open = false;
      resolve(value);
      dialog.onclose?.();
    };
    const accept = ok && button(ok, () => done('ok'), { kind: okKind });
    const update = () => accept && (accept.disabled = check ? !check() : false);
    const d = h('dialog', { class: wide ? 'wide' : '', oninput: update, 'aria-label': title },
      h('div', { class: 'dialog-head' + (danger ? ' danger' : '') }, h('em', {}, icon(glyph)), h('div', {}, h('h2', {}, title), sub(text))),
      h('div', { class: 'dialog-body' }, body),
      h('div', { class: 'dialog-buttons' }, cancel && button(cancel, () => done('')), accept));
    d.addEventListener('cancel', (e) => {
      e.preventDefault();
      if (escape) done('');
    });
    document.body.append(d);
    update();
    dialog.open = true;
    d.showModal();
    onopen?.(d);
  });
}

export const eraseInput = () => h('label', { class: 'erase' }, 'Type ERASE to continue', h('input', { type: 'text', class: 'mono', autocomplete: 'off', 'data-erase': '' }));

export function pickFiles({ accept = '', folder = false }) {
  const input = document.getElementById('picker');
  input.value = '';
  input.accept = accept;
  input.webkitdirectory = folder;
  return new Promise((resolve) => {
    input.onchange = () => resolve([...input.files]);
    input.oncancel = () => resolve([]);
    input.click();
  });
}

export function saveFile(blob, name) {
  const url = URL.createObjectURL(blob);
  h('a', { href: url, download: name }).click();
  setTimeout(() => URL.revokeObjectURL(url), 3600000);
}

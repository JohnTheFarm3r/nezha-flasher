// The page of a running or finished job. It is built again only when something other than a number changes, so a button
// stays the same while it is clicked.

import { banner, button, card, gap, h, header, icon, label as section, sub } from './ui.js';
import { S, app, phoneReady } from './state.js';
import { connectButton, saveLogs, savedBackupCard } from './pages.js';

let built = null;

const shape = (job) => JSON.stringify([job.running, job.cancellable, job.cancelled, job.hint, job.replug, job.waiting, job.automatic, job.prompt, job.choices.length, job.error, job.note, S.retry !== null, !!S.savedBackup,
  app.phones.info.mode, app.phones.opening, job.steps.map((s) => [s.state, s.state === 'running' ? '' : s.detail])]);

function current(job) {
  const at = job.steps.findIndex((s) => s.state === 'running'), step = job.steps[at];
  const connect = job.waiting && !job.automatic && !phoneReady(app.phones.info);
  const percent = h('b', { class: 'percent' }), bar = h('progress', { max: 1 }), detail = h('p', { class: 'mono sub' });
  const el = card(h('div', { class: 'between top' }, h('div', {}, sub(step ? `Step ${at + 1} of ${job.steps.length}` : 'Starting'), h('h2', { class: 'big' }, step ? step.title : 'Preparing')), percent), bar, detail,
    job.hint && banner('info', job.hint, 'warn'), job.prompt && banner('warning', job.prompt, 'warn'),
    (connect || job.choices.length > 0) && h('div', { class: 'buttons' }, connect && connectButton(), job.choices.map((c, i) => button(c.text, c.pick, { kind: i === 0 && !connect ? 'primary' : '' }))),
    !job.prompt && !job.cancellable && !job.replug && !job.waiting && banner('usb', 'The phone is being written. Do not unplug it and keep this page open.', 'warn'));
  const update = () => {
    const part = step?.progress ?? -1;
    percent.textContent = part >= 0 ? Math.floor(part * 100) + '%' : '';
    if (part >= 0) bar.value = part;
    else bar.removeAttribute('value');
    detail.textContent = step?.detail || '';
  };
  return { el, update };
}

function result(job, close) {
  const failed = job.steps.find((s) => s.state === 'failed');
  const good = job.success;
  const el = h('section', { class: 'card result ' + (good ? 'good' : 'bad') }, h('em', {}, icon(good ? 'check' : 'cross')), gap(
    h('h2', { class: 'big' }, good ? 'Finished' : failed ? 'Stopped at ' + failed.title : 'Stopped'),
    good ? sub(job.note) : [h('p', {}, job.error), sub('Everything that happened is saved in the session log.')],
    h('div', { class: 'buttons' }, good ? button('Back to overview', () => close('home'), { kind: 'primary' })
      : [S.retry && button('Retry from the start', S.retry, { kind: 'primary' }), !phoneReady(app.phones.info) && connectButton(''), button('Save logs', saveLogs)])));
  return { el: good && S.backupJob ? gap(el, savedBackupCard()) : el, update() {} };
}

export function jobView(root, close) {
  const { job } = S, key = shape(job);
  if (built?.job !== job) {
    const log = h('pre', { class: 'mono', tabIndex: 0 });
    built = { job, key: '', lines: 0, log, head: h('div'), now: h('div'), steps: h('ol', { class: 'steps' }) };
    root.replaceChildren(built.head, built.now, h('div', { class: 'two job' }, card(built.steps),
      h('section', { class: 'card log' }, h('div', { class: 'between' }, section('Log'), button('Copy log', () => navigator.clipboard.writeText(job.lines.join('\n')))), log)));
  }
  if (key !== built.key) {
    built.key = key;
    built.head.replaceChildren(header(job.title, job.running ? 'Keep the phone connected.' : job.success ? 'Done.' : 'Stopped.',
      job.running ? button(job.cancelled ? 'Cancelling' : 'Cancel', () => job.cancel(), { enabled: job.cancellable && !job.cancelled }) : button('Close', () => close(''))));
    built.view = job.running ? current(job) : result(job, close);
    built.now.replaceChildren(built.view.el);
    built.steps.replaceChildren(...job.steps.map((s, i) => h('li', { class: s.state }, h('em', {}, s.state === 'done' ? icon('check') : s.state === 'failed' ? icon('cross') : String(i + 1)),
      h('span', {}, h('strong', {}, s.title), s.state !== 'running' && s.detail && h('small', {}, s.detail)))));
  }
  built.view.update();
  const { log } = built, follow = log.scrollTop + log.clientHeight >= log.scrollHeight - 40;
  for (; built.lines < job.lines.length; built.lines++) {
    const line = job.lines[built.lines];
    log.append(h('span', { class: line.startsWith('Error') ? 'bad' : '' }, line + '\n'));
  }
  if (follow) log.scrollTop = log.scrollHeight;
}

export const leaveJobView = () => (built = null);

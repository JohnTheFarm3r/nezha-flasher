// A running task with its steps and log. The page shows it, flows.js drives it.

export class JobError extends Error {}

export class Job {
  constructor(title, onChange = () => {}, diag = () => {}) {
    Object.assign(this, { title, onChange, diag, steps: [], lines: [], hint: '', replug: false, waiting: false, prompt: '', choices: [], error: '', note: '' });
    this.running = true;
    this.success = false;
    this.cancellable = true;
    this.abort = new AbortController();
  }

  get cancelled() {
    return this.abort.signal.aborted;
  }

  step(title) {
    this.steps.push({ title, detail: '', state: 'pending', progress: -1 });
    return this.steps.length - 1;
  }

  set(step, values) {
    Object.assign(this.steps[step], values);
    this.onChange();
  }

  begin(step, detail = '') {
    this.diag(`Step: ${this.steps[step].title}`);
    this.set(step, { state: 'running', detail, progress: -1 });
  }

  progress(step, part, detail = '') {
    this.set(step, { progress: part < 0 ? -1 : Math.min(1, part), detail });
  }

  done(step, detail = '') {
    this.set(step, { state: 'done', detail });
  }

  skip(step, detail = '') {
    this.set(step, { state: 'skipped', detail });
  }

  failStep(step, detail = '') {
    this.set(step, { state: 'failed', detail });
  }

  log(line) {
    this.lines.push(line);
    this.diag('  ' + line);
    this.onChange();
  }

  setHint(text, replug = false) {
    if (text && text !== this.hint) this.diag('Shown: ' + text);
    this.hint = text;
    this.replug = replug;
    this.onChange();
  }

  // From here on the phone is written, so the job can no longer be cancelled.
  lock() {
    this.check();
    this.cancellable = false;
    this.onChange();
  }

  check() {
    if (this.cancelled) throw new JobError('Cancelled');
  }

  cancel() {
    if (this.cancellable) this.abort.abort();
    this.onChange();
  }

  // Resolves with the index of the button the user picks.
  ask(message, choices) {
    this.diag('Asked: ' + message);
    return new Promise((resolve) => {
      this.prompt = message;
      this.choices = choices.map((text, i) => ({
        text,
        pick: () => {
          this.prompt = '';
          this.choices = [];
          this.diag('Picked: ' + text);
          this.onChange();
          resolve(i);
        },
      }));
      this.onChange();
    });
  }

  finish(error = '', note = '') {
    for (const s of this.steps) if (s.state === 'running') s.state = error ? 'failed' : 'done';
    if (error) this.lines.push('Error: ' + error);
    this.diag(error ? 'Job failed: ' + error : 'Job finished' + (note ? ': ' + note : ''));
    Object.assign(this, { running: false, success: !error, error, note, hint: '', prompt: '', choices: [], waiting: false });
    this.onChange();
  }
}

// The animated background: contour lines that drift slowly, with light running along them. It is drawn by the graphics
// card from a worker, so it does not take time from the page while that talks to the phone.

const VERTEX = `#version 300 es
void main() { gl_Position = vec4(vec2(gl_VertexID == 1 ? 3 : -1, gl_VertexID == 2 ? 3 : -1), 0, 1); }`;

const FRAGMENT = `#version 300 es
precision highp float;
uniform vec2 size;
uniform vec2 pointer;
uniform float time;
out vec4 color;

vec2 hash(vec2 p) {
  p = vec2(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)));
  return -1.0 + 2.0 * fract(sin(p) * 43758.5453);
}

float noise(vec2 p) {
  vec2 i = floor(p), f = fract(p), u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
  return mix(mix(dot(hash(i), f), dot(hash(i + vec2(1, 0)), f - vec2(1, 0)), u.x),
             mix(dot(hash(i + vec2(0, 1)), f - vec2(0, 1)), dot(hash(i + vec2(1, 1)), f - vec2(1, 1)), u.x), u.y);
}

void main() {
  vec2 p = (gl_FragCoord.xy - 0.5 * size) / 900.0;
  float t = time * 0.035;
  vec2 warp = vec2(noise(p * 1.1 + vec2(t, 3.0)), noise(p * 1.1 + vec2(7.0, -t)));
  float height = noise(p * 1.25 + warp * 1.5 + vec2(0.0, t * 0.6)) + 0.25 * noise(p * 3.1 - warp + t);

  // The pointer lifts the ground a little.
  float near = exp(-dot(p - pointer, p - pointer) * 9.0);
  height += near * 0.10;

  float level = height * 15.0, distance = abs(fract(level) - 0.5), line = 1.0 - smoothstep(0.0, fwidth(level) * 1.3, distance);
  float halo = exp(-distance * 9.0);

  // Light that runs along the lines.
  float way = noise(p * 0.9 - warp * 0.8 + 11.0) * 5.0 + floor(level) * 0.37 - time * 0.11;
  float pulse = pow(0.5 + 0.5 * sin(way * 6.2832), 14.0);

  float ridge = smoothstep(-0.35, 0.55, height);
  vec3 teal = vec3(0.204, 0.827, 0.690), blue = vec3(0.16, 0.42, 0.78);
  vec3 tint = mix(blue, teal, smoothstep(-0.25, 0.3, height + warp.x * 0.5));
  vec3 c = vec3(0.039, 0.043, 0.051) + tint * ridge * 0.045;
  c += tint * line * (0.10 + 0.10 * ridge + 0.14 * near);
  c += mix(tint, vec3(0.8, 1.0, 0.95), 0.35) * pulse * (line * 0.5 + halo * 0.07);

  // Fine grain, so the dark gradients show no steps.
  c += (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 160.0;
  color = vec4(c, 1);
}`;

const FRAME = 1000 / 30;

function paint(canvas) {
  const gl = canvas.getContext('webgl2', { alpha: false, antialias: false, powerPreference: 'low-power' });
  if (!gl) return null;
  const program = gl.createProgram();
  for (const [type, source] of [[gl.VERTEX_SHADER, VERTEX], [gl.FRAGMENT_SHADER, FRAGMENT]]) {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    gl.attachShader(program, shader);
  }
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) return null;
  gl.useProgram(program);
  const at = (name) => gl.getUniformLocation(program, name), size = at('size'), pointer = at('pointer'), time = at('time');
  return (seconds, x, y) => {
    gl.viewport(0, 0, canvas.width, canvas.height);
    gl.uniform2f(size, canvas.width, canvas.height);
    gl.uniform2f(pointer, x, y);
    gl.uniform1f(time, seconds);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
  };
}

// In the worker.
function run() {
  let canvas, draw, still = false, hidden = false, last = 0, seconds = 40, timer = 0;
  const to = { x: 9, y: 9 }, now = { x: 9, y: 9 };
  const frame = (ms) => {
    timer = 0;
    if (ms - last >= FRAME - 2) {
      seconds += Math.min(ms - last, 100) / 1000;
      last = ms;
      now.x += (to.x - now.x) * 0.08;
      now.y += (to.y - now.y) * 0.08;
      draw(seconds, now.x, now.y);
    }
    next();
  };
  const next = () => {
    if (!still && !hidden && !timer) timer = requestAnimationFrame(frame);
  };
  self.onmessage = ({ data }) => {
    if (data.canvas) {
      canvas = data.canvas;
      draw = paint(canvas);
      if (draw) self.postMessage('ready');
      canvas.addEventListener('webglcontextlost', () => self.close());
    }
    if (!draw) return;
    if (data.width) {
      canvas.width = data.width;
      canvas.height = data.height;
      draw(seconds, now.x, now.y);
    }
    if (data.pointer) {
      if (to.x === 9) Object.assign(now, { x: data.pointer[0], y: data.pointer[1] });
      [to.x, to.y] = data.pointer;
    }
    if ('still' in data) still = data.still;
    if ('hidden' in data) hidden = data.hidden;
    next();
  };
}

// On the page. Without WebGL the background stays plain.
export function startBackground() {
  const canvas = document.createElement('canvas');
  if (!canvas.transferControlToOffscreen || !window.Worker) return;
  canvas.id = 'background';
  canvas.setAttribute('aria-hidden', 'true');
  document.body.prepend(canvas);
  const worker = new Worker('background.js', { type: 'module' });
  worker.onmessage = () => canvas.classList.add('on');
  worker.onerror = () => canvas.remove();
  const calm = matchMedia('(prefers-reduced-motion: reduce)');
  const area = () => ({ width: Math.max(1, innerWidth), height: Math.max(1, innerHeight) });
  const off = canvas.transferControlToOffscreen();
  worker.postMessage({ canvas: off, ...area(), still: calm.matches, hidden: document.hidden }, [off]);
  addEventListener('resize', () => worker.postMessage(area()));
  addEventListener('pointermove', (e) => worker.postMessage({ pointer: [(e.clientX - innerWidth / 2) / 900, (innerHeight / 2 - e.clientY) / 900] }), { passive: true });
  calm.addEventListener('change', () => worker.postMessage({ still: calm.matches }));
  document.addEventListener('visibilitychange', () => worker.postMessage({ hidden: document.hidden }));
}

if (typeof document === 'undefined' && typeof self !== 'undefined') run();

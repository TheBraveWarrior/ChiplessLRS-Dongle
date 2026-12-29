/* The picture behind the page: the FPV simulator of docs/overview.svg, as a world to fly through.
 * The binding phrase decides where the gates stand, flashing turns the sunset into the blue hour,
 * and a connected dongle flies. It is decoration: without WebGL the background is plain. */
import { md5 } from "./settings.js";

const COURSE = 32, SEEN = 8;           /* gates until the course repeats, and gates in sight */
const APART = 15, WIDE = 2.1, TALL = 3.3; /* between gates, half the opening, height */

const SHADER = `
precision highp float;
uniform vec2 size, vanish, turn, craft;
uniform float time, flight, scale, front, lit, narrow, aim, flash;
uniform vec3 gates[${SEEN}]; /* to the right, ahead, how visible */

const float LENS = 0.72;

float hash(float n) { return fract(sin(n * 127.1) * 43758.5453); }
float hash2(vec2 p) {
  vec3 q = fract(vec3(p.xyx) * 0.1031);
  q += dot(q, q.yzx + 33.33);
  return fract((q.x + q.y) * q.z);
}
/* Mountains of straight lines between random heights. */
float ridge(float x, float seed, float low, float high) {
  float i = floor(x), a = hash(i + seed), b = hash(i + 1.0 + seed);
  a = mod(i, 2.0) < 0.5 ? a * 0.45 : 0.55 + a * 0.45;
  b = mod(i + 1.0, 2.0) < 0.5 ? b * 0.45 : 0.55 + b * 0.45;
  return mix(low, high, mix(a, b, fract(x)));
}
/* Grid lines that keep their brightness when they get thinner than a pixel. */
float lines(float x, float width, float blur) {
  float away = abs(fract(x - 0.5) - 0.5);
  return smoothstep(width + blur, max(width - blur, 0.0), away) * min(1.0, 2.0 * width / max(blur, 0.0001) + 0.12);
}
vec3 three(vec3 low, vec3 middle, vec3 high, float x) {
  return x < 0.45 ? mix(low, middle, x / 0.45) : mix(middle, high, min((x - 0.45) / 0.55, 1.0));
}

void main() {
  vec2 p = gl_FragCoord.xy / scale;
  vec2 q = p / size;
  float unit = min(size.y, size.x * 1.35);
  vec2 view = (p - vanish * size) / unit;
  float cross_ = length(view);
  vec2 level = view;
  float c = cos(turn.x), s = sin(turn.x);
  view = vec2(c * view.x - s * view.y, s * view.x + c * view.y);
  view.y += turn.y;
  float pixel = 1.0 / unit;

  float dusk = smoothstep(0.0, 1.0, front);
  float up = view.y;
  vec3 sky = mix(
    three(vec3(1.00, 0.70, 0.36), vec3(0.76, 0.27, 0.49), vec3(0.165, 0.165, 0.47), up / 0.62),
    three(vec3(0.52, 0.88, 1.00), vec3(0.12, 0.42, 0.82), vec3(0.045, 0.09, 0.33), up / 0.62), dusk);
  vec3 color = sky;

  if (up > 0.0) {
    vec2 cell = floor(view * 70.0), at = fract(view * 70.0) - 0.5;
    float star = step(0.985, hash2(cell + 400.0)) * smoothstep(0.16, 0.0, length(at));
    color += star * smoothstep(0.22, 0.6, up) * (0.55 + 0.45 * sin(time * 2.0 + hash2(cell) * 40.0)) * vec3(0.73, 0.77, 1.0);

    float side = view.x + craft.x * 0.004;
    float sun = length(vec2(side - 0.15, up - 0.125));
    vec3 disc = mix(vec3(1.0, 0.89, 0.60), vec3(0.90, 0.98, 1.0), dusk);
    color += disc * exp(-sun * 6.5) * 0.42;
    color = mix(color, disc, smoothstep(0.092 + pixel, 0.092 - pixel, sun));

    vec3 haze = mix(vec3(1.0, 0.56, 0.44), vec3(0.42, 0.78, 1.0), dusk);
    float back = ridge(side * 5.2 + 3.0, 7.0, 0.035, 0.165);
    vec3 far = mix(vec3(0.60, 0.22, 0.47), vec3(0.11, 0.32, 0.68), dusk);
    color = mix(color, mix(haze, far, 0.55 + 0.45 * smoothstep(0.0, 0.16, up)), smoothstep(pixel, -pixel, up - back));
    float x = side * 3.1 + craft.x * 0.006 + 0.4;
    float near = ridge(x, 31.0, 0.012, 0.150);
    float slope = ridge(x + 0.02, 31.0, 0.012, 0.150) - near; /* one side of each peak is in the light */
    vec3 rock = mix(vec3(0.357, 0.165, 0.431), vec3(0.07, 0.17, 0.43), dusk) * (slope < 0.0 ? 0.82 : 1.12);
    color = mix(color, mix(mix(rock, haze, 0.28), rock, smoothstep(0.0, 0.10, up)), smoothstep(pixel, -pixel, up - near));
  } else {
    float away = craft.y / max(-up, 0.0006);          /* 1 is LENS ahead */
    vec2 ground = vec2(craft.x + view.x * away, flight + LENS * away);
    vec2 blur = vec2(away, LENS * away * away / craft.y) * pixel;
    float below = clamp(-level.y / vanish.y * unit / size.y, 0.0, 1.0);
    float reach = 1.0 - front;
    float done = front > 1.0 ? 1.0 : smoothstep(reach - 0.01, reach + 0.01, below) * step(0.0001, front);
    vec3 earth = mix(mix(vec3(0.07, 0.04, 0.17), vec3(0.25, 0.12, 0.38), exp(up * 7.0)), mix(vec3(0.02, 0.05, 0.17), vec3(0.06, 0.20, 0.46), exp(up * 7.0)), done);
    vec3 neon = mix(vec3(1.0, 0.37, 0.69), vec3(0.32, 0.86, 1.0), done);
    float grid = max(lines(ground.x / 1.5, 0.013, blur.x / 1.5), lines(ground.y / 1.9, 0.011, blur.y / 1.9));
    float glow = exp(-abs(fract(ground.x / 1.5 - 0.5) - 0.5) * 22.0) + exp(-abs(fract(ground.y / 1.9 - 0.5) - 0.5) * 26.0);
    float fade = exp(-away * 0.012);
    color = earth + neon * (grid * 0.80 + glow * 0.10 * exp(-away * 0.10)) * fade;
    for (int i = 0; i < ${SEEN}; i++) {
      vec2 to = abs(vec2(ground.x - gates[i].x, ground.y - flight - gates[i].y));
      color += vec3(0.10, 0.89, 1.0) * 0.26 * gates[i].z * exp(-to.y * 1.1 - max(to.x - ${WIDE.toFixed(1)}, 0.0) * 1.3);
    }
    color = mix(sky, color, exp(-away * 0.0045));
    float writing = step(0.001, front) * step(front, 1.0), edge = abs(below - reach);
    color += vec3(0.75, 0.95, 1.0) * writing * (exp(-edge * 300.0) + exp(-edge * 28.0) * 0.35);
  }
  color += mix(vec3(1.0, 0.72, 0.42), vec3(0.6, 0.92, 1.0), dusk) * exp(-abs(up) * 34.0) * 0.30;

  /* The gates, far ones first. */
  for (int i = ${SEEN - 1}; i >= 0; i--) {
    vec3 gate = gates[i];
    if (gate.y < 0.12) continue;
    float t = gate.y / LENS;
    vec2 at = vec2(craft.x + view.x * t - gate.x, craft.y + up * t);
    float soft = t * pixel, x = abs(at.x);
    float leg = length(vec2(x - ${WIDE.toFixed(1)}, max(max(at.y - ${TALL.toFixed(1)}, -at.y), 0.0)));
    float top = length(vec2(max(x - ${WIDE.toFixed(1)}, 0.0), at.y - ${TALL.toFixed(1)}));
    float d = min(leg, top);
    float along = leg < top ? at.y : at.x + ${(TALL + WIDE).toFixed(1)};
    float dash = smoothstep(0.23, 0.23 - soft - 0.01, abs(fract(along / 0.8) - 0.5));
    float body = smoothstep(0.20 + soft, 0.20 - soft, d);
    float stripe = smoothstep(0.062 + soft, 0.062 - soft, d) * dash;
    vec3 cyan = vec3(0.10, 0.89, 1.0) * (1.05 - 0.35 * smoothstep(0.08, 0.20, d));
    color += vec3(0.10, 0.80, 1.0) * exp(-max(d - 0.18, 0.0) * 3.2) * 0.30 * gate.z * step(0.0, at.y);
    color = mix(color, mix(cyan, vec3(1.0), stripe), body * gate.z);
  }
  color += vec3(0.4, 0.9, 1.0) * flash * 0.22;

  /* The crosshair of the simulator. */
  vec2 a = abs(level) * unit;
  float mark = max(step(9.0, a.x) * step(a.x, 27.0) * step(a.y, 1.2), max(step(cross_ * unit, 2.6), step(a.x, 1.2) * step(9.0, level.y * unit) * step(level.y * unit, 17.0)));
  color = mix(color, vec3(1.0), mark * aim);

  /* Into the night where the text is: on the left, or on a phone at the bottom. */
  vec3 night = mix(vec3(0.075, 0.062, 0.215), vec3(0.043, 0.063, 0.188), q.y);
  float clear = mix(smoothstep(0.26, 0.62, q.x), smoothstep(0.50, 0.70, q.y), narrow);
  color = mix(night, color, mix(0.05, 1.0, clear) * lit);
  color += (hash2(gl_FragCoord.xy + fract(time)) - 0.5) / 160.0; /* against banding */
  gl_FragColor = vec4(color, 1.0);
}`;

/* Only two bytes of a hash decide the course, so that a screenshot does not give the phrase away. */
function courseOf(phrase) {
  const [a, b] = md5(new TextEncoder().encode("picture of " + phrase));
  let seed = a << 8 | b;
  return Array.from({ length: COURSE }, () => {
    seed = (Math.imul(seed, 214013) + 2531011) & 0x7fffffff;
    return ((seed >> 16) / 0x7fff - 0.5) * 9;
  });
}

export function createScene(canvas, { onGate } = {}) {
  const idle = { phrase() {}, progress() {}, brightness() {}, steer() {} };
  const gl = canvas.getContext("webgl", { alpha: false, antialias: false, powerPreference: "low-power" });
  if (!gl) return idle;
  const program = gl.createProgram();
  for (const [type, source] of [[gl.VERTEX_SHADER, "attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }"], [gl.FRAGMENT_SHADER, SHADER]]) {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    gl.attachShader(program, shader);
  }
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
    console.warn("No picture:", gl.getAttachedShaders(program).map((s) => gl.getShaderInfoLog(s)).join("\n"));
    return idle;
  }
  gl.useProgram(program);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  const corner = gl.getAttribLocation(program, "p");
  gl.enableVertexAttribArray(corner);
  gl.vertexAttribPointer(corner, 2, gl.FLOAT, false, 0, 0);
  const where = Object.fromEntries(["size", "vanish", "turn", "craft", "time", "flight", "scale", "front", "lit", "narrow", "aim", "flash", "gates"]
    .map((name) => [name, gl.getUniformLocation(program, name)]));

  const still = matchMedia("(prefers-reduced-motion: reduce)");
  const REPEAT = APART * COURSE;
  let course = courseOf(""), wanted = course, frame = 0, last = 0, clock = 0;
  let flight = APART * 0.35, speed = 6, x = course[1], height = 1.9, roll = 0, pitch = 0;
  let front = 0, frontTo = 0, lit = 1, litTo = 1, aim = 0, flash = 0, sticks = null, mouse = [0, 0];
  const gate = (i) => course[((i % COURSE) + COURSE) % COURSE];

  /* Without a joystick the craft follows the course by itself: from gate to gate, leaning into the turns. */
  function autopilot() {
    const at = flight / APART, i = Math.floor(at), part = at - i, turn = gate(i + 1) - gate(i);
    return { x: gate(i) + turn * (0.5 - Math.cos(part * Math.PI) / 2), lean: turn * Math.sin(part * 2 * Math.PI) * 0.045 };
  }

  function draw(now) {
    frame = 0;
    const passed = Math.min((now - last) / 1000, 0.05), moving = !still.matches;
    last = now;
    const ease = (from, to, rate) => moving ? from + (to - from) * (1 - Math.exp(-rate * passed)) : to;
    const scale = Math.min(devicePixelRatio, 1.5), width = innerWidth, tall = innerHeight, small = width < 800;
    if (canvas.width !== Math.round(width * scale) || canvas.height !== Math.round(tall * scale)) {
      canvas.width = Math.round(width * scale);
      canvas.height = Math.round(tall * scale);
      gl.viewport(0, 0, canvas.width, canvas.height);
    }
    course = course.map((v, i) => ease(v, wanted[i], 5));
    front = ease(front, frontTo, 5);
    lit = ease(lit, litTo, 5);
    aim = ease(aim, sticks ? 0.9 : 0, 5);
    flash = ease(flash, 0, 5);
    if (moving) {
      clock += passed;
      const before = Math.floor(flight / APART);
      speed = ease(speed, sticks ? 2 + (sticks.throttle + 1) * 9 : 7, 2.5);
      flight += speed * passed;
      if (sticks) {
        x = Math.max(-8, Math.min(8, x + (sticks.roll * 0.75 + sticks.yaw * 0.35) * speed * passed));
        height = ease(height, 1.9 - sticks.pitch * 1.3, 4);
        roll = ease(roll, -sticks.roll * 0.55, 9);
        pitch = ease(pitch, -sticks.pitch * 0.12, 9);
      } else {
        const auto = autopilot();
        x = ease(x, auto.x, 6);
        height = ease(height, 1.9, 3);
        roll = ease(roll, -auto.lean - mouse[0] * 0.05, 4);
        pitch = ease(pitch, -mouse[1] * 0.03, 4);
      }
      const reached = Math.floor(flight / APART);
      if (sticks && reached !== before && Math.abs(x - gate(reached)) < WIDE && height < TALL) {
        flash = 1;
        onGate?.();
      }
      if (flight >= REPEAT) flight -= REPEAT;
    } else {
      x = autopilot().x;
    }
    const seen = [];
    for (let k = 1; k <= SEEN; k++) {
      const i = Math.floor(flight / APART) + k, ahead = i * APART - flight;
      seen.push(gate(i), ahead, Math.min(1, (SEEN * APART - ahead) / 25));
    }
    gl.uniform3fv(where.gates, seen);
    gl.uniform2f(where.size, width, tall);
    gl.uniform2f(where.vanish, small ? 0.5 : 0.69, small ? 0.78 : 0.53);
    gl.uniform2f(where.turn, roll, pitch);
    gl.uniform2f(where.craft, x, height);
    for (const [name, value] of Object.entries({ time: clock, flight, scale, front, lit, aim, flash, narrow: small ? 1 : 0 }))
      gl.uniform1f(where[name], value);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    if (moving) request();
  }
  function request() {
    if (!frame) frame = requestAnimationFrame(draw);
  }
  addEventListener("resize", request);
  addEventListener("pointermove", (event) => {
    if (event.pointerType === "mouse") mouse = [event.clientX / innerWidth * 2 - 1, 1 - event.clientY / innerHeight * 2];
  }, { passive: true });
  still.addEventListener("change", request);
  request();

  return {
    phrase(text) {
      wanted = courseOf(text);
      request();
    },
    /* 0: sunset. 1 and more: blue hour. */
    progress(part) {
      frontTo = part >= 1 ? 1.1 : part;
      request();
    },
    brightness(level) {
      if (level === litTo) return;
      litTo = level;
      request();
    },
    /* Roll, pitch, throttle and yaw from -1 to 1, or null without a joystick. */
    steer(positions) {
      sticks = positions;
    },
  };
}

import * as library from "./vendor/esptool-js-0.8.1.js";
import { enterFlashingMode, flash, PORT_FILTERS, runsJoystick, UserError } from "./flash.js";
import { createScene } from "./scene.js";
import { phraseToUid } from "./settings.js";

const $ = (id) => document.getElementById(id);
const installing = () => $("form").elements.mode.value === "install";
let flown = 0;
const scene = createScene($("scene"), {
  onGate() { $("flown").textContent = ++flown; },
});
let busy = false;

/* idle, working, writing, ready (for "Continue"), done, flying: the board drawing and the colors follow. */
function state(name) {
  document.body.dataset.state = name;
}
/* After flashing, trying it out is the next step, and flashing again only the second choice. */
function offerFlight(offer) {
  $("try").hidden = !offer;
  $("start").classList.toggle("quiet", offer);
  $("start").textContent = offer ? "Flash again" : "Connect and flash";
}
function showProgress(part) {
  $("progress").hidden = part === 0;
  $("progress").value = part;
  $("percent").textContent = part > 0 && part < 1 ? `${Math.floor(part * 100)}%` : "";
  $("fill").style.setProperty("--part", part);
  document.querySelector(".board").classList.toggle("written", part === 1);
  scene.progress(part);
}

function status(text, kind = "") {
  $("status").textContent = text;
  $("status").className = `notice ${kind}`;
  $("status").hidden = false;
}
function log(text) {
  $("log").textContent += text + "\n";
}
function setBusy(value) {
  busy = value;
  for (const control of $("form").querySelectorAll("input, #start")) control.disabled = value;
}
function showMode() {
  for (const part of document.querySelectorAll("[data-mode]"))
    part.hidden = part.dataset.mode !== $("form").elements.mode.value;
}

/* The firmware comes from this site, because GitHub does not let pages load release files. */
async function download(name) {
  const response = await fetch(`firmware/${name}`, { cache: "no-cache" });
  if (!response.ok) throw new UserError("The firmware could not be loaded. Check your internet connection and try again.");
  return new Uint8Array(await response.arrayBuffer());
}
async function loadFirmware() {
  const sums = new TextDecoder().decode(await download("SHA256SUMS"));
  const [full, app] = await Promise.all(["full", "app"].map(async (kind) => {
    const name = `ChiplessLRS-Dongle-${kind}.bin`;
    const data = await download(name);
    const hash = new Uint8Array(await crypto.subtle.digest("SHA-256", data));
    const hex = Array.from(hash, (byte) => byte.toString(16).padStart(2, "0")).join("");
    if (!sums.split("\n").some((line) => line.trim() === `${hex}  ${name}`))
      throw new UserError("The downloaded firmware is damaged. Reload the page and try again.");
    return data;
  }));
  return { full, app };
}

function confirmBoard(problem) {
  $("confirm-text").textContent = problem;
  $("confirm").hidden = false;
  $("confirm-no").focus();
  return new Promise((resolve) => {
    const answer = (go) => () => { $("confirm").hidden = true; resolve(go); };
    $("confirm-yes").onclick = answer(true);
    $("confirm-no").onclick = answer(false);
  });
}

async function start() {
  const phrase = $("phrase").value;
  if (installing() && !phrase.trim()) {
    phraseMessage("Enter your binding phrase first.");
    $("phrase").focus();
    return;
  }
  const settings = installing() ? { uid: phraseToUid(phrase), telemetry: $("telemetry").checked } : null;
  $("log").textContent = "";
  showProgress(0);
  state("working");
  offerFlight(false);
  setBusy(true);
  try {
    status("Choose the port of the board.");
    let port;
    try {
      /* First, because the browser only shows its list right after a click. */
      port = await navigator.serial.requestPort({ filters: PORT_FILTERS });
    } catch {
      throw new UserError("No port was chosen. If the board is not in the list, try another USB cable: some only charge.");
    }
    if (runsJoystick(port)) {
      status("Restarting the board for flashing…");
      await enterFlashingMode(port);
      $("start").textContent = "Continue";
      state("ready");
      status("The board is ready for flashing and now has another port. Click “Continue” and choose “USB JTAG/serial debug unit”.");
      return;
    }
    status("Loading the firmware…");
    const firmware = await loadFirmware();
    const restarted = await flash({
      port, firmware, settings, library, status, log, confirmBoard,
      progress(part) {
        state("writing");
        showProgress(Math.min(part, 0.99)); /* the rest is the verification */
      },
    });
    showProgress(1);
    state("done");
    offerFlight(true);
    status(restarted ? "Done. Unplug the board, plug it in again and switch on the transmitter."
      : "Written and verified. Unplug the board and plug it in again to start it.", "done");
  } catch (error) {
    log(String(error));
    showProgress(0);
    state("idle");
    status(error instanceof UserError ? error.message : `Something went wrong: ${error.message}`, "error");
  } finally {
    setBusy(false);
    if (!$("try").hidden) $("try").focus({ preventScroll: true });
  }
}

/* ---- Sticks ---- */

const TRAVEL = 78;
function drawing(parent, name, attributes) {
  const element = document.createElementNS("http://www.w3.org/2000/svg", name);
  for (const [key, value] of Object.entries(attributes)) element.setAttribute(key, value);
  parent.append(element);
  return element;
}
function stick(id) {
  const group = $(id);
  drawing(group, "rect", { class: "gate", x: -106, y: -106, width: 212, height: 212, rx: 26 });
  drawing(group, "path", { class: "cross", d: "M-90 0H90M0 -90V90" });
  const trail = drawing(group, "polyline", { class: "trail" });
  const arm = drawing(group, "line", { class: "arm", x1: 0, y1: 0, x2: 0, y2: 0 });
  const knob = drawing(group, "circle", { class: "knob", r: 19 });
  const points = [];
  return (x, y) => {
    const at = [x * TRAVEL, -y * TRAVEL];
    points.push(at.map((v) => v.toFixed(1)).join());
    if (points.length > 40) points.shift();
    trail.setAttribute("points", points.join(" "));
    arm.setAttribute("x2", at[0]);
    arm.setAttribute("y2", at[1]);
    knob.setAttribute("cx", at[0]);
    knob.setAttribute("cy", at[1]);
  };
}
const left = stick("stick-left"), right = stick("stick-right");
const switches = ["AUX1", "AUX2", "AUX3", "AUX4"].map((name) => {
  const row = document.createElement("div"), track = document.createElement("span"), bar = document.createElement("b");
  track.className = "track";
  track.append(bar);
  row.append(name, track);
  $("switches").append(row);
  return bar;
});
/* The axes in the order of the README: roll, pitch, throttle, yaw, AUX1 to AUX4. Sticks as in mode 2. */
let flying = false;
function showSticks() {
  const pad = navigator.getGamepads().find((p) => p && /chipless|303a.*4005/i.test(p.id));
  if (!!pad !== flying) {
    flying = !!pad;
    $("gamepad-hint").hidden = flying;
    $("gamepad-found").hidden = !flying;
    if (!pad) scene.steer(null);
    if (!busy) {
      state(flying ? "flying" : "idle");
    }
  }
  if (pad) {
    const [roll = 0, pitch = 0, throttle = 0, yaw = 0, ...aux] = pad.axes;
    scene.steer({ roll, pitch, throttle, yaw });
    left(yaw, throttle);
    right(roll, pitch);
    switches.forEach((bar, i) => bar.style.setProperty("--part", ((aux[i] ?? -1) + 1) / 2));
  }
  requestAnimationFrame(showSticks);
}

/* ---- Page ---- */

/* The picture is bright behind the title and the sticks, and steps back behind instructions. */
function showLight() {
  const { top } = $("fly").getBoundingClientRect(), { state } = document.body.dataset;
  const title = Math.max(0, 1 - scrollY / (innerHeight * 0.7));
  const sticks = Math.max(0, 1 - Math.max(0, top) / (innerHeight * 0.7)) * (state === "flying" ? 1 : 0.8);
  scene.brightness(Math.max(title, sticks, state === "writing" || state === "done" ? 0.5 : 0.07));
}
addEventListener("scroll", showLight, { passive: true });
addEventListener("resize", showLight);
new MutationObserver(showLight).observe(document.body, { attributeFilter: ["data-state"] });
showLight();

$("form").addEventListener("submit", (event) => {
  event.preventDefault();
  if (!busy) start();
});
for (const input of $("form").elements.mode) input.addEventListener("change", showMode);
$("show").addEventListener("change", () => { $("phrase").type = $("show").checked ? "text" : "password"; });
function phraseMessage(text) {
  $("phrase-warning").textContent = text;
  $("phrase-warning").hidden = !text;
}
$("phrase").addEventListener("input", () => {
  const { value } = $("phrase");
  phraseMessage(value === value.trim() ? "" : "The phrase starts or ends with a space. That counts as part of it.");
  scene.phrase(value);
});
function next() {
  if (installing() && !$("phrase").value.trim()) {
    phraseMessage("Enter your binding phrase first.");
    $("phrase").focus();
  } else {
    $("connect").scrollIntoView();
    $("start").focus({ preventScroll: true });
  }
}
$("next").addEventListener("click", next);
$("try").addEventListener("click", () => $("fly").scrollIntoView());
$("phrase").addEventListener("keydown", (event) => {
  if (event.key !== "Enter") return; /* the board has to be plugged in first */
  event.preventDefault();
  next();
});
window.addEventListener("beforeunload", (event) => { if (busy) event.preventDefault(); });
window.addEventListener("pageshow", showMode); /* browsers restore the choice after going back */

if (!navigator.serial) {
  $("unsupported").hidden = false;
  $("start").disabled = true;
}
if (navigator.getGamepads) showSticks();
fetch("firmware/version.txt").then((r) => r.ok ? r.text() : "").then((text) => {
  if (text) $("version").textContent = `Firmware of ${text.trim()}.`;
}).catch(() => {});

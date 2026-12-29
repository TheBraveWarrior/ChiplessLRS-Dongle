/* node --test web/test/*.test.js */
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import { flash, runsJoystick, enterFlashingMode, UserError } from "../flash.js";
import { imageWithSettings, md5, partitions, phraseToUid, settingsImage } from "../settings.js";

const release = (name) => new Uint8Array(readFileSync(new URL(`../../release/ChiplessLRS-Dongle-${name}.bin`, import.meta.url)));
const firmware = { full: release("full"), app: release("app") };
const UID = Uint8Array.of(0xa1, 0xb2, 0xc3, 0xd4);

/* The start of what ESP-IDF 6.2 makes of this file, with esp_idf_nvs_partition_gen generate x.csv x.bin 0x6000.
 * The rest is 0xff.
 *   key,type,encoding,value
 *   elrs,namespace,,
 *   uid,data,hex2bin,a1b2c3d4
 *   telemetry,data,u8,1 (or 0) */
const START = "feffffff00000000feffffffffffffffffffffffffffffffffffffff842dbab9aafe" + "ff".repeat(30) +
  "000101ff8a2aca65656c727300000000000000000000000001ffffffffffffff" +
  "014202008f843917756964000000000000000000000000000400ffffa1399bad" +
  "a1b2c3d4" + "ff".repeat(28) +
  "014801ffb910142a75696400000000000000000000000000040000000100ffff";
const TELEMETRY = {
  true: "010101ff9f04616274656c656d657472790000000000000001ffffffffffffff",
  false: "010101ff0104cbae74656c656d657472790000000000000000ffffffffffffff",
};

test("settings are what Espressif's tool generates", () => {
  for (const telemetry of [true, false]) {
    const expected = Buffer.alloc(0x6000, 0xff);
    Buffer.from(START + TELEMETRY[telemetry], "hex").copy(expected);
    assert.deepEqual(Buffer.from(settingsImage({ uid: UID, telemetry }, 0x6000)), expected);
  }
});

test("MD5 agrees with Node for every padding", () => {
  for (let n = 0; n < 200; n++) {
    const data = Uint8Array.from({ length: n }, (_, i) => i * 37 + n);
    assert.equal(Buffer.from(md5(data)).toString("hex"), createHash("md5").update(data).digest("hex"));
  }
});

test("the UID of a phrase", () => {
  assert.equal(Buffer.from(phraseToUid("my binding phrase")).toString("hex"), "5f40fe79");
  assert.equal(Buffer.from(phraseToUid("grüße 123")).toString("hex"), md5Of("grüße 123"));
});
const md5Of = (phrase) => createHash("md5").update(`-DMY_BINDING_PHRASE="${phrase}"`).digest("hex").slice(4, 12);

test("the released image takes the settings and nothing else changes", () => {
  assert.deepEqual(partitions(firmware.full.subarray(0x8000)).nvs, { offset: 0x9000, size: 0x6000 });
  const image = imageWithSettings(firmware.full, { uid: UID, telemetry: false });
  assert.deepEqual(image.subarray(0x9000, 0xf000), settingsImage({ uid: UID, telemetry: false }, 0x6000));
  assert.ok(Buffer.from(image.subarray(0, 0x9000)).equals(firmware.full.subarray(0, 0x9000)));
  assert.ok(Buffer.from(image.subarray(0xf000)).equals(firmware.full.subarray(0xf000)));
  assert.ok(Buffer.from(firmware.full.subarray(0x10000)).equals(firmware.app));
});

/* A board that remembers what was written to it. */
function board({ chip = "ESP32-S3", psram = 1, table = firmware.full.subarray(0x8000, 0x8c00), refuses } = {}) {
  const seen = { writes: [], registers: [], closed: 0 };
  class Transport { async disconnect() { seen.closed++; } }
  class ESPLoader {
    chip = { CHIP_NAME: chip, getPsramCap: async () => psram };
    async main() { if (refuses) throw new Error("no sync"); }
    async readFlash() { return table; }
    async writeFlash(options) { seen.writes.push(...options.fileArray); options.reportProgress(0, 1, 2); }
    async writeReg(address, value) { seen.registers.push([address, value]); }
  }
  return { seen, library: { Transport, ESPLoader } };
}
const run = (b, options = {}) => flash({
  port: {}, firmware, settings: { uid: UID, telemetry: false }, library: b.library,
  status() {}, progress() {}, log() {}, confirmBoard: async () => false, ...options,
});

test("a new installation writes everything, then restarts", async () => {
  const b = board();
  assert.equal(await run(b), true);
  assert.equal(b.seen.writes.length, 1);
  assert.equal(b.seen.writes[0].address, 0);
  assert.deepEqual(b.seen.registers[0], [0x6000812c, 0]);
  assert.deepEqual(b.seen.registers[3], [0x60008098, 0xd0000102]);
  assert.equal(b.seen.closed, 1);
});

test("an update writes only the app", async () => {
  const b = board();
  await run(b, { settings: null });
  assert.deepEqual(b.seen.writes.map((f) => [f.address, f.data.length]), [[0x10000, firmware.app.length]]);
});

test("nothing is written to the wrong board, and the port is closed", async () => {
  const wrong = [
    [{ chip: "ESP32-C3" }, {}],
    [{ psram: 0 }, {}],
    [{ refuses: true }, {}],
    [{ table: new Uint8Array(0xc00).fill(0xff) }, { settings: null }],
  ];
  for (const [kind, options] of wrong) {
    const b = board(kind);
    await assert.rejects(run(b, options), UserError);
    assert.equal(b.seen.writes.length, 0);
    assert.equal(b.seen.closed, 1);
  }
});

test("the user can go on with an unknown PSRAM", async () => {
  const b = board({ psram: 0 });
  await run(b, { confirmBoard: async () => true });
  assert.equal(b.seen.writes.length, 1);
});

/* A serial port that answers each line with answer(line). */
function serial(answer) {
  let out;
  const lines = [];
  return {
    lines, closed: false,
    getInfo: () => ({ usbVendorId: 0x303a, usbProductId: 0x4005 }),
    async open() {
      this.readable = new ReadableStream({ start(c) { out = c; } });
      this.writable = new WritableStream({
        write(bytes) {
          const line = new TextDecoder().decode(bytes);
          lines.push(line);
          const reply = answer(line);
          if (reply) out.enqueue(new TextEncoder().encode(reply));
        },
      });
    },
    async close() { this.closed = true; },
  };
}

test("the running firmware is restarted for flashing", async () => {
  const port = serial((line) => line === "BOOTLOADER\n" ? "OK\n" : "");
  assert.ok(runsJoystick(port));
  await enterFlashingMode(port);
  assert.deepEqual(port.lines, ["\n", "BOOTLOADER\n"]);
  assert.ok(port.closed);
});

test("a silent board is reported", async () => {
  const port = serial(() => "");
  await assert.rejects(enterFlashingMode(port), UserError);
  assert.ok(port.closed);
});

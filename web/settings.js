/* The settings of the firmware as a flash image: what ELRSPHRASE and ELRSTLM store (elrs_uid.h,
 * elrs_c3.h), in the format of ESP-IDF's NVS library. The tests compare it with Espressif's tool. */

const SECTOR = 4096;
const SHIFTS = [[7, 12, 17, 22], [5, 9, 14, 20], [4, 11, 16, 23], [6, 10, 15, 21]];

/* Browsers have no MD5 of their own. */
export function md5(bytes) {
  const padded = new Uint8Array(((bytes.length + 8 >> 6) + 1) * 64);
  padded.set(bytes);
  padded[bytes.length] = 0x80;
  const view = new DataView(padded.buffer);
  view.setUint32(padded.length - 8, bytes.length * 8, true);
  const state = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476];
  for (let block = 0; block < padded.length; block += 64) {
    let [a, b, c, d] = state;
    for (let i = 0; i < 64; i++) {
      const round = i >> 4;
      const f = [b & c | ~b & d, d & b | ~d & c, b ^ c ^ d, c ^ (b | ~d)][round];
      const word = [i, 5 * i + 1, 3 * i + 5, 7 * i][round] % 16;
      const constant = Math.floor(Math.abs(Math.sin(i + 1)) * 2 ** 32);
      const sum = (a + f + constant + view.getUint32(block + 4 * word, true)) | 0;
      const shift = SHIFTS[round][i % 4];
      [a, d, c, b] = [d, c, b, (b + (sum << shift | sum >>> 32 - shift)) | 0];
    }
    [a, b, c, d].forEach((v, i) => { state[i] = (state[i] + v) | 0; });
  }
  const digest = new DataView(new ArrayBuffer(16));
  state.forEach((v, i) => digest.setInt32(4 * i, v, true));
  return new Uint8Array(digest.buffer);
}

/* Bytes 2 to 5 of the binding UID, which is all that the firmware keeps. */
export function phraseToUid(phrase) {
  return md5(new TextEncoder().encode(`-DMY_BINDING_PHRASE="${phrase}"`)).slice(2, 6);
}

/* zlib's crc32(data, 0xffffffff), as in NVS. */
function crc32(bytes) {
  let crc = 0;
  for (const byte of bytes) {
    crc ^= byte;
    for (let i = 0; i < 8; i++) crc = crc >>> 1 ^ (crc & 1 ? 0xedb88320 : 0);
  }
  return ~crc >>> 0;
}

export function settingsImage({ uid, telemetry }, size) {
  const image = new Uint8Array(size).fill(0xff);
  const view = new DataView(image.buffer);
  view.setUint32(0, 0xfffffffe, true); /* the page in use */
  view.setUint32(4, 0, true);
  image[8] = 0xfe; /* format version 2 */
  view.setUint32(28, crc32(image.subarray(4, 28)), true);

  let used = 0;
  function put(namespace, type, chunk, key, value, extra = []) {
    const at = 64 + 32 * used, span = 1 + Math.ceil(extra.length / 32);
    image.set([namespace, type, span, chunk], at);
    image.fill(0, at + 8, at + 24);
    image.set(new TextEncoder().encode(key), at + 8);
    image.set(value, at + 24);
    const entry = image.subarray(at, at + 32);
    view.setUint32(at + 4, crc32([...entry.subarray(0, 4), ...entry.subarray(8)]), true);
    image.set(extra, at + 32);
    for (let i = 0; i < span; i++, used++) image[32 + (used >> 2)] &= ~(1 << 2 * (used % 4)); /* written */
  }
  const checksum = new Uint8Array(new Uint32Array([crc32(uid)]).buffer);
  put(0, 0x01, 0xff, "elrs", [1]);
  put(1, 0x42, 0, "uid", [uid.length, 0, 0xff, 0xff, ...checksum], uid);
  put(1, 0x48, 0xff, "uid", [uid.length, 0, 0, 0, 1, 0]);
  put(1, 0x01, 0xff, "telemetry", [telemetry ? 1 : 0]);
  return image;
}

export const PARTITION_TABLE = 0x8000;
export const PARTITION_TABLE_SIZE = 0xc00;

/* { name: { offset, size } } of a partition table. */
export function partitions(table) {
  const view = new DataView(table.buffer, table.byteOffset, table.byteLength);
  const found = {};
  for (let at = 0; at + 32 <= table.length && view.getUint16(at, true) === 0x50aa; at += 32) {
    const name = new TextDecoder().decode(table.subarray(at + 12, at + 28)).replace(/\0.*$/s, "");
    found[name] = { offset: view.getUint32(at + 4, true), size: view.getUint32(at + 8, true) };
  }
  return found;
}

/* A copy of the full firmware image with the settings in their partition. */
export function imageWithSettings(full, settings) {
  const { nvs } = partitions(full.subarray(PARTITION_TABLE, PARTITION_TABLE + PARTITION_TABLE_SIZE));
  if (!nvs || nvs.size < 3 * SECTOR || nvs.offset + nvs.size > full.length)
    throw new Error("The firmware file has no place for the settings.");
  if (full.subarray(nvs.offset, nvs.offset + nvs.size).some((byte) => byte !== 0xff))
    throw new Error("The firmware file already has something where the settings belong.");
  const image = full.slice();
  image.set(settingsImage(settings, nvs.size), nvs.offset);
  return image;
}

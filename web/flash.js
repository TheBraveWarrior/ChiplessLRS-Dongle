/* Talking to the board: esptool-js does the flashing, this is what is special about the dongle. */
import { imageWithSettings, partitions, PARTITION_TABLE, PARTITION_TABLE_SIZE } from "./settings.js";

const ESPRESSIF = 0x303a;
const JOYSTICK_PID = 0x4005; /* the running firmware, see usb_joystick.c */

/* Boards with a second USB port have one of these chips behind it: WCH, Silicon Labs, FTDI. */
export const PORT_FILTERS = [ESPRESSIF, 0x1a86, 0x10c4, 0x0403].map((usbVendorId) => ({ usbVendorId }));

const OPTION1 = 0x6000812c; /* bit 0, FORCE_DOWNLOAD_BOOT, keeps the chip in flashing mode */
const WDTCONFIG0 = 0x60008098, WDTCONFIG1 = 0x6000809c, WDTWPROTECT = 0x600080b0, WDT_KEY = 0x50d83aa1;

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

/* An error whose text is meant for the user. */
export class UserError extends Error {}

export function runsJoystick(port) {
  const { usbVendorId, usbProductId } = port.getInfo();
  return usbVendorId === ESPRESSIF && usbProductId === JOYSTICK_PID;
}

/* The running firmware has the USB pins, so esptool's reset cannot reach the chip. Its BOOTLOADER
 * command restarts it for flashing, as another USB device that the user has to choose again. */
export async function enterFlashingMode(port) {
  try {
    await port.open({ baudRate: 115200 });
  } catch {
    throw new UserError("The port is in use. Close other programs that use the board, then try again.");
  }
  const reader = port.readable.getReader();
  const writer = port.writable.getWriter();
  const decoder = new TextDecoder();
  let text = "", gone = false;
  const reading = (async () => {
    try {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) break;
        text += decoder.decode(value, { stream: true });
      }
    } catch { /* the board left */ }
    gone = true;
  })();
  const accepted = () => gone || /^OK\r?$/m.test(text);
  try {
    /* End what may be left of an earlier line, and ignore the answer to that. */
    await writer.write(new TextEncoder().encode("\n"));
    await sleep(300);
    text = "";
    for (let attempt = 0; attempt < 4 && !accepted(); attempt++) {
      await writer.write(new TextEncoder().encode("BOOTLOADER\n"));
      for (let i = 0; i < 15 && !accepted(); i++) await sleep(100);
    }
  } catch { /* unplugged, or already restarting */
    gone = true;
  }
  const ok = accepted();
  await reader.cancel().catch(() => {});
  await reading;
  reader.releaseLock();
  writer.releaseLock();
  await port.close().catch(() => {});
  if (!ok) throw new UserError("The board did not answer. Unplug it, hold BOOT while you plug it in again, then try once more.");
}

/* Back to normal operation. The watchdog also restarts a chip that was put into flashing mode with
 * the BOOT button, which the usual reset over USB does not. */
async function restart(loader) {
  await loader.writeReg(OPTION1, 0, 1);
  await loader.writeReg(WDTWPROTECT, WDT_KEY);
  await loader.writeReg(WDTCONFIG1, 2000);
  await loader.writeReg(WDTCONFIG0, (1 << 31 | 5 << 28 | 1 << 8 | 2) >>> 0);
  await loader.writeReg(WDTWPROTECT, 0);
  await sleep(500);
}

/* What goes where. Without settings only the app is replaced. */
export function filesToWrite(firmware, settings) {
  if (settings) return [{ address: 0, data: imageWithSettings(firmware.full, settings) }];
  const { factory } = partitions(firmware.full.subarray(PARTITION_TABLE));
  return [{ address: factory.offset, data: firmware.app }];
}

/* firmware: { full, app }. settings: { uid, telemetry }, or null to keep those on the board.
 * confirmBoard(problem) asks whether to go on. Returns whether the board was restarted. */
export async function flash({ port, firmware, settings, library, status, progress, log, confirmBoard }) {
  const files = filesToWrite(firmware, settings);
  const transport = new library.Transport(port);
  const terminal = { clean() {}, write: log, writeLine: log };
  const loader = new library.ESPLoader({ transport, baudrate: 115200, romBaudrate: 115200, terminal });
  try {
    status("Connecting…");
    try {
      await loader.main();
    } catch (error) {
      log(String(error));
      throw new UserError("Could not connect. Unplug the board, hold BOOT while you plug it in again, then try once more.");
    }
    if (loader.chip.CHIP_NAME !== "ESP32-S3")
      throw new UserError(`This is an ${loader.chip.CHIP_NAME}. The firmware needs an ESP32-S3.`);
    if (await loader.chip.getPsramCap(loader) !== 1) {
      const go = await confirmBoard("This chip does not report 8 MB of built-in PSRAM. The firmware does not start without it.");
      if (!go) throw new UserError("Stopped. Nothing was written.");
    }
    if (!settings) {
      status("Checking what is on the board…");
      const table = await loader.readFlash(PARTITION_TABLE, PARTITION_TABLE_SIZE);
      const wanted = firmware.full.subarray(PARTITION_TABLE, PARTITION_TABLE + PARTITION_TABLE_SIZE);
      if (JSON.stringify(partitions(table)) !== JSON.stringify(partitions(wanted)))
        throw new UserError("There is no matching firmware on this board to update. Use a new installation instead. Nothing was written.");
    }
    status("Writing. Do not unplug the board…");
    try {
      await loader.writeFlash({
        fileArray: files, flashMode: "keep", flashFreq: "keep", flashSize: "keep",
        eraseAll: false, compress: true,
        reportProgress: (_file, written, total) => progress(written / total),
      });
    } catch (error) {
      log(String(error));
      throw new UserError("Writing failed, and the board may not start now. Hold BOOT while you plug it in again, then do a new installation.");
    }
    try {
      await restart(loader);
      return true;
    } catch (error) { /* the connection may end with the restart */
      log(String(error));
      return false;
    }
  } finally {
    await transport.disconnect().catch(() => {});
  }
}

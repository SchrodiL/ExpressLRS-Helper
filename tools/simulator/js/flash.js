// Flash the assets partition over WebSerial.
//
// The theme lives in its own data partition, so writing a theme never touches
// the application: only 0x360000..0x400000 is erased and rewritten. A device
// already running firmware with this partition table therefore needs no
// recompile, only this write and a reset.
//
// esptool-js is vendored (Apache-2.0, see vendor/LICENSE-esptool-js.txt) rather
// than fetched from a CDN: the editor is installable and must keep flashing
// with no network at all. The bundle is a single ES module with its
// dependencies inlined, and it is imported lazily so the embedded Android
// editor (which has no WebSerial and no Flash action) does not ship it.

import {
    assertSupportedChip,
    buildFirmwareFlashRequest,
    overallProgress,
    parseFirmwareManifest,
    verifyFirmwareParts,
} from './firmware.js';

export const ASSETS_ADDRESS = 0x360000;
export const ASSETS_CAPACITY = 0xa0000;

/** Throw a readable error when the payload cannot fit the partition. */
export function assertFits(bytes) {
    const length = bytes?.length ?? 0;
    if (length === 0) {
        throw new Error('the asset container is empty');
    }
    if (length > ASSETS_CAPACITY) {
        const over = Math.ceil((length - ASSETS_CAPACITY) / 1024);
        throw new Error(`asset container is ${over} KB over the 640 KB partition`);
    }
    return length;
}

/** The single image entry esptool-js needs for this write. */
export function buildFlashRequest(bytes) {
    assertFits(bytes);
    return [
        {
            data: bytes,
            address: ASSETS_ADDRESS,
        },
    ];
}

/**
 * Erase and write only the assets partition, then hard-reset the device.
 *
 * @param {Uint8Array} bytes packed container from theme.buildContainer()
 * @param {{onProgress?:(frac:number)=>void, onLog?:(line:string)=>void}} hooks
 */
export async function flashAssets(bytes, { onProgress, onLog } = {}) {
    const fileArray = buildFlashRequest(bytes);

    if (!('serial' in navigator)) {
        throw new Error('WebSerial is unavailable; use Chrome or Edge, and serve the page over https or localhost');
    }

    const { ESPLoader, Transport } = await import('../vendor/esptool-js-0.7.1.js');
    const log = (line) => { if (onLog) onLog(String(line)); };

    const port = await navigator.serial.requestPort();
    const transport = new Transport(port, true);
    let loader;

    try {
        loader = new ESPLoader({
            transport,
            baudrate: 115200,
            terminal: {
                clean: () => {},
                writeLine: log,
                write: log,
            },
        });

        const chip = await loader.main();
        log(`connected: ${chip}`);

        await loader.writeFlash({
            fileArray,
            flashMode: 'dio',
            flashFreq: '80m',
            flashSize: '4MB',
            eraseAll: false,
            compress: true,
            reportProgress: (_index, written, total) => {
                if (onProgress && total > 0) onProgress(written / total);
            },
        });

        await loader.after('hard_reset');
        log('assets written, device reset');
        return chip;
    } finally {
        try {
            await transport.disconnect();
        } catch (error) {
            log(`disconnect: ${error.message}`);
        }
    }
}

/**
 * Erase and write a complete firmware image (bootloader, partition table,
 * OTA data and application) at the offsets listed in the manifest, then
 * hard-reset the device. Theme assets in 0x360000 and NVS are left untouched.
 *
 * Every part is size- and SHA-256-checked before the serial port is opened, so
 * a truncated or swapped image never reaches flash. The optional hooks let
 * callers inject a fake serial port and loader for tests.
 *
 * @param {object} manifest parsed manifest from parseFirmwareManifest()
 * @param {Record<string, Uint8Array>|Map<string, Uint8Array>} files image bytes by path
 * @param {{onProgress?:(frac:number)=>void, onLog?:(line:string)=>void,
 *          onStage?:(stage:string)=>void, requestPort?:()=>Promise<any>,
 *          loadEsptool?:()=>Promise<any>}} hooks
 */
export async function flashFirmware(manifest, files, {
    onProgress,
    onLog,
    onStage,
    requestPort,
    loadEsptool,
} = {}) {
    // Re-validate even when the caller already parsed the manifest: this is the
    // boundary that guarantees only the fixed partition layout can be written.
    const checked = parseFirmwareManifest(manifest);
    await verifyFirmwareParts(checked, files);
    const fileArray = buildFirmwareFlashRequest(checked, files);

    const openPort = requestPort ?? (() => {
        if (typeof navigator === 'undefined' || !('serial' in navigator)) {
            throw new Error('WebSerial is unavailable; use Chrome or Edge, and serve the page over https or localhost');
        }
        return navigator.serial.requestPort();
    });
    const load = loadEsptool ?? (() => import('../vendor/esptool-js-0.7.1.js'));
    const log = (line) => { if (onLog) onLog(String(line)); };
    const stage = (name) => { if (onStage) onStage(name); };

    stage('connecting');
    const port = await openPort();
    const { ESPLoader, Transport } = await load();
    const transport = new Transport(port, true);
    let loader;

    try {
        loader = new ESPLoader({
            transport,
            baudrate: 115200,
            terminal: {
                clean: () => {},
                writeLine: log,
                write: log,
            },
        });

        const chip = await loader.main();
        log(`connected: ${chip}`);
        assertSupportedChip(chip);

        stage('writing');
        await loader.writeFlash({
            fileArray,
            flashMode: checked.flash.mode,
            flashFreq: checked.flash.freq,
            flashSize: checked.flash.size,
            eraseAll: false,
            compress: true,
            reportProgress: (index, written, total) => {
                if (onProgress) {
                    onProgress(overallProgress(checked.parts, index, written, total));
                }
            },
        });

        stage('resetting');
        await loader.after('hard_reset');
        log('firmware written, device reset');
        stage('done');
        return chip;
    } finally {
        try {
            await transport.disconnect();
        } catch (error) {
            log(`disconnect: ${error.message}`);
        }
    }
}

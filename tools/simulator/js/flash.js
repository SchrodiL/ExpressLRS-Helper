// Flash the assets partition over WebSerial.
//
// The theme lives in its own data partition, so writing a theme never touches
// the application: only 0x360000..0x400000 is erased and rewritten. A device
// already running firmware with this partition table therefore needs no
// recompile, only this write and a reset.
//
// esptool-js is loaded from a CDN as a single ES module (its dependencies are
// inlined), so there is no build step and no bundled copy to keep in sync.

export const ASSETS_ADDRESS = 0x360000;
export const ASSETS_CAPACITY = 0xa0000;
// Pinned: unpkg's "latest" can change under us and break flashing.
export const ESPTOOL_URL = 'https://unpkg.com/esptool-js@0.7.1/bundle.js';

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
        throw new Error('WebSerial is unavailable; use Chrome or Edge over http://localhost');
    }

    const log = (line) => { if (onLog) onLog(String(line)); };
    const mod = await import(ESPTOOL_URL);
    const { ESPLoader, Transport } = mod;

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

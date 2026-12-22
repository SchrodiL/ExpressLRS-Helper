/*
 * Firmware image manifest: parsing, validation and request building.
 *
 * The manifest is generated at deploy time by tools/flasher/pack-firmware.mjs
 * from the ESP-IDF build output and published next to the flasher page as
 * firmware/manifest.json. Keeping it separate from flash.js lets Node tests
 * exercise every rule without a DOM, WebSerial or the vendored esptool bundle.
 */

export const SUPPORTED_CHIP = 'ESP32-C3';

const FLASH_MODES = new Set(['dio', 'qio', 'dout', 'qout']);
const FLASH_FREQS = new Set(['80m', '40m', '26m', '20m']);
const SHA256_RE = /^[0-9a-f]{64}$/i;
const PART_PATH_RE = /^[A-Za-z0-9][A-Za-z0-9._-]*(?:\/[A-Za-z0-9._-]+)*$/;

/*
 * The only flash layout the browser flasher may write, matching partitions.csv
 * and tools/flasher/pack-firmware.mjs. The fixed allowlist is a safety boundary:
 * a manifest cannot move a part onto NVS (0x9000), phy_init (0x11000), ota_1
 * (0x1c0000) or the theme assets partition (0x360000). `end` is exclusive.
 */
export const FIRMWARE_LAYOUT = Object.freeze([
    Object.freeze({ path: 'bootloader.bin', offset: 0x0, end: 0x8000 }),
    Object.freeze({ path: 'partition-table.bin', offset: 0x8000, end: 0x9000 }),
    Object.freeze({ path: 'ota_data_initial.bin', offset: 0xf000, end: 0x11000 }),
    Object.freeze({ path: 'elrshelper.bin', offset: 0x20000, end: 0x1c0000 }),
]);

/** Bytes described by an ESP-IDF flash size string such as "4MB". */
export function parseFlashSize(size) {
    const match = /^(\d+)\s*(KB|MB)$/i.exec(String(size ?? '').trim());
    if (!match) {
        throw new Error(`invalid flash size: ${size}`);
    }
    const n = Number(match[1]);
    const unit = match[2].toUpperCase();
    if (!Number.isSafeInteger(n) || n <= 0) {
        throw new Error(`invalid flash size: ${size}`);
    }
    return n * (unit === 'MB' ? 1024 * 1024 : 1024);
}

function isInteger(value) {
    return typeof value === 'number' && Number.isSafeInteger(value);
}

/**
 * Parse and validate a firmware manifest object or JSON string.
 *
 * Returns a normalised copy: parts sorted by ascending offset, sha256
 * lower-cased and flash size paired with its byte length.
 */
export function parseFirmwareManifest(input) {
    let raw = input;
    if (typeof raw === 'string') {
        try {
            raw = JSON.parse(raw);
        } catch (error) {
            throw new Error(`manifest is not valid JSON: ${error.message}`);
        }
    }
    if (!raw || typeof raw !== 'object' || Array.isArray(raw)) {
        throw new Error('manifest must be an object');
    }

    const chip = String(raw.chip ?? '').trim().toUpperCase();
    if (chip !== SUPPORTED_CHIP) {
        throw new Error(`unsupported chip in manifest: ${raw.chip ?? '(missing)'}`);
    }
    const version = String(raw.version ?? '').trim();
    if (!version) {
        throw new Error('manifest has no version');
    }

    const flash = raw.flash;
    if (!flash || typeof flash !== 'object') {
        throw new Error('manifest has no flash settings');
    }
    const mode = String(flash.mode ?? '').toLowerCase();
    const freq = String(flash.freq ?? '').toLowerCase();
    const size = String(flash.size ?? '').toUpperCase();
    if (!FLASH_MODES.has(mode)) {
        throw new Error(`unsupported flash mode: ${flash.mode}`);
    }
    if (!FLASH_FREQS.has(freq)) {
        throw new Error(`unsupported flash frequency: ${flash.freq}`);
    }
    const flashBytes = parseFlashSize(size);

    if (!Array.isArray(raw.parts) || raw.parts.length === 0) {
        throw new Error('manifest has no firmware parts');
    }
    const parts = raw.parts.map((part, index) => {
        if (!part || typeof part !== 'object') {
            throw new Error(`part ${index} is not an object`);
        }
        const path = String(part.path ?? '');
        if (!PART_PATH_RE.test(path) || path.split('/').includes('..')) {
            throw new Error(`invalid part path: ${part.path}`);
        }
        if (!isInteger(part.offset) || part.offset < 0) {
            throw new Error(`invalid offset for ${path}: ${part.offset}`);
        }
        if (!isInteger(part.size) || part.size <= 0) {
            throw new Error(`invalid size for ${path}: ${part.size}`);
        }
        const sha256 = String(part.sha256 ?? '').toLowerCase();
        if (!SHA256_RE.test(sha256)) {
            throw new Error(`invalid sha256 for ${path}`);
        }
        return { path, offset: part.offset, size: part.size, sha256 };
    });

    parts.sort((a, b) => a.offset - b.offset);
    for (let i = 0; i < parts.length; i++) {
        const part = parts[i];
        if (part.offset + part.size > flashBytes) {
            throw new Error(`${part.path} ends past the ${size} flash`);
        }
        if (i === 0) {
            if (part.offset !== 0) {
                throw new Error('the bootloader must start at offset 0');
            }
            continue;
        }
        const prev = parts[i - 1];
        if (part.offset < prev.offset + prev.size) {
            throw new Error(`${part.path} overlaps ${prev.path}`);
        }
    }

    if (parts.length !== FIRMWARE_LAYOUT.length) {
        throw new Error(
            `unexpected firmware layout: expected ${FIRMWARE_LAYOUT.length} parts, got ${parts.length}`,
        );
    }
    for (let i = 0; i < parts.length; i++) {
        const part = parts[i];
        const expected = FIRMWARE_LAYOUT[i];
        if (part.path !== expected.path || part.offset !== expected.offset) {
            throw new Error(
                `unexpected firmware layout at position ${i}: ` +
                `got ${part.path} @ 0x${part.offset.toString(16)}, ` +
                `expected ${expected.path} @ 0x${expected.offset.toString(16)}`,
            );
        }
        const end = part.offset + part.size;
        if (end > expected.end) {
            throw new Error(
                `${part.path} ends at 0x${end.toString(16)}, past its partition end 0x${expected.end.toString(16)}`,
            );
        }
    }

    return {
        name: String(raw.name ?? 'ELRS Helper'),
        version,
        built: raw.built ? String(raw.built) : '',
        chip,
        flash: { mode, freq, size, bytes: flashBytes },
        parts,
    };
}

function getFile(files, path) {
    if (files instanceof Map) return files.get(path);
    return files?.[path];
}

function bytesToHex(buffer) {
    return Array.from(new Uint8Array(buffer), (b) => b.toString(16).padStart(2, '0')).join('');
}

/** SHA-256 of a Uint8Array as lower-case hex. */
export async function sha256Hex(bytes) {
    if (!globalThis.crypto?.subtle) {
        throw new Error('SHA-256 is unavailable in this browser context');
    }
    const digest = await globalThis.crypto.subtle.digest('SHA-256', bytes);
    return bytesToHex(digest);
}

/**
 * Check that every manifest part is present with the exact size and SHA-256.
 * `files` is either a Map or an object keyed by part path. Resolves to true;
 * throws a readable error on the first mismatch.
 */
export async function verifyFirmwareParts(manifest, files) {
    for (const part of manifest.parts) {
        const data = getFile(files, part.path);
        if (!data) {
            throw new Error(`missing firmware file: ${part.path}`);
        }
        if (!(data instanceof Uint8Array)) {
            throw new Error(`${part.path} is not a byte array`);
        }
        if (data.length !== part.size) {
            throw new Error(`${part.path}: expected ${part.size} bytes, got ${data.length}`);
        }
        const actual = await sha256Hex(data);
        if (actual !== part.sha256) {
            throw new Error(`SHA-256 mismatch for ${part.path}`);
        }
    }
    return true;
}

/**
 * Build the fileArray esptool-js writeFlash() expects: one entry per part at
 * its flash offset, in ascending address order.
 */
export function buildFirmwareFlashRequest(manifest, files) {
    return manifest.parts.map((part) => {
        const data = getFile(files, part.path);
        if (!data) {
            throw new Error(`missing firmware file: ${part.path}`);
        }
        if (!(data instanceof Uint8Array)) {
            throw new Error(`${part.path} is not a byte array`);
        }
        if (data.length !== part.size) {
            throw new Error(`${part.path}: expected ${part.size} bytes, got ${data.length}`);
        }
        return { data, address: part.offset };
    });
}

/** Accept the chip description reported by esptool and reject other targets. */
export function assertSupportedChip(chip) {
    const text = String(chip ?? '').toUpperCase();
    // esptool-js reports ESP8685/ESP8686 for other ESP32-C3 package variants;
    // they share the same chip family and download path.
    if (!/(^|[^A-Z0-9])(?:ESP32-C3|ESP8685|ESP8686)([^A-Z0-9]|$)/.test(text)) {
        throw new Error(
            `unsupported chip "${chip ?? 'unknown'}": this firmware needs ` +
            `${SUPPORTED_CHIP} (or ESP8685/ESP8686)`,
        );
    }
    return chip;
}

/**
 * Map esptool's per-file progress (`index`, `written`, `total` for that file)
 * onto one 0..1 fraction weighted by each part's image size.
 */
export function overallProgress(parts, index, written, total) {
    if (!Array.isArray(parts) || parts.length === 0) return 0;
    const all = parts.reduce((sum, part) => sum + part.size, 0);
    if (all <= 0) return 0;
    const i = Math.min(parts.length - 1, Math.max(0, Math.trunc(index)));
    const before = parts.slice(0, i).reduce((sum, part) => sum + part.size, 0);
    const fraction = total > 0 ? Math.min(1, Math.max(0, written / total)) : 0;
    return Math.min(1, (before + parts[i].size * fraction) / all);
}

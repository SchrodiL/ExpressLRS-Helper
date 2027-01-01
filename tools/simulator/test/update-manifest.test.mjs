import test from 'node:test';
import assert from 'node:assert/strict';
import {
    APP_REPO_URL,
    PAGES_BASE_URL,
    appDownloadUrl,
    buildUpdateManifest,
    parseAppVersion,
    parseFirmwareVersion,
} from '../../flasher/write-update-manifest.mjs';

const sha = '0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef';

test('parseAppVersion reads versionName and versionCode from build.gradle.kts', () => {
    const text = `
        defaultConfig {
            versionCode = 7
            versionName = "1.4.2"
        }
    `;
    assert.deepEqual(parseAppVersion(text), { versionName: '1.4.2', versionCode: 7 });
    assert.throws(() => parseAppVersion('versionCode = 1'), /versionName/);
    assert.throws(() => parseAppVersion('versionName = "1.0.0"'), /versionCode/);
    assert.throws(() => parseAppVersion('versionCode = 1\nversionName = "1.0.0-rc"'), /versionName/);
});

test('parseFirmwareVersion combines the three firmware macros', () => {
    const text = `
        #define BLE_HELPER_FW_MAJOR 2
        #define BLE_HELPER_FW_MINOR 3
        #define BLE_HELPER_FW_PATCH 4
    `;
    assert.equal(parseFirmwareVersion(text), '2.3.4');
    assert.throws(() => parseFirmwareVersion('#define BLE_HELPER_FW_MAJOR 1'), /MINOR/);
});

test('buildUpdateManifest produces the app/update.json schema', () => {
    const manifest = buildUpdateManifest({
        appVersionName: '1.2.0',
        appVersionCode: 12,
        firmwareVersion: '1.1.0',
        firmwarePart: { path: 'elrshelper.bin', size: 1205648, sha256: sha.toUpperCase() },
    });
    assert.deepEqual(manifest, {
        schema: 1,
        app: { versionName: '1.2.0', versionCode: 12, url: appDownloadUrl('1.2.0') },
        module: {
            version: '1.1.0',
            url: `${PAGES_BASE_URL}/firmware/elrshelper.bin`,
            sha256: sha,
            size: 1205648,
        },
    });
});

test('appDownloadUrl points at the versioned APK asset of ELRS-Helper-App', () => {
    assert.equal(
        appDownloadUrl('1.2.0'),
        `${APP_REPO_URL}/releases/download/v1.2.0/ELRS-Helper-1.2.0.apk`,
    );
    assert.equal(
        appDownloadUrl('1.2.0'),
        'https://github.com/SchrodiL/ELRS-Helper-App/releases/download/v1.2.0/ELRS-Helper-1.2.0.apk',
    );
    assert.throws(() => appDownloadUrl('bad'), /versionName/);
    assert.throws(() => appDownloadUrl(''), /versionName/);
});

test('buildUpdateManifest accepts an explicit APP url and rejects a bad one', () => {
    const base = {
        appVersionName: '1.2.0',
        appVersionCode: 12,
        firmwareVersion: '1.1.0',
        firmwarePart: { path: 'elrshelper.bin', size: 10, sha256: sha },
    };
    const manifest = buildUpdateManifest({ ...base, appUrl: 'https://example.com/app.apk' });
    assert.equal(manifest.app.url, 'https://example.com/app.apk');
    assert.throws(() => buildUpdateManifest({ ...base, appUrl: 'not-a-url' }), /APP url/);
});

test('buildUpdateManifest rejects invalid metadata', () => {
    const base = {
        appVersionName: '1.2.0',
        appVersionCode: 12,
        firmwareVersion: '1.1.0',
        firmwarePart: { path: 'elrshelper.bin', size: 10, sha256: sha },
    };
    assert.throws(() => buildUpdateManifest({ ...base, appVersionName: 'bad' }), /versionName/);
    assert.throws(() => buildUpdateManifest({ ...base, appVersionCode: -1 }), /versionCode/);
    assert.throws(() => buildUpdateManifest({ ...base, firmwareVersion: 'x' }), /firmware/);
    assert.throws(() => buildUpdateManifest({
        ...base,
        firmwarePart: { path: 'elrshelper.bin', size: 10, sha256: 'abc' },
    }), /SHA-256/);
    assert.throws(() => buildUpdateManifest({
        ...base,
        firmwarePart: { path: 'elrshelper.bin', size: 0, sha256: sha },
    }), /size/);
});

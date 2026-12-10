// Proves the production browser persistence module. The module mounts an
// IndexedDB backed file system on /UserData, flushes a save write through
// FS.syncfs and restores the persisted data in a later session. The
// Emscripten file system is replaced by a fixture that implements the same
// contract, so the IndexedDB round trip is observed without a WASM build.
const { chromium } = require('playwright');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const http = require('node:http');
const path = require('node:path');

(async () => {
    const moduleSource = await fs.readFile(path.join(__dirname, '..', 'WebPersistence.js'), 'utf8');
    const fixtureSource = await fs.readFile(path.join(__dirname, 'web-persistence-fixture.js'), 'utf8');
    const errors = [];
    const server = http.createServer((request, response) => {
        response.setHeader('Content-Type', 'text/html');
        response.end('<!doctype html><script>var Module = {};</script>');
    });
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    let browser;
    try {
        browser = await chromium.launch({ headless: true, channel: process.env.TOMCAT_BROWSER_CHANNEL || undefined });
        const page = await browser.newPage();
        page.on('pageerror', error => errors.push(String(error)));
        const url = `http://127.0.0.1:${server.address().port}`;
        await page.goto(url);
        await page.addScriptTag({ content: fixtureSource });
        await page.addScriptTag({ content: moduleSource });

        // A refused mount has to be visible instead of degrading silently.
        const rejected = await page.evaluate(() => {
            globalThis.FS = createTestFileSystem();
            FS.writeFile('/UserData', 'blocked');
            const status = Module.tomcatPersistence.boot('/UserData', '/UserData/Saves');
            return { status, error: Module.tomcatPersistence.hasError() ? Module.tomcatPersistence.takeError() : '' };
        });
        assert.equal(rejected.status, -1, 'the blocked mount point was accepted');
        assert.ok(rejected.error.length > 0, 'the refused mount reported no diagnostic');

        // The first session writes a save and flushes it to IndexedDB.
        const written = await page.evaluate(async () => {
            const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
            const waitFor = async predicate => {
                for (let attempt = 0; attempt < 400; ++attempt) {
                    if (predicate()) return true;
                    await delay(10);
                }
                return false;
            };
            await new Promise(resolve => {
                const request = indexedDB.deleteDatabase('/UserData');
                request.onsuccess = request.onerror = request.onblocked = () => resolve();
            });
            globalThis.FS = createTestFileSystem();
            const status = Module.tomcatPersistence.boot('/UserData', '/UserData/Saves');
            if (status !== 0) throw new Error('mount failed: ' + Module.tomcatPersistence.takeError());
            if (!await waitFor(() => Module.tomcatPersistence.isReady())) throw new Error('the restore did not finish');
            FS.writeFile('/UserData/Saves/slot1.json', '{"score":7}');
            // The atomic writer stages a sibling file before it replaces the
            // destination. The staging file must never reach IndexedDB.
            FS.writeFile('/UserData/Saves/slot1.json.tmp-1-2', '{"score":');
            if (!Module.tomcatPersistence.poll()) throw new Error('the save write did not start a flush');
            // A second save + shutdown flush while the first sync is still in
            // flight must queue and persist the newer save instead of dropping it.
            FS.writeFile('/UserData/Saves/slot1.json', '{"score":9}');
            if (!Module.tomcatPersistence.flush()) throw new Error('the queued flush did not schedule');
            await delay(300);
            const idle = Module.tomcatPersistence.poll();
            const records = await new Promise((resolve, reject) => {
                const request = indexedDB.open('/UserData');
                request.onsuccess = () => {
                    const db = request.result;
                    if (!db.objectStoreNames.contains('FILE_DATA')) { resolve([]); return; }
                    const transaction = db.transaction(['FILE_DATA'], 'readonly');
                    const store = transaction.objectStore('FILE_DATA');
                    const keys = store.getAllKeys();
                    const values = store.getAll();
                    transaction.oncomplete = () => resolve(keys.result.map((key, index) => ({
                        key, contents: Array.from(values.result[index].contents || [])
                    })));
                    transaction.onerror = () => reject(transaction.error);
                };
                request.onerror = () => reject(request.error);
            });
            return { records, idle, error: Module.tomcatPersistence.hasError() ? Module.tomcatPersistence.takeError() : '' };
        });
        assert.equal(written.error, '', 'the flush reported a diagnostic');
        assert.equal(written.idle, 0, 'an unchanged save directory started another flush');
        const persisted = written.records.find(record => record.key === '/UserData/Saves/slot1.json');
        assert.ok(persisted, 'the save was not persisted: ' + JSON.stringify(written.records));
        assert.equal(Buffer.from(persisted.contents).toString('utf8'), '{"score":9}');
        assert.ok(!written.records.some(record => record.key.includes('.tmp-')), 'the staging file reached IndexedDB');

        // The second session restores the persisted save into a fresh file system.
        // A new session starts from a new module, so the module state is reset.
        await page.evaluate(() => { delete Module['tomcatPersistenceState']; });
        await page.addScriptTag({ content: moduleSource });
        const restored = await page.evaluate(async () => {
            const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
            const waitFor = async predicate => {
                for (let attempt = 0; attempt < 400; ++attempt) {
                    if (predicate()) return true;
                    await delay(10);
                }
                return false;
            };
            globalThis.FS = createTestFileSystem();
            const status = Module.tomcatPersistence.boot('/UserData', '/UserData/Saves');
            if (status !== 0) throw new Error('mount failed: ' + Module.tomcatPersistence.takeError());
            if (!await waitFor(() => Module.tomcatPersistence.isReady())) throw new Error('the restore did not finish');
            let contents = 'missing';
            try { contents = new TextDecoder().decode(FS.readFile('/UserData/Saves/slot1.json')); }
            catch (error) { contents = 'missing'; }
            return { contents, error: Module.tomcatPersistence.hasError() ? Module.tomcatPersistence.takeError() : '' };
        });
        assert.equal(restored.error, '', 'the restore reported a diagnostic');
        assert.equal(restored.contents, '{"score":9}', 'the persisted save was not restored');
        assert.deepEqual(errors, []);
        console.log('PASS WebPersistence: IndexedDB mount, save flush, staging file exclusion and restore across sessions');
    } finally {
        if (browser) await browser.close();
        await new Promise(resolve => server.close(resolve));
    }
})().catch(error => { console.error(error); process.exitCode = 1; });

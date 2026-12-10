// Browser side persistence for the TomCat Web player.
//
// The player keeps its per game data below /UserData. Emscripten's MEMFS is
// session local, so this module mounts an IndexedDB backed file system on the
// data root and drives it through FS.syncfs: the restore runs once at boot and
// every save write that follows is flushed with FS.syncfs(false, callback).
//
// Emscripten only links its own IDBFS implementation when the module is built
// with -lidbfs.js. The managed host owns its link step, so this module
// installs an API compatible file system when the built in one is missing.
// Both implementations share the same IndexedDB layout: the database name is
// the mount point, the store is FILE_DATA and every record holds the file
// mode, the modification time and the contents. A player that is built with
// -lidbfs.js therefore reads back what a managed host wrote.
(function () {
  'use strict';

  if (typeof Module === 'undefined') return;

  const DB_VERSION = 21;
  const STORE_NAME = 'FILE_DATA';
  // WriteFileAtomically stages a sibling ".tmp-<pid>-<counter>" file before it
  // replaces the destination. Those staging files never reach IndexedDB.
  const TEMPORARY_FILE = /\.tmp-\d+-\d+$/;

  // The state lives on the module object, so a repeated evaluation of this
  // script keeps the mounted file system instead of mounting it twice.
  const state = Module['tomcatPersistenceState'] || (Module['tomcatPersistenceState'] = {
    mounted: false,
    restored: false,
    pending: false,
    flushQueued: false,
    dirtyDuringRestore: false,
    watch: '',
    signature: '',
    error: ''
  });

  function describe(error) {
    if (!error) return 'unknown failure';
    if (typeof error === 'string') return error;
    if (error.message) return String(error.message);
    return String(error);
  }

  function fail(message) {
    state.error = String(message || 'unknown persistence failure');
    return -1;
  }

  function indexedDBFactory() {
    if (typeof indexedDB !== 'undefined') return indexedDB;
    if (typeof window === 'object')
      return window.indexedDB || window.webkitIndexedDB ||
        window.mozIndexedDB || window.msIndexedDB || null;
    return null;
  }

  function openDatabase(name, callback) {
    const factory = indexedDBFactory();
    if (!factory) {
      callback(new Error('IndexedDB is not available in this browser context'));
      return;
    }
    let request = null;
    try {
      request = factory.open(name, DB_VERSION);
    } catch (error) {
      callback(error);
      return;
    }
    request.onupgradeneeded = () => {
      const db = request.result;
      const store = db.objectStoreNames.contains(STORE_NAME)
        ? request.transaction.objectStore(STORE_NAME)
        : db.createObjectStore(STORE_NAME);
      if (!store.indexNames.contains('timestamp'))
        store.createIndex('timestamp', 'timestamp', { unique: false });
    };
    request.onsuccess = () => callback(null, request.result);
    request.onerror = () => callback(request.error || new Error('IndexedDB could not be opened'));
  }

  function join(directory, name) {
    return directory === '/' ? '/' + name : directory + '/' + name;
  }

  function directoryOf(path) {
    const index = path.lastIndexOf('/');
    if (index <= 0) return '/';
    return path.slice(0, index);
  }

  // Collects every file and directory below the mount point. The staging files
  // of the atomic writer are skipped because they never survive a save.
  function collectEntries(root) {
    const entries = [];
    const pending = [root];
    while (pending.length) {
      const directory = pending.pop();
      let names = [];
      try {
        names = FS.readdir(directory);
      } catch (error) {
        continue;
      }
      for (const name of names) {
        if (name === '.' || name === '..') continue;
        const path = join(directory, name);
        let stat = null;
        try {
          stat = FS.stat(path);
        } catch (error) {
          continue;
        }
        if (FS.isDir(stat.mode)) {
          entries.push({ path: path, directory: true, mode: stat.mode, timestamp: stat.mtime });
          pending.push(path);
        } else if (FS.isFile(stat.mode)) {
          if (TEMPORARY_FILE.test(name)) continue;
          entries.push({
            path: path,
            directory: false,
            mode: stat.mode,
            timestamp: stat.mtime,
            contents: FS.readFile(path)
          });
        }
      }
    }
    return entries;
  }

  function restore(mount, db, callback) {
    const transaction = db.transaction([STORE_NAME], 'readwrite');
    const store = transaction.objectStore(STORE_NAME);
    let failure = null;
    const request = store.openCursor();
    request.onsuccess = () => {
      const cursor = request.result;
      if (!cursor) return;
      const path = cursor.primaryKey;
      const entry = cursor.value;
      // A local copy that is newer than the persisted one wins: the restore
      // must not roll back a save that the session already wrote.
      try {
        const stat = FS.stat(path);
        if (stat.mtime.getTime() > new Date(entry.timestamp).getTime()) {
          state.dirtyDuringRestore = true;
          cursor.continue();
          return;
        }
      } catch (error) {
        // The local copy is absent, the persisted one is restored below.
      }
      try {
        if (FS.isDir(entry.mode)) {
          FS.mkdirTree(path);
        } else if (FS.isFile(entry.mode)) {
          FS.mkdirTree(directoryOf(path));
          FS.writeFile(path, entry.contents);
        }
        if (entry.timestamp) FS.utime(path, new Date(entry.timestamp), new Date(entry.timestamp));
      } catch (error) {
        failure = failure || error;
      }
      cursor.continue();
    };
    request.onerror = () => { failure = failure || request.error; };
    transaction.oncomplete = () => callback(failure);
    transaction.onerror = transaction.onabort = () =>
      callback(failure || transaction.error || new Error('IndexedDB restore failed'));
  }

  function store(mount, db, callback) {
    const entries = collectEntries(mount.mountpoint);
    const transaction = db.transaction([STORE_NAME], 'readwrite');
    const store = transaction.objectStore(STORE_NAME);
    const local = {};
    for (const entry of entries) {
      local[entry.path] = true;
      const record = { mode: entry.mode, timestamp: entry.timestamp };
      if (!entry.directory) record.contents = entry.contents;
      store.put(record, entry.path);
    }
    // Records whose local counterpart disappeared are dropped from the store.
    const keys = store.getAllKeys();
    keys.onsuccess = () => {
      for (const key of keys.result) if (!local[key]) store.delete(key);
    };
    transaction.oncomplete = () => callback(null);
    transaction.onerror = transaction.onabort = () =>
      callback(transaction.error || new Error('IndexedDB write failed'));
  }

  // The IndexedDB backed file system. It reuses the MEMFS node operations and
  // only replaces the persistence step, exactly like the Emscripten original.
  function createIndexedDbFileSystem() {
    return {
      mount: (mount) => FS.filesystems.MEMFS.mount(mount),
      syncfs: (mount, populate, callback) => {
        openDatabase(mount.mountpoint, (error, db) => {
          if (error) {
            callback(error);
            return;
          }
          let settled = false;
          const done = (syncError) => {
            if (settled) return;
            settled = true;
            try { db.close(); } catch (closeError) {}
            callback(syncError);
          };
          try {
            if (populate) restore(mount, db, done);
            else store(mount, db, done);
          } catch (failure) {
            done(failure);
          }
        });
      }
    };
  }

  // A short digest of the watched tree. A save write changes the
  // modification time or the size of a file, so the digest changes with it.
  function signatureOf(root) {
    if (!root) return '';
    const parts = [];
    const pending = [root];
    while (pending.length) {
      const directory = pending.pop();
      let names = [];
      try {
        names = FS.readdir(directory);
      } catch (error) {
        parts.push(directory + '!unreadable');
        continue;
      }
      for (const name of names) {
        if (name === '.' || name === '..') continue;
        const path = join(directory, name);
        let stat = null;
        try {
          stat = FS.stat(path);
        } catch (error) {
          continue;
        }
        if (FS.isDir(stat.mode)) {
          parts.push(path + '/');
          pending.push(path);
        } else if (FS.isFile(stat.mode)) {
          parts.push(path + ':' + stat.mtime.getTime() + ':' + stat.size);
        }
      }
    }
    parts.sort();
    return parts.join('\n');
  }

  function startSync(populate) {
    if (!state.mounted || state.pending) return 0;
    state.pending = true;
    try {
      FS.syncfs(populate, (error) => {
        state.pending = false;
        if (error) {
          state.flushQueued = false;
          state.dirtyDuringRestore = false;
          fail('IndexedDB sync failed: ' + describe(error));
          return;
        }
        if (populate) {
          state.restored = true;
          const needsFlush = state.flushQueued || state.dirtyDuringRestore;
          state.flushQueued = false;
          state.dirtyDuringRestore = false;
          state.signature = signatureOf(state.watch);
          if (needsFlush) startSync(false);
          return;
        }
        if (state.flushQueued) {
          state.flushQueued = false;
          state.signature = signatureOf(state.watch);
          startSync(false);
        }
      });
    } catch (error) {
      state.pending = false;
      state.flushQueued = false;
      return fail('IndexedDB sync could not start: ' + describe(error));
    }
    return 1;
  }

  function boot(dataRoot, watchDirectory) {
    if (state.mounted) return 0;
    if (typeof FS === 'undefined') return fail('The browser file system is not available');
    try {
      if (!FS.filesystems.IDBFS) FS.filesystems.IDBFS = createIndexedDbFileSystem();
      FS.mkdirTree(dataRoot);
      FS.mount(FS.filesystems.IDBFS, {}, dataRoot);
    } catch (error) {
      return fail('Could not mount the IndexedDB file system on ' + dataRoot + ': ' + describe(error));
    }
    state.mounted = true;
    state.watch = watchDirectory || dataRoot;
    state.signature = signatureOf(state.watch);
    startSync(true);
    return 0;
  }

  function poll() {
    if (!state.mounted || !state.restored || state.pending) return 0;
    const signature = signatureOf(state.watch);
    if (signature === state.signature) return 0;
    state.signature = signature;
    return startSync(false);
  }

  function flush() {
    if (!state.mounted) return 0;
    if (!state.restored) {
      if (state.pending) {
        state.flushQueued = true;
        return 1;
      }
      return 0;
    }
    if (state.pending) {
      state.flushQueued = true;
      return 1;
    }
    state.signature = signatureOf(state.watch);
    return startSync(false);
  }

  function isReady() {
    return state.restored ? 1 : 0;
  }

  function hasError() {
    return state.error ? 1 : 0;
  }

  function takeError() {
    const message = state.error;
    state.error = '';
    return message;
  }

  // The module is installed into the Emscripten module object.
  Module['tomcatPersistence'] = {
    boot: boot,
    poll: poll,
    flush: flush,
    isReady: isReady,
    hasError: hasError,
    takeError: takeError
  };
})();

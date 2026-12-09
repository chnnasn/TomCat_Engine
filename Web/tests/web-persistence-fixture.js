// A minimal stand-in for the Emscripten file system. It implements only the
// calls the browser persistence module makes, so the regression can prove the
// IndexedDB round trip of the production module without building a WASM
// module. The file layout, the modification times and the mount bookkeeping
// follow the Emscripten contract the module relies on.
(function () {
  const S_IFMT = 0xF000, S_IFDIR = 0x4000, S_IFREG = 0x8000;
  const isDirectory = mode => (mode & S_IFMT) === S_IFDIR;
  const isFile = mode => (mode & S_IFMT) === S_IFREG;

  function createTestFileSystem() {
    const entries = new Map([['/', { mode: S_IFDIR | 0x1FF, mtime: new Date(), children: new Set(), contents: null }]]);
    const mounts = [];
    const now = () => new Date();

    function directoryOf(path) {
      const index = path.lastIndexOf('/');
      return index <= 0 ? '/' : path.slice(0, index);
    }
    function requireEntry(path) {
      const entry = entries.get(path);
      if (!entry) throw new Error('no such file or directory: ' + path);
      return entry;
    }
    function mkdirTree(path) {
      const segments = path.split('/').filter(segment => segment.length > 0);
      let current = '';
      for (const segment of segments) {
        current += '/' + segment;
        const existing = entries.get(current);
        if (existing) {
          if (!isDirectory(existing.mode)) throw new Error('not a directory: ' + current);
          continue;
        }
        entries.set(current, { mode: S_IFDIR | 0x1FF, mtime: now(), children: new Set(), contents: null });
        requireEntry(directoryOf(current)).children.add(segment);
      }
    }
    function toBytes(data) {
      if (data instanceof Uint8Array) return new Uint8Array(data);
      if (data instanceof ArrayBuffer) return new Uint8Array(data.slice(0));
      return new TextEncoder().encode(String(data));
    }

    const FS = {
      filesystems: { MEMFS: { mount: () => ({ mode: S_IFDIR | 0x1FF, mtime: now() }) } },
      isDir: isDirectory,
      isFile: isFile,
      mkdirTree,
      readdir(path) {
        const entry = requireEntry(path);
        if (!isDirectory(entry.mode)) throw new Error('not a directory: ' + path);
        return ['.', '..', ...entry.children];
      },
      stat(path) {
        const entry = requireEntry(path);
        return { mode: entry.mode, mtime: entry.mtime, size: entry.contents ? entry.contents.byteLength : 0 };
      },
      readFile(path) {
        const entry = requireEntry(path);
        if (!isFile(entry.mode)) throw new Error('not a file: ' + path);
        return new Uint8Array(entry.contents);
      },
      writeFile(path, data) {
        mkdirTree(directoryOf(path));
        const name = path.slice(path.lastIndexOf('/') + 1);
        const parent = requireEntry(directoryOf(path));
        const existing = entries.get(path);
        if (!existing) parent.children.add(name);
        entries.set(path, { mode: S_IFREG | 0x1B6, mtime: now(), children: new Set(), contents: toBytes(data) });
      },
      utime(path, atime, mtime) {
        requireEntry(path).mtime = new Date(mtime);
      },
      mount(type, opts, mountpoint) {
        mkdirTree(mountpoint);
        const mount = { type, opts, mountpoint };
        mounts.push(mount);
        return mount;
      },
      syncfs(populate, callback) {
        const pending = mounts.filter(mount => mount.type && mount.type.syncfs);
        if (!pending.length) { callback(null); return; }
        let failure = null;
        let remaining = pending.length;
        for (const mount of pending) {
          mount.type.syncfs(mount, populate, error => {
            if (error && !failure) failure = error;
            if (--remaining === 0) callback(failure);
          });
        }
      }
    };
    return FS;
  }

  globalThis.createTestFileSystem = createTestFileSystem;
})();

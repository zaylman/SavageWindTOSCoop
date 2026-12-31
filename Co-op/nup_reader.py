"""Minimal read-only NUP v1 container reader for Savage Wind Co-op overlay building.

Allows build_overlay.py to read game files (romfs + aoc1/aoc2) straight from Savage Wind 0.7.3's
.nup container (via extracted/nup.txt or a direct .nup path) without unpacking 16 GB to disk.
"""
import os
import re
import struct

try:
    import zstandard
except ImportError:
    zstandard = None

_NONE = 0xFFFFFFFF


class NupArchive:
    def __init__(self, nup_paths, cache_dir):
        self.cache_dir = cache_dir
        self.base_index = {}  # rel path -> (nup_path, size, at, stored, codec)
        self.aoc_index = {}   # rel path -> (nup_path, size, at, stored, codec)
        self._handles = {}
        self._dctx = zstandard.ZstdDecompressor() if zstandard else None
        for path in nup_paths:
            self._index_nup(path)

    def _index_nup(self, path):
        with open(path, 'rb') as f:
            hdr = f.read(0x80)
            if len(hdr) < 0x80 or hdr[:4] != b'NUP\x01':
                raise ValueError(f'Not a NUP v1 file: {path}')
            toc_at = struct.unpack_from('<Q', hdr, 0x08)[0]
            toc_sz = struct.unpack_from('<Q', hdr, 0x10)[0]
            packages = struct.unpack_from('<I', hdr, 0x48)[0]
            f.seek(toc_at)
            toc = f.read(toc_sz)

        if toc[:4] != b'TOC\x01':
            raise ValueError(f'Bad NUP TOC: {path}')
        dirs = struct.unpack_from('<Q', toc, 0x08)[0]
        files = struct.unpack_from('<Q', toc, 0x10)[0]
        pool = struct.unpack_from('<Q', toc, 0x18)[0]
        at_dirs = 0x30 + packages * 0x40
        at_files = at_dirs + dirs * 0x18
        at_child = at_files + files * 0x50

        def read_name(rec_off):
            no, nl = struct.unpack_from('<II', toc, rec_off)
            return toc[pool + no:pool + no + nl].decode('utf-8', 'replace')

        def walk(d, prefix, target):
            first, cnt = struct.unpack_from('<II', toc, at_dirs + d * 0x18 + 8)
            for i in range(cnt):
                cid = struct.unpack_from('<I', toc, at_child + (first + i) * 4)[0]
                if cid < dirs:
                    nm = read_name(at_dirs + cid * 0x18)
                    walk(cid, f'{prefix}/{nm}' if prefix else nm, target)
                else:
                    fid = cid - dirs
                    foff = at_files + fid * 0x50
                    nm = read_name(foff)
                    rel = f'{prefix}/{nm}' if prefix else nm
                    sz, at, stored = struct.unpack_from('<QQQ', toc, foff + 8)
                    codec = toc[foff + 0x40]
                    target[rel] = (path, sz, at, stored, codec)

        # Pass 1: base (kind 0), Pass 2: update (kind 1, overrides base), Pass 3: DLC (kind >= 2)
        pkg_list = []
        for i in range(packages):
            poff = 0x30 + i * 0x40
            romfs = struct.unpack_from('<I', toc, poff + 16)[0]
            kind = toc[poff + 0x18]
            if romfs != _NONE:
                pkg_list.append((kind, romfs))
        for kind, romfs in sorted(pkg_list, key=lambda x: x[0]):
            walk(romfs, '', self.base_index if kind <= 1 else self.aoc_index)

    def _extract_entry(self, rel, entry, bucket):
        dst = os.path.join(self.cache_dir, bucket, *rel.split('/'))
        if os.path.isfile(dst) and os.path.getsize(dst) == entry[1]:
            return dst
        nup_path, sz, at, stored, codec = entry
        fh = self._handles.get(nup_path)
        if fh is None:
            fh = open(nup_path, 'rb')
            self._handles[nup_path] = fh
        fh.seek(at)
        raw = fh.read(stored)
        if codec == 1:
            if self._dctx is None:
                raise RuntimeError('zstandard package is required to read compressed .nup files')
            data = self._dctx.decompress(raw, max_output_size=sz)
        else:
            data = raw
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        tmp = dst + '.tmp'
        with open(tmp, 'wb') as out:
            out.write(data)
        os.replace(tmp, dst)
        return dst

    def base_file(self, *parts):
        rel = '/'.join(p.replace('\\', '/').strip('/') for p in parts if p)
        entry = self.base_index.get(rel)
        if entry is None:
            return None
        return self._extract_entry(rel, entry, 'romfs')

    def aoc_file(self, *parts):
        rel = '/'.join(p.replace('\\', '/').strip('/') for p in parts if p)
        entry = self.aoc_index.get(rel)
        if entry is None:
            return None
        return self._extract_entry(rel, entry, 'aoc')

    def list_dir(self, *parts):
        prefix = '/'.join(p.replace('\\', '/').strip('/') for p in parts if p) + '/'
        plen = len(prefix)
        out = set()
        for rel in self.base_index:
            if rel.startswith(prefix):
                rest = rel[plen:]
                if '/' not in rest:
                    out.add(rest)
        return sorted(out)


def parse_nup_txt(nup_txt_path):
    paths = []
    with open(nup_txt_path, 'r', encoding='utf-8', errors='replace') as f:
        for ln in f:
            ln = ln.strip()
            if not ln or ln.startswith('#'):
                continue
            m = re.match(r'^nup\s+\d+\s+[0-9a-fA-F]{64}\s+(.+)$', ln)
            if m:
                p = m.group(1).strip()
                if os.path.isfile(p):
                    paths.append(p)
    return paths


def open_from_game_arg(game_arg, cache_dir):
    """Return a NupArchive if game_arg points to a .nup, a folder with nup.txt, or <dir>/romfs beside nup.txt."""
    if not game_arg:
        return None
    if os.path.isfile(game_arg) and game_arg.lower().endswith('.nup'):
        return NupArchive([game_arg], cache_dir)
    if os.path.isfile(os.path.join(game_arg, 'Pack', 'TitleBG.pack')):
        return None  # plain unpacked romfs
    for cand in (
        os.path.join(game_arg, 'nup.txt'),
        os.path.join(os.path.dirname(game_arg.rstrip('/\\')), 'nup.txt'),
    ):
        if os.path.isfile(cand):
            paths = parse_nup_txt(cand)
            if paths:
                return NupArchive(paths, cache_dir)
    return None

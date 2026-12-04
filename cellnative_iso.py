"""
Read PS3 disc images (.iso) in place: list files and read them without extracting.

Encrypted images (raw disc rips) are decrypted on the fly with the game's disc key
(32 hex digits, the "dkey"). The layout, as PS3Dec and libray read it:
  sector 0: number of unencrypted regions (u32 BE), 4 unused bytes, then for each
            region its first and last sector (u32 BE, inclusive);
  the sectors between unencrypted regions are AES-128-CBC with the disc key and an
  IV of 12 zero bytes followed by the sector number (u32 BE), each sector separately.
Native twin: native/apkfs.cpp (the phone reads images with the same rules).
"""

import struct

SECTOR = 2048

try:  # fast path; the Windows build bundles it
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

    def _cbc_decrypt(key, iv, data):
        d = Cipher(algorithms.AES(key), modes.CBC(iv)).decryptor()
        return d.update(data) + d.finalize()
except Exception:  # pure Python fallback (slow, fine for an EBOOT)
    Cipher = None

    def _cbc_decrypt(key, iv, data):
        return _PyAes(key).cbc_decrypt(iv, data)


class IsoError(Exception):
    pass


class _PyAes:
    _sbox = None

    @classmethod
    def _tables(cls):
        if cls._sbox:
            return
        sbox = [0] * 256
        p = q = 1
        while True:
            p = (p ^ (p << 1) ^ (0x1B if p & 0x80 else 0)) & 0xFF
            q ^= q << 1
            q ^= q << 2
            q ^= q << 4
            q &= 0xFF
            if q & 0x80:
                q ^= 0x09
            rot = lambda v, n: ((v << n) | (v >> (8 - n))) & 0xFF
            sbox[p] = q ^ rot(q, 1) ^ rot(q, 2) ^ rot(q, 3) ^ rot(q, 4) ^ 0x63
            if p == 1:
                break
        sbox[0] = 0x63
        inv = [0] * 256
        for i, v in enumerate(sbox):
            inv[v] = i

        def mul(a, b):
            r = 0
            while b:
                if b & 1:
                    r ^= a
                a = ((a << 1) ^ (0x1B if a & 0x80 else 0)) & 0xFF
                b >>= 1
            return r
        cls._sbox, cls._inv = sbox, inv
        cls._m = {k: [mul(i, k) for i in range(256)] for k in (9, 11, 13, 14)}

    def __init__(self, key):
        self._tables()
        sb = self._sbox
        w = [list(key[i:i + 4]) for i in range(0, 16, 4)]
        rcon = 1
        for i in range(4, 44):
            t = list(w[i - 1])
            if i % 4 == 0:
                t = [sb[b] for b in t[1:] + t[:1]]
                t[0] ^= rcon
                rcon = ((rcon << 1) ^ (0x1B if rcon & 0x80 else 0)) & 0xFF
            w.append([a ^ b for a, b in zip(w[i - 4], t)])
        self.rk = [sum(w[r * 4:r * 4 + 4], []) for r in range(11)]

    def _block(self, b):
        inv, m9, m11, m13, m14 = self._inv, self._m[9], self._m[11], self._m[13], self._m[14]
        s = [x ^ k for x, k in zip(b, self.rk[10])]
        for r in range(9, -1, -1):
            # InvShiftRows + InvSubBytes
            s = [inv[s[((c - row) % 4) * 4 + row]] for c in range(4) for row in range(4)]
            s = [x ^ k for x, k in zip(s, self.rk[r])]
            if r:
                out = []
                for c in range(4):
                    a0, a1, a2, a3 = s[c * 4:c * 4 + 4]
                    out += [m14[a0] ^ m11[a1] ^ m13[a2] ^ m9[a3], m9[a0] ^ m14[a1] ^ m11[a2] ^ m13[a3],
                            m13[a0] ^ m9[a1] ^ m14[a2] ^ m11[a3], m11[a0] ^ m13[a1] ^ m9[a2] ^ m14[a3]]
                s = out
        return bytes(s)

    def cbc_decrypt(self, iv, data):
        out = bytearray()
        prev = iv
        for i in range(0, len(data), 16):
            blk = data[i:i + 16]
            out += bytes(a ^ b for a, b in zip(self._block(blk), prev))
            prev = blk
        return bytes(out)


class IsoImage:
    def __init__(self, path, disc_key=None):
        self.path = path
        self.f = open(path, "rb")
        self.key = bytes.fromhex(disc_key) if disc_key else None
        if self.key is not None and len(self.key) != 16:
            raise IsoError("The disc key must be 32 hex digits.")
        s0 = self._raw(0, SECTOR)
        n = struct.unpack_from(">I", s0, 0)[0]
        self.plain = []
        if 1 <= n < 200:
            for i in range(n):
                self.plain.append(struct.unpack_from(">II", s0, 8 + 8 * i))
        self.files = {}          # "PS3_GAME/USRDIR/EBOOT.BIN" -> [(offset, length), ...]
        self._index()

    def close(self):
        self.f.close()

    # -- sectors -----------------------------------------------------------
    def _raw(self, off, n):
        self.f.seek(off)
        return self.f.read(n)

    def has_encrypted_regions(self):
        return len(self.plain) >= 2

    def _encrypted(self, sector):
        if not self.plain or sector > self.plain[-1][1]:
            return False
        return not any(a <= sector <= b for a, b in self.plain)

    def read_at(self, off, n):
        out = bytearray()
        while n > 0:
            sector, inside = divmod(off, SECTOR)
            take = min(n, SECTOR - inside)
            if self.key is not None and self._encrypted(sector):
                # decrypt a run of whole sectors at once
                first = sector
                last = (off + n - 1) // SECTOR
                run_end = first
                while run_end + 1 <= last and self._encrypted(run_end + 1):
                    run_end += 1
                raw = self._raw(first * SECTOR, (run_end - first + 1) * SECTOR)
                plain = bytearray()
                for i in range(0, len(raw), SECTOR):
                    s = first + i // SECTOR
                    plain += _cbc_decrypt(self.key, b"\0" * 12 + struct.pack(">I", s), raw[i:i + SECTOR])
                take = min(n, len(plain) - inside)
                out += plain[inside:inside + take]
            else:
                out += self._raw(off, take)
            off += take
            n -= take
        return bytes(out)

    # -- ISO 9660 ----------------------------------------------------------
    def _index(self):
        root = None
        joliet = False
        for sec in range(16, 32):
            vd = self.read_at(sec * SECTOR, SECTOR)
            if vd[1:6] != b"CD001" or vd[0] == 255:
                break
            rec = vd[156:156 + 34]
            # every number is stored twice (LE, then BE): extent LE at 2, length LE at 10
            loc = (struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0])
            if vd[0] == 1 and not joliet:
                root = loc
            if vd[0] == 2 and vd[88:90] == b"%/" and vd[90:91] in (b"@", b"C", b"E"):
                root = loc
                joliet = True
        if not root:
            raise IsoError("This is not a PS3 disc image (no ISO 9660 file system found).")
        self._walk(root[0], root[1], "", joliet, 0)

    def _walk(self, lba, size, prefix, joliet, depth):
        if depth > 64:
            return
        buf = self.read_at(lba * SECTOR, size)
        p = 0
        pending, extents = None, []
        while p < len(buf):
            ln = buf[p]
            if ln == 0:
                p = (p // SECTOR + 1) * SECTOR
                continue
            if ln < 34 or p + ln > len(buf):
                break
            r = buf[p:p + ln]
            p += ln
            ext, dlen = struct.unpack_from("<I", r, 2)[0], struct.unpack_from("<I", r, 10)[0]
            flags, nlen = r[25], r[32]
            raw = r[33:33 + nlen]
            if nlen == 1 and raw in (b"\0", b"\1"):
                continue
            name = raw.decode("utf-16-be", "replace") if joliet else raw.decode("latin-1")
            name = name.split(";")[0]
            if name.endswith("."):
                name = name[:-1]
            rel = prefix + name
            if flags & 0x02:
                self._walk(ext, dlen, rel + "/", joliet, depth + 1)
                continue
            if pending != rel:
                if pending:
                    self.files.setdefault(pending, extents)
                pending, extents = rel, []
            extents.append((ext * SECTOR, dlen))
            if not flags & 0x80:
                self.files.setdefault(pending, extents)
                pending, extents = None, []
        if pending:
            self.files.setdefault(pending, extents)

    # -- files -------------------------------------------------------------
    def find(self, rel):
        """Case-insensitive lookup: disc names can differ in case."""
        if rel in self.files:
            return rel
        low = rel.lower()
        for k in self.files:
            if k.lower() == low:
                return k
        return None

    def size(self, rel):
        return sum(n for _, n in self.files[rel])

    def read(self, rel):
        out = bytearray()
        for off, n in self.files[rel]:
            out += self.read_at(off, n)
        return bytes(out)

    def extract(self, rel, dest):
        with open(dest, "wb") as f:
            for off, n in self.files[rel]:
                while n:
                    take = min(n, 8 << 20)
                    f.write(self.read_at(off, take))
                    off += take
                    n -= take

    def looks_decrypted(self):
        """True when the EBOOT reads as a SELF/ELF: plain image, or the right key."""
        eb = self.find("PS3_GAME/USRDIR/EBOOT.BIN")
        if not eb:
            return True
        head = self.read_at(self.files[eb][0][0], 4)
        return head in (b"SCE\0", b"\x7fELF")

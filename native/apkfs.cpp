/*
 * CellNative game filesystem: the game's own files, read in place.
 *
 * Sources (any mix, given to cellnative_vfs_init one per line):
 *   dir:<folder>          a dump folder on the phone (PS3_GAME/..., or a PSN-style
 *                         folder with PARAM.SFO + USRDIR, which is served as PS3_GAME)
 *   iso:<file>[|<key>]    a disc image. Encrypted images (raw disc rips) are
 *                         decrypted on the fly: <key> is the 32-hex-digit disc key
 *   apk:<file>            files stored under assets/game/ in an APK
 *
 * (The section below describes the APK source, the first one written.)
 *
 * The converter stores the game's own files uncompressed inside the APK (and,
 * for games over ~3.8 GB, inside extra split APKs of the same app) under
 * assets/game/<path below the game root>, e.g. assets/game/PS3_GAME/USRDIR/x.
 * At startup this reads each APK's zip directory and remembers where every
 * game file's bytes are. The game's file calls are then served straight from
 * the APKs: nothing is unpacked, nothing is stored twice.
 *
 * The runtime maps every PS3 device (/dev_bdvd, /dev_hdd0, /app_home, cache)
 * to paths under one host root. That root is a real, writable folder in the
 * app's private storage, and this layer overlays the APK contents on it:
 *   - reads of a path that exists in the real folder use the real file,
 *   - otherwise, reads of a path packed in an APK are served from the APK,
 *   - writes, new files and new folders always go to the real folder,
 *   - directory listings show both.
 * So saves, caches and anything the game writes behave normally, and the
 * read-only disc data comes from the APKs.
 *
 * The libc calls the runtime uses are redirected with the linker's --wrap
 * (see cellnative.cmake): fopen, fdopen, open/__open_2, close, fileno, fstat,
 * stat, lstat, access, opendir, readdir, closedir, rewinddir. Calls on paths
 * outside the root, and every call when no game data is packed, go straight
 * to libc.
 */
#define _GNU_SOURCE 1
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" {
FILE* __real_fopen(const char* path, const char* mode);
FILE* __real_fdopen(int fd, const char* mode);
int __real_open(const char* path, int flags, ...);
int __real___open_2(const char* path, int flags);
int __real_close(int fd);
int __real_fileno(FILE* f);
int __real_fstat(int fd, struct stat* st);
int __real_stat(const char* path, struct stat* st);
int __real_lstat(const char* path, struct stat* st);
int __real_access(const char* path, int mode);
DIR* __real_opendir(const char* path);
struct dirent* __real_readdir(DIR* d);
int __real_closedir(DIR* d);
void __real_rewinddir(DIR* d);
}

namespace {

const char* kPrefix = "assets/game/";

struct Apk {
    int fd;
    std::string path;
    time_t mtime;
};

enum Kind : uint8_t { K_APK, K_ISO, K_DIR };

struct Extent {
    uint64_t off;     // byte offset in the image
    uint64_t len;
};

struct Entry {
    int apk;          // K_APK: index into g_apks; K_ISO: index into g_isos; K_DIR: index into g_paths
    uint64_t off;     // K_APK: where the stored bytes start in that APK
    uint64_t size;
    Kind kind = K_APK;
    std::vector<Extent> extents;   // K_ISO: the file's extents (several for files over 4 GB)
};

// ---------------------------------------------------------------- AES-128 (decrypt)
// Encrypted PS3 disc images: every sector inside an encrypted region is
// AES-128-CBC with the disc key and an IV holding the sector number.
struct Aes128 {
    uint32_t rk[44];
    bool ok = false;
};

uint8_t g_sbox[256], g_inv[256];
uint32_t g_td[4][256];

uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
uint8_t gmul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; }
    return r;
}

void aes_tables()
{
    static bool done = false;
    if (done) return;
    // S-box from the multiplicative inverse and the affine map
    uint8_t p = 1, q = 1;
    do {
        p = p ^ (uint8_t)(p << 1) ^ ((p & 0x80) ? 0x1b : 0);
        q ^= q << 1; q ^= q << 2; q ^= q << 4; if (q & 0x80) q ^= 0x09;
        uint8_t x = q ^ (uint8_t)((q << 1) | (q >> 7)) ^ (uint8_t)((q << 2) | (q >> 6))
                      ^ (uint8_t)((q << 3) | (q >> 5)) ^ (uint8_t)((q << 4) | (q >> 4));
        g_sbox[p] = x ^ 0x63;
    } while (p != 1);
    g_sbox[0] = 0x63;
    for (int i = 0; i < 256; i++) g_inv[g_sbox[i]] = (uint8_t)i;
    for (int i = 0; i < 256; i++) {
        uint8_t v = g_inv[i];
        uint32_t t = (uint32_t)gmul(v, 14) | (uint32_t)gmul(v, 9) << 8 | (uint32_t)gmul(v, 13) << 16
                   | (uint32_t)gmul(v, 11) << 24;
        for (int k = 0; k < 4; k++) g_td[k][i] = (t << (8 * k)) | (t >> (32 - 8 * k));
    }
    done = true;
}

uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
void wr32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

// Decryption round keys (equivalent inverse cipher).
void aes_key(Aes128* a, const uint8_t key[16])
{
    aes_tables();
    uint32_t w[44];
    for (int i = 0; i < 4; i++) w[i] = rd32(key + 4 * i);
    uint8_t rcon = 1;
    for (int i = 4; i < 44; i++) {
        uint32_t t = w[i - 1];
        if (i % 4 == 0) {
            t = (t >> 8) | (t << 24);
            t = (uint32_t)g_sbox[t & 0xff] | (uint32_t)g_sbox[(t >> 8) & 0xff] << 8
              | (uint32_t)g_sbox[(t >> 16) & 0xff] << 16 | (uint32_t)g_sbox[t >> 24] << 24;
            t ^= rcon;
            rcon = xt(rcon);
        }
        w[i] = w[i - 4] ^ t;
    }
    // reverse the round order; InvMixColumns on the middle round keys
    for (int r = 0; r <= 10; r++)
        for (int c = 0; c < 4; c++) {
            uint32_t k = w[(10 - r) * 4 + c];
            if (r > 0 && r < 10) {
                k = g_td[0][g_sbox[k & 0xff]] ^ g_td[1][g_sbox[(k >> 8) & 0xff]]
                  ^ g_td[2][g_sbox[(k >> 16) & 0xff]] ^ g_td[3][g_sbox[k >> 24]];
            }
            a->rk[r * 4 + c] = k;
        }
    a->ok = true;
}

void aes_block(const Aes128* a, const uint8_t in[16], uint8_t out[16])
{
    uint32_t s0 = rd32(in) ^ a->rk[0], s1 = rd32(in + 4) ^ a->rk[1];
    uint32_t s2 = rd32(in + 8) ^ a->rk[2], s3 = rd32(in + 12) ^ a->rk[3];
    for (int r = 1; r < 10; r++) {
        const uint32_t* k = a->rk + 4 * r;
        uint32_t t0 = g_td[0][s0 & 0xff] ^ g_td[1][(s3 >> 8) & 0xff] ^ g_td[2][(s2 >> 16) & 0xff] ^ g_td[3][s1 >> 24] ^ k[0];
        uint32_t t1 = g_td[0][s1 & 0xff] ^ g_td[1][(s0 >> 8) & 0xff] ^ g_td[2][(s3 >> 16) & 0xff] ^ g_td[3][s2 >> 24] ^ k[1];
        uint32_t t2 = g_td[0][s2 & 0xff] ^ g_td[1][(s1 >> 8) & 0xff] ^ g_td[2][(s0 >> 16) & 0xff] ^ g_td[3][s3 >> 24] ^ k[2];
        uint32_t t3 = g_td[0][s3 & 0xff] ^ g_td[1][(s2 >> 8) & 0xff] ^ g_td[2][(s1 >> 16) & 0xff] ^ g_td[3][s0 >> 24] ^ k[3];
        s0 = t0; s1 = t1; s2 = t2; s3 = t3;
    }
    const uint32_t* k = a->rk + 40;
    uint32_t o[4] = {
        (uint32_t)g_inv[s0 & 0xff] | (uint32_t)g_inv[(s3 >> 8) & 0xff] << 8 | (uint32_t)g_inv[(s2 >> 16) & 0xff] << 16 | (uint32_t)g_inv[s1 >> 24] << 24,
        (uint32_t)g_inv[s1 & 0xff] | (uint32_t)g_inv[(s0 >> 8) & 0xff] << 8 | (uint32_t)g_inv[(s3 >> 16) & 0xff] << 16 | (uint32_t)g_inv[s2 >> 24] << 24,
        (uint32_t)g_inv[s2 & 0xff] | (uint32_t)g_inv[(s1 >> 8) & 0xff] << 8 | (uint32_t)g_inv[(s0 >> 16) & 0xff] << 16 | (uint32_t)g_inv[s3 >> 24] << 24,
        (uint32_t)g_inv[s3 & 0xff] | (uint32_t)g_inv[(s2 >> 8) & 0xff] << 8 | (uint32_t)g_inv[(s1 >> 16) & 0xff] << 16 | (uint32_t)g_inv[s0 >> 24] << 24,
    };
    for (int i = 0; i < 4; i++) wr32(out + 4 * i, o[i] ^ k[i]);
}

// ---------------------------------------------------------------- disc images
const uint64_t kSector = 2048;

struct Iso {
    int fd;
    std::string path;
    time_t mtime;
    Aes128 aes;                                   // set when the image is encrypted
    std::vector<std::pair<uint32_t, uint32_t>> plain;   // unencrypted sector ranges, inclusive
};

std::vector<Iso> g_isos;
std::vector<std::string> g_paths;                 // K_DIR: the real file for each entry

bool iso_sector_encrypted(const Iso& iso, uint64_t sector)
{
    if (!iso.aes.ok || iso.plain.empty()) return false;
    if (sector > iso.plain.back().second) return false;          // past the table: plain
    for (const auto& r : iso.plain)
        if (sector >= r.first && sector <= r.second) return false;
    return true;
}

// Read len bytes at image offset off, decrypting encrypted sectors.
bool iso_read(const Iso& iso, uint64_t off, uint8_t* out, size_t len)
{
    while (len) {
        const uint64_t sector = off / kSector, in = off % kSector;
        const size_t n = (size_t)std::min<uint64_t>(len, kSector - in);
        if (!iso_sector_encrypted(iso, sector)) {
            if (pread(iso.fd, out, n, (off_t)off) != (ssize_t)n) return false;
        } else {
            uint8_t buf[kSector], plainbuf[kSector];
            if (pread(iso.fd, buf, kSector, (off_t)(sector * kSector)) != (ssize_t)kSector) return false;
            uint8_t iv[16] = { 0 };
            iv[12] = (uint8_t)(sector >> 24); iv[13] = (uint8_t)(sector >> 16);
            iv[14] = (uint8_t)(sector >> 8); iv[15] = (uint8_t)sector;
            for (size_t b = 0; b < kSector; b += 16) {
                aes_block(&iso.aes, buf + b, plainbuf + b);
                for (int i = 0; i < 16; i++) plainbuf[b + i] ^= iv[i];
                memcpy(iv, buf + b, 16);
            }
            memcpy(out, plainbuf + in, n);
        }
        off += n; out += n; len -= n;
    }
    return true;
}

bool g_enabled = false;
std::string g_root;                                   // real writable root, no trailing '/'
std::vector<Apk> g_apks;
std::unordered_map<std::string, Entry> g_files;       // "PS3_GAME/USRDIR/a.bin"
std::unordered_map<std::string, std::set<std::string>> g_children;   // dir -> names
std::unordered_set<std::string> g_dirs;               // "", "PS3_GAME", ...
uint64_t g_total = 0;

// ---------------------------------------------------------------- zip index
uint16_t le16(const unsigned char* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t le32(const unsigned char* p) { return (uint32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24); }

void add_dirs(const std::string& key)
{
    std::string child = key;
    for (;;) {
        size_t slash = child.rfind('/');
        std::string parent = slash == std::string::npos ? "" : child.substr(0, slash);
        std::string name = slash == std::string::npos ? child : child.substr(slash + 1);
        g_children[parent].insert(name);
        if (g_dirs.count(parent)) break;
        g_dirs.insert(parent);
        if (parent.empty()) break;
        child = parent;
    }
}

void add_file(const std::string& rel, Entry e);

bool index_apk(int apk_index, int fd, char* err, size_t errcap)
{
    struct stat st;
    if (__real_fstat(fd, &st) != 0) { snprintf(err, errcap, "fstat failed"); return false; }
    const uint64_t fsize = (uint64_t)st.st_size;
    // End of central directory: in the last 64 KiB + 22 bytes.
    const size_t tail = (size_t)std::min<uint64_t>(fsize, 65536 + 22);
    std::vector<unsigned char> buf(tail);
    if (pread(fd, buf.data(), tail, (off_t)(fsize - tail)) != (ssize_t)tail) {
        snprintf(err, errcap, "could not read the zip directory");
        return false;
    }
    long eocd = -1;
    for (long i = (long)tail - 22; i >= 0; i--)
        if (le32(&buf[i]) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) { snprintf(err, errcap, "no zip directory"); return false; }
    const uint32_t cd_size = le32(&buf[eocd + 12]);
    const uint32_t cd_off = le32(&buf[eocd + 16]);
    if ((uint64_t)cd_off + cd_size > fsize) { snprintf(err, errcap, "bad zip directory"); return false; }

    std::vector<unsigned char> cd(cd_size);
    if (pread(fd, cd.data(), cd_size, cd_off) != (ssize_t)cd_size) {
        snprintf(err, errcap, "could not read the zip directory");
        return false;
    }
    const size_t plen = strlen(kPrefix);
    for (size_t p = 0; p + 46 <= cd.size();) {
        if (le32(&cd[p]) != 0x02014b50) break;
        const uint16_t method = le16(&cd[p + 10]);
        const uint32_t csize = le32(&cd[p + 20]);
        const uint32_t usize = le32(&cd[p + 24]);
        const uint16_t nlen = le16(&cd[p + 28]), xlen = le16(&cd[p + 30]), clen = le16(&cd[p + 32]);
        const uint32_t lho = le32(&cd[p + 42]);
        if (p + 46 + nlen > cd.size()) break;
        std::string name((const char*)&cd[p + 46], nlen);
        p += 46 + nlen + xlen + clen;
        if (name.size() <= plen || name.compare(0, plen, kPrefix) != 0 || name.back() == '/') continue;
        if (method != 0 || csize != usize) {
            snprintf(err, errcap, "%s is compressed (the converter stores game files uncompressed)", name.c_str());
            return false;
        }
        unsigned char lh[30];
        if (pread(fd, lh, sizeof lh, lho) != (ssize_t)sizeof lh || le32(lh) != 0x04034b50) {
            snprintf(err, errcap, "bad local header for %s", name.c_str());
            return false;
        }
        const uint64_t data = (uint64_t)lho + 30 + le16(&lh[26]) + le16(&lh[28]);
        Entry e;
        e.kind = K_APK;
        e.apk = apk_index;
        e.off = data;
        e.size = usize;
        add_file(name.substr(plen), e);
    }
    return true;
}

// ---------------------------------------------------------------- ISO 9660
// Which folder of the source becomes which game path: a disc keeps its layout
// (PS3_GAME/...); a folder that IS the game folder (PARAM.SFO + USRDIR at the
// top: a PSN title, or PS3_GAME picked directly) is served as PS3_GAME.
std::string g_prefix_for_source;

void add_file(const std::string& rel, Entry e)
{
    std::string key = g_prefix_for_source + rel;
    auto it = g_files.find(key);
    if (it != g_files.end()) return;             // the first source wins
    g_total += e.size;
    g_files[key] = std::move(e);
    add_dirs(key);
}

std::string joliet_name(const uint8_t* p, size_t n)
{
    std::string out;                             // UCS-2 big-endian -> UTF-8
    for (size_t i = 0; i + 1 < n; i += 2) {
        unsigned c = (unsigned)p[i] << 8 | p[i + 1];
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xC0 | c >> 6); out += (char)(0x80 | (c & 0x3F)); }
        else { out += (char)(0xE0 | c >> 12); out += (char)(0x80 | ((c >> 6) & 0x3F)); out += (char)(0x80 | (c & 0x3F)); }
    }
    return out;
}

std::string iso_name(const uint8_t* p, size_t n, bool joliet)
{
    std::string name = joliet ? joliet_name(p, n) : std::string((const char*)p, n);
    size_t semi = name.rfind(';');
    if (semi != std::string::npos) name.resize(semi);           // "FILE.BIN;1"
    if (!name.empty() && name.back() == '.') name.pop_back();   // "NOEXT."
    return name;
}

bool iso_walk(int iso_index, uint64_t lba, uint64_t size, const std::string& dir, bool joliet, int depth,
              char* err, size_t errcap)
{
    if (depth > 64) { snprintf(err, errcap, "directory tree too deep"); return false; }
    const Iso& iso = g_isos[iso_index];
    std::vector<uint8_t> buf(size);
    if (!iso_read(iso, lba * kSector, buf.data(), buf.size())) {
        snprintf(err, errcap, "cannot read a directory of the image");
        return false;
    }
    std::string pending;                         // a multi-extent file being collected
    Entry pending_e;
    for (size_t p = 0; p < buf.size();) {
        const uint8_t len = buf[p];
        if (len == 0) { p = (p / kSector + 1) * kSector; continue; }   // rest of the sector is padding
        if (p + len > buf.size() || len < 34) break;
        const uint8_t* r = &buf[p];
        const uint32_t ext = rd32(r + 2), dlen = rd32(r + 10);
        const uint8_t flags = r[25], nlen = r[32];
        p += len;
        if (nlen == 1 && (r[33] == 0 || r[33] == 1)) continue;          // "." and ".."
        std::string name = iso_name(r + 33, nlen, joliet);
        if (name.empty()) continue;
        std::string rel = dir.empty() ? name : dir + "/" + name;
        if (flags & 0x02) {
            if (!iso_walk(iso_index, ext, dlen, rel, joliet, depth + 1, err, errcap)) return false;
            continue;
        }
        if (pending != rel) {
            if (!pending.empty()) add_file(pending, pending_e);
            pending = rel;
            pending_e = Entry();
            pending_e.kind = K_ISO;
            pending_e.apk = iso_index;
            pending_e.size = 0;
        }
        pending_e.extents.push_back(Extent{ (uint64_t)ext * kSector, dlen });
        pending_e.size += dlen;
        if (!(flags & 0x80)) {                   // last (or only) extent of this file
            add_file(pending, pending_e);
            pending.clear();
        }
    }
    if (!pending.empty()) add_file(pending, pending_e);
    return true;
}

bool index_iso(const std::string& path, const std::string& key_hex, char* err, size_t errcap)
{
    int fd = __real_open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) { snprintf(err, errcap, "cannot open: %s", strerror(errno)); return false; }
    struct stat st;
    __real_fstat(fd, &st);
    Iso iso;
    iso.fd = fd;
    iso.path = path;
    iso.mtime = st.st_mtime;
    // Sector 0: number of unencrypted regions, 4 unused bytes, then a start and
    // end sector (inclusive) for each; the sectors between them are encrypted.
    uint8_t s0[kSector];
    if (pread(fd, s0, sizeof s0, 0) == (ssize_t)sizeof s0) {
        auto be = [&](size_t o) { return (uint32_t)s0[o] << 24 | s0[o + 1] << 16 | s0[o + 2] << 8 | s0[o + 3]; };
        const uint32_t n = be(0);
        if (n >= 1 && n < 200)
            for (uint32_t i = 0; i < n; i++) iso.plain.push_back({ be(8 + 8 * i), be(12 + 8 * i) });
    }
    if (!key_hex.empty()) {
        uint8_t key[16];
        if (key_hex.size() != 32) { snprintf(err, errcap, "the disc key must be 32 hex digits"); return false; }
        for (int i = 0; i < 16; i++) {
            unsigned v;
            if (sscanf(key_hex.c_str() + 2 * i, "%2x", &v) != 1) { snprintf(err, errcap, "the disc key is not hex"); return false; }
            key[i] = (uint8_t)v;
        }
        aes_key(&iso.aes, key);
    }
    g_isos.push_back(iso);
    const int idx = (int)g_isos.size() - 1;

    // Prefer the Joliet tree (full-length, mixed-case names), else the primary one.
    uint64_t root_lba = 0, root_len = 0;
    bool joliet = false;
    for (uint64_t sec = 16; sec < 32; sec++) {
        uint8_t vd[kSector];
        if (!iso_read(g_isos[idx], sec * kSector, vd, sizeof vd)) break;
        if (memcmp(vd + 1, "CD001", 5) != 0) break;
        if (vd[0] == 255) break;
        const bool is_joliet = vd[0] == 2 && vd[88] == 0x25 && vd[89] == 0x2F &&
                               (vd[90] == 0x40 || vd[90] == 0x43 || vd[90] == 0x45);
        if (vd[0] == 1 && !joliet) { root_lba = rd32(vd + 156 + 2); root_len = rd32(vd + 156 + 10); }
        if (is_joliet) { root_lba = rd32(vd + 156 + 2); root_len = rd32(vd + 156 + 10); joliet = true; }
    }
    if (!root_lba) { snprintf(err, errcap, "not an ISO 9660 image"); return false; }
    return iso_walk(idx, root_lba, root_len, "", joliet, 0, err, errcap);
}

// ---------------------------------------------------------------- folders
bool walk_dir(const std::string& real, const std::string& rel, int depth)
{
    if (depth > 64) return true;
    DIR* d = __real_opendir(real.c_str());
    if (!d) return false;
    while (struct dirent* de = __real_readdir(d)) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        std::string rp = real + "/" + de->d_name, r = rel.empty() ? de->d_name : rel + "/" + de->d_name;
        struct stat st;
        if (__real_stat(rp.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { walk_dir(rp, r, depth + 1); continue; }
        Entry e;
        e.kind = K_DIR;
        e.apk = (int)g_paths.size();
        e.size = (uint64_t)st.st_size;
        g_paths.push_back(rp);
        add_file(r, e);
    }
    __real_closedir(d);
    return true;
}

bool is_game_folder(const std::string& path)   // PARAM.SFO + USRDIR at the top
{
    struct stat a, b;
    return __real_stat((path + "/PARAM.SFO").c_str(), &a) == 0 && __real_stat((path + "/USRDIR").c_str(), &b) == 0;
}

// ---------------------------------------------------------------- paths
// The path relative to the root, normalised ("a/b"), if it is under the root.
bool under_root(const char* path, std::string* key)
{
    if (!g_enabled || !path) return false;
    const size_t n = g_root.size();
    if (strncmp(path, g_root.c_str(), n) != 0) return false;
    if (path[n] != '/' && path[n] != '\0') return false;
    std::vector<std::string> parts;
    const char* s = path + n;
    while (*s) {
        while (*s == '/') s++;
        const char* e = s;
        while (*e && *e != '/') e++;
        std::string part(s, (size_t)(e - s));
        s = e;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (parts.empty()) return false;        // escapes the root: not ours
            parts.pop_back();
            continue;
        }
        parts.push_back(part);
    }
    key->clear();
    for (size_t i = 0; i < parts.size(); i++) {
        if (i) *key += '/';
        *key += parts[i];
    }
    return true;
}

bool real_exists(const char* path)
{
    struct stat st;
    return __real_stat(path, &st) == 0;
}

const Entry* packed_file(const char* path, std::string* key_out = nullptr)
{
    std::string key;
    if (!under_root(path, &key)) return nullptr;
    auto it = g_files.find(key);
    if (it == g_files.end()) return nullptr;
    if (key_out) *key_out = key;
    return &it->second;
}

bool packed_dir(const char* path, std::string* key_out)
{
    std::string key;
    if (!under_root(path, &key)) return false;
    if (!g_dirs.count(key)) return false;
    *key_out = key;
    return true;
}

void fill_stat(struct stat* st, const Entry* e, bool dir)
{
    memset(st, 0, sizeof *st);
    st->st_mode = dir ? (S_IFDIR | 0555) : (S_IFREG | 0444);
    st->st_nlink = 1;
    st->st_size = dir ? 4096 : (off_t)e->size;
    st->st_blksize = 4096;
    st->st_blocks = (blkcnt_t)((st->st_size + 511) / 512);
    time_t t = 0;
    if (e && e->kind == K_APK && e->apk < (int)g_apks.size()) t = g_apks[e->apk].mtime;
    else if (e && e->kind == K_ISO && e->apk < (int)g_isos.size()) t = g_isos[e->apk].mtime;
    else if (!g_apks.empty()) t = g_apks[0].mtime;
    else if (!g_isos.empty()) t = g_isos[0].mtime;
    st->st_mtime = st->st_atime = st->st_ctime = t;
}

// ---------------------------------------------------------------- open files
// A packed file opened with open() gets a stand-in descriptor number from a
// range real descriptors never reach; fdopen/fstat/close know these numbers.
const int kFakeBase = 1 << 29;

struct Handle {
    Entry e;
    uint64_t pos;
    int fake_fd;
};

std::mutex g_lock;
std::unordered_map<int, Handle*> g_fake;          // stand-in fd -> handle
std::unordered_map<FILE*, Handle*> g_streams;     // FILE* we made -> handle
int g_next_fake = kFakeBase;

int new_fake(Handle* h)
{
    std::lock_guard<std::mutex> lk(g_lock);
    int fd = g_next_fake++;
    if (g_next_fake >= kFakeBase + (1 << 28)) g_next_fake = kFakeBase;
    h->fake_fd = fd;
    g_fake[fd] = h;
    return fd;
}

Handle* fake_lookup(int fd)
{
    if (fd < kFakeBase) return nullptr;
    std::lock_guard<std::mutex> lk(g_lock);
    auto it = g_fake.find(fd);
    return it == g_fake.end() ? nullptr : it->second;
}

ssize_t h_read(void* c, char* buf, size_t n)
{
    Handle* h = (Handle*)c;
    if (h->pos >= h->e.size) return 0;
    n = (size_t)std::min<uint64_t>(n, h->e.size - h->pos);
    if (h->e.kind == K_APK) {
        ssize_t got = pread(g_apks[h->e.apk].fd, buf, n, (off_t)(h->e.off + h->pos));
        if (got > 0) h->pos += (uint64_t)got;
        return got;
    }
    // K_ISO: walk the extents (one per 4 GB of file)
    size_t done = 0;
    uint64_t pos = h->pos, base = 0;
    for (const Extent& x : h->e.extents) {
        if (done == n) break;
        if (pos < base + x.len) {
            const uint64_t in = pos - base;
            const size_t take = (size_t)std::min<uint64_t>(n - done, x.len - in);
            if (!iso_read(g_isos[h->e.apk], x.off + in, (uint8_t*)buf + done, take)) {
                if (done) break;
                errno = EIO;
                return -1;
            }
            done += take;
            pos += take;
        }
        base += x.len;
    }
    h->pos = pos;
    return (ssize_t)done;
}

ssize_t h_write(void*, const char*, size_t)
{
    errno = EROFS;
    return -1;
}

int h_seek(void* c, off64_t* off, int whence)
{
    Handle* h = (Handle*)c;
    int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)h->pos
                 : whence == SEEK_END ? (int64_t)h->e.size : -1;
    if (base < 0) { errno = EINVAL; return -1; }
    const int64_t np = base + (int64_t)*off;
    if (np < 0) { errno = EINVAL; return -1; }
    h->pos = (uint64_t)np;
    *off = np;
    return 0;
}

int h_close(void* c)
{
    Handle* h = (Handle*)c;
    std::lock_guard<std::mutex> lk(g_lock);
    g_fake.erase(h->fake_fd);
    for (auto it = g_streams.begin(); it != g_streams.end(); ++it)
        if (it->second == h) { g_streams.erase(it); break; }
    delete h;
    return 0;
}

#if defined(__ANDROID__)
// Bionic has the BSD funopen64 rather than glibc's fopencookie.
int b_read(void* c, char* buf, int n) { return (int)h_read(c, buf, (size_t)n); }
int b_write(void* c, const char* buf, int n) { return (int)h_write(c, buf, (size_t)n); }
fpos64_t b_seek(void* c, fpos64_t off, int whence)
{
    off64_t o = (off64_t)off;
    return h_seek(c, &o, whence) == 0 ? (fpos64_t)o : (fpos64_t)-1;
}
#endif

FILE* stream_for(Handle* h)
{
#if defined(__ANDROID__)
    FILE* f = funopen64(h, b_read, b_write, b_seek, h_close);
#else
    cookie_io_functions_t io = { h_read, h_write, h_seek, h_close };
    FILE* f = fopencookie(h, "rb", io);
#endif
    if (!f) return nullptr;
    setvbuf(f, nullptr, _IOFBF, 256 * 1024);       // fewer, larger reads from the APK
    std::lock_guard<std::mutex> lk(g_lock);
    g_streams[f] = h;
    return f;
}

bool read_only_mode(const char* mode)
{
    return mode && !strchr(mode, 'w') && !strchr(mode, 'a') && !strchr(mode, '+');
}

// ---------------------------------------------------------------- directories
struct FakeDir {
    uint32_t magic;
    std::vector<std::pair<std::string, unsigned char>> names;
    size_t next;
    struct dirent ent;
};
const uint32_t kDirMagic = 0xCE11D1A5;
std::unordered_set<void*> g_fake_dirs;

FakeDir* as_fake(DIR* d)
{
    std::lock_guard<std::mutex> lk(g_lock);
    return g_fake_dirs.count((void*)d) ? (FakeDir*)d : nullptr;
}

}  // namespace

// ==================================================================== setup
static void set_root(const char* root)
{
    g_root = root;
    while (g_root.size() > 1 && g_root.back() == '/') g_root.pop_back();
}

static bool add_apk_source(const std::string& path, char* msg, size_t msgcap)
{
    int fd = __real_open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) { snprintf(msg, msgcap, "cannot open %s: %s", path.c_str(), strerror(errno)); return false; }
    struct stat st;
    __real_fstat(fd, &st);
    g_apks.push_back(Apk{ fd, path, st.st_mtime });
    char err[512];
    g_prefix_for_source.clear();
    if (!index_apk((int)g_apks.size() - 1, fd, err, sizeof err)) {
        snprintf(msg, msgcap, "%s: %s", path.c_str(), err);
        return false;
    }
    return true;
}

static void summarise(char* msg, size_t msgcap)
{
    g_enabled = !g_files.empty();
    snprintf(msg, msgcap, "%zu game files (%.1f GB), served in place under %s", g_files.size(), g_total / 1e9,
             g_root.c_str());
}

/* Sources, one per line: "dir:<folder>", "iso:<image>[|<32-hex disc key>]", "apk:<file>".
 * Returns the number of game files, or -1 with msg saying what went wrong. */
extern "C" int cellnative_vfs_init(const char* root, const char* sources, char* msg, size_t msgcap)
{
    msg[0] = 0;
    if (!root || !*root || !sources || !*sources) return 0;
    set_root(root);
    std::string all = sources;
    size_t start = 0;
    while (start < all.size()) {
        size_t end = all.find('\n', start);
        if (end == std::string::npos) end = all.size();
        std::string line = all.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() < 5) continue;
        const std::string kind = line.substr(0, 4), arg = line.substr(4);
        char err[512] = "";
        if (kind == "apk:") {
            if (!add_apk_source(arg, msg, msgcap)) return -1;
        } else if (kind == "dir:") {
            std::string dir = arg;
            while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
            g_prefix_for_source = is_game_folder(dir) ? "PS3_GAME/" : "";
            if (!walk_dir(dir, "", 0)) { snprintf(msg, msgcap, "cannot read the folder %s: %s", dir.c_str(), strerror(errno)); return -1; }
        } else if (kind == "iso:") {
            size_t bar = arg.find('|');
            std::string path = arg.substr(0, bar), key = bar == std::string::npos ? "" : arg.substr(bar + 1);
            g_prefix_for_source.clear();
            if (!index_iso(path, key, err, sizeof err)) { snprintf(msg, msgcap, "%s: %s", path.c_str(), err); return -1; }
        }
    }
    g_prefix_for_source.clear();
    summarise(msg, msgcap);
    return (int)g_files.size();
}

/* The APK-only form: a ':'-separated list of APK files. */
extern "C" int cellnative_apkfs_init(const char* root, const char* apk_list, char* msg, size_t msgcap)
{
    if (!apk_list || !*apk_list) { msg[0] = 0; return 0; }
    std::string spec, list = apk_list;
    size_t start = 0;
    while (start <= list.size()) {
        size_t end = list.find(':', start);
        if (end == std::string::npos) end = list.size();
        if (end > start) spec += "apk:" + list.substr(start, end - start) + "\n";
        start = end + 1;
    }
    return cellnative_vfs_init(root, spec.c_str(), msg, msgcap);
}

/* For tests and the converter's checks: AES-128 single-block decrypt. */
extern "C" void cellnative_aes128_decrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    Aes128 a;
    aes_key(&a, key);
    aes_block(&a, in, out);
}

// ==================================================================== wrappers
extern "C" {

FILE* __wrap_fopen(const char* path, const char* mode)
{
    if (g_enabled && read_only_mode(mode) && !real_exists(path)) {
        if (const Entry* e = packed_file(path)) {
            if (e->kind == K_DIR) return __real_fopen(g_paths[e->apk].c_str(), mode);
            Handle* h = new Handle{ *e, 0, -1 };
            new_fake(h);
            FILE* f = stream_for(h);
            if (!f) { h_close(h); errno = ENOMEM; }
            return f;
        }
        std::string key;
        if (packed_dir(path, &key)) { errno = EISDIR; return nullptr; }
    }
    return __real_fopen(path, mode);
}

int __wrap_open(const char* path, int flags, ...)
{
    mode_t mode = 0;
    if (flags & (O_CREAT | O_TMPFILE)) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    if (g_enabled && (flags & O_ACCMODE) == O_RDONLY && !(flags & O_CREAT) && !real_exists(path)) {
        if (const Entry* e = packed_file(path)) {
            if (flags & O_DIRECTORY) { errno = ENOTDIR; return -1; }
            if (e->kind == K_DIR) return __real_open(g_paths[e->apk].c_str(), flags);
            return new_fake(new Handle{ *e, 0, -1 });
        }
    }
    return __real_open(path, flags, mode);
}

int __wrap___open_2(const char* path, int flags)
{
    return __wrap_open(path, flags);
}

FILE* __wrap_fdopen(int fd, const char* mode)
{
    if (Handle* h = fake_lookup(fd)) {
        if (!read_only_mode(mode)) { errno = EROFS; return nullptr; }
        return stream_for(h);       // the FILE* now owns the handle
    }
    return __real_fdopen(fd, mode);
}

int __wrap_close(int fd)
{
    if (Handle* h = fake_lookup(fd)) {
        bool streamed;
        {
            std::lock_guard<std::mutex> lk(g_lock);
            streamed = std::any_of(g_streams.begin(), g_streams.end(),
                                   [h](const std::pair<FILE* const, Handle*>& p) { return p.second == h; });
        }
        if (!streamed) h_close(h);  // a FILE* made by fdopen closes it with fclose
        return 0;
    }
    return __real_close(fd);
}

int __wrap_fileno(FILE* f)
{
    {
        std::lock_guard<std::mutex> lk(g_lock);
        auto it = g_streams.find(f);
        if (it != g_streams.end()) return it->second->fake_fd;
    }
    return __real_fileno(f);
}

int __wrap_fstat(int fd, struct stat* st)
{
    if (Handle* h = fake_lookup(fd)) {
        fill_stat(st, &h->e, false);
        return 0;
    }
    return __real_fstat(fd, st);
}

int __wrap_stat(const char* path, struct stat* st)
{
    int r = __real_stat(path, st);
    if (r == 0 || !g_enabled) return r;
    const int saved = errno;
    if (const Entry* e = packed_file(path)) {
        if (e->kind == K_DIR) return __real_stat(g_paths[e->apk].c_str(), st);
        fill_stat(st, e, false);
        return 0;
    }
    std::string key;
    if (packed_dir(path, &key)) { fill_stat(st, nullptr, true); return 0; }
    errno = saved;
    return r;
}

int __wrap_lstat(const char* path, struct stat* st)
{
    int r = __real_lstat(path, st);
    if (r == 0 || !g_enabled) return r;
    const int saved = errno;
    if (const Entry* e = packed_file(path)) {
        if (e->kind == K_DIR) return __real_stat(g_paths[e->apk].c_str(), st);
        fill_stat(st, e, false);
        return 0;
    }
    std::string key;
    if (packed_dir(path, &key)) { fill_stat(st, nullptr, true); return 0; }
    errno = saved;
    return r;
}

int __wrap_access(const char* path, int mode)
{
    int r = __real_access(path, mode);
    if (r == 0 || !g_enabled || (mode & W_OK)) return r;
    std::string key;
    if (packed_file(path) || packed_dir(path, &key)) return 0;
    return r;
}

DIR* __wrap_opendir(const char* path)
{
    std::string key;
    if (!packed_dir(path, &key)) return __real_opendir(path);
    FakeDir* fd = new FakeDir();
    fd->magic = kDirMagic;
    fd->next = 0;
    std::set<std::string> seen;
    fd->names.push_back({ ".", DT_DIR });
    fd->names.push_back({ "..", DT_DIR });
    for (const std::string& name : g_children[key]) {
        std::string child = key.empty() ? name : key + "/" + name;
        fd->names.push_back({ name, (unsigned char)(g_dirs.count(child) ? DT_DIR : DT_REG) });
        seen.insert(name);
    }
    if (DIR* real = __real_opendir(path)) {        // things the game wrote here too
        while (struct dirent* de = __real_readdir(real)) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || seen.count(de->d_name)) continue;
            fd->names.push_back({ de->d_name, de->d_type });
        }
        __real_closedir(real);
    }
    std::lock_guard<std::mutex> lk(g_lock);
    g_fake_dirs.insert(fd);
    return (DIR*)fd;
}

struct dirent* __wrap_readdir(DIR* d)
{
    FakeDir* fd = as_fake(d);
    if (!fd) return __real_readdir(d);
    if (fd->next >= fd->names.size()) return nullptr;
    const auto& n = fd->names[fd->next++];
    memset(&fd->ent, 0, sizeof fd->ent);
    fd->ent.d_ino = (ino_t)(fd->next + 1);
    fd->ent.d_off = (off_t)fd->next;
    fd->ent.d_reclen = sizeof fd->ent;
    fd->ent.d_type = n.second;
    snprintf(fd->ent.d_name, sizeof fd->ent.d_name, "%s", n.first.c_str());
    return &fd->ent;
}

int __wrap_closedir(DIR* d)
{
    if (FakeDir* fd = as_fake(d)) {
        {
            std::lock_guard<std::mutex> lk(g_lock);
            g_fake_dirs.erase(fd);
        }
        delete fd;
        return 0;
    }
    return __real_closedir(d);
}

void __wrap_rewinddir(DIR* d)
{
    if (FakeDir* fd = as_fake(d)) { fd->next = 0; return; }
    __real_rewinddir(d);
}

}  // extern "C"

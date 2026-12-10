#include "importer.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include "host.h"

namespace fs = std::filesystem;

namespace {

struct Disc {
    std::ifstream f;
    int sectorSize = 2048, dataOffset = 0;
    bool open(const std::string& path, std::string& err) {
        std::string p = path;
        std::string lower = p;
        for (auto& c : lower) c = (char)tolower((unsigned char)c);
        if (lower.size() > 4 && lower.substr(lower.size() - 4) == ".cue") {
            std::ifstream cf(p);
            std::string line, bin;
            while (std::getline(cf, line)) {
                size_t a = line.find("FILE");
                if (a == std::string::npos) continue;
                size_t q1 = line.find('"', a), q2 = q1 == std::string::npos ? q1 : line.find('"', q1 + 1);
                if (q1 != std::string::npos && q2 != std::string::npos) bin = line.substr(q1 + 1, q2 - q1 - 1);
                else {
                    std::string rest = line.substr(a + 4);
                    size_t s = rest.find_first_not_of(' ');
                    size_t e = rest.find(' ', s);
                    bin = rest.substr(s, e - s);
                }
                break;
            }
            if (bin.empty()) { err = "The .cue file doesn't name a .bin file."; return false; }
            fs::path bp = fs::path(p).parent_path() / bin;
            if (!fs::exists(bp)) {
                // case-insensitive search in the same folder
                std::error_code ec;
                for (auto& e : fs::directory_iterator(fs::path(p).parent_path(), ec)) {
                    std::string n = e.path().filename().string(), b2 = bin;
                    for (auto& c : n) c = (char)tolower((unsigned char)c);
                    for (auto& c : b2) c = (char)tolower((unsigned char)c);
                    if (n == b2) { bp = e.path(); break; }
                }
            }
            p = bp.string();
        }
        f.open(p, std::ios::binary);
        if (!f) { err = "Could not open " + p; return false; }
        f.seekg(0, std::ios::end);
        uint64_t size = (uint64_t)f.tellg();
        f.seekg(0);
        unsigned char hdr[16] = {};
        f.read((char*)hdr, 16);
        static const unsigned char sync[12] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
        if (memcmp(hdr, sync, 12) == 0) {
            sectorSize = 2352;
            dataOffset = hdr[15] == 2 ? 24 : 16;
        } else if (size % 2352 == 0 && size % 2048 != 0) {
            sectorSize = 2352;
            dataOffset = 16;
        }
        return true;
    }
    bool read(uint32_t lba, uint8_t* out, uint32_t count = 1) {
        for (uint32_t i = 0; i < count; i++) {
            f.seekg((std::streamoff)(lba + i) * sectorSize + dataOffset);
            f.read((char*)out + 2048 * i, 2048);
            if (!f) return false;
        }
        return true;
    }
};

struct Entry {
    std::string name;
    uint32_t lba, size;
    bool dir;
};

std::vector<Entry> readDir(Disc& d, uint32_t lba, uint32_t size) {
    std::vector<Entry> out;
    std::vector<uint8_t> buf(((size + 2047) / 2048) * 2048);
    if (!d.read(lba, buf.data(), (uint32_t)buf.size() / 2048)) return out;
    size_t p = 0;
    while (p < size) {
        uint8_t len = buf[p];
        if (len == 0) { p = (p / 2048 + 1) * 2048; continue; }
        Entry e;
        memcpy(&e.lba, &buf[p + 2], 4);
        memcpy(&e.size, &buf[p + 10], 4);
        e.dir = buf[p + 25] & 2;
        uint8_t nl = buf[p + 32];
        e.name.assign((const char*)&buf[p + 33], nl);
        size_t semi = e.name.find(';');
        if (semi != std::string::npos) e.name = e.name.substr(0, semi);
        if (!e.name.empty() && e.name.back() == '.') e.name.pop_back();
        for (auto& c : e.name) c = (char)toupper((unsigned char)c);
        if (!(nl == 1 && (buf[p + 33] == 0 || buf[p + 33] == 1))) out.push_back(e);
        p += len;
    }
    return out;
}


// ------------------------------------------------------------------------------------------ inflate
// Raw DEFLATE (RFC 1951) decoder, for the InstallShield cabinet that holds Clifford.exe.
struct Inflater {
    const uint8_t* in;
    size_t inLen, pos = 0;
    uint32_t bitBuf = 0;
    int bitCnt = 0;
    std::vector<uint8_t>& out;
    bool err = false;
    Inflater(const uint8_t* d, size_t n, std::vector<uint8_t>& o) : in(d), inLen(n), out(o) {}
    int bits(int need) {
        uint32_t v = bitBuf;
        while (bitCnt < need) {
            if (pos >= inLen) { err = true; return 0; }
            v |= (uint32_t)in[pos++] << bitCnt;
            bitCnt += 8;
        }
        bitBuf = v >> need;
        bitCnt -= need;
        return (int)(v & ((1u << need) - 1));
    }
    struct Huff { int16_t count[16]; int16_t sym[320]; };
    static int build(Huff& h, const int16_t* lengths, int n) {
        for (int i = 0; i < 16; i++) h.count[i] = 0;
        for (int i = 0; i < n; i++) h.count[lengths[i]]++;
        if (h.count[0] == n) return 0;
        int left = 1;
        for (int len = 1; len < 16; len++) { left <<= 1; left -= h.count[len]; if (left < 0) return left; }
        int16_t offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; len++) offs[len + 1] = (int16_t)(offs[len] + h.count[len]);
        for (int i = 0; i < n; i++) if (lengths[i]) h.sym[offs[lengths[i]]++] = (int16_t)i;
        return left;
    }
    int decode(const Huff& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; len++) {
            code |= bits(1);
            if (err) return -1;
            int count = h.count[len];
            if (code - count < first) return h.sym[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        err = true;
        return -1;
    }
    bool codes(const Huff& lencode, const Huff& distcode) {
        static const int16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const int16_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const int16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const int16_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int sym = decode(lencode);
            if (sym < 0 || err) return false;
            if (sym < 256) { out.push_back((uint8_t)sym); continue; }
            if (sym == 256) return true;
            sym -= 257;
            if (sym >= 29) return false;
            int len = lbase[sym] + bits(lext[sym]);
            int ds = decode(distcode);
            if (ds < 0 || ds >= 30) return false;
            size_t dist = (size_t)(dbase[ds] + bits(dext[ds]));
            if (err || dist > out.size()) return false;
            size_t from = out.size() - dist;
            for (int i = 0; i < len; i++) out.push_back(out[from + (size_t)i]);
        }
    }
    bool run() {
        int last;
        do {
            last = bits(1);
            int type = bits(2);
            if (err) return false;
            if (type == 0) {
                bitBuf = 0;
                bitCnt = 0;
                if (pos + 4 > inLen) return false;
                unsigned len = in[pos] | (in[pos + 1] << 8);
                pos += 4;
                if (pos + len > inLen) return false;
                out.insert(out.end(), in + pos, in + pos + len);
                pos += len;
            } else if (type == 1) {
                static Huff lc, dc;
                static bool ready = false;
                if (!ready) {
                    int16_t l[288];
                    int i = 0;
                    for (; i < 144; i++) l[i] = 8;
                    for (; i < 256; i++) l[i] = 9;
                    for (; i < 280; i++) l[i] = 7;
                    for (; i < 288; i++) l[i] = 8;
                    build(lc, l, 288);
                    for (i = 0; i < 30; i++) l[i] = 5;
                    build(dc, l, 30);
                    ready = true;
                }
                if (!codes(lc, dc)) return false;
            } else if (type == 2) {
                static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
                if (err || nlen > 286 || ndist > 30) return false;
                int16_t lengths[320] = {};
                for (int i = 0; i < ncode; i++) lengths[order[i]] = (int16_t)bits(3);
                Huff lc, dc;
                if (build(lc, lengths, 19) != 0) return false;
                int index = 0;
                while (index < nlen + ndist) {
                    int sym = decode(lc);
                    if (sym < 0) return false;
                    if (sym < 16) { lengths[index++] = (int16_t)sym; continue; }
                    int len = 0, rep;
                    if (sym == 16) { if (!index) return false; len = lengths[index - 1]; rep = 3 + bits(2); }
                    else if (sym == 17) rep = 3 + bits(3);
                    else rep = 11 + bits(7);
                    if (index + rep > nlen + ndist) return false;
                    while (rep--) lengths[index++] = (int16_t)len;
                }
                if (!lengths[256]) return false;
                int e = build(lc, lengths, nlen);
                if (e < 0 || (e > 0 && nlen - lc.count[0] != 1)) return false;
                e = build(dc, lengths + nlen, ndist);
                if (e < 0 || (e > 0 && ndist - dc.count[0] != 1)) return false;
                if (!codes(lc, dc)) return false;
            } else return false;
        } while (!last && !err);
        return !err;
    }
};

// Reads a whole file from the disc into memory.
bool readWhole(Disc& d, const Entry& e, std::vector<uint8_t>& out) {
    out.resize(((size_t)e.size + 2047) / 2048 * 2048);
    if (!d.read(e.lba, out.data(), (uint32_t)(out.size() / 2048))) return false;
    out.resize(e.size);
    return true;
}

// InstallShield 5 cabinet (data1.hdr + data1.cab): finds a file by name and inflates it. The file data
// is a series of chunks, each a 16-bit length followed by an independent raw DEFLATE stream.
bool cabExtract(const std::vector<uint8_t>& hdr, const std::vector<uint8_t>& cab, const std::string& want,
                std::vector<uint8_t>& out, std::string& error) {
    auto u32 = [](const std::vector<uint8_t>& v, size_t o) -> uint32_t {
        return o + 4 <= v.size() ? v[o] | (v[o + 1] << 8) | (v[o + 2] << 16) | ((uint32_t)v[o + 3] << 24) : 0;
    };
    auto u16 = [](const std::vector<uint8_t>& v, size_t o) -> uint32_t { return o + 2 <= v.size() ? v[o] | (v[o + 1] << 8) : 0; };
    if (u32(hdr, 0) != 0x28635349 || u32(cab, 0) != 0x28635349) { error = "The installer cabinet on this CD image is damaged."; return false; }
    size_t cdo = u32(hdr, 12);
    size_t ft = cdo + u32(hdr, cdo + 0x0c);
    uint32_t dirs = u32(hdr, cdo + 0x1c), files = u32(hdr, cdo + 0x28);
    std::string w = want;
    for (auto& ch : w) ch = (char)toupper((unsigned char)ch);
    for (uint32_t i = 0; i < files; i++) {
        size_t p = ft + u32(hdr, ft + 4 * (dirs + i));
        size_t no = ft + u32(hdr, p);
        std::string name;
        while (no < hdr.size() && hdr[no] && name.size() < 260) name += (char)toupper(hdr[no++]);
        if (name != w) continue;
        uint32_t flags = u16(hdr, p + 8), expanded = u32(hdr, p + 10), compressed = u32(hdr, p + 14), off = u32(hdr, p + 0x26);
        out.clear();
        out.reserve(expanded);
        if (!(flags & 4)) {  // stored
            if ((size_t)off + expanded > cab.size()) break;
            out.assign(cab.begin() + off, cab.begin() + off + expanded);
            return true;
        }
        size_t q = off, end = (size_t)off + compressed;
        if (end > cab.size()) break;
        while (q + 2 <= end) {
            size_t n = u16(cab, q);
            q += 2;
            if (q + n > end) break;
            Inflater inf(cab.data() + q, n, out);
            if (!inf.run()) { error = "Could not unpack " + want + " from the installer cabinet."; return false; }
            q += n;
        }
        if (out.size() != expanded) break;
        return true;
    }
    error = "The installer cabinet on this CD image doesn't contain " + want + ".";
    return false;
}

bool writeFile(const fs::path& p, const std::vector<uint8_t>& d, std::string& error) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".part";
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        if (!o) { error = "Could not write " + p.string(); return false; }
        o.write((const char*)d.data(), (std::streamsize)d.size());
        if (!o) { error = "Could not write " + p.string() + " (is the disk full?)"; return false; }
    }
    fs::rename(tmp, p, ec);
    if (ec) { error = "Could not write " + p.string(); return false; }
    return true;
}

// Copies one file from the disc (resumable: a complete copy is kept).
bool copyFile(Disc& d, const Entry& e, const fs::path& out, uint64_t& done, uint64_t total,
              const std::function<void(float)>& progress, std::string& error) {
    std::error_code ec;
    fs::create_directories(out.parent_path(), ec);
    if (fs::file_size(out, ec) == e.size && !ec) { done += e.size; return true; }
    fs::path tmp = out;
    tmp += ".part";
    std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
    if (!o) { error = "Could not write " + tmp.string(); return false; }
    std::vector<uint8_t> buf(2048 * 64);
    uint32_t remain = e.size, lba = e.lba;
    while (remain) {
        uint32_t secs = std::min<uint32_t>(64, (remain + 2047) / 2048);
        if (!d.read(lba, buf.data(), secs)) { error = "Read error in the CD image (it may be incomplete)."; return false; }
        uint32_t n = std::min<uint32_t>(remain, secs * 2048);
        o.write((const char*)buf.data(), n);
        if (!o) { error = "Could not write " + out.string() + " (is the disk full?)"; return false; }
        remain -= n;
        lba += secs;
        done += n;
        if (progress && total) progress((float)done / (float)total);
    }
    o.close();
    fs::rename(tmp, out, ec);
    if (ec) { error = "Could not write " + out.string(); return false; }
    return true;
}

}  // namespace

// What the original setup installs, and what the game reads from the CD:
//   CD (drive D:)       DATA\CLIFFORD.IEF (399 MB: all pictures, animation and sound)
//   C:\Program Files\Scholastic\Clifford
//                       Clifford.exe and CL_Cache.ief (from the installer cabinet DATA1.CAB), IET.ief
//   C:\WINDOWS\FONTS    the ScholBroadway fonts (SUPPORT\*.TTF)
static const uint64_t kExeSize = 1323008;

static fs::path installDir(const std::string& dataDir) { return fs::path(dataDir) / "C" / "Program Files" / "Scholastic" / "Clifford"; }

bool cdImported(const std::string& dataDir) {
    std::error_code ec;
    fs::path inst = installDir(dataDir);
    return fs::file_size(inst / "Clifford.exe", ec) == kExeSize && fs::exists(inst / "CL_Cache.ief", ec) &&
           fs::exists(fs::path(dataDir) / "CD" / "DATA" / "CLIFFORD.IEF", ec) && fs::exists(fs::path(dataDir) / "CD" / ".imported", ec);
}

bool importCD(const std::string& imagePath, const std::string& dataDir, std::function<void(float)> progress,
              std::string& error) {
    Disc d;
    if (!d.open(imagePath, error)) return false;
    uint8_t pvd[2048];
    if (!d.read(16, pvd) || memcmp(pvd + 1, "CD001", 5) != 0) {
        error = "This doesn't look like a CD image (no ISO 9660 file system found).";
        return false;
    }
    Entry root{"", 0, 0, true};
    memcpy(&root.lba, pvd + 156 + 2, 4);
    memcpy(&root.size, pvd + 156 + 10, 4);
    auto top = readDir(d, root.lba, root.size);
    auto find = [](const std::vector<Entry>& v, const char* n, bool dir) -> const Entry* {
        for (auto& e : v) if (e.dir == dir && e.name == n) return &e;
        return nullptr;
    };
    const Entry *dataDirE = find(top, "DATA", true), *support = find(top, "SUPPORT", true);
    const Entry *hdrE = find(top, "DATA1.HDR", false), *cabE = find(top, "DATA1.CAB", false), *iet = find(top, "IET.IEF", false);
    std::vector<Entry> dataFiles, supportFiles;
    if (dataDirE) dataFiles = readDir(d, dataDirE->lba, dataDirE->size);
    if (support) supportFiles = readDir(d, support->lba, support->size);
    const Entry* ief = find(dataFiles, "CLIFFORD.IEF", false);
    if (!ief || !hdrE || !cabE || !iet) {
        error = "This CD image doesn't contain Clifford the Big Red Dog: Learning Activities (DATA\\CLIFFORD.IEF and the "
                "installer files weren't found).";
        return false;
    }
    std::error_code ec;
    fs::path inst = installDir(dataDir);
    fs::create_directories(inst, ec);
    // the program and its cache file, from the installer cabinet
    std::vector<uint8_t> hdr, cab, exe, cache;
    if (!readWhole(d, *hdrE, hdr) || !readWhole(d, *cabE, cab)) { error = "Read error in the CD image (it may be incomplete)."; return false; }
    if (!cabExtract(hdr, cab, "Clifford.exe", exe, error)) return false;
    if (exe.size() != kExeSize) {
        error = "This CD image has a different version of Clifford Learning Activities than the one this port supports "
                "(Clifford.exe should be 1,323,008 bytes).";
        return false;
    }
    if (!cabExtract(hdr, cab, "CL_Cache.ief", cache, error)) return false;
    uint64_t total = (uint64_t)ief->size + iet->size + exe.size() + cache.size(), done = 0;
    for (auto& f : supportFiles) if (!f.dir) total += f.size;
    if (!writeFile(inst / "Clifford.exe", exe, error)) return false;
    done += exe.size();
    if (!writeFile(inst / "CL_Cache.ief", cache, error)) return false;
    done += cache.size();
    if (progress) progress((float)done / (float)total);
    if (!copyFile(d, *iet, inst / "IET.ief", done, total, progress, error)) return false;
    for (auto& f : supportFiles) {
        if (f.dir) continue;
        std::string n = f.name;
        if (n.size() > 4 && n.substr(n.size() - 4) == ".TTF" &&
            !copyFile(d, f, fs::path(dataDir) / "C" / "WINDOWS" / "FONTS" / n, done, total, progress, error))
            return false;
    }
    if (!copyFile(d, *ief, fs::path(dataDir) / "CD" / "DATA" / "CLIFFORD.IEF", done, total, progress, error)) return false;
    std::ofstream(fs::path(dataDir) / "CD" / ".imported") << "ok\n";
    if (!cdImported(dataDir)) {
        error = "The game files on this CD image are incomplete.";
        return false;
    }
    return true;
}

void prepareDrives(const std::string& dataDir) {
    std::error_code ec;
    fs::create_directories(fs::path(dataDir) / "C" / "WINDOWS" / "TEMP", ec);
    fs::create_directories(fs::path(dataDir) / "C" / "WINDOWS" / "FONTS", ec);
}

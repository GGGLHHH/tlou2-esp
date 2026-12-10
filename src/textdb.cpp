#include "textdb.h"

#include <bcrypt.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace textdb {
namespace {

// ---- LZ4 块解压（DSAR 的块用它）----
bool Lz4Block(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstLen)
{
    size_t i = 0, o = 0;
    while (i < srcLen) {
        const uint8_t token = src[i++];
        size_t lit = token >> 4;
        if (lit == 15) {
            uint8_t b;
            do {
                if (i >= srcLen)
                    return false;
                b = src[i++];
                lit += b;
            } while (b == 255);
        }
        if (i + lit > srcLen || o + lit > dstLen)
            return false;
        std::memcpy(dst + o, src + i, lit);
        i += lit;
        o += lit;
        if (i >= srcLen)
            break; // 最后一段只有字面量
        if (i + 2 > srcLen)
            return false;
        const size_t off = src[i] | (src[i + 1] << 8);
        i += 2;
        size_t ml = token & 15;
        if (ml == 15) {
            uint8_t b;
            do {
                if (i >= srcLen)
                    return false;
                b = src[i++];
                ml += b;
            } while (b == 255);
        }
        ml += 4;
        if (off == 0 || off > o || o + ml > dstLen)
            return false;
        for (size_t k = 0; k < ml; ++k, ++o)
            dst[o] = dst[o - off];
    }
    return o == dstLen;
}

// ---- inflate（raw deflate，照 zlib 的 puff.c 的思路写的最小实现）----
struct Inflate {
    const uint8_t* in;
    size_t inLen, inPos = 0;
    uint32_t bitBuf = 0;
    int bitCnt = 0;
    std::vector<uint8_t>* out;
    bool bad = false;

    int Bits(int need)
    {
        uint32_t val = bitBuf;
        while (bitCnt < need) {
            if (inPos >= inLen) {
                bad = true;
                return 0;
            }
            val |= static_cast<uint32_t>(in[inPos++]) << bitCnt;
            bitCnt += 8;
        }
        bitBuf = val >> need;
        bitCnt -= need;
        return static_cast<int>(val & ((1u << need) - 1));
    }
    struct Huff {
        short count[16];
        short symbol[288];
    };
    int Decode(const Huff& h)
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= Bits(1);
            if (bad)
                return -1;
            const int count = h.count[len];
            if (code - count < first)
                return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }
    static bool Build(Huff& h, const short* length, int n)
    {
        std::memset(h.count, 0, sizeof(h.count));
        for (int s = 0; s < n; ++s)
            h.count[length[s]]++;
        if (h.count[0] == n)
            return true;
        int left = 1;
        for (int len = 1; len <= 15; ++len) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0)
                return false;
        }
        short offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; ++len)
            offs[len + 1] = static_cast<short>(offs[len] + h.count[len]);
        for (int s = 0; s < n; ++s)
            if (length[s] != 0)
                h.symbol[offs[length[s]]++] = static_cast<short>(s);
        return true;
    }
    bool Codes(const Huff& lencode, const Huff& distcode)
    {
        static const short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
        static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        static const short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
        static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
        for (;;) {
            int sym = Decode(lencode);
            if (sym < 0 || bad)
                return false;
            if (sym < 256) {
                out->push_back(static_cast<uint8_t>(sym));
            } else if (sym == 256) {
                return true;
            } else {
                sym -= 257;
                if (sym >= 29)
                    return false;
                const int len = lbase[sym] + Bits(lext[sym]);
                const int ds = Decode(distcode);
                if (ds < 0 || ds >= 30 || bad)
                    return false;
                const size_t dist = static_cast<size_t>(dbase[ds] + Bits(dext[ds]));
                if (bad || dist > out->size())
                    return false;
                const size_t from = out->size() - dist;
                for (int k = 0; k < len; ++k)
                    out->push_back((*out)[from + k]);
            }
        }
    }
    bool Stored()
    {
        bitBuf = 0;
        bitCnt = 0;
        if (inPos + 4 > inLen)
            return false;
        const unsigned len = in[inPos] | (in[inPos + 1] << 8);
        inPos += 4;
        if (inPos + len > inLen)
            return false;
        out->insert(out->end(), in + inPos, in + inPos + len);
        inPos += len;
        return true;
    }
    bool Fixed()
    {
        static Huff lencode, distcode;
        static bool built = false;
        if (!built) {
            short lengths[288];
            int s = 0;
            for (; s < 144; ++s)
                lengths[s] = 8;
            for (; s < 256; ++s)
                lengths[s] = 9;
            for (; s < 280; ++s)
                lengths[s] = 7;
            for (; s < 288; ++s)
                lengths[s] = 8;
            Build(lencode, lengths, 288);
            for (s = 0; s < 30; ++s)
                lengths[s] = 5;
            Build(distcode, lengths, 30);
            built = true;
        }
        return Codes(lencode, distcode);
    }
    bool Dynamic()
    {
        static const short order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
        short lengths[320];
        const int nlen = Bits(5) + 257, ndist = Bits(5) + 1, ncode = Bits(4) + 4;
        if (bad || nlen > 286 || ndist > 30)
            return false;
        int index = 0;
        for (; index < ncode; ++index)
            lengths[order[index]] = static_cast<short>(Bits(3));
        for (; index < 19; ++index)
            lengths[order[index]] = 0;
        Huff lencode, distcode;
        if (!Build(lencode, lengths, 19))
            return false;
        index = 0;
        while (index < nlen + ndist) {
            int sym = Decode(lencode);
            if (sym < 0 || bad)
                return false;
            if (sym < 16) {
                lengths[index++] = static_cast<short>(sym);
            } else {
                short len = 0;
                int rep;
                if (sym == 16) {
                    if (index == 0)
                        return false;
                    len = lengths[index - 1];
                    rep = 3 + Bits(2);
                } else if (sym == 17) {
                    rep = 3 + Bits(3);
                } else {
                    rep = 11 + Bits(7);
                }
                if (index + rep > nlen + ndist)
                    return false;
                while (rep--)
                    lengths[index++] = len;
            }
        }
        if (lengths[256] == 0)
            return false;
        if (!Build(lencode, lengths, nlen) || !Build(distcode, lengths + nlen, ndist))
            return false;
        return Codes(lencode, distcode);
    }
    bool Run()
    {
        int last;
        do {
            last = Bits(1);
            const int type = Bits(2);
            if (bad)
                return false;
            const bool ok = type == 0 ? Stored() : type == 1 ? Fixed() : type == 2 ? Dynamic() : false;
            if (!ok)
                return false;
        } while (!last);
        return true;
    }
};

// ---- DSAR：外层，分块 LZ4 ----
class Dsar {
public:
    bool Open(const std::wstring& path, std::string& err)
    {
        if (_wfopen_s(&f_, path.c_str(), L"rb") != 0 || !f_) {
            err = "打不开 core.psarc";
            return false;
        }
        uint8_t h[0x20];
        if (fread(h, 1, sizeof(h), f_) != sizeof(h) || std::memcmp(h, "DSAR", 4) != 0) {
            err = "core.psarc 不是 DSAR 格式";
            return false;
        }
        uint32_t n = 0;
        std::memcpy(&n, h + 8, 4);
        if (n == 0 || n > 1000000) {
            err = "DSAR 块数不对";
            return false;
        }
        std::vector<uint8_t> t(static_cast<size_t>(n) * 0x20);
        if (fread(t.data(), 1, t.size(), f_) != t.size()) {
            err = "DSAR 块表读不全";
            return false;
        }
        blocks_.resize(n);
        for (uint32_t i = 0; i < n; ++i) {
            const uint8_t* e = t.data() + static_cast<size_t>(i) * 0x20;
            Block& b = blocks_[i];
            std::memcpy(&b.dOff, e, 8);
            std::memcpy(&b.cOff, e + 8, 8);
            std::memcpy(&b.dSize, e + 16, 4);
            std::memcpy(&b.cSize, e + 20, 4);
            b.type = e[24];
        }
        return true;
    }
    ~Dsar()
    {
        if (f_)
            fclose(f_);
    }
    bool Read(uint64_t off, void* dst, size_t n)
    {
        uint8_t* out = static_cast<uint8_t*>(dst);
        while (n) {
            const auto it = std::upper_bound(blocks_.begin(), blocks_.end(), off, [](uint64_t v, const Block& b) { return v < b.dOff; });
            if (it == blocks_.begin())
                return false;
            const size_t bi = static_cast<size_t>(it - blocks_.begin()) - 1;
            if (!Load(bi))
                return false;
            const Block& b = blocks_[bi];
            const uint64_t in = off - b.dOff;
            if (in >= b.dSize)
                return false;
            const size_t take = static_cast<size_t>(std::min<uint64_t>(n, b.dSize - in));
            std::memcpy(out, cache_.data() + in, take);
            out += take;
            off += take;
            n -= take;
        }
        return true;
    }

private:
    struct Block {
        uint64_t dOff, cOff;
        uint32_t dSize, cSize;
        uint8_t type;
    };
    bool Load(size_t bi)
    {
        if (bi == cached_)
            return true;
        const Block& b = blocks_[bi];
        std::vector<uint8_t> c(b.cSize);
        if (_fseeki64(f_, static_cast<__int64>(b.cOff), SEEK_SET) != 0 || fread(c.data(), 1, c.size(), f_) != c.size())
            return false;
        cache_.resize(b.dSize);
        if (b.type == 0 || b.cSize == b.dSize)
            std::memcpy(cache_.data(), c.data(), std::min<size_t>(c.size(), cache_.size()));
        else if (!Lz4Block(c.data(), c.size(), cache_.data(), cache_.size()))
            return false;
        cached_ = bi;
        return true;
    }
    FILE* f_ = nullptr;
    std::vector<Block> blocks_;
    std::vector<uint8_t> cache_;
    size_t cached_ = static_cast<size_t>(-1);
};

uint32_t Be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint64_t Be40(const uint8_t* p) { return (uint64_t(p[0]) << 32) | Be32(p + 1); }

bool Md5(const std::string& s, uint8_t out[16])
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0) != 0)
        return false;
    const bool ok = BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(s.data())), static_cast<ULONG>(s.size()), out, 16) == 0;
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

} // namespace

bool LoadCommon(const std::wstring& coreArchive, const char* lang, std::unordered_map<uint64_t, std::string>& out, std::string& err)
{
    Dsar d;
    if (!d.Open(coreArchive, err))
        return false;
    uint8_t h[32];
    if (!d.Read(0, h, sizeof(h)) || std::memcmp(h, "PSAR", 4) != 0) {
        err = "里面不是 PSARC";
        return false;
    }
    if (std::memcmp(h + 8, "zlib", 4) != 0) {
        err = "PSARC 不是 zlib 压缩";
        return false;
    }
    const uint32_t tocLen = Be32(h + 12), esz = Be32(h + 16), nfiles = Be32(h + 20), bs = Be32(h + 24);
    if (tocLen < 32 || esz < 30 || nfiles == 0 || nfiles > 200000 || bs == 0 || bs > 0x1000000) {
        err = "PSARC 头不对";
        return false;
    }
    std::vector<uint8_t> toc(tocLen - 32);
    if (!d.Read(32, toc.data(), toc.size())) {
        err = "PSARC 目录读不全";
        return false;
    }
    uint8_t want[16];
    if (!Md5(std::string("text2/") + lang + ".common", want)) {
        err = "MD5 算不了";
        return false;
    }
    const uint8_t* e = nullptr;
    for (uint32_t i = 0; i < nfiles; ++i)
        if (std::memcmp(toc.data() + static_cast<size_t>(i) * esz, want, 16) == 0)
            e = toc.data() + static_cast<size_t>(i) * esz;
    if (!e) {
        err = std::string("core.psarc 里没有 text2/") + lang + ".common";
        return false;
    }
    const int w = bs <= 0x10000 ? 2 : bs <= 0x1000000 ? 3 : 4;
    const uint8_t* zs = toc.data() + static_cast<size_t>(nfiles) * esz;
    const size_t nzs = (toc.size() - static_cast<size_t>(nfiles) * esz) / w;
    uint32_t blk = Be32(e + 16);
    const uint64_t size = Be40(e + 20);
    uint64_t pos = Be40(e + 25);
    if (size == 0 || size > 64ull * 1024 * 1024) {
        err = "文字表大小不对";
        return false;
    }
    std::vector<uint8_t> data;
    data.reserve(static_cast<size_t>(size));
    std::vector<uint8_t> chunk;
    while (data.size() < size) {
        if (blk >= nzs) {
            err = "PSARC 块表越界";
            return false;
        }
        const uint8_t* zp = zs + static_cast<size_t>(blk++) * w;
        uint32_t z = 0;
        for (int k = 0; k < w; ++k)
            z = (z << 8) | zp[k];
        const size_t remain = static_cast<size_t>(size - data.size());
        const size_t n = z ? z : std::min<size_t>(bs, remain);
        chunk.resize(n);
        if (!d.Read(pos, chunk.data(), n)) {
            err = "PSARC 数据读不全";
            return false;
        }
        pos += n;
        const bool zlib = n >= 2 && chunk[0] == 0x78 && (chunk[0] * 256 + chunk[1]) % 31 == 0;
        if (z == 0 || (!zlib && n == std::min<size_t>(bs, remain))) {
            data.insert(data.end(), chunk.begin(), chunk.end());
        } else {
            Inflate inf{ chunk.data() + 2, n - 2 };
            inf.out = &data;
            if (!inf.Run()) {
                err = "zlib 解不开";
                return false;
            }
        }
    }
    if (data.size() < 4) {
        err = "文字表太短";
        return false;
    }
    uint32_t cnt = 0;
    std::memcpy(&cnt, data.data(), 4);
    const size_t base = 4 + static_cast<size_t>(cnt) * 16;
    if (cnt == 0 || base > data.size()) {
        err = "文字表条数不对";
        return false;
    }
    out.clear();
    out.reserve(cnt);
    for (uint32_t i = 0; i < cnt; ++i) {
        uint64_t key = 0, off = 0;
        std::memcpy(&key, data.data() + 4 + static_cast<size_t>(i) * 16, 8);
        std::memcpy(&off, data.data() + 12 + static_cast<size_t>(i) * 16, 8);
        if (base + off >= data.size())
            continue;
        const char* s = reinterpret_cast<const char*>(data.data() + base + off);
        const size_t len = strnlen(s, data.size() - base - static_cast<size_t>(off));
        out.emplace(key, std::string(s, len));
    }
    return true;
}

} // namespace textdb

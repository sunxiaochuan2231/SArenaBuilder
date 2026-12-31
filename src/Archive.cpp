#include "Archive.h"
#include "sgpk/SgpkChunk.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <set>
#include <sstream>
#include <windows.h>
#include <zlib.h>

namespace sab {
using namespace sgpk::detail;
using Section = Archive::Section;
constexpr size_t MiB = 1024 * 1024;
constexpr char Air[] = "minecraft:air", Skip[] = "minecraft:structure_void";
static void write(std::ostream& out, Bytes const& data) {
    out.write(reinterpret_cast<char const*>(data.data()), data.size());
    require(bool(out), "写入失败，请检查剩余空间");
}
static Bytes readAt(std::istream& in, uint64_t pos, size_t n) {
    Bytes b(n);
    in.seekg(pos);
    in.read(reinterpret_cast<char*>(b.data()), n);
    require(bool(in), "文件读取失败");
    return b;
}
void publish(Path const& tmp, Path const& dest) {
    require(MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
            "文件提交失败");
}
void save(Path const& dest, Bytes const& bytes) {
    Path tmp = dest;
    tmp += ".tmp";
    std::ofstream out(tmp, std::ios::binary);
    write(out, bytes);
    out.close();
    require(bool(out), "写入未完成");
    publish(tmp, dest);
}
Bytes load(Path const& src, size_t limit) {
    auto len = fs::file_size(src);
    require(len <= limit);
    std::ifstream f(src, std::ios::binary);
    return readAt(f, 0, len);
}
uint32_t crc(Bytes const& b) {
    return ::crc32(0, b.data(), unsigned(b.size()));
}
Bytes compressBytes(Bytes const& b) {
    Bytes result(compressBound(unsigned(b.size())) + 128);
    z_stream s{};
    s.next_in = const_cast<Bytef*>(b.data());
    s.avail_in = unsigned(b.size());
    s.next_out = result.data();
    s.avail_out = unsigned(result.size());
    require(deflateInit2(&s, 5, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK);
    int state = deflate(&s, Z_FINISH);
    deflateEnd(&s);
    require(state == Z_STREAM_END);
    result.resize(s.total_out);
    return result;
}
Bytes inflateBytes(Bytes const& b, size_t len) {
    require(len <= 16 * MiB && b.size() <= 17 * MiB, "单包超过限制，请使用分块 SGPK");
    Bytes result(len + 1);
    z_stream s{};
    s.next_in = const_cast<Bytef*>(b.data());
    s.avail_in = unsigned(b.size());
    s.next_out = result.data();
    s.avail_out = unsigned(result.size());
    require(inflateInit2(&s, -15) == Z_OK);
    int state = inflate(&s, Z_FINISH);
    inflateEnd(&s);
    require(state == Z_STREAM_END && s.total_out == len && !s.avail_in, "压缩数据异常");
    result.resize(len);
    return result;
}
std::string fingerprint(Path const& p, Check const& check) {
    auto n = fs::file_size(p);
    require(n && n <= 4ull * 1024 * MiB, "仅支持 4 GiB 以内的文件");
    std::ifstream f(p, std::ios::binary);
    Bytes b(MiB);
    uint32_t sum = 0;
    for (uint64_t pos = 0; pos < n; pos += MiB) {
        check();
        auto len = unsigned(std::min<uint64_t>(n - pos, MiB));
        f.read(reinterpret_cast<char*>(b.data()), len);
        require(bool(f));
        sum = ::crc32(sum, b.data(), len);
    }
    return std::to_string(n) + "-" + std::to_string(sum);
}

bool allowed(std::string const& name) {
    if (!name.starts_with("minecraft:") || name.size() > 106 ||
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_", 10) != std::string::npos)
        return false;
    auto n = std::string_view(name).substr(10);
    static constexpr std::string_view exact[] = {"",
                                                 "structure_block",
                                                 "structure_void",
                                                 "jigsaw",
                                                 "moving_block",
                                                 "movingblock",
                                                 "mob_spawner",
                                                 "trial_spawner",
                                                 "vault",
                                                 "portal",
                                                 "end_gateway",
                                                 "end_portal",
                                                 "tnt",
                                                 "fire",
                                                 "soul_fire",
                                                 "lava",
                                                 "water",
                                                 "flowing_lava",
                                                 "flowing_water",
                                                 "hopper",
                                                 "barrel",
                                                 "dispenser",
                                                 "dropper",
                                                 "brewing_stand",
                                                 "crafter",
                                                 "beehive",
                                                 "bee_nest",
                                                 "lectern",
                                                 "decorated_pot",
                                                 "unknown",
                                                 "info_update",
                                                 "info_update2",
                                                 "bedrock",
                                                 "barrier",
                                                 "border_block",
                                                 "allow",
                                                 "deny",
                                                 "jukebox",
                                                 "piston",
                                                 "sticky_piston",
                                                 "piston_arm_collision",
                                                 "suspicious_sand",
                                                 "suspicious_gravel",
                                                 "chiseled_bookshelf"};
    for (auto v : exact)
        if (n == v)
            return false;
    for (auto s : {"command_block", "chest", "shulker_box", "furnace", "_sign", "_banner", "_shelf", "_cauldron"})
        if (n.ends_with(s))
            return false;
    return true;
}
static int number(std::string const& s) {
    int v;
    auto end = s.data() + s.size();
    auto r = std::from_chars(s.data(), end, v);
    require(r.ec == std::errc{} && r.ptr == end, "方块状态不是整数");
    return v;
}
static void valid(Spec const& b) {
    require(allowed(b.name) || b.name == Skip, "动态、敏感或非原版方块：" + b.name);
    std::set<std::string> keys;
    for (auto& s : b.states) {
        constexpr char chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_:.-";
        require(keys.insert(s.key).second && s.key.size() <= 96 && !s.key.empty() &&
                s.key.find_first_not_of(chars) == std::string::npos && s.val.size() <= 128 &&
                s.val.find_first_not_of(chars) == std::string::npos);
        require(s.type == 8 || s.type == 3 || s.type == 1);
        if (s.type != 8) {
            auto v = number(s.val);
            require(s.type != 1 || (v >= -128 && v <= 127));
        }
    }
}

struct Nbt {
    std::istream& in;
    template <class T> T take() {
        T v{};
        in.read(reinterpret_cast<char*>(&v), sizeof(v));
        require(bool(in));
        return v;
    }
    int byte() { return take<uint8_t>(); }
    std::string str() {
        auto n = take<uint16_t>();
        require(n <= 512);
        std::string s(n, 0);
        in.read(s.data(), n);
        require(bool(in));
        return s;
    }
    template <class F> void fields(F fn) {
        std::set<std::string> seen;
        while (int t = byte()) {
            auto k = str();
            require(seen.size() < 48 && seen.insert(k).second);
            fn(k, t);
        }
    }
    int version = 0;
    Spec block() {
        Spec b;
        bool states = false;
        int v = 0;
        fields([&](auto k, int t) {
            if (k == "name" && t == 8)
                b.name = str();
            else if (k == "version" && t == 3)
                v = take<int>();
            else if (k == "states" && t == 10) {
                states = true;
                fields([&](auto s, int ty) {
                    require(ty == 1 || ty == 3 || ty == 8);
                    b.states.push_back(
                        {s, ty == 8 ? str() : std::to_string(ty == 1 ? int(take<int8_t>()) : take<int>()), ty});
                });
            } else
                require(false, "方块含未知附加数据");
        });
        require(states && v > 0 && (version == 0 || version == v), "请统一方块版本后重新导出");
        version = v;
        valid(b);
        return b;
    }
    struct Span {
        int64_t pos;
        int n;
    };
    std::vector<Span> arrays;
    void structure(Model& m) {
        fields([&](auto k, int t) {
            if (k == "entities" && t == 9) {
                byte();
                require(take<int>() == 0, "请先移除实体");
            } else if (k == "block_indices" && t == 9) {
                auto ty = byte();
                int n = take<int>();
                require((ty == 9 || ty == 11) && (n == 1 || n == 2));
                while (n--) {
                    if (ty == 9)
                        require(byte() == 3);
                    auto len = take<int>();
                    require(len > 0 && len <= 536870912);
                    arrays.push_back({in.tellg(), len});
                    in.seekg(int64_t(len) * 4, std::ios::cur);
                    require(bool(in));
                }
            } else if (k == "palette" && t == 10)
                fields([&](auto k, int t) {
                    require(k == "default" && t == 10);
                    fields([&](auto k, int t) {
                        if (k == "block_position_data" && t == 10)
                            require(!byte(), "请移除方块实体、容器和计划刻");
                        else {
                            require(k == "block_palette" && t == 9 && byte() == 10);
                            auto n = take<int>();
                            require(n > 0 && n <= 4096);
                            while (n--)
                                m.palette.push_back(block());
                        }
                    });
                });
            else
                require(false, "不支持的结构字段：" + k);
        });
    }
    Model header() {
        require(byte() == 10, "请选择未压缩的小端结构文件");
        str();
        Model m;
        int format = 0;
        fields([&](auto k, int t) {
            if (k == "format_version" && t == 3)
                format = take<int>();
            else if (k == "compression" && t == 3)
                require(!take<int>(), "仅支持未压缩结构");
            else if (k == "structure" && t == 10)
                structure(m);
            else if (k == "size" || k == "structure_world_origin") {
                require((t == 11 || (t == 9 && byte() == 3)) && take<int>() == 3);
                V a{take<int>(), take<int>(), take<int>()};
                if (k == "size")
                    m.size = a;
            } else
                require(false, "未知结构字段：" + k);
        });
        require((format == 1 || format == 2) && !m.palette.empty() && !arrays.empty() && in.peek() == EOF);
        in.clear();
        m.version = version;
        m.grid();
        for (auto a : arrays)
            require(a.n == m.size.count(), "结构尺寸与索引不一致");
        return m;
    }
};
Spec parseBlock(std::string const& raw) {
    std::istringstream in(raw);
    Nbt r{in};
    require(r.byte() == 10);
    r.str();
    return r.block();
}
std::string binary(Spec const& b, int version) {
    Bytes out{10, 0, 0, 8};
    putString(out, "name");
    putString(out, b.name);
    putU8(out, 10);
    putString(out, "states");
    for (auto& s : b.states) {
        putU8(out, uint8_t(s.type));
        putString(out, s.key);
        if (s.type == 8)
            putString(out, s.val);
        else if (s.type == 3)
            putI32(out, number(s.val));
        else
            putU8(out, uint8_t(number(s.val)));
    }
    putU8(out, 0);
    putU8(out, 3);
    putString(out, "version");
    putI32(out, version);
    putU8(out, 0);
    return {reinterpret_cast<char*>(out.data()), out.size()};
}
void Model::grid() {
    require(size.x > 0 && size.x <= 4096 && size.y > 0 && size.y <= 384 && size.z > 0 && size.z <= 4096 &&
                size.count() <= 536870912,
            "尺寸超限：横向 4096、高 384、体积 536870912");
    for (int v : {min.x, min.y, min.z})
        require(v >= -30000000 && v <= 30000000);
    tiles.clear();
    for (int y = -(min.y & 15); y < size.y; y += 16)
        for (int z = -(min.z & 15); z < size.z; z += 16)
            for (int x = -(min.x & 15); x < size.x; x += 16) {
                V a{std::max(x, 0), std::max(y, 0), std::max(z, 0)};
                V b{std::min(x + 16, size.x), std::min(y + 16, size.y), std::min(z + 16, size.z)};
                tiles.push_back({a, b - a});
            }
}

Bytes Archive::read(Section const& s) {
    auto b = readAt(file, s.pos, s.len);
    require(crc(b) == s.crc, "SGPK 包校验失败");
    return inflateBytes(b, s.raw);
}
Archive::Archive(Path const& path) : file(path, std::ios::binary) {
    auto len = fs::file_size(path);
    auto header = readAt(file, 0, 64);
    Cursor c(header);
    uint32_t magic, sz, count, checksum;
    uint16_t major, minor;
    uint64_t n;
    require(c.u32(magic) && magic == 0x4b504753 && c.u16(major) && major == 1 && c.u16(minor) && minor <= 2 &&
                c.u32(sz) && sz == 64 && c.skip(4) && c.u64(n) && n == len && c.u32(count) && count >= 2 &&
                count <= 65536 && c.skip(20) && c.u32(checksum),
            "SGPK 文件头错误");
    memset(header.data() + 48, 0, 4);
    header.resize(60);
    require(crc(header) == checksum, "SGPK 头校验失败");
    auto table = readAt(file, 64, count * 40);
    Cursor t(table);
    Bytes manifest, palette;
    bool edition = false;
    for (unsigned i = 0; i < count; i++) {
        uint32_t type;
        Section s{};
        require(t.u32(type) && t.skip(4) && t.u64(s.pos) && t.u64(s.len) && t.u64(s.raw) && t.u32(s.crc) &&
                t.skip(4));
        require(s.pos >= 64 + table.size() && s.pos <= len && s.len <= len - s.pos && s.len <= 17 * MiB &&
                    s.raw <= 16 * MiB,
                "段越界或超过 16 MiB，请使用分块格式");
        if (type == 4)
            packs.push_back(s);
        else if (type == 1 && manifest.empty())
            manifest = read(s);
        else if (type == 2 && palette.empty())
            palette = read(s);

        else if (type == 8 && !edition) {
            edition = true;
            auto data = read(s);
            Cursor r(data);
            uint8_t ed, flags;
            require(r.u8(ed) && r.u8(flags) && (ed == 0 || ed == 2) && flags <= 3, "仅支持基岩版方块");
            if (flags & 1)
                require(r.i32(model.version) && model.version >= 0);
            if (flags & 2) {
                std::string pack;
                require(r.str(pack));
            }
            require(!r.remaining());
        } else if (type == 6 || type == 7 || type == 9) {
            require(read(s) == Bytes(4, 0), "禁止导入含流体、容器物品或方块实体的 SGPK");
        } else
            require(false, "不支持的 SGPK 附加段");
    }
    Cursor p(palette);
    uint32_t total;
    require(p.u32(total) && total > 0 && total <= 4098);
    Bytes prev;
    size_t expanded = 0;
    for (unsigned i = 0; i < total; i++) {
        uint64_t prefix, suffix;
        uint8_t const* start;
        require(p.varint(prefix) && prefix <= prev.size() && p.varint(suffix) && suffix <= 8192 &&
                prefix + suffix <= 8192 && p.bytes(suffix, start));
        prev.resize(prefix);
        prev.insert(prev.end(), start, start + suffix);
        expanded += prev.size();
        require(expanded <= 8 * MiB);
        Cursor cur(prev);
        Spec b;
        uint16_t k;
        require(cur.str(b.name) && cur.u16(k) && k <= 48);
        while (k--) {
            State st;
            uint8_t ty;
            require(cur.str(st.key) && cur.u8(ty) && cur.str(st.val));
            st.type = ty;
            b.states.push_back(std::move(st));
        }
        require(!cur.remaining());
        valid(b);
        model.palette.push_back(std::move(b));
    }
    require(!p.remaining() && model.palette[0].name == Air, "默认调色板项必须是空气");
    Cursor idx(manifest);
    uint16_t nr;
    uint8_t flags;
    V& a = model.min;
    V& b = model.size;
    require(idx.u16(major) && major == 1 && idx.u16(minor) && minor <= 2 && idx.u16(nr) && nr == 1,
            "请选择只含一座建筑的 SGPK 文件");
    require(idx.str(model.name) && idx.i32(a.x) && idx.i32(a.y) && idx.i32(a.z) && idx.i32(b.x) && idx.i32(b.y) &&
            idx.i32(b.z) && idx.u64(model.solid) && idx.u8(flags) && idx.u32(count));
    model.grid();
    require(model.solid <= uint64_t(b.count()));
    uint64_t pack = 0, off = 0;
    if (flags == 1) {
        require(!count && idx.varint(pack) && pack < packs.size() && idx.varint(off) && off < packs[pack].raw);
        flat = true;
        flatOffset = unsigned(off);
        for (auto& tile : model.tiles) {
            tile.pack = unsigned(pack);
            tile.off = flatOffset;
        }
    } else {
        uint8_t const* bitmap;
        require(!flags && idx.bytes((model.tiles.size() + 7) / 8, bitmap));
        for (size_t i = 0; i < model.tiles.size(); ++i) {
            if (!(bitmap[i / 8] & (1u << (i % 8))))
                continue;
            uint64_t delta, value;
            require(count && idx.varint(delta) && delta < packs.size() && idx.varint(value) && value <= 16 * MiB);
            --count;
            pack += delta;
            off = delta ? value : off + value;
            require(pack < packs.size() && off < packs[pack].raw);
            model.tiles[i].pack = unsigned(pack);
            model.tiles[i].off = unsigned(off);
        }
        require(!count);
    }
    require(!idx.remaining());
}
void Archive::decode(Tile const& tile, std::vector<uint32_t>& ids) {
    auto size = tile.size;
    if (tile.pack == ~0u) {
        ids.assign(size.count(), 0);
        return;
    }
    require(tile.pack < packs.size());
    if (tile.pack != cached) {
        buf = read(packs[tile.pack]);
        cached = tile.pack;
    }
    size_t off = tile.off;
    require(off < buf.size());
    if (buf[off] == 4) {
        Cursor ref(buf.data() + off + 1, buf.size() - off - 1);
        uint64_t dst;
        require(ref.varint(dst) && dst < off);
        off = dst;
    }
    if (flat) {
        require(buf[off] == 5 && off + 2 <= buf.size());
        unsigned width = buf[off + 1];
        require(width >= 1 && width <= 16 && off + 2 + (model.size.count() * width + 7) / 8 <= buf.size());
        ids.resize(size.count());
        for (int i = 0; i < int(ids.size()); i++) {
            V v = tile.pos(i);
            uint64_t bit = ((int64_t(v.x) * model.size.y + v.y) * model.size.z + v.z) * width;
            auto pos = off + 2 + bit / 8;
            uint32_t val = buf[pos];
            if (bit % 8 + width > 8)
                val |= buf[pos + 1] << 8;
            if (bit % 8 + width > 16)
                val |= buf[pos + 2] << 16;
            ids[i] = (val >> (bit % 8)) & ((1u << width) - 1);
        }
    } else {
        uint8_t x, y, z;
        require(decodeChunkBody(buf.data() + off, buf.size() - off, ids, x, y, z) && size == V{x, y, z},
                "分片尺寸或编码错误");
    }
    for (auto id : ids)
        require(id < model.palette.size(), "调色板引用越界");
}

static Section store(std::fstream& f, Bytes const& v) {
    auto b = compressBytes(v);
    Section s{uint64_t(f.tellp()), b.size(), v.size(), crc(b)};
    write(f, b);
    return s;
}
Writer::Writer(Path const& p, Model m)
    : model(std::move(m)), path(p), file(p, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc) {
    require(bool(file), "无法创建临时文件");
    model.grid();
    model.solid = 0;
    // Reserve table space. An encoded tile never exceeds its local bitpack fallback.
    file.seekp(64 + 40 * (5 + (model.size.count() * 6 + model.tiles.size() * 16) / (512 * 1024)));
}
void Writer::flush() {
    if (pack.empty())
        return;
    packs.push_back(store(file, pack));
    pack.clear();
}
void Writer::append(std::vector<uint32_t> const& ids) {
    auto& t = model.tiles.at(next++);
    auto s = t.size;
    require(ids.size() == s.count());
    bool any = false;
    for (auto id : ids) {
        require(id < model.palette.size());
        if (id != 0) {
            any = true;
            if (model.palette[id].name != Skip)
                ++model.solid;
        }
    }
    if (!any)
        return;
    auto data = encodeChunk(ids, uint8_t(s.x), uint8_t(s.y), uint8_t(s.z), unsigned(model.palette.size()));
    t.pack = unsigned(packs.size());
    t.off = unsigned(pack.size());
    pack.insert(pack.end(), data.begin(), data.end());
    if (pack.size() >= 512 * 1024)
        flush();
}
void Writer::finish() {
    require(next == model.tiles.size() && !model.palette.empty() && model.palette[0].name == Air);
    require(model.solid > 0, "没有可导入的非空气方块");
    flush();
    Bytes manifest, bitmap((model.tiles.size() + 7) / 8, 0), refs;
    putU16(manifest, 1);
    putU16(manifest, 2);
    putU16(manifest, 1);
    putString(manifest, model.name);
    for (V v : {model.min, model.size})
        for (int i : {v.x, v.y, v.z})
            putI32(manifest, i);
    putU64(manifest, model.solid);
    putU8(manifest, 0);
    unsigned n = 0, p = 0, o = 0;
    for (size_t i = 0; i < model.tiles.size(); i++) {
        auto& t = model.tiles[i];
        if (t.pack == ~0u)
            continue;
        bitmap[i / 8] |= 1u << (i % 8);
        n++;
        putVarint(refs, t.pack - p);
        putVarint(refs, t.pack == p ? t.off - o : t.off);
        p = t.pack;
        o = t.off;
    }

    putU32(manifest, n);
    manifest.insert(manifest.end(), bitmap.begin(), bitmap.end());
    manifest.insert(manifest.end(), refs.begin(), refs.end());
    Bytes palette, edition{2, 1};
    putU32(edition, model.version);
    putU32(palette, unsigned(model.palette.size()));
    Bytes prev;
    for (auto& b : model.palette) {
        valid(b);
        Bytes v;
        putString(v, b.name);
        putU16(v, uint16_t(b.states.size()));
        for (auto& st : b.states) {
            putString(v, st.key);
            putU8(v, uint8_t(st.type));
            putString(v, st.val);
        }
        size_t common = 0;
        while (common < v.size() && common < prev.size() && prev[common] == v[common])
            common++;
        putVarint(palette, common);
        putVarint(palette, v.size() - common);
        palette.insert(palette.end(), v.begin() + common, v.end());
        prev.swap(v);
    }
    auto m = store(file, manifest), a = store(file, palette), e = store(file, edition);
    Bytes h{'S', 'G', 'P', 'K'}, table;
    putU16(h, 1);
    putU16(h, 2);
    putU32(h, 64);
    putU32(h, 0);
    putU64(h, uint64_t(file.tellp()));
    putU32(h, unsigned(packs.size() + 3));
    putU32(h, 0);
    putU64(h, m.pos);
    putU64(h, m.len);
    h.resize(60);
    auto sum = crc(h);
    memcpy(h.data() + 48, &sum, 4);
    h.resize(64);
    auto section = [&](int type, Section s) {
        putU32(table, type);
        putU32(table, 0);
        putU64(table, s.pos);
        putU64(table, s.len);
        putU64(table, s.raw);
        putU32(table, s.crc);
        putU32(table, 0);
    };
    section(1, m);
    section(2, a);
    section(8, e);
    for (auto s : packs)
        section(4, s);
    require(!packs.empty() && table.size() + 64 <= packs.front().pos);
    file.seekp(0);
    write(file, h);
    write(file, table);
    file.close();
    require(bool(file));
}
void convert(Path const& src, Path const& dest, Check const& check) {
    std::ifstream f(src, std::ios::binary);
    Nbt nbt{f};
    auto m = nbt.header();
    auto original = std::move(m.palette);
    m.palette = {{Air, {}}, {Skip, {}}};
    std::vector<unsigned> remap;
    for (auto& s : original) {
        if (s.name == Air)
            remap.push_back(0);
        else if (s.name == Skip)
            remap.push_back(1);
        else {
            remap.push_back(unsigned(m.palette.size()));
            m.palette.push_back(s);
        }
    }
    m.name = utf(src.stem());
    auto size = m.size;
    Path tmp = dest;
    tmp += ".part";
    Writer w(tmp, std::move(m));
    // Reorder XYZ into YZX strips, capped at 8 MiB independent of the volume.
    int stride = std::max(16, int(8 * MiB / (size.x * 16 * 4)) / 16 * 16);
    stride = std::min(stride, size.z);
    std::vector<int> row(16 * stride);
    std::vector<uint32_t> stripe(size.x * 16 * stride), ids;
    for (int y = 0; y < size.y; y += 16) {
        int h = std::min(16, size.y - y);
        for (int z = 0; z < size.z; z += stride) {
            int d = std::min(stride, size.z - z);
            for (int x = 0; x < size.x; x++) {
                check();
                int step = stride == size.z ? h : 1;
                for (int j = 0; j < h; j += step) {
                    auto idx = (int64_t(x) * size.y + y + j) * size.z + z;
                    for (size_t layer = 0; layer < nbt.arrays.size(); layer++) {
                        f.seekg(nbt.arrays[layer].pos + idx * 4);
                        f.read(reinterpret_cast<char*>(row.data()), step * d * 4);
                        require(bool(f));
                        for (int k = 0; k < step * d; k++) {
                            int raw = row[k];
                            require(raw >= -1 && raw < int(remap.size()), "索引越界");
                            if (layer) {
                                require(raw < 0 || remap[raw] == 0, "结构有流体或第二层");
                                continue;
                            }
                            stripe[(j * d + k) * size.x + x] = raw < 0 ? 1 : remap[raw];
                        }
                    }
                }
            }
            for (int k = 0; k < d; k += 16)
                for (int x = 0; x < size.x; x += 16) {
                    int dx = std::min(16, size.x - x), dz = std::min(16, d - k);
                    ids.resize(h * dz * dx);
                    for (int j = 0; j < h; j++)
                        for (int i = 0; i < dz; i++)
                            std::copy_n(stripe.data() + ((j * d + i + k) * size.x + x), dx,
                                        ids.data() + (j * dz + i) * dx);
                    w.append(ids);
                }
        }
    }
    w.finish();
    check();
    publish(tmp, dest);
}
} // namespace sab

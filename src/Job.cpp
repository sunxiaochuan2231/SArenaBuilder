#include "Job.h"
#include "sgpk/SgpkDetail.h"
#include <format>
#include <set>

namespace sab {
using namespace sgpk::detail;
using json = nlohmann::json;
static V rotate(V p, V size, int turn, int mirror) {
    if (mirror == 1)
        p.x = size.x - 1 - p.x;
    if (mirror == 2)
        p.z = size.z - 1 - p.z;
    switch (turn) {
    case 1:
        return {size.z - 1 - p.z, p.y, p.x};
    case 2:
        return {size.x - 1 - p.x, p.y, size.z - 1 - p.z};
    case 3:
        return {p.z, p.y, size.x - 1 - p.x};
    default:
        return p;
    }
}
Spec transform(Spec b, int turn, int mirror) {
    if (!turn && !mirror)
        return b;
    for (auto& s : b.states) {
        std::vector<std::string> dirs;
        if (s.key == "weirdo_direction")
            dirs = {"3", "0", "2", "1"};
        else if (s.key == "facing_direction") {
            if (s.val == "0" || s.val == "1")
                continue;
            dirs = {"2", "5", "3", "4"};
        } else if (s.key == "direction")
            dirs = {"2", "3", "0", "1"};
        else if (s.key == "minecraft:cardinal_direction" || s.key == "minecraft:facing_direction" ||
                 s.key == "minecraft:block_face") {
            if (s.val == "up" || s.val == "down")
                continue;
            dirs = {"north", "east", "south", "west"};
        } else if (s.key == "pillar_axis" || s.key == "axis") {
            if (turn % 2 && s.val != "y")
                s.val = s.val == "x" ? "z" : "x";
        } else if (s.key == "minecraft:corner" && mirror) {
            if (s.val.ends_with("left"))
                s.val.replace(s.val.size() - 4, 4, "right");
            else if (s.val.ends_with("right"))
                s.val.replace(s.val.size() - 5, 5, "left");
        } else if (s.key == "door_hinge_bit" && mirror)
            s.val = s.val == "1" ? "0" : "1";
        else if (s.key.find("direction") != std::string::npos || s.key.find("rotation") != std::string::npos ||
                 s.key.find("facing") != std::string::npos || s.key.starts_with("wall_connection") ||
                 s.key == "multi_face_direction_bits")
            require(false, "该方块暂不支持旋转或镜像：" + b.name);
        if (dirs.empty())
            continue;
        int dir = int(std::find(dirs.begin(), dirs.end(), s.val) - dirs.begin());
        require(dir < 4);
        if (mirror == 1)
            dir = 4 - dir;
        if (mirror == 2)
            dir = 6 - dir;
        s.val = dirs[(dir + turn) % 4];
    }
    return b;
}
V Plan::world(V p) const {
    return origin() + rotate(p, size, turn, mirror);
}
V Plan::shape() const {
    return turn % 2 ? V{size.z, size.y, size.x} : size;
}
V Plan::origin() const {
    return anchor - V{shape().x / 2, 0, shape().z / 2};
}
void Plan::check() const {
    require(dim >= 0 && dim < 3 && turn >= 0 && turn < 4 && mirror >= 0 && mirror < 3);
    require(anchor.x >= -30000000 && anchor.x <= 30000000 && anchor.z >= -30000000 && anchor.z <= 30000000 &&
            anchor.y >= -448 && anchor.y < 320 && size.x >= 1 && size.x <= 4096 && size.z >= 1 && size.z <= 4096 &&
            size.y >= 1 && size.y <= 384);
    auto a = origin(), b = a + shape();
    require(start >= 0 && end > start && end <= size.y, "施工层数无效");
    require(a.y + start >= (dim == 0 ? -64 : 0) && a.y + end <= (dim == 0   ? 320
                                                                 : dim == 1 ? 128
                                                                            : 256),
            "超出维度高度");
    require(a.x >= -29999983 && a.z >= -29999983 && b.x <= 29999984 && b.z <= 29999984, "超出世界边界");
}
std::string Plan::bounds() const {
    auto a = origin(), b = a + shape();
    return std::format("{} · {} × {} × {}\n从 {} {} {} 到 {} {} {}\n顺时针 {}° · {} · {}",
                       dim == 0   ? "主世界"
                       : dim == 1 ? "下界"
                                  : "末地",
                       shape().x, end - start, shape().z, a.x, a.y + start, a.z, b.x - 1, a.y + end - 1, b.z - 1,
                       turn * 90,
                       mirror == 1   ? "翻转X"
                       : mirror == 2 ? "翻转Z"
                                     : "不镜像",
                       air ? "含空气覆盖" : "跳过空气");
}

static std::vector<Group> groups(std::vector<Part> parts, Plan const& p) {
    std::map<std::pair<int, int>, Group> grouped;
    for (auto s : parts) {
        auto a = p.world(s.tile.at), b = p.world(s.tile.at + s.tile.size - V{1, 1, 1});
        s.lo = {std::min(a.x, b.x), 0, std::min(a.z, b.z)};
        s.hi = {std::max(a.x, b.x), 0, std::max(a.z, b.z)};
        // The extra chunk is necessary for unaligned anchors.
        auto& g = grouped[{(s.lo.x + 30000000) / 48, (s.lo.z + 30000000) / 48}];
        if (g.parts.empty()) {
            g.lo = s.lo;
            g.hi = s.hi;
        }
        g.lo = {std::min(g.lo.x, s.lo.x), 0, std::min(g.lo.z, s.lo.z)};
        g.hi = {std::max(g.hi.x, s.hi.x), 0, std::max(g.hi.z, s.hi.z)};
        g.parts.push_back(s);
    }
    std::vector<Group> result;
    for (auto& [k, g] : grouped)
        result.push_back(std::move(g));
    return result;
}
std::vector<Group> groupTiles(Model const& m, Plan const& p) {
    std::vector<Part> parts;
    for (unsigned i = 0; i < m.tiles.size(); ++i) {
        auto& t = m.tiles[i];
        if (t.at.y >= p.end || t.at.y + t.size.y <= p.start || (!p.air && t.pack == ~0u))
            continue;
        parts.push_back({i, t});
    }
    return groups(std::move(parts), p);
}
Path history(Path const& root) {
    return root / "history-v2";
}
Path journal(Path const& root, std::string const& id) {
    require(!id.empty() && id.size() <= 20 && id.find_first_not_of("0123456789") == std::string::npos);
    return history(root) / id;
}
Source prepare(Path root, Plan p, Check const& check) {
    auto name = fs::u8path(p.file);
    require(!name.has_parent_path() && !name.has_root_path() && p.file.find(':') == std::string::npos);
    auto src = root / "structures" / name;
    require(fs::is_regular_file(src) && !fs::is_symlink(src), "结构文件不存在");
    auto initial = fs::last_write_time(src);
    auto hash = fingerprint(src, check);
    require(p.hash.empty() || p.hash == hash, "源文件已改变，请撤销或重新选择");
    p.hash = hash;
    Path path = src;
    if (src.extension() == ".mcstructure") {
        fs::create_directories(root / "cache");
        path = root / "cache" / ("v2-" + hash + ".sgpk");
        if (!fs::exists(path)) {
            convert(src, path, check);
        }
    } else
        require(src.extension() == ".sgpk");
    auto a = std::make_shared<Archive>(path);
    auto& m = a->model;
    if (p.size.x)
        require(p.size == m.size);
    p.size = m.size;
    if (!p.end)
        p.end = m.size.y;
    p.check();
    require(initial == fs::last_write_time(src), "源文件正在更新");
    // Validate external packs on the worker. The cache was validated when created.
    if (path == src) {
        std::vector<uint32_t> ids;
        m.solid = 0;
        for (auto& t : m.tiles) {
            check();
            if (t.pack == ~0u)
                continue;
            a->decode(t, ids);
            for (auto id : ids)
                if (id && m.palette[id].name != "minecraft:structure_void")
                    ++m.solid;
        }
    }
    require(m.solid > 0, "结构为空");
    return {p, a, groupTiles(m, p)};
}
void record(Path const& dir, Progress const& r) {
    auto& p = r.plan;
    json j = {{"version", 2},
              {"id", p.id},
              {"world", p.worldId},
              {"file", p.file},
              {"hash", p.hash},
              {"state", r.state},
              {"done", r.done},
              {"dim", p.dim},
              {"turn", p.turn},
              {"mirror", p.mirror},
              {"air", p.air},
              {"start", p.start},
              {"end", p.end},
              {"anchor", {p.anchor.x, p.anchor.y, p.anchor.z}},
              {"size", {p.size.x, p.size.y, p.size.z}}};
    auto s = j.dump();
    save(dir.parent_path() / "latest.json", Bytes(s.begin(), s.end()));
}
Progress recent(Path const& root) {
    auto path = history(root) / "latest.json";
    if (!fs::exists(path))
        return {};
    auto data = load(path, 8192);
    auto j = json::parse(data.begin(), data.end());
    require(j.at("version") == 2);
    Progress r;
    r.plan.worldId = j.at("world");
    auto& p = r.plan;
    p.file = j.at("file");
    p.id = j.at("id");
    p.hash = j.at("hash");
    p.dim = j.at("dim");
    p.turn = j.at("turn");
    p.mirror = j.at("mirror");
    p.air = j.at("air");
    p.start = j.at("start");
    p.end = j.at("end");
    auto a = j.at("anchor"), b = j.at("size");
    p.anchor = {a.at(0), a.at(1), a.at(2)};
    p.size = {b.at(0), b.at(1), b.at(2)};
    r.done = j.at("done");
    r.state = j.at("state");
    p.check();
    journal(root, p.id);
    require(r.done >= 0 && r.done <= 500000 && !p.hash.empty());
    return r;
}

static Path entry(Path const& dir, unsigned i) {
    return dir / (std::to_string(i) + ".sab");
}
static void coords(Bytes& b, V v) {
    for (int i : {v.x, v.y, v.z})
        putI32(b, i);
}
void saveLedger(Path const& dir, Part const& s, Ledger const& d) {
    Bytes b;
    putU32(b, s.index);
    coords(b, s.tile.at);
    coords(b, s.tile.size);
    putU32(b, unsigned(d.blocks.size()));
    for (auto& v : d.blocks) {
        require(v.size() <= 8192);
        putString(b, v);
    }
    putU32(b, unsigned(d.changes.size()));
    for (auto c : d.changes) {
        putU16(b, c.index);
        putU16(b, c.before);
        putU16(b, c.after);
    }
    require(b.size() <= 16 * 1024 * 1024);
    Bytes blob{'S', 'A', 'B', 2};
    putU32(blob, unsigned(b.size()));
    putU32(blob, crc(b));
    auto z = compressBytes(b);
    blob.insert(blob.end(), z.begin(), z.end());
    save(entry(dir, s.index), blob);
}
static Bytes ledger(Path const& f) {
    auto b = load(f, 17 * 1024 * 1024);
    Cursor c(b);
    uint32_t magic, len, checksum;
    require(c.u32(magic) && magic == 0x02424153 && c.u32(len) && c.u32(checksum));
    Bytes raw = inflateBytes(Bytes(b.begin() + 12, b.end()), len);
    require(crc(raw) == checksum, "回滚数据校验失败");
    return raw;
}
static Part part(Cursor& c, unsigned i) {
    Part s{};
    auto& a = s.tile.at;
    auto& b = s.tile.size;
    require(c.u32(s.index) && s.index == i && c.i32(a.x) && c.i32(a.y) && c.i32(a.z) && c.i32(b.x) && c.i32(b.y) &&
            c.i32(b.z));
    for (int v : {b.x, b.y, b.z})
        require(v >= 1 && v <= 16);
    return s;
}

std::vector<Group> undoGroups(Path const& dir, Plan const& p) {
    std::vector<Part> parts;
    for (auto& e : fs::directory_iterator(dir)) {
        if (e.path().extension() != ".sab")
            continue;
        auto raw = ledger(e.path());
        Cursor c(raw);
        auto s = part(c, unsigned(std::stoul(utf(e.path().stem()))));
        V a = s.tile.at;
        require(a.x >= 0 && a.x < p.size.x && a.y >= 0 && a.y < p.size.y && a.z >= 0 && a.z < p.size.z);
        V b = a + s.tile.size;
        require(b.x <= p.size.x && b.y <= p.size.y && b.z <= p.size.z);
        parts.push_back(s);
    }
    require(!parts.empty(), "没有可撤销的改动");
    std::sort(parts.begin(), parts.end(), [](auto& a, auto& b) { return a.index > b.index; });
    auto result = groups(std::move(parts), p);
    std::reverse(result.begin(), result.end());
    return result;
}
Page readPage(Path const& dir, Part const& s, std::shared_ptr<Archive> a) {
    Page out{s};
    auto f = entry(dir, s.index);
    if (a && !fs::exists(f)) {
        a->decode(s.tile, out.ids);
        return out;
    }
    out.journal = true;
    auto raw = ledger(f);
    Cursor c(raw);
    auto old = part(c, s.index);
    require(old.tile.at == s.tile.at && old.tile.size == s.tile.size);
    auto& l = out.ledger;
    uint32_t n;
    require(c.u32(n) && n <= 8192);
    l.blocks.resize(n);
    for (auto& b : l.blocks) {
        require(c.str(b) && b.size() <= 8192);
        parseBlock(b);
    }
    require(c.u32(n) && n <= 4096);
    std::set<uint16_t> seen;
    while (n--) {
        Change v;
        require(c.u16(v.index) && v.index < s.tile.size.count() && seen.insert(v.index).second && c.u16(v.before) &&
                v.before < l.blocks.size() && c.u16(v.after) && v.after < l.blocks.size());
        l.changes.push_back(v);
    }
    require(!c.remaining());
    return out;
}
} // namespace sab

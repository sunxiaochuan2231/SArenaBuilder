#include "Job.h"
#include <chrono>
#include <format>
#include <string_view>
#ifdef SAB_HOLOGRAM
#include <hologramlib/HologramLib.h>
#endif
#include "ll/api/mod/RegisterHelper.h"
#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/form/SimpleForm.h"
#include "ll/api/form/CustomForm.h"
#include "ll/api/service/Bedrock.h"
#include "mc/server/ServerLevel.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/ServerCommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ChunkPos.h"
#include "mc/world/level/chunk/ChunkSource.h"
#include "mc/world/level/chunk/LevelChunk.h"
#include "mc/world/level/chunk/ChunkState.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockChangeContext.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/world/actor/player/Player.h"
#include "mc/deps/ecs/gamerefs_entity/GameRefsEntity.h"
#include <windows.h>

namespace sab {
static void clearOutlines(bool all = false);
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Ptr = Block const*;
static BlockPos pos(V v) {
    return BlockPos(v.x, v.y, v.z);
}
static std::string xyz(V v) {
    return std::format("{} {} {}", v.x, v.y, v.z);
}
static bool safe(Ptr b) {
    return b && b->getBlockType().mBlockEntityType == BlockActorType::Undefined && allowed(b->getTypeName());
}
static Ptr resolve(std::string const& raw) {
    auto tag = CompoundTag::fromBinaryNbt(raw);
    require(bool(tag), "方块 NBT 无法读取");
    auto opt = Block::tryGetFromRegistry(tag.value());
    require(bool(opt), "注册表中找不到 " + parseBlock(raw).name);
    auto block = &*opt;
    auto want = parseBlock(raw);
    require(safe(block) && block->getTypeName() == want.name, "方块未注册、被替换或含方块实体：" + want.name);
    auto got = parseBlock(block->mSerializationId->toBinaryNbt());
    for (auto& s : want.states) {
        require(std::find(got.states.begin(), got.states.end(), s) != got.states.end(),
                "状态不匹配：" + want.name + " " + s.key + "=" + s.val);
    }
    return block;
}
static std::vector<Ptr> registry(Model const& m, Plan const& p) {
    std::vector<Ptr> out;
    for (auto const& s : m.palette) {
        if (s.name == "minecraft:structure_void") {
            out.push_back(nullptr);
            continue;
        }
        auto tag = binary(transform(s, p.turn, p.mirror), m.version ? m.version : 18168865);
        out.push_back(resolve(tag));
    }
    return out;
}
static bool command(ServerLevel& level, int dim, std::string const& cmd) {
    ServerCommandOrigin origin("SArenaBuilder", level, CommandPermissionLevel::Owner, DimensionType{dim});
    return ll::command::CommandRegistrar::getServerInstance()
               .executeCommand(cmd, origin, CommandOutputType::AllOutput)
               .mSuccessCount > 0;
}
struct Pin {
    Path marker;
    int dim = -1, stable = 0;
    Clock::time_point until;
    static constexpr char name[] = "SArenaBuilder_v2_import";
    void recover(ServerLevel& level, Path const& root) {
        marker = root / "area-v2.dat";
        if (!fs::exists(marker))
            return;
        auto data = load(marker, 4096);
        require(!data.empty() && data[0] <= 2, "临时区记录无效");
        if (std::string(data.begin() + 1, data.end()) != level.getLevelId())
            return;
        command(level, data[0], std::string("tickingarea remove ") + name);
        fs::remove(marker);
    }
    void clear(ServerLevel& level) {
        if (dim < 0)
            return;
        require(command(level, dim, std::string("tickingarea remove ") + name),
                "临时区卸载失败，请检查 tickingarea list");
        dim = -1;
        stable = 0;
        fs::remove(marker);
    }
    bool active(ServerLevel& level, BlockSource& w, int d, Group const& g) {
        if (dim < 0) {
            auto center = [](int a) { return (a & ~15) + 8; };
            auto add = std::format("tickingarea add {} 0 {} {} 0 {} {} true", center(g.lo.x), center(g.lo.z),
                                   center(g.hi.x), center(g.hi.z), name);
            auto id = level.getLevelId();
            Bytes info{uint8_t(d)};
            info.insert(info.end(), id.begin(), id.end());
            save(marker, info);
            if (!command(level, d, add)) {
                fs::remove(marker);
                throw std::runtime_error("临时加载失败，请检查作弊开关和常加载区配额");
            }
            dim = d;
            until = Clock::now() + 45s;
            stable = 0;
            return false;
        }
        bool ok = true;
        for (int x = g.lo.x >> 4; x <= g.hi.x >> 4; ++x)
            for (int z = g.lo.z >> 4; z <= g.hi.z >> 4; ++z) {
                auto chunk = w.getChunkSource().getAvailableChunk(ChunkPos(x, z));
                if (!chunk || chunk->mLoadState->load(std::memory_order_acquire) != ChunkState::Loaded)
                    ok = false;
            }
        if (!ok) {
            if (stable >= 2)
                until = Clock::now() + 45s;
            stable = 0;
            require(Clock::now() < until, "区块加载超时");
            return false;
        }
        return ++stable >= 2;
    }
};

struct Budget {
    Clock::time_point last{};
    double interval = 50;
    int sample() {
        auto now = Clock::now();
        if (last.time_since_epoch().count())
            interval +=
                0.04 *
                (std::clamp(std::chrono::duration<double, std::milli>(now - last).count(), 1., 400.) - interval);
        last = now;
        double tps = 1000. / interval;
        return tps >= 19.5 ? 2048 : tps >= 18 ? 1024 : tps >= 16 ? 512 : tps >= 14 ? 128 : 0;
    }
};
static bool busy(BlockSource& w, BlockPos const& p) {
    return std::as_const(w).getBlockEntity(p) || !w.getExtraBlock(p).isAir() ||
           w.hasTickInPendingTicks(p, TickingQueueType::Internal);
}
static void protect(BlockSource& w, BlockPos const& p, Ptr b, V v) {
    if (!safe(b) || busy(w, p))
        throw std::runtime_error("受保护方块、方块实体或流体 @ " + xyz(v));
}
struct Task {
    std::string owner;
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
    Check check() const {
        return [flag = cancelled] { require(!flag->load(), "已取消"); };
    }
    ~Task() { cancelled->store(true); }
    std::future<Source> opening;
    std::future<void> barrier;
    std::deque<std::future<Page>> fetch;
    Source src;
    Path dir;
    Progress progress;
    std::vector<Ptr> palette, local;
    std::unordered_map<Ptr, uint16_t> codes;
    std::optional<Page> page;
    bool undo = false, resume = false, preview = false, finish = false, published = false;
    size_t group = 0, next = 0, scan = 0, apply = 0, verify = 0;
    uint64_t written = 0, checked = 0, conflicts = 0;
    std::string stage = "读取文件";
    Clock::time_point tell = Clock::now() + 5s;
    std::string status() const {
        return std::format("{} · 区域 {}/{} · 已改 {} · 已核对 {} · 冲突 {}", stage, group, src.groups.size(),
                           written, checked, conflicts);
    }
    uint16_t code(Ptr b) {
        auto [it, added] = codes.try_emplace(b, uint16_t(local.size()));
        if (added) {
            local.push_back(b);
            page->ledger.blocks.push_back(b->mSerializationId->toBinaryNbt());
        }
        return it->second;
    }

    void start(Worker& io, Path root, Progress r, bool reverse) {
        progress = r;
        undo = reverse;
        resume = !r.plan.id.empty();
        auto test = check();
        opening = io.run([root, r, reverse, test] {
            test();
            auto p = r.plan;
            if (reverse)
                return Source{p, {}, undoGroups(journal(root, p.id), p)};
            return prepare(root, p, test);
        });
    }
    void begin(Path root) {
        auto& p = src.plan;
        p.check();
        if (!undo)
            palette = registry(src.archive->model, p);
        if (!resume) {
            p.id = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::system_clock::now().time_since_epoch())
                                      .count());
            progress = {p};
        } else {
            published = true;
            if (!undo)
                group = progress.done;
            require(group <= src.groups.size());
        }
        dir = journal(root, p.id);
        if (!resume)
            require(fs::create_directories(dir), "任务目录已存在");
        if (undo)
            progress.state = "undo";
    }
    void prefetch(Worker& io, Group const& g) {
        while (next < g.parts.size() && fetch.size() + (page ? 1 : 0) < 2) {
            auto s = g.parts[next++];
            fetch.push_back(io.run([d = dir, s, a = src.archive, ok = check()] {
                ok();
                return readPage(d, s, a);
            }));
        }
    }
    bool scanPage(BlockSource& w, Worker& io, Clock::time_point deadline) {
        auto& a = *page;
        auto& p = src.plan;
        while (scan < a.ids.size()) {
            if (!(scan % 64) && Clock::now() >= deadline)
                return false;
            auto i = scan++;
            auto target = palette.at(a.ids[i]);
            if (!target || (!p.air && target->isAir()))
                continue;
            auto v = a.part.tile.pos(int(i));
            if (v.y < p.start || v.y >= p.end)
                continue;
            v = p.world(v);
            auto at = pos(v);
            auto old = &w.getBlock(at);
            if (old == target)
                continue;
            protect(w, at, old, v);
            a.ledger.changes.push_back({uint16_t(i), code(old), code(target)});
        }
        if (!a.ledger.changes.empty()) {
            stage = "提交撤销记录";
            barrier = io.run([d = dir, s = a.part, l = a.ledger, first = !published, r = progress] {
                saveLedger(d, s, l);
                if (first)
                    record(d, r);
            });
            published = true;
            a.journal = true;
            return false;
        }
        return true;
    }
    bool writePage(BlockSource& w, int& remaining, Clock::time_point deadline) {
        auto& a = *page;
        auto& p = src.plan;
        auto& changes = a.ledger.changes;
        BlockChangeContext context{};
        *context.mContextSource = StatelessBlockChangeContext::Structure;
        context.mTickSchedulingEnabled = true;
        while (apply < changes.size()) {
            if (remaining <= 0 || (!(apply % 16) && Clock::now() >= deadline))
                return false;
            auto& c = changes[apply++];
            auto v = p.world(a.part.tile.pos(c.index));
            auto at = pos(v);
            Ptr from = local.at(undo ? c.after : c.before), to = local.at(undo ? c.before : c.after);
            Ptr current = &w.getBlock(at);
            if (current == to) {
                c.before = c.after;
                continue;
            }
            if (current != from || busy(w, at)) {
                if (!resume)
                    throw std::runtime_error("提交前地形已变化 @ " + xyz(v));
                c.before = c.after;
                ++conflicts;
                continue;
            }
            if (!w.setBlock(at, *to, 2, nullptr, context) && &w.getBlock(at) != to)
                throw std::runtime_error("方块写入失败 @ " + xyz(v));
            ++written;
            --remaining;
        }
        while (verify < changes.size()) {
            if (!(verify % 64) && Clock::now() >= deadline)
                return false;
            auto& c = changes[verify++];
            if (c.before == c.after)
                continue;
            auto v = p.world(a.part.tile.pos(c.index));
            if (&w.getBlock(pos(v)) != local.at(undo ? c.before : c.after))
                throw std::runtime_error("回读不匹配 @ " + xyz(v));
            ++checked;
        }
        return true;
    }
    bool step(ServerLevel& level, BlockSource& w, Worker& io, Pin& pin, int remaining) {
        auto deadline = Clock::now() + 4ms;
        if (barrier.valid()) {
            if (!ready(barrier))
                return false;
            barrier.get();
        }
        if (finish)
            return true;
        if (!remaining) {
            stage = "TPS 低于 14，暂停";
            if (pin.dim >= 0)
                pin.clear(level);
            return false;
        }
        if (group == src.groups.size()) {
            finish = true;
            require(written == checked);
            if (!published)
                return true;
            progress.state = undo ? "undone" : "completed";
            barrier = io.run([d = dir, r = progress] { record(d, r); });
            return false;
        }
        auto& g = src.groups[group];
        prefetch(io, g);
        if (!pin.active(level, w, src.plan.dim, g)) {
            stage = "等待区块";
            return false;
        }
        while (remaining > 0 && Clock::now() < deadline) {
            if (!page) {
                if (fetch.empty()) {
                    pin.clear(level);
                    next = 0;
                    group++;
                    if (published && !undo) {
                        progress.done = int(group);
                        barrier = io.run([d = dir, r = progress] { record(d, r); });
                    }
                    return false;
                }
                if (!ready(fetch.front()))
                    return false;
                page = fetch.front().get();
                fetch.pop_front();
                prefetch(io, g);
                scan = apply = verify = 0;
                local.clear();
                codes.clear();
                if (page->journal)
                    for (auto& b : page->ledger.blocks)
                        local.push_back(resolve(b));
            }
            stage = undo ? "撤销中" : "施工中";
            if (!page->journal && !scanPage(w, io, deadline))
                return false;
            if (!writePage(w, remaining, deadline))
                return false;
            page.reset();
            prefetch(io, g);
        }
        return false;
    }
};

// Export scans nearby tiles together; a disk spool restores SGPK's ordering without holding the region.
struct Spool {
    Path file;
    std::fstream out;
    std::vector<uint64_t> offsets;
    Spool(Path name, size_t n)
        : file(name), out(name, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc), offsets(n) {
        require(bool(out), "无法建立临时导出文件");
    }
    ~Spool() {
        out.close();
        std::error_code ec;
        fs::remove(file, ec);
    }
    void push(size_t i, std::vector<uint32_t> const& ids) {
        offsets.at(i) = uint64_t(out.tellp());
        out.write(reinterpret_cast<char const*>(ids.data()), ids.size() * 4);
        require(bool(out), "写入导出临时文件失败");
    }
    void finish(Model m, Path target, Check check) {
        auto tmp = target;
        tmp += ".part";
        Writer writer(tmp, std::move(m));
        std::vector<uint32_t> ids;
        for (size_t i = 0; i < offsets.size(); ++i) {
            check();
            ids.resize(writer.model.tiles[i].size.count());
            out.seekg(offsets[i]);
            out.read(reinterpret_cast<char*>(ids.data()), ids.size() * 4);
            require(bool(out));
            writer.append(ids);
        }
        writer.finish();
        check();
        require(!fs::exists(target), "导出文件已存在");
        fs::rename(tmp, target);
    }
};
struct Exporter {
    std::string owner;
    Plan p;
    Model model;
    std::shared_ptr<Spool> spool;
    std::deque<std::future<void>> pending;
    std::vector<Group> groups;
    size_t group = 0, part = 0;
    std::vector<uint32_t> ids;
    std::unordered_map<Ptr, uint32_t> seen;
    Path dest;
    bool finishing = false;
    std::shared_ptr<std::atomic_bool> stop = std::make_shared<std::atomic_bool>(false);
    ~Exporter() { stop->store(true); }
    Exporter(Path const& root, Plan plan, std::string pl) : owner(pl), p(plan) {
        p.air = true;
        p.check();
        model.size = p.size;
        model.name = p.file;
        model.palette.push_back({"minecraft:air", {}});
        model.version = 18168865;
        model.grid();
        groups = groupTiles(model, p);
        auto folder = root / "cache";
        fs::create_directories(folder);
        dest = root / "structures" / fs::u8path(p.file);
        require(!fs::exists(dest), "文件已存在");
        auto stamp = Clock::now().time_since_epoch().count();
        spool = std::make_shared<Spool>(folder / ("export-" + std::to_string(stamp) + ".tmp"), model.tiles.size());
    }
    std::string status() const { return std::format("导出 {} · 区域 {}/{}", p.file, group, groups.size()); }
    bool step(ServerLevel& level, BlockSource& w, Worker& io, Pin& pin, int budget) {
        auto deadline = Clock::now() + 4ms;
        while (!pending.empty() && ready(pending.front())) {
            pending.front().get();
            pending.pop_front();
        }
        if (finishing)
            return pending.empty();
        if (!budget) {
            if (pin.dim >= 0)
                pin.clear(level);
            return false;
        }
        if (group == groups.size()) {
            if (!pending.empty())
                return false;
            finishing = true;
            pending.push_back(io.run([s = spool, m = std::move(model), f = dest, c = stop]() mutable {
                s->finish(std::move(m), f, [c] { require(!c->load(), "导出已取消"); });
            }));
            return false;
        }
        auto& g = groups[group];
        if (!pin.active(level, w, p.dim, g))
            return false;
        int left = budget * 8;
        while (part < g.parts.size() && pending.size() < 2) {
            auto& a = g.parts[part];
            while (ids.size() < size_t(a.tile.size.count())) {
                if (--left < 0 || (!(ids.size() % 64) && Clock::now() >= deadline))
                    return false;
                V v = p.world(a.tile.pos(int(ids.size())));
                auto at = pos(v);
                auto b = &w.getBlock(at);
                if (b->isAir() && w.getExtraBlock(at).isAir()) {
                    ids.push_back(0);
                    continue;
                }
                protect(w, at, b, v);
                auto [it, created] = seen.try_emplace(b, uint32_t(model.palette.size()));
                if (created) {
                    require(model.palette.size() < 4096, "调色板超过 4096");
                    model.palette.push_back(parseBlock(b->mSerializationId->toBinaryNbt()));
                }
                ids.push_back(it->second);
            }
            pending.push_back(io.run([s = spool, i = a.index, b = std::move(ids)] { s->push(i, b); }));
            ids.clear();
            ++part;
        }
        if (part == g.parts.size()) {
            part = 0;
            ++group;
            pin.clear(level);
        }
        return false;
    }
};
class Plugin {
  public:
    ll::mod::NativeMod& self = *ll::mod::NativeMod::current();
    static Plugin& get() {
        static Plugin instance;
        return instance;
    }
    std::unique_ptr<Worker> io;
    std::unique_ptr<Task> task;
    std::unique_ptr<Exporter> exporting;
    std::string status() const;
    void cancel(Player&);
    void exportMenu(Player&);
    Path root;
    Pin pin;
    Budget budget;
    ll::event::ListenerPtr listener;
    uint64_t epoch = 0;
    int warm = 0;
    bool load() {
        root = self.getModDir();
        fs::create_directories(root / "structures");
        self.getLogger().info("SArenaBuilder 2.0.0 · /sbuild · 孙笑川");
        return true;
    }
    bool enable();
    bool disable();
    void tick(ServerLevel&);
    void controls();
    void home(Player&, int page = 0);
    void confirm(Player&, Source);
    void launch(std::string owner, Progress r, bool undo = false, bool preview = false) {
        require(!task && !exporting, "正在执行其他任务");
        ++epoch;
        auto t = std::make_unique<Task>();
        auto level = ll::service::getLevel();
        require(bool(level), "世界尚未加载");
        auto world = level->getLevelId();
        if (r.plan.id.empty())
            r.plan.worldId = world;
        else
            require(r.plan.worldId == world, "该任务属于其他世界，已拒绝执行");
        t->owner = owner;
        t->preview = preview;
        t->start(*io, root, r, undo);
        task = std::move(t);
    }
};
bool Plugin::enable() {
    io = std::make_unique<Worker>();
    auto& bus = ll::event::EventBus::getInstance();
    using E = ll::event::ServerLevelTickEvent;
    listener = ll::event::Listener<E>::create([this](E& event) { tick(static_cast<ServerLevel&>(event.level())); });
    auto key = ll::event::getEventId<E>;
    if (!bus.hasEvent(key))
        key = ll::event::EventIdView{"ll::event::ServerLevelTickEvent"};
    require(bus.hasEvent(key) && bus.addListener(listener, key), "无法注册 LL Tick");
    controls();
    return true;
}
bool Plugin::disable() {
    ++epoch;
    clearOutlines(true);
    if (listener)
        ll::event::EventBus::getInstance().removeListener(listener);
    listener.reset();
    task.reset();
    exporting.reset();
    io.reset();
    return true;
}

void Plugin::tick(ServerLevel& level) {
    int remaining = budget.sample();
    Player* who = nullptr;
    try {
        clearOutlines();
        if (warm < 30) {
            if (++warm == 30) {
                pin.recover(level, root);
#ifdef SAB_FIXTURE
                require(fs::current_path().filename() == "server" &&
                        fs::current_path().parent_path().filename() == "work");
                if (auto run = std::getenv("SAB_CASE")) {
                    std::string name(run);
                    if (name == "export") {
                        Plan p;
                        p.anchor = {-417, 175, 321};
                        p.file = "Fixture.sgpk";
                        p.size = {145, 52, 145};
                        p.end = 52;
                        exporting = std::make_unique<Exporter>(root, p, "");
                    } else if (name == "undo" || name == "resume")
                        launch("", recent(root), name == "undo");
                    else {
                        Plan p;
                        p.file = name == "bay"     ? "潮汐湾现代城.mcstructure"
                                 : name == "jiuli" ? "蚩尤九黎城.mcstructure"
                                                   : "SunCourt.mcstructure";
                        p.anchor = {name == "bay" ? 560 : name == "jiuli" ? 1120 : -15, 160, 560};
                        if (name == "rotate") {
                            p.anchor = {-417, 175, 321};
                            p.turn = 1;
                            p.mirror = 1;
                        }
                        launch("", {p});
                    }
                }
#endif
            }
            return;
        }
        if (exporting) {
            auto& e = *exporting;
            if (!e.owner.empty()) {
                who = level.getPlayer(e.owner);
                require(who && who->isOperator() && who->getRealName() == e.owner, "操作者离线或权限丢失");
            }
            auto d = level.getDimension(DimensionType{e.p.dim}).lock();
            require(bool(d), "维度不可用");
            if (e.step(level, d->getBlockSourceFromMainChunkSource(), *io, pin, remaining)) {
                auto msg = "导出完成：" + e.p.file;
                self.getLogger().info("{}", msg);
                if (who)
                    who->sendMessage(msg);
                exporting.reset();
            }
            return;
        }
        if (!task) {
            if (pin.dim >= 0)
                pin.clear(level);
            return;
        }
        auto& t = *task;
        if (!t.owner.empty()) {
            who = level.getPlayer(t.owner);
            require(who && who->isOperator() && who->getRealName() == t.owner, "操作者已离线或失去权限");
        }
        if (t.opening.valid()) {
            if (!ready(t.opening))
                return;
            t.src = t.opening.get();
            if (t.preview) {
                auto src = std::move(t.src);
                task.reset();
                require(who != nullptr);
                confirm(*who, std::move(src));
                return;
            }
            t.begin(root);
            self.getLogger().info("任务开始 {} · 区域 {} · {}", t.src.plan.file, t.src.groups.size(),
                                  t.src.plan.bounds());
            if (t.undo)
                t.barrier = io->run([d = t.dir, r = t.progress] { record(d, r); });
            return;
        }
        auto dim = level.getDimension(DimensionType{t.src.plan.dim}).lock();
        require(bool(dim), "维度不可用");
        auto& w = dim->getBlockSourceFromMainChunkSource();
        if (t.step(level, w, *io, pin, remaining)) {
            auto msg = (t.undo ? "撤销完成 · " : "导入完成 · ") + t.status();
            self.getLogger().info("{}", msg);
            if (who)
                who->sendMessage(msg);
            task.reset();
            return;
        }
        if (Clock::now() >= t.tell) {
            t.tell = Clock::now() + 5s;
            if (who)
                who->sendMessage(t.status());
#ifdef SAB_FIXTURE
            self.getLogger().info("FIXTURE {}", t.status());
#endif
        }
#ifdef SAB_FIXTURE
        if (t.written >= 12500 && std::getenv("SAB_PAUSE")) {
            pin.clear(level);
            task.reset();
            self.getLogger().info("FIXTURE_PAUSED");
        }
#endif
    } catch (std::exception const& ex) {
        self.getLogger().error("任务中止：{}", ex.what());
        if (who)
            who->sendMessage(std::string("§c建筑任务中止：") + ex.what());
        task.reset();
        exporting.reset();
        try {
            pin.clear(level);
        } catch (...) {
            pin.dim = -1;
        }
    }
}

using Action = std::function<void(Player&)>;
using Menu = std::vector<std::pair<std::string, Action>>;
static void safeCall(Player& p, Action const& f) {
    try {
        require(p.isOperator(), "仅 OP 可用");
        f(p);
    } catch (std::exception const& ex) {
        p.sendMessage(std::string("§c[建筑] ") + ex.what());
    }
}
static void show(Player& p, std::string title, std::string body, Menu rows) {
    ll::form::SimpleForm form(title, body);
    for (auto& [text, f] : rows)
        form.appendButton(text);
    auto epoch = Plugin::get().epoch;
    form.sendTo(p, [epoch, rows = std::move(rows)](Player& pl, int i, auto) {
        if (i < 0 || size_t(i) >= rows.size())
            return;
        if (epoch != Plugin::get().epoch) {
            pl.sendMessage("任务已变化，请重新打开 /sbuild");
            return;
        }
        safeCall(pl, rows[i].second);
    });
}
static V feet(Player& p) {
    auto v = p.getFeetPos();
    return {int(std::floor(v.x)), int(std::floor(v.y + 0.001)) - 1, int(std::floor(v.z))};
}
static int dimension(Player& p) {
    return static_cast<int>(p.getDimensionId());
}

#ifdef SAB_HOLOGRAM
static std::deque<std::pair<Clock::time_point, int64_t>> outlines;
static hologramlib::IShapeDrawer* shapes() {
    auto h = GetModuleHandleW(L"HologramLib.dll");
    if (!h)
        return nullptr;
    using Get = hologramlib::IHologramLib& (*)();
    auto get = reinterpret_cast<Get>(GetProcAddress(h, "?getInstance@IHologramLib@hologramlib@@SAAEAV12@XZ"));
    if (!get || get().version() != HOLOGLIB_API_VERSION)
        return nullptr;
    return &get().shapes();
}
#endif
static void clearOutlines(bool all) {
#ifdef SAB_HOLOGRAM
    while (!outlines.empty() && (all || Clock::now() >= outlines.front().first)) {
        auto id = outlines.front().second;
        outlines.pop_front();
        if (auto ptr = shapes(); ptr && ptr->exists(id))
            ptr->destroy(id);
    }
#endif
}
static void outline(Player& pl, Plan const& p) {
#ifdef SAB_HOLOGRAM
    auto ptr = shapes();
    if (!ptr)
        return;
    auto& drawer = *ptr;
    auto a = p.origin(), b = a + p.shape();
    auto id =
        drawer.createBox(float(a.x), float(a.y + p.start), float(a.z), float(b.x), float(a.y + p.end), float(b.z));
    if (id <= 0)
        return;
    drawer.setDimension(id, p.dim);
    drawer.setDuration(id, 12.0f);
    drawer.setColor(id, 1.f, .7f, .1f, 1.f);
    if (!drawer.drawToPlayer(id, pl.getRealName()))
        drawer.destroy(id);
    else
        outlines.emplace_back(Clock::now() + 12s, id);
#endif
}
static void resumeMenu(Player& p, bool undo) {
    auto& plugin = Plugin::get();
    require(!plugin.task, "请等待当前任务结束");
    auto r = recent(plugin.root);
    require(!r.plan.id.empty() && r.state != "undone" && (undo || r.state == "running"), "没有符合条件的任务");
    require(dimension(p) == r.plan.dim, "请回到原施工维度");
    std::string action = undo ? "撤销" : "续建";
    show(p, "确认" + action,
         r.plan.file + "\n" + r.plan.bounds() +
             (undo ? "\n只还原当前仍匹配导入结果的格子，跳过后来改动的方块。"
                   : "\n接着原来的位置施工，不会更换起点。"),
         {{"取消", [](Player&) {}}, {"确认" + action, [undo, r](Player& who) {
                                         auto& self = Plugin::get();
                                         auto last = recent(self.root);
                                         require(last.plan.id == r.plan.id && last.state == r.state &&
                                                     dimension(who) == r.plan.dim,
                                                 "记录或维度已变化");
                                         self.launch(who.getRealName(), r, undo);
                                     }}});
}
void Plugin::confirm(Player& who, Source src) {
    auto p = src.plan;
    require(dimension(who) == p.dim, "维度发生变化");
    auto count = src.archive->model.solid;
    auto deadline = Clock::now() + 120s;
    auto submit = [p, deadline, this](Player& pl) {
        require(Clock::now() < deadline && dimension(pl) == p.dim, "预览过期或维度已改变");
        launch(pl.getRealName(), {p});
        pl.sendMessage("§a已提交建筑，/sbuild 查看进度。");
    };
    outline(who, p);
    auto body = p.file + "\n" + p.bounds() + "\n全结构非空气：" + std::to_string(count) +
                "\n§c将替换已有方块，并切换最近撤销入口。请先备份并离开施工区。";
    show(who, "确认建筑范围", body,
         {{"取消", [](Player&) {}}, {p.air ? "§c含空气覆盖…" : "§a开始施工", [p, submit](Player& pl) {
                                         if (!p.air)
                                             return submit(pl);
                                         show(pl, "确认清空空气位",
                                              p.bounds() + "\n§c空气位置的现有方块也会被清除！",
                                              {{"取消", [](Player&) {}}, {"确认覆盖", submit}});
                                     }}});
}
static int field(ll::form::CustomFormResult const& r, std::string k, int fallback = 0) {
    auto s = std::get<std::string>(r->at(k));
    if (s.empty())
        return fallback;
    size_t len = 0;
    int value = std::stoi(s, &len);
    require(len == s.size(), "请输入整数");
    return value;
}
static void choose(Player& p, std::string name) {
    Plan plan;
    plan.file = name;
    plan.anchor = feet(p);
    plan.dim = dimension(p);
    ll::form::CustomForm f("施工设置");
    f.appendLabel(name + "\n锁定脚下底面中心：" + xyz(plan.anchor));
    f.appendDropdown("turn", "顺时针旋转", {"0°", "90°", "180°", "270°"});
    f.appendDropdown("mirror", "镜像（先镜像后旋转）", {"关闭", "翻转 X", "翻转 Z"});
    f.appendDropdown("air", "空气处理", {"保留原地形", "含空气覆盖"});
    f.appendInput("from", "起始层（从 1 开始）", "1");
    f.appendInput("to", "截止层（含）", "留空到顶层");
    f.setSubmitButton("查看施工范围");
    f.sendTo(p, [plan](Player& pl, auto const& r, auto) mutable {
        if (!r)
            return;
        safeCall(pl, [&](Player& who) {
            plan.turn = int(std::get<uint64_t>(r->at("turn")));
            plan.mirror = int(std::get<uint64_t>(r->at("mirror")));
            plan.air = std::get<uint64_t>(r->at("air")) == 1;
            auto start = field(r, "from", 1);
            require(start > 0, "起始层应大于零");
            plan.start = start - 1;
            plan.end = field(r, "to");
            Plugin::get().launch(who.getRealName(), {plan}, false, true);
            who.sendMessage("正在检查文件…");
        });
    });
}

void Plugin::home(Player& p, int page) {
    if (task || exporting) {
        show(p, "建筑任务", status(),
             {{"刷新", [this](Player& pl) { home(pl); }}, {"停止任务", [this](Player& pl) { cancel(pl); }}});
        return;
    }
    std::vector<std::string> names;
    for (auto& e : fs::directory_iterator(root / "structures")) {
        auto n = e.path().filename();
        if (e.is_regular_file() && !e.is_symlink() && (n.extension() == ".mcstructure" || n.extension() == ".sgpk"))
            names.push_back(utf(n));
    }
    std::sort(names.begin(), names.end());
    int pages = std::max(1, (int(names.size()) + 7) / 8);
    page = std::clamp(page, 0, pages - 1);
    Menu rows;
    auto r = recent(root);
    if (!r.plan.id.empty() && r.state != "undone") {
        if (r.state == "running")
            rows.push_back({"续建 · " + r.plan.file, [](Player& pl) { resumeMenu(pl, false); }});
        rows.push_back({"§c撤销 · " + r.plan.file, [](Player& pl) { resumeMenu(pl, true); }});
    }
    for (int i = page * 8; i < std::min(int(names.size()), page * 8 + 8); ++i) {
        rows.push_back({names[i] == "SunCourt.mcstructure" ? "曜阳竞技场" : names[i],
                        [n = names[i]](Player& pl) { choose(pl, n); }});
    }
    if (page)
        rows.push_back({"上一页", [this, page](Player& pl) { home(pl, page - 1); }});
    if (page + 1 < pages)
        rows.push_back({"下一页", [this, page](Player& pl) { home(pl, page + 1); }});
    rows.push_back({"导出脚下区域 · SGPK", [this](Player& pl) { exportMenu(pl); }});
    rows.push_back({"重新扫描文件", [this, page](Player& pl) { home(pl, page); }});
    show(p, std::format("大型建筑 · {}/{}", page + 1, pages),
         "脚下方块为底层中心。选中建筑后可以调整方向和施工层数。\n支持 .mcstructure 和 .sgpk。", std::move(rows));
}
std::string Plugin::status() const {
    if (exporting)
        return exporting->status();
    return task ? task->status() : "当前没有任务";
}
void Plugin::cancel(Player& p) {
    ++epoch;
    task.reset();
    exporting.reset();
    p.sendMessage("§e已停止。已提交的导入可从 /sbuild 续建或撤销。");
}
void Plugin::controls() {
    auto& cmd = ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
        "sbuild", "大型建筑导入与导出 · 仅 OP", CommandPermissionLevel::GameDirectors);
    auto add = [&](std::string_view k, Action action) {
        auto ov = cmd.overload();
        if (!k.empty())
            (void)ov.text(k);
        ov.execute([action](CommandOrigin const& origin, CommandOutput& out) {
            auto a = origin.getEntity();
            if (!a || !a->isPlayer()) {
                out.error("仅限游戏内 OP 操作");
                return;
            }
            safeCall(*static_cast<Player*>(a), action);
        });
    };
    add("", [this](Player& p) { home(p); });
    add("status", [this](Player& p) { p.sendMessage(status()); });
    add("cancel", [this](Player& p) { cancel(p); });
    add("resume", [](Player& p) { resumeMenu(p, false); });
    add("undo", [](Player& p) { resumeMenu(p, true); });
    add("export", [this](Player& p) { exportMenu(p); });
}
void Plugin::exportMenu(Player& pl) {
    require(!task && !exporting, "另一个任务正在运行");
    Plan p;
    p.anchor = feet(pl);
    p.dim = dimension(pl);
    ll::form::CustomForm form("导出脚下区域");
    form.appendLabel("底面中心已锁定：" + xyz(p.anchor) + "\n仅导出静态建筑，不能包含容器、流体或受保护方块。");
    form.appendInput("w", "宽度 X", "16", "16");
    form.appendInput("h", "高度 Y", "16", "16");
    form.appendInput("d", "深度 Z", "16", "16");
    form.sendTo(pl, [this, p](Player& who, auto const& r, auto) mutable {
        if (!r)
            return;
        safeCall(who, [&](Player& user) {
            p.size = {field(r, "w"), field(r, "h"), field(r, "d")};
            p.end = p.size.y;
            p.check();
            p.file = std::format("Export-{}.sgpk", std::chrono::duration_cast<std::chrono::milliseconds>(
                                                       std::chrono::system_clock::now().time_since_epoch())
                                                       .count());
            outline(user, p);
            show(user, "确认导出", p.file + "\n" + p.bounds() + "\n仅仅读取，不更改世界。",
                 {{"取消", [](Player&) {}}, {"导出", [this, p](Player& u) {
                                                 require(!task && !exporting && p.dim == dimension(u),
                                                         "任务或维度已变更");
                                                 exporting = std::make_unique<Exporter>(root, p, u.getRealName());
                                                 ++epoch;
                                             }}});
        });
    });
}
} // namespace sab
LL_REGISTER_MOD(sab::Plugin, sab::Plugin::get());

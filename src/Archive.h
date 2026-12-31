#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace sab {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
using Path = fs::path;
inline void require(bool ok, std::string const& message = "文件损坏或格式不支持") {
    if (!ok)
        throw std::runtime_error(message);
}
inline std::string utf(Path const& p) {
    auto s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
struct V {
    int x = 0, y = 0, z = 0;
    bool operator==(V const&) const = default;
    V operator+(V b) const { return {x + b.x, y + b.y, z + b.z}; }
    V operator-(V b) const { return {x - b.x, y - b.y, z - b.z}; }
    int64_t count() const { return int64_t(x) * y * z; }
};
struct Tile {
    V at, size;
    unsigned pack = ~0u, off = 0;
    V pos(int i) const { return at + V{i % size.x, i / size.x / size.z, i / size.x % size.z}; }
};
struct State {
    std::string key, val;
    int type;
    bool operator==(State const&) const = default;
};
struct Spec {
    std::string name;
    std::vector<State> states;
    bool operator==(Spec const&) const = default;
};
bool allowed(std::string const& name);
Spec parseBlock(std::string const& littleEndianNBT);
std::string binary(Spec const&, int version);
Spec transform(Spec s, int turn, int mirror);
struct Model {
    V size, min;
    std::vector<Spec> palette;
    std::vector<Tile> tiles;
    int version = 0;
    uint64_t solid = 0;
    std::string name;
    void grid();
};
struct Archive {
    struct Section {
        uint64_t pos, len, raw;
        uint32_t crc;
    };
    std::ifstream file;
    Model model;
    std::vector<Section> packs;
    Bytes buf;
    unsigned cached = ~0u;
    bool flat = false;
    unsigned flatOffset = 0;
    explicit Archive(Path const& path);
    Bytes read(Section const& section);
    void decode(Tile const&, std::vector<uint32_t>& ids);
};
using Check = std::function<void()>;
struct Writer {
    Model model;
    Path path;
    std::fstream file;
    Bytes pack;
    std::vector<Archive::Section> packs;
    unsigned next = 0;
    explicit Writer(Path const&, Model);
    void flush();
    void append(std::vector<uint32_t> const& ids);
    void finish();
};
void convert(Path const& src, Path const& dest, Check const& check);
std::string fingerprint(Path const& p, Check const& check);
void publish(Path const& tmp, Path const& dest);
void save(Path const& dest, Bytes const& bytes);
Bytes load(Path const& src, size_t maxSize);
uint32_t crc(Bytes const& b);
Bytes compressBytes(Bytes const&);
Bytes inflateBytes(Bytes const&, size_t n);
} // namespace sab

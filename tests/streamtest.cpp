#include "Archive.h"
#include <iostream>
#include <chrono>
#include <algorithm>
using namespace sab;

int wmain(int argc, wchar_t** args) try {
    require(argc >= 2, "streamtest file.mcstructure|file.sgpk ...");
    fs::create_directories("work");
    for (int i = 1; i < argc; i++) {
        Path p = args[i];
        auto start = std::chrono::steady_clock::now();
        auto path = p;
        if (p.extension() == ".mcstructure") {
            path = Path("work") / p.stem();
            path += ".sgpk";
            convert(p, path, [] {});
        }
        Archive a(path);
        auto& m = a.model;
        size_t nonempty = 0, solid = 0, air = 0, skipped = 0;
        std::vector<uint32_t> ids;
        for (auto& t : m.tiles) {
            a.decode(t, ids);
            if (t.pack != ~0u)
                nonempty++;
            for (auto id : ids) {
                auto& b = m.palette.at(id);
                if (b.name == "minecraft:air")
                    air++;
                else if (b.name == "minecraft:structure_void")
                    skipped++;
                else
                    solid++;
            }
        }
        require(air + skipped + solid == m.size.count());
        if (path != p)
            require(solid == m.solid);
        for (auto& b : m.palette)
            require(parseBlock(binary(b, 18168865)) == b);
        std::cout << utf(path) << " bytes=" << fs::file_size(path) << " tiles=" << nonempty << "/" << m.tiles.size()
                  << " solid=" << solid << " air=" << air << " skipped=" << skipped << " ms="
                  << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start)
                         .count()
                  << std::endl;
    }
    return 0;
} catch (std::exception const& ex) {
    std::cerr << ex.what() << std::endl;
    return 1;
}

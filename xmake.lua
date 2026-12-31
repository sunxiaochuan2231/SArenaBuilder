add_rules("mode.debug", "mode.release")

set_project("SArenaBuilder")
set_version("2.0.0")

add_repositories("levimc-repo https://github.com/LiteLDev/xmake-repo.git")

option("target_type")
    set_default("server")
    set_showmenu(true)
    set_values("server", "client")
option_end()

option("levilamina_sdk")
    set_showmenu(true)
    set_description("Prepared official LeviLamina 26.60.7 SDK directory")
option_end()

local sdk = get_config("levilamina_sdk")
local sdk_packages = {"entt", "expected-lite", "fmt", "gsl", "glm", "leveldb", "magic_enum", "nlohmann_json", "rapidjson", "type_safe", "pcg_cpp", "pfr", "symbolprovider", "parallel-hashmap", "concurrentqueue", "stb", "bedrockdata"}
if sdk then
    add_requires("prelink v0.8.8")
    add_requires("entt v4.0.0", "expected-lite v0.8.0", "fmt 11.2.0", "gsl v4.2.0", "glm 1.0.1", "leveldb 1.23")
    add_requires("magic_enum v0.9.7", "nlohmann_json v3.12.0", "rapidjson 2025.02.05", "type_safe v0.2.4")
    add_requires("pcg_cpp v1.0.0", "pfr 2.1.1", "symbolprovider v1.3.0", "parallel-hashmap v2.0.0")
    add_requires("concurrentqueue v1.0.4", "stb 2025.03.14", "bedrockdata v26.60.6-server.14")
else
    add_requires("levilamina 26.60.7", {configs = {target_type = get_config("target_type")}})
end
add_requires("levibuildscript 0.6.1")

if not has_config("vs_runtime") then
    set_runtimes("MD")
end

add_requires("zlib v1.3.2")

option("hologram_include")
    set_showmenu(true)
    set_description("Optional HologramLib header directory")
option_end()

option("fixture")
    set_default(false)
    set_showmenu(true)
option_end()

target("SArenaBuilder")
    if has_config("fixture") then
        add_defines("SAB_FIXTURE")
    end
    add_rules("@levibuildscript/linkrule")
    add_rules("@levibuildscript/modpacker", {modVersion = "2.0.0"})
    add_packages("zlib")
    if is_plat("windows") then
        add_defines("NOMINMAX", "UNICODE", "_UNICODE")
        set_exceptions("none")
        add_cxflags("/EHa", "/utf-8", "/W4", "/w44265", "/w44289", "/w44296", "/w45263", "/w44738", "/w45204")
        set_toolchains("msvc")
    end
    if sdk then
        add_packages("prelink")
        add_packages(table.unpack(sdk_packages))
        add_includedirs(path.join(sdk, "include"), {system = true})
        add_linkdirs(path.join(sdk, "lib"))
        add_links("LeviLamina")
        add_defines("LL_PLAT_S", "ENTT_PACKED_PAGE=128", "ENTT_SPARSE_PAGE=4096", "ENTT_NO_MIXIN")
    else
        add_packages("levilamina")
    end
    set_kind("shared")
    set_languages("c++20")
    set_symbols("debug")
    add_headerfiles("src/**.h")
    add_files("src/**.cpp")
    add_includedirs("src")
    add_includedirs("vendor")
    if get_config("hologram_include") then
        add_includedirs(get_config("hologram_include"))
        add_defines("SAB_HOLOGRAM")
    end

target("streamtest")
    set_default(false)
    set_kind("binary")
    set_languages("c++20")
    add_cxflags("/utf-8", "/EHsc")
    add_defines("NOMINMAX")
    add_files("src/Archive.cpp", "tests/streamtest.cpp")
    add_includedirs("src", "vendor")
    add_packages("zlib")

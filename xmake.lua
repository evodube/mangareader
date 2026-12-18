-- Manga Reader: read your own manga (CBZ files) in Fallout 4 (F4SE plugin). Opens when you read a manga book in
-- the Pip-Boy (Manga Collector's, or any book named "<Series> Vol. <n>"), or from its library key.
-- One DLL for Old-gen (1.10.163), Next-gen (1.10.984) and Anniversary (1.11.x). Built against Dear-Modding CommonLibF4.
includes("lib/commonlibf4")

set_project("MangaReader")
set_version("0.2.0")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")
set_encodings("utf-8")
set_allowedarchs("windows|x64")
set_allowedmodes("debug", "releasedbg")
set_defaultarchs("windows|x64")
set_defaultmode("releasedbg")

add_rules("mode.debug", "mode.releasedbg")

-- REL::ID / REL::Offset initializer slots are [OG, NG, AE].
add_defines("COMMONLIB_RUNTIMECOUNT=3")

add_requires("imgui v1.90", { configs = { dx11 = true } })
add_requires("miniz 3.0.2")

local common_cxxflags = {
    "/permissive-",
    "/Zc:preprocessor",
    "/EHsc",
    "/wd4100", -- unreferenced parameter
    "/wd4189", -- local variable initialized but not referenced
    "/wd4244", -- conversion, possible loss of data
    "/wd4267", -- size_t conversion
    "/wd4996", -- deprecated CRT functions
    "/wd5054"  -- enum bitwise ops
}

-- Everything that needs the real Windows headers or no game code at all (keyboard/mouse hooks, picture decoding,
-- CBZ files, the loader thread): built on its own, without CommonLib's precompiled header.
target("MangaReaderWin", function()
    set_kind("static")
    set_default(false)
    add_files("src/Input.cpp", "src/Decode.cpp", "src/Loader.cpp", "src/Archive.cpp", "src/Names.cpp", "src/Library.cpp")
    add_headerfiles("src/Input.h", "src/Decode.h", "src/Loader.h", "src/Archive.h", "src/Names.h", "src/Library.h", "src/Spreads.h")
    add_includedirs("src")
    add_packages("spdlog", "miniz")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "_CRT_SECURE_NO_WARNINGS", "_WIN32_WINNT=0x0A00", "WINVER=0x0A00")
    add_cxxflags(common_cxxflags)
    set_runtimes("MD")
    set_symbols("debug")
    set_optimize("fastest")
end)

target("MangaReader", function()
    add_rules("commonlibf4.plugin", {
        name = "MangaReader",
        author = "evodube",
        description = "Read your own manga (CBZ) in Fallout 4",
        plugin_template = path.join(os.projectdir(), "res/commonlibf4-plugin.cpp.in"),
    })

    -- don't run `xmake install` after every build (CI has no game folder)
    set_values("commonlib.plugin.install", false)

    add_deps("MangaReaderWin")
    add_packages("imgui", "miniz")

    add_files("src/main.cpp", "src/Reader.cpp", "src/Settings.cpp", "src/Lang.cpp", "src/LangFile.cpp")
    add_headerfiles("src/Reader.h", "src/Settings.h", "src/HudDraw.h", "src/F4SEMenuFramework.h", "src/Lang.h", "src/LangFile.h", "src/PCH.h", "src/Strings.inc")
    add_includedirs("src")

    add_defines("NOMINMAX", "_CRT_SECURE_NO_WARNINGS", "_WIN32_WINNT=0x0A00", "WINVER=0x0A00")
    add_cxxflags(common_cxxflags)
    add_cxxflags("/Zi")

    add_syslinks("d3d11", "dxgi", "dxguid", "ole32", "oleaut32", "windowscodecs", "shell32", "user32", "kernel32", "uuid")

    set_pcxxheader("src/PCH.h")
    set_runtimes("MD")
    set_symbols("debug")
    set_optimize("fastest")
    set_targetdir("build/out/F4SE/Plugins")
end)

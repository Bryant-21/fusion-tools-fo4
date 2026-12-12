
includes("lib/commonlibf4")
includes("extern/fusion-framework-fo4/xmake.lua")

set_project("FusionTools")
local devtools_version = "1.8.1"
set_version(devtools_version)
set_languages("c++23")
set_encodings("utf-8")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")
add_rules("plugin.vsxmake.autoupdate")

add_requires("nlohmann_json")
add_requires("zlib")
target("FusionTools")
    add_rules("commonlibf4.plugin", {
        name = "FusionTools",
        author = "B21",
        description = "Paged in-game catalogs, spawning, inspectors, quest control, bookmarks, and diagnostics"
    })
    set_installdir("$(projectdir)")
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    fusionframework_use()
    fusionui_use()
    add_packages("nlohmann_json", "zlib")
    add_syslinks("user32")
    add_defines("COMMONLIB_RUNTIMECOUNT=3")
    add_defines('FUSIONTOOLS_VERSION="' .. devtools_version .. '"')
    set_pcxxheader("src/pch.h")
    add_shflags("/PDBALTPATH:FusionTools.pdb", { force = true })
    add_shflags("/PDBSTRIPPED:$(builddir)/FusionTools.stripped.pdb", { force = true })
    add_installfiles("config/FusionTools.toml", { prefixdir = "F4SE/Plugins" })
    add_installfiles("assets/translations/FusionTools_*.txt", { prefixdir = "F4SE/Plugins" })


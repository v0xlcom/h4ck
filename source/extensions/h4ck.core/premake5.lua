-- Use folder name to build extension name and tag. Version is specified explicitly.
local ext = get_current_extension_info()

-- libvterm is C99. Upstream warns under Kit's fatal -Wall, so this static lib does not fail the app build on those warnings.
project "h4ck_libvterm"
    kind "StaticLib"
    language "C"
    -- Upstream libvterm does not build with Kit's -Werror. -Wno-error applies to this static lib only.
    buildoptions { "-fPIC", "-std=c99", "-Wno-error" }
    includedirs {
        "%{root}/source/thirdparty/libvterm/include",
        "%{root}/source/thirdparty/libvterm/src",
    }
    files { "%{root}/source/thirdparty/libvterm/src/*.c" }

project_ext (ext)

-- Link only those files and folders into the extension target directory
repo_build.prebuild_link {
    { "data", ext.target_dir.."/data" },
    { "docs", ext.target_dir.."/docs" },
}

-- Build Carbonite plugin to be loaded by the extension. This plugin implements
-- omni::ext::IExt interface to be automatically started by extension system.
project_ext_plugin(ext, "h4ck.core.plugin")
    local plugin_name = "h4ck.core"
    add_files("iface", "%{root}/include/omni/ext", "IExt.h")
    add_files("impl", "plugins/"..plugin_name)
    includedirs {
        "plugins/"..plugin_name,
        "%{root}/source/thirdparty/libvterm/include",
    }
    dependson { "h4ck_libvterm" }
    links { "h4ck_libvterm" }

    -- Carbonite's SharedMemory implementation can trigger a GCC
    -- -Wmaybe-uninitialized warning when IEventDispatcher::observeEvent() is
    -- instantiated in optimized builds. Keep the warning visible, but do not
    -- promote this external-header warning to an error.
    filter { "system:linux" }
        disablewarnings { "error=maybe-uninitialized" }
    filter {}

project_ext_tests(ext, "h4ck.core.tests")
    dependson { "h4ck.core.plugin" }
    add_files("impl", "tests.cpp")
    includedirs { "%{root}/include", "%{target_deps}/doctest/include" }

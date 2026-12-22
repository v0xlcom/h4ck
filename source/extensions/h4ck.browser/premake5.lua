-- Use folder name to build extension name and tag. Version is specified explicitly.
local ext = get_current_extension_info()

project_ext (ext)

-- Link only those files and folders into the extension target directory
repo_build.prebuild_link {
    { "data", ext.target_dir.."/data" },
    { "docs", ext.target_dir.."/docs" },
}

-- Build Carbonite plugin to be loaded by the extension. This plugin implements
-- omni::ext::IExt interface to be automatically started by extension system.
project_ext_plugin(ext, "h4ck.browser.plugin")
    local plugin_name = "h4ck.browser"
    add_files("iface", "%{root}/include/omni/ext", "IExt.h")
    add_files("impl", "plugins/"..plugin_name)
    includedirs {
        "plugins/"..plugin_name,
        "%{root}/_build/target-deps/boost-preprocessor",
    }
    libdirs {
        "%{root}/_build/linux-x86_64/release/extsbuild/omni.ui/bin",
        "/usr/lib/x86_64-linux-gnu",
    }
    links { "omni.ui", "X11", "Xext", "Xtst", "png" }

    -- Carbonite's SharedMemory implementation can trigger a GCC
    -- -Wmaybe-uninitialized warning when IEventDispatcher::observeEvent() is
    -- instantiated in optimized builds. Keep the warning visible, but do not
    -- promote this external-header warning to an error.
    filter { "system:linux" }
        disablewarnings { "error=maybe-uninitialized" }
    filter {}

-- To write C++ tests, we have to create a shared library with tests to be loaded
-- project_ext_tests(ext, ext.id..".tests")
    -- dependson { ext.id..".plugin" }
    -- add_files("impl", "tests.cpp")
    -- includedirs { "%{target_deps}/doctest/include" }

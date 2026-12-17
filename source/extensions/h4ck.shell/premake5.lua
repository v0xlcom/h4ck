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
project_ext_plugin(ext, "h4ck.shell.plugin")
    local plugin_name = "h4ck.shell"
    add_files("iface", "%{root}/include/omni/ext", "IExt.h")
    add_files("impl", "plugins/"..plugin_name)
    includedirs {
        "plugins/"..plugin_name,
        "%{root}/_build/target-deps/boost-preprocessor",
        "/usr/include/freetype2",
        "%{root}/source/thirdparty/libvterm/include",
    }

    -- Carbonite's SharedMemory implementation can trigger a GCC
    -- -Wmaybe-uninitialized warning when IEventDispatcher::observeEvent() is
    -- instantiated in optimized builds. Keep the warning visible, but do not
    -- promote this external-header warning to an error.
    filter { "system:linux" }
        disablewarnings { "error=maybe-uninitialized" }
    filter {}

    files { "plugins/"..plugin_name.."/compose.cu" }
    filter { "files:**.cu" }
        make_nvcc_command("-fPIC", "-ccbin g++-12 -O3 -lineinfo -gencode arch=compute_75,code=sm_75 -gencode arch=compute_75,code=compute_75")
    filter {}

    -- libomni.ui.so is staged by the Kit precache into extsbuild. CUDA is the system 12.4 toolkit.
    libdirs {
        "%{root}/_build/linux-x86_64/release/extsbuild/omni.ui/bin",
        "/usr/lib/x86_64-linux-gnu",
    }
    links { "omni.ui", "cudart_static", "cuda", "nvToolsExt", "freetype", "rt", "dl", "pthread" }

-- To write C++ tests, we have to create a shared library with tests to be loaded
-- project_ext_tests(ext, ext.id..".tests")
    -- dependson { ext.id..".plugin" }
    -- add_files("impl", "tests.cpp")
    -- includedirs { "%{target_deps}/doctest/include" }

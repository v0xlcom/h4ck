-- Shared build scripts from repo_build package.
repo_build = require("omni/repo/build")

-- Repo root
root = repo_build.get_abs_path(".")

-- CUDA 12.4 on this machine. The Kit helper otherwise defaults to a packman CUDA path this repo does not fetch.
nvccPath = "/usr/bin/nvcc"

-- Kit uploads crash dumps to NVIDIA by default. The app turns that off in h4ck.app.kit, which the test
-- launchers do not load. The first argument is for the launcher, the second for the Kit it starts.
-- This has to come before setup_all, which writes the launchers of the extensions.
EXT_TEST_GLOBAL_EXTRA_ARGS = {
    "--/crashreporter/url=''",
    "--/exts/omni.kit.test/testExtArgs/0='--/crashreporter/url='",
}

-- Run repo_kit_tools premake5-kit that includes a bunch of Kit-friendly tooling configuration.
kit = require("_repo/deps/repo_kit_tools/kit-template/premake5-kit")
kit.setup_all({ cppdialect = "C++17" })


-- Registries config for testing
repo_build.prebuild_copy {
    { "%{root}/tools/deps/user.toml", "%{root}/_build/deps/user.toml" },
}

-- h4ck shells have the release folder first in PATH, so this is the `sudo` their commands find.
repo_build.prebuild_copy {
    { "%{root}/tools/shell-bin/sudo", "%{root}/_build/linux-x86_64/release" },
}

-- Apps: for each app generate batch files and a project based on kit files (e.g. my_name.my_app.kit)
-- Kit registers the app as h4ck.app. The test launcher must use that id.
define_app("h4ck.app")
-- The second Kit process of h4ck.face. Listing it here fetches the RTX renderer.
define_app("h4ck.face.render")

project "h4ck_api"
    kind "ConsoleApp"
    language "C++"
    files { "api/main.cpp" }
    targetdir "%{root}/_build/linux-x86_64/release"
    targetname "h4ck"
    links { "png" }
    exceptionhandling "Off"
    rtti "Off"

project "h4ck_mcp"
    kind "ConsoleApp"
    language "C++"
    files { "mcp/main.cpp" }
    targetdir "%{root}/_build/linux-x86_64/release"
    targetname "h4ck-mcp"
    exceptionhandling "Off"
    rtti "Off"

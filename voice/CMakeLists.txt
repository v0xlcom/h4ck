# Voice engine of h4ck.voice: Kokoro on CUDA. Built by voice/build.sh, apart from Kit.
cmake_minimum_required(VERSION 3.18)
project(h4ck_voice LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(KOKORO_VULKAN OFF CACHE BOOL "" FORCE)
set(KOKORO_CUDA ON CACHE BOOL "" FORCE)
# espeak-ng/speak_lib.h is here. The pkg-config check would clear these two paths.
set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig TRUE)
set(ESPEAK_NG_INCLUDEDIR ${CMAKE_CURRENT_SOURCE_DIR} CACHE PATH "" FORCE)
set(ESPEAK_NG_LIB /usr/lib/x86_64-linux-gnu/libespeak-ng.so.1 CACHE FILEPATH "" FORCE)
add_subdirectory(kokoro.cpp EXCLUDE_FROM_ALL)

add_executable(kokoro-bench bench.cpp)
target_link_libraries(kokoro-bench PRIVATE kokoro)

add_executable(h4ck-voice main.cpp)
target_link_libraries(h4ck-voice PRIVATE kokoro pulse systemd)

add_executable(h4ck-voice-hook hook.cpp)

# "cmake --build voice/build --target language-test": which voice reads what.
add_executable(language-test EXCLUDE_FROM_ALL language_test.cpp)
target_link_libraries(language-test PRIVATE kokoro)

# "cmake --build voice/build --target chatonly-test": what the chat-only lock lets through.
add_executable(chatonly-test EXCLUDE_FROM_ALL chatonly_test.cpp)

# "cmake --build voice/build --target others-test && python3 voice/others_test.py": pausing and fading, without touching what the user plays.
add_executable(others-test EXCLUDE_FROM_ALL others_test.cpp)
target_link_libraries(others-test PRIVATE pulse systemd pthread)

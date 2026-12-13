cmake_minimum_required(VERSION 3.24)
project(OPPW3Fix VERSION 1.0.2 LANGUAGES C CXX)

# The game is a 32-bit executable: always build Win32.
#   cmake -B build -A Win32
#   cmake --build build --config Release
if(MSVC AND NOT CMAKE_GENERATOR_PLATFORM STREQUAL "Win32" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "OPPW3 is 32-bit. Configure with -A Win32.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>") # static CRT: no VC++ redist needed

include(FetchContent)

FetchContent_Declare(spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG v1.15.3
    GIT_SHALLOW TRUE)
set(SPDLOG_USE_STD_FORMAT OFF CACHE BOOL "" FORCE)

FetchContent_Declare(safetyhook
    GIT_REPOSITORY https://github.com/cursey/safetyhook.git
    GIT_TAG v0.7.0
    GIT_SHALLOW TRUE)
set(SAFETYHOOK_FETCH_ZYDIS ON CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(spdlog safetyhook)

# SMAA (MIT): shader source and lookup textures, compiled into the .asi.
FetchContent_Declare(smaa
    GIT_REPOSITORY https://github.com/iryoku/smaa.git
    GIT_TAG 71c806a838bdd7d517df19192a20f0c61b3ca29d)
FetchContent_MakeAvailable(smaa)

# Dear ImGui (MIT): the in-game settings overlay.
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.93.1
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(imgui)
set(IMGUI_SOURCES
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx9.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp)

# Shaders are compiled at build time with fxc from the Windows SDK.
file(GLOB FXC_CANDIDATES "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/10.*/x64/fxc.exe")
list(SORT FXC_CANDIDATES COMPARE NATURAL ORDER DESCENDING)
if(FXC_CANDIDATES)
    list(GET FXC_CANDIDATES 0 FXC_NEWEST)
endif()
set(FXC "${FXC_NEWEST}" CACHE FILEPATH "fxc.exe from the Windows SDK")
if(NOT EXISTS "${FXC}")
    message(FATAL_ERROR "fxc.exe not found: install the Windows 10/11 SDK or set -DFXC=<path>")
endif()
message(STATUS "Shader compiler: ${FXC}")
set(SHADER_OUT ${CMAKE_BINARY_DIR}/shaders)
set(SMAA_HLSL ${CMAKE_SOURCE_DIR}/src/shaders/smaa_d3d9.hlsl)
set(SHADER_HEADERS)
foreach(entry EdgeVS:vs_3_0 EdgePS:ps_3_0 EdgeAlphaPS:ps_3_0 WeightVS:vs_3_0 WeightPS:ps_3_0 BlendVS:vs_3_0 BlendPS:ps_3_0)
    string(REPLACE ":" ";" parts ${entry})
    list(GET parts 0 name)
    list(GET parts 1 profile)
    set(out ${SHADER_OUT}/smaa_${name}.h)
    add_custom_command(OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_OUT}
        COMMAND ${FXC} /nologo /O3 /T ${profile} /E ${name} /Vn kSmaa${name} /I ${smaa_SOURCE_DIR} /Fh ${out} ${SMAA_HLSL}
        DEPENDS ${SMAA_HLSL}
        COMMENT "fxc ${name} (${profile})"
        VERBATIM)
    list(APPEND SHADER_HEADERS ${out})
endforeach()
set(FXAA_HLSL ${CMAKE_SOURCE_DIR}/src/shaders/fxaa_d3d9.hlsl)
foreach(entry FxaaVS:vs_3_0 FxaaPS:ps_3_0 FxaaAlphaPS:ps_3_0)
    string(REPLACE ":" ";" parts ${entry})
    list(GET parts 0 name)
    list(GET parts 1 profile)
    set(out ${SHADER_OUT}/${name}.h)
    add_custom_command(OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_OUT}
        COMMAND ${FXC} /nologo /O3 /T ${profile} /E ${name} /Vn k${name} /Fh ${out} ${FXAA_HLSL}
        DEPENDS ${FXAA_HLSL}
        COMMENT "fxc ${name} (${profile})"
        VERBATIM)
    list(APPEND SHADER_HEADERS ${out})
endforeach()

# Version information (Properties > Details), from the project version.
configure_file(src/version.rc.in ${CMAKE_CURRENT_BINARY_DIR}/version.rc @ONLY)

add_library(OPPW3Fix SHARED
    ${CMAKE_CURRENT_BINARY_DIR}/version.rc
    src/dllmain.cpp
    src/config.cpp
    src/iat.cpp
    src/hooks_window.cpp
    src/hooks_d3d9.cpp
    src/hooks_movie.cpp
    src/patch_startup.cpp
    src/patch_resolution.cpp
    src/patch_shadows.cpp
    src/pattern.cpp
    src/smaa.cpp
    src/overlay.cpp
    src/display_live.cpp
    src/framerate.cpp
    src/frame_counted.cpp
    src/hooks_input.cpp
    src/smoke_test.cpp
    ${SHADER_HEADERS}
    ${IMGUI_SOURCES}
)
target_compile_definitions(OPPW3Fix PRIVATE
    WIN32_LEAN_AND_MEAN NOMINMAX
    OPPW3FIX_VERSION="${PROJECT_VERSION}")
target_include_directories(OPPW3Fix PRIVATE ${SHADER_OUT} ${smaa_SOURCE_DIR}/Textures ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(OPPW3Fix PRIVATE spdlog::spdlog safetyhook::safetyhook d3d9 user32 ole32 strmiids)
set_target_properties(OPPW3Fix PROPERTIES PREFIX "" SUFFIX ".asi" OUTPUT_NAME "OPPW3Fix")

if(MSVC)
    target_compile_options(OPPW3Fix PRIVATE /W4 /utf-8)
else()
    target_link_options(OPPW3Fix PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# ---- tests -------------------------------------------------------------------
#   ctest --test-dir build -C Release --output-on-failure
# unit_tests: ini, key names, pattern scanning (no game needed; runs in CI).
# Local-only extra tests, if present, come from local/tests.cmake.
option(OPPW3FIX_TESTS "Build the tests" ON)
if(OPPW3FIX_TESTS)
    enable_testing()
    add_executable(unit_tests tests/unit_tests.cpp src/config.cpp src/pattern.cpp)
    target_include_directories(unit_tests PRIVATE src)
    target_compile_definitions(unit_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
        OPPW3FIX_DIST_INI="${CMAKE_SOURCE_DIR}/dist/OPPW3Fix.ini")
    target_link_libraries(unit_tests PRIVATE spdlog::spdlog user32)
    if(MSVC)
        target_compile_options(unit_tests PRIVATE /W4 /utf-8)
    endif()
    add_test(NAME unit_tests COMMAND unit_tests)

    include(${CMAKE_SOURCE_DIR}/local/tests.cmake OPTIONAL)
endif()

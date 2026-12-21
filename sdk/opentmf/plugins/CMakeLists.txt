# Horizon Client's plugins built as OpenTMF plugins (opentmf_plugin.h ABI 1 through horizon_on_opentmf.h), and a test
# program per plugin: the plugin's sources linked with the fake OpenTMF host (../tests/fake_otmf_host.cpp), which loads
# it through otmf_plugin_info / otmf_plugin_init, feeds sample race data, draws frames and checks what it did.
#
#   Windows x64 (x64 Native Tools prompt or build_opentmf.cmd):
#     cmake -S sdk/opentmf/plugins -B build/otmf-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release
#     cmake --build build/otmf-x64 && ctest --test-dir build/otmf-x64
#   Android arm64 (NDK; compile and link only, nothing runs here):
#     cmake -S sdk/opentmf/plugins -B build/otmf-android -G Ninja -DCMAKE_BUILD_TYPE=Release ^
#           -DCMAKE_TOOLCHAIN_FILE=%ANDROID_NDK%/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a ^
#           -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static
#
# Output: <build>/out/<id>/ with the library (scripts.dll / libscripts.so ...), plugin.json (OpenTMF's form, from
# plugins/<id>/opentmf/) and icon.png.
cmake_minimum_required(VERSION 3.20)
project(horizon_plugins_on_opentmf LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# one static runtime per plugin on Windows (opentmf_imgui.h: ImGui memory goes through the host's allocator)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(REPO ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
set(OTMF_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/../tests/opentmf)
set(IMGUI ${REPO}/third_party/imgui)

add_library(imgui STATIC ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${IMGUI})

add_subdirectory(${REPO}/third_party/angelscript ${CMAKE_CURRENT_BINARY_DIR}/angelscript)

if(ANDROID OR NOT CMAKE_SYSTEM_NAME STREQUAL CMAKE_HOST_SYSTEM_NAME)
    set(OTMF_RUN_TESTS OFF)
else()
    set(OTMF_RUN_TESTS ON)
endif()
enable_testing()

# Flags for our code (not for vendored code: ImGui, AngelScript, stb).
function(otmf_flags target)
    target_include_directories(${target} PRIVATE ${OTMF_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/.. ${REPO}/include ${REPO}/src)
    target_compile_definitions(${target} PRIVATE HORIZON_EXPORT= OTMF_PLUGIN_BUILD HZ_OPENTMF)
    if(WIN32)
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /utf-8 /EHsc /external:W0)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers -Wno-invalid-offsetof)
    endif()
    target_link_libraries(${target} PRIVATE imgui)
endfunction()

# The library OpenTMF loads: only otmf_plugin_info and otmf_plugin_init exported; on ELF OpenTMF's rules
# (opentmf_imgui.h): hidden symbols, ImGui and libc++ kept inside, -Bsymbolic.
function(otmf_plugin id dir)
    cmake_parse_arguments(P "" "" "SOURCES;LIBS;INCLUDES" ${ARGN})
    set(lib otmf_${id})
    add_library(${lib} SHARED ${P_SOURCES})
    otmf_flags(${lib})
    target_include_directories(${lib} PRIVATE ${P_INCLUDES})
    target_link_libraries(${lib} PRIVATE ${P_LIBS})
    set_target_properties(${lib} PROPERTIES OUTPUT_NAME ${id}
                          LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/${id} RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/${id})
    if(NOT WIN32)
        set_target_properties(${lib} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
        # -s: no debug info or symbol table in the shipped .so (libscripts.so was 20 MB with it)
        target_link_options(${lib} PRIVATE -s -Wl,--exclude-libs,ALL -Wl,-Bsymbolic
            -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/otmf_exports.map)
    endif()
    add_custom_command(TARGET ${lib} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${REPO}/plugins/${dir}/opentmf/plugin.json ${REPO}/plugins/${dir}/icon.png ${CMAKE_BINARY_DIR}/out/${id}/)
    # the test: same sources + the fake host + a glue file with the plugin's test hook
    set(test otmf_${id}_test)
    add_executable(${test} ${P_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/../tests/fake_otmf_host.cpp ${CMAKE_CURRENT_SOURCE_DIR}/glue_${id}.cpp)
    otmf_flags(${test})
    target_include_directories(${test} PRIVATE ${P_INCLUDES})
    target_link_libraries(${test} PRIVATE ${P_LIBS})
    target_compile_definitions(${test} PRIVATE HZOT_FAKE_REPO="${REPO}" HZOT_FAKE_OUT="${CMAKE_BINARY_DIR}/fake/${id}")
    if(OTMF_RUN_TESTS)
        add_test(NAME ${test} COMMAND ${test})
    endif()
endfunction()

set(CK ${REPO}/plugins/client-common)

# ---------------------------------------------------------------- Horizon Scripts
set(SC ${REPO}/plugins/scripts)
otmf_plugin(scripts scripts
    SOURCES ${SC}/plugin_main.cpp ${SC}/src/api_core.cpp ${SC}/src/api_game.cpp ${SC}/src/api_io.cpp ${SC}/src/api_ui.cpp
            ${SC}/src/budget.cpp ${SC}/src/engine.cpp ${SC}/src/fsutil.cpp ${SC}/src/gate.cpp ${SC}/src/manifest.cpp
            ${SC}/src/settings_meta.cpp ${SC}/src/opentmf/api_reflection_none.cpp ${SC}/src/opentmf/race_opentmf.cpp
            ${SC}/src/opentmf/opentmf_main.cpp
    INCLUDES ${SC}/src
    LIBS angelscript)

# ---------------------------------------------------------------- Input Display
set(ID ${REPO}/plugins/input-display)
otmf_plugin(input-display input-display
    SOURCES ${ID}/input_display.cpp ${ID}/source_opentmf.cpp ${ID}/opentmf_main.cpp
    INCLUDES ${CK} ${REPO}/ui-core/include)

# ---------------------------------------------------------------- WR Hunter
set(WH ${REPO}/plugins/wr-hunter)
otmf_plugin(wr-hunter wr-hunter
    SOURCES ${WH}/wr_hunter.cpp ${WH}/src/splits.cpp ${WH}/src/game_opentmf.cpp ${WH}/src/tmx_direct.cpp ${WH}/src/opentmf_main.cpp
            ${CK}/replayfile.cpp ${REPO}/src/common/util.cpp
    INCLUDES ${WH} ${WH}/src ${CK} ${REPO}/ui-core/include)

# ---------------------------------------------------------------- TMX Browser
# stb_image (vendored, not ours) in its own library without our warning flags
set(TB ${REPO}/plugins/tmx-browser)
add_library(tmxb_thumbs STATIC ${TB}/src/thumb_decode.cpp)
target_include_directories(tmxb_thumbs PRIVATE ${TB}/src ${REPO}/third_party/stb)
otmf_plugin(tmx-browser tmx-browser
    SOURCES ${TB}/src/tmx_browser.cpp ${TB}/src/tmx_logic.cpp ${TB}/src/tmx_api.cpp ${TB}/src/tmx_net.cpp ${TB}/src/opentmf_main.cpp
    INCLUDES ${TB}/src ${CK} ${REPO}/ui-core/include
    LIBS tmxb_thumbs)
target_include_directories(otmf_tmx-browser_test PRIVATE ${TB}/tests)
target_compile_definitions(otmf_tmx-browser_test PRIVATE HZOT_FAKE_TMX)

# ---------------------------------------------------------------- TMX Upload
# Not shipped on OpenTMF at the start (no TMX upload there until TMX has said yes to OpenTMF replays), so it is not
# built by default; -DHZOT_TMX_UPLOAD=ON builds it and its test. No sockets on OpenTMF (HZ_OPENTMF in tmx_upload.cpp):
# queue, rules, page and the request handler only.
option(HZOT_TMX_UPLOAD "Build TMX Upload for OpenTMF (not shipped)" OFF)
if(HZOT_TMX_UPLOAD)
    set(TU ${REPO}/plugins/tmx-upload)
    otmf_plugin(tmx-upload tmx-upload
        SOURCES ${TU}/tmx_upload.cpp ${TU}/opentmf_main.cpp
        INCLUDES ${CK} ${REPO}/ui-core/include)
endif()

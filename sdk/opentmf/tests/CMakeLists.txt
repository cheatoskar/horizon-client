# Compile test of horizon_on_opentmf.h against OpenTMF's headers (copied in opentmf/, see opentmf/SOURCE.txt).
#   hzot_portable_test: a portable Horizon plugin + the adapter + a fake OpenTMF host (every platform)
#   hzot_sample_test:   plugins/sample/sample.cpp unchanged + the adapter + the fake host (MSVC only: the sample uses
#                       localtime_s and getenv_s)
cmake_minimum_required(VERSION 3.20)
project(horizon_on_opentmf_tests LANGUAGES CXX)

set(REPO ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
set(IMGUI ${REPO}/third_party/imgui)
add_library(imgui STATIC ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp)
target_include_directories(imgui PUBLIC ${IMGUI})
target_compile_features(imgui PUBLIC cxx_std_17)
set_target_properties(imgui PROPERTIES POSITION_INDEPENDENT_CODE ON)

function(hzot_test name)
    add_executable(${name} fake_otmf_host.cpp ${ARGN})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/opentmf ${CMAKE_CURRENT_SOURCE_DIR}/.. ${REPO}/include)
    # HORIZON_EXPORT empty: the HorizonPlugin_* functions stay internal, only otmf_* are exported
    target_compile_definitions(${name} PRIVATE HORIZON_EXPORT= OTMF_PLUGIN_BUILD)
    target_link_libraries(${name} PRIVATE imgui)
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
    endif()
    if(NOT CMAKE_CROSSCOMPILING)
        add_test(NAME ${name} COMMAND ${name})
    endif()
endfunction()

enable_testing()
hzot_test(hzot_portable_test portable_plugin.cpp)
if(MSVC)
    hzot_test(hzot_sample_test sample_adapter.cpp ${REPO}/plugins/sample/sample.cpp)
endif()

# The portable plugin as the shared library OpenTMF would load: only otmf_plugin_info and otmf_plugin_init exported,
# with OpenTMF's ELF rules (opentmf_imgui.h): hidden symbols, ImGui and libc++ kept inside, -Bsymbolic.
add_library(hzot_portable_plugin SHARED portable_plugin.cpp)
target_include_directories(hzot_portable_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/opentmf ${CMAKE_CURRENT_SOURCE_DIR}/.. ${REPO}/include)
target_compile_definitions(hzot_portable_plugin PRIVATE HORIZON_EXPORT= OTMF_PLUGIN_BUILD)
target_link_libraries(hzot_portable_plugin PRIVATE imgui)
if(NOT WIN32)
    set_target_properties(hzot_portable_plugin PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    target_link_options(hzot_portable_plugin PRIVATE -Wl,--exclude-libs,ALL -Wl,-Bsymbolic)
endif()

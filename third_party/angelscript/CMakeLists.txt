# AngelScript 2.38.0 (zlib, not ours) as a static library, for the targets the cmd build does not cover:
#   Windows x64  MSVC  native calls through as_callfunc_x64_msvc_asm.asm (MASM)
#   Linux x86_64 gcc/clang  as_callfunc_x64_gcc.cpp (inline asm, no extra file)
#   Android arm64 NDK clang  as_callfunc_arm64.cpp + as_callfunc_arm64_gcc.S
# Windows x86 (Horizon Client itself) is still built by plugins\scripts\build_plugin.cmd.
# The two asm files are copied unchanged from the official SDK zip (third_party/README.md).
cmake_minimum_required(VERSION 3.20)
project(angelscript_horizon LANGUAGES CXX)

file(GLOB AS_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/source/*.cpp)
set(AS_ADDONS
    add_on/scriptarray/scriptarray.cpp
    add_on/scriptbuilder/scriptbuilder.cpp
    add_on/scriptstdstring/scriptstdstring.cpp
    add_on/scriptstdstring/scriptstdstring_utils.cpp
    add_on/scriptmath/scriptmath.cpp)

add_library(angelscript STATIC ${AS_SOURCES} ${AS_ADDONS})
target_include_directories(angelscript SYSTEM PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/add_on)
target_compile_features(angelscript PUBLIC cxx_std_17)
set_target_properties(angelscript PROPERTIES POSITION_INDEPENDENT_CODE ON)

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" AS_CPU)
if(MSVC)
    target_compile_definitions(angelscript PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(angelscript PRIVATE /W3)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND AS_CPU MATCHES "amd64|x86_64|x64")
        enable_language(ASM_MASM)
        target_sources(angelscript PRIVATE source/as_callfunc_x64_msvc_asm.asm)
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "AngelScript: MSVC on ${CMAKE_SYSTEM_PROCESSOR} needs as_callfunc_arm64_msvc.asm, not vendored")
    endif()
else()
    target_compile_options(angelscript PRIVATE -w)
    if(AS_CPU MATCHES "aarch64|arm64")
        if(APPLE)
            message(FATAL_ERROR "AngelScript: Apple arm64 needs as_callfunc_arm64_xcode.S, not vendored")
        endif()
        enable_language(ASM)
        target_sources(angelscript PRIVATE source/as_callfunc_arm64_gcc.S)
    elseif(NOT AS_CPU MATCHES "x86_64|amd64")
        message(FATAL_ERROR "AngelScript: no native calling convention vendored for ${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    if(ANDROID)
        # 2.38.0 bug (scriptstdstring.cpp, parseFloat): with ANDROID defined the second "#if !defined(ANDROID)" ends
        # before uselocale(orig_locale), which then names an undeclared variable. Bionic has newlocale/uselocale
        # (API 21+), so this one file is compiled as on Linux instead of editing the vendored source.
        set_source_files_properties(add_on/scriptstdstring/scriptstdstring.cpp PROPERTIES COMPILE_OPTIONS "-UANDROID")
    else()
        find_package(Threads REQUIRED)
        target_link_libraries(angelscript PUBLIC Threads::Threads)
    endif()
endif()

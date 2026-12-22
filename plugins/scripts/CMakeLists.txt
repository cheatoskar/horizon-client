# Horizon Scripts for the 64-bit targets (OpenTMF): Windows x64, Linux x86_64, Android arm64.
# Today this builds AngelScript with its native calling conventions and a test that calls C++ from a script
# (tests/as_native_calls.cpp). The plugin itself still builds only for Horizon Client (build_plugin.cmd, Windows x86);
# what it needs before it builds here is listed in sdk/opentmf/README.md ("Horizon Scripts on 64-bit").
#
#   cmake -S plugins/scripts -B build/scripts-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release          (x64 Native Tools prompt)
#   cmake -S plugins/scripts -B build/scripts-android -G Ninja -DCMAKE_BUILD_TYPE=Release ^
#         -DCMAKE_TOOLCHAIN_FILE=%ANDROID_NDK%/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a ^
#         -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static
cmake_minimum_required(VERSION 3.20)
project(horizon_scripts LANGUAGES CXX)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/angelscript ${CMAKE_CURRENT_BINARY_DIR}/angelscript)

add_executable(as_native_calls tests/as_native_calls.cpp)
target_link_libraries(as_native_calls PRIVATE angelscript)
if(NOT ANDROID)
    enable_testing()
    add_test(NAME as_native_calls COMMAND as_native_calls)
endif()

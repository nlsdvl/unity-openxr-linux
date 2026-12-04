cmake_minimum_required(VERSION 3.22)
project(OpenXRLinux LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# The OpenXR loader is linked statically: Unity players have no OpenXR loader, and Unity only copies *.so plugins (not
# libopenxr_loader.so.1) into the player. Build it with:
#   cmake -S OpenXR-SDK-Source -B OpenXR-SDK-Source/build/linux_static -DCMAKE_BUILD_TYPE=Release -DDYNAMIC_LOADER=OFF \
#         -DBUILD_TESTS=OFF -DBUILD_API_LAYERS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON
#   cmake --build OpenXR-SDK-Source/build/linux_static --target openxr_loader
set(OPENXR_SDK_BUILD "${CMAKE_CURRENT_SOURCE_DIR}/../../OpenXR-SDK-Source/build/linux_static" CACHE PATH "OpenXR-SDK-Source static build directory")
find_library(OPENXR_LOADER NAMES libopenxr_loader.a PATHS "${OPENXR_SDK_BUILD}/src/loader" NO_DEFAULT_PATH REQUIRED)
find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)

# libOpenXRLinux.so: the name must not contain "UnityOpenXR" (see LibraryName in Runtime/OpenXRLinuxLoader.cs)
add_library(OpenXRLinux SHARED
    src/plugin.cpp
    src/log.cpp
    src/xr.cpp
    src/vulkan_hook.cpp
    src/display_provider.cpp
    src/input_provider.cpp
    src/actions.cpp
)
target_include_directories(OpenXRLinux PRIVATE
    src
    third_party/unity/PluginAPI
    third_party/unity/ProviderInterface
    third_party/openxr
)
target_compile_definitions(OpenXRLinux PRIVATE XR_USE_GRAPHICS_API_VULKAN)
target_compile_options(OpenXRLinux PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_link_libraries(OpenXRLinux PRIVATE "${OPENXR_LOADER}" Vulkan::Headers Threads::Threads ${CMAKE_DL_LIBS})
set_target_properties(OpenXRLinux PROPERTIES SKIP_BUILD_RPATH ON)
# no undefined symbols; and keep the loader's (and libstdc++'s) symbols out of the dynamic symbol table
target_link_options(OpenXRLinux PRIVATE -Wl,-z,defs -Wl,--exclude-libs,ALL -static-libstdc++ -static-libgcc)

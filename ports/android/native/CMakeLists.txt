cmake_minimum_required(VERSION 3.30)
project(TriAevumAndroidNative LANGUAGES C CXX)
if(NOT ANDROID OR NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "Configure with the Android NDK toolchain and arm64-v8a")
endif()
if(ANDROID_NATIVE_API_LEVEL LESS 29)
    message(FATAL_ERROR "The initial Android host targets API 29 or newer")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
include(FetchContent)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(nlohmann_json)

add_subdirectory("${root}/runtime/triaevum_module" module)
add_subdirectory("${root}/tools/triaevum_release/native_probe" abi)
add_executable(native_presentation_policy_tests
    "${root}/runtime/three_ds_recomp/tests/native_presentation_policy_tests.cpp")
target_include_directories(native_presentation_policy_tests PRIVATE "${root}/runtime/three_ds_recomp/include")
add_executable(triaevum_android_abi_probe "${root}/tools/triaevum_release/whole_aot_abi_probe.cpp")
target_link_libraries(triaevum_android_abi_probe PRIVATE triaevum_title_whole_aot_support dl)

option(TRIAEVUM_ANDROID_BUILD_NRI "Cross-build the same pinned Vulkan/NRI core" ON)
if(TRIAEVUM_ANDROID_BUILD_NRI)
    set(NRI_STATIC_LIBRARY ON CACHE BOOL "" FORCE)
    set(NRI_ENABLE_VK_SUPPORT ON CACHE BOOL "" FORCE)
    set(NRI_ENABLE_NONE_SUPPORT OFF CACHE BOOL "" FORCE)
    set(NRI_ENABLE_NVTX_SUPPORT OFF CACHE BOOL "" FORCE)
    set(NRI_ENABLE_VALIDATION_SUPPORT ON CACHE BOOL "" FORCE)
    set(NRI_ENABLE_NIS_SDK OFF CACHE BOOL "" FORCE)
    set(NRI_ENABLE_NGX_SDK OFF CACHE BOOL "" FORCE)
    set(NRI_ENABLE_FFX_SDK OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(nri
        URL https://github.com/NVIDIA-RTX/NRI/archive/4b485316463969f182db15e67aad2aec2f40a3d7.tar.gz
        PATCH_COMMAND "${CMAKE_COMMAND}" -DNRI_SOURCE_DIR=<SOURCE_DIR>
            -P "${root}/runtime/three_ds_recomp/cmake/patches/nri_android_platform.cmake")
    FetchContent_MakeAvailable(nri)
    add_executable(triaevum_android_nri_probe nri_probe.cpp)
    target_link_libraries(triaevum_android_nri_probe PRIVATE NRI ${CMAKE_DL_LIBS} log)
endif()

set(TRIAEVUM_TRANSLATED_TITLE_DIR "" CACHE PATH "Verified translated title sources (publisher only)")
set(TRIAEVUM_ANDROID_TITLE "oot3d" CACHE STRING "Title of the publisher ARM64 module (oot3d, mm3d)")
include("${CMAKE_CURRENT_LIST_DIR}/AndroidTitle.cmake")
triaevum_android_title_plugin("${TRIAEVUM_ANDROID_TITLE}" "${root}" title_plugin_source title_plugin_definition)
if(TRIAEVUM_TRANSLATED_TITLE_DIR)
    set(TRIAEVUM_ANDROID_TITLE_OPTIMIZATION "2" CACHE STRING "Publisher ARM64 optimization level (0, 1, 2)")
    if(NOT TRIAEVUM_ANDROID_TITLE_OPTIMIZATION MATCHES "^[012]$")
        message(FATAL_ERROR "TRIAEVUM_ANDROID_TITLE_OPTIMIZATION must be 0, 1 or 2")
    endif()
    include("${root}/tools/triaevum_release/cmake/TranslatedTitleSources.cmake")
    triaevum_android_require_source_title("${TRIAEVUM_ANDROID_TITLE}" "${TRIAEVUM_TRANSLATED_TITLE_DIR}")
    triaevum_translated_title_sources("${TRIAEVUM_TRANSLATED_TITLE_DIR}" title_sources)
    add_library(triaevum_android_title SHARED EXCLUDE_FROM_ALL ${title_sources} "${title_plugin_source}")
    target_compile_definitions(triaevum_android_title PRIVATE ${title_plugin_definition})
    target_include_directories(triaevum_android_title PRIVATE "${TRIAEVUM_TRANSLATED_TITLE_DIR}")
    option(TRIAEVUM_ANDROID_TITLE_DEBUG_INFO "Emit large translated-title debug information" OFF)
    target_compile_options(triaevum_android_title PRIVATE -O${TRIAEVUM_ANDROID_TITLE_OPTIMIZATION} -ffp-model=strict
        $<$<NOT:$<BOOL:${TRIAEVUM_ANDROID_TITLE_DEBUG_INFO}>>:-g0>)
    target_compile_options(triaevum_title_whole_aot_support PRIVATE -O2 -ffp-model=strict)
    # The headset's cores (the Quest 3: Cortex-A78C): scheduling and the ARMv8.2 instructions they have.
    # Empty, the default: the NDK's generic arm64 target.
    set(TRIAEVUM_ANDROID_TITLE_CPU "" CACHE STRING "Publisher ARM64 -mcpu (e.g. cortex-a78c); empty: generic")
    if(TRIAEVUM_ANDROID_TITLE_CPU)
        target_compile_options(triaevum_android_title PRIVATE -mcpu=${TRIAEVUM_ANDROID_TITLE_CPU})
        target_compile_options(triaevum_title_whole_aot_support PRIVATE -mcpu=${TRIAEVUM_ANDROID_TITLE_CPU})
    endif()
    # Profile-guided optimisation of the title: "generate" counts every branch (the
    # runtime writes the counts while it plays - TRIAEVUM_TITLE_PROFILE=<file>, the app is never let
    # exit on a headset); "use" builds with the merged profile TRIAEVUM_ANDROID_TITLE_PGO_PROFILE, code no
    # training run reached optimised for speed as without one (-mllvm -pgso=false). Empty: no PGO.
    set(TRIAEVUM_ANDROID_TITLE_PGO "" CACHE STRING "Publisher ARM64 PGO: empty, generate or use")
    set(TRIAEVUM_ANDROID_TITLE_PGO_PROFILE "" CACHE FILEPATH "Merged .profdata for TRIAEVUM_ANDROID_TITLE_PGO=use")
    if(TRIAEVUM_ANDROID_TITLE_PGO STREQUAL "generate")
        foreach(target triaevum_android_title triaevum_title_whole_aot_support)
            target_compile_options(${target} PRIVATE -fprofile-generate)
        endforeach()
        target_compile_definitions(triaevum_android_title PRIVATE TRIAEVUM_TITLE_PGO_GENERATE=1)
        target_link_options(triaevum_android_title PRIVATE -fprofile-generate)
    elseif(TRIAEVUM_ANDROID_TITLE_PGO STREQUAL "use")
        if(NOT EXISTS "${TRIAEVUM_ANDROID_TITLE_PGO_PROFILE}")
            message(FATAL_ERROR "TRIAEVUM_ANDROID_TITLE_PGO=use needs TRIAEVUM_ANDROID_TITLE_PGO_PROFILE")
        endif()
        foreach(target triaevum_android_title triaevum_title_whole_aot_support)
            # -mllvm -pgso=false: clang's partial training - no size optimisation of code the runs
            # never reached, so places they did not visit keep their speed
            target_compile_options(${target} PRIVATE -fprofile-use=${TRIAEVUM_ANDROID_TITLE_PGO_PROFILE}
                "SHELL:-mllvm -pgso=false" -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date
                -Wno-profile-instr-missing)
        endforeach()
    elseif(TRIAEVUM_ANDROID_TITLE_PGO)
        message(FATAL_ERROR "TRIAEVUM_ANDROID_TITLE_PGO must be empty, generate or use")
    endif()
    target_link_libraries(triaevum_android_title PRIVATE triaevum_title_whole_aot_support)
    target_link_options(triaevum_android_title PRIVATE -Wl,--no-undefined -Wl,-z,max-page-size=16384)
    set_target_properties(triaevum_android_title PROPERTIES OUTPUT_NAME triaevum_title_aot
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endif()

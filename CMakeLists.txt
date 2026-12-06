cmake_minimum_required(VERSION 3.22)

# TickCommand - LeviLauncher Android native mod (preload-native, arm64-v8a).
#
# This project is modelled on the official LeviLauncher Android mod template
# (https://github.com/QYCottage/levilauncher-android-mod-template) and on the
# reference implementation in LiteLDev/LeviLaunchroid (examples/full-cpp-mod).
#
# The mod itself talks to the Preloader runtime through dynamically resolved
# symbols (dlopen("libpreloader.so") + dlsym), exactly like the original source
# did, so the produced library has no hard DT_NEEDED dependency on the loader.
# When the public Preloader SDK headers are available they are used at compile
# time to assert that the hand-written ABI matches the SDK (see
# src/runtime/SdkCompat.cpp).

project(TickCommand LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# Package metadata (also drives manifest.json validation at package time)
# ---------------------------------------------------------------------------
set(MOD_ID "TickCommand" CACHE STRING "LeviLauncher mod package directory name (runtime mod id)")
set(MOD_NAME "Tick Command" CACHE STRING "LeviLauncher mod display name")
set(MOD_AUTHOR "MrPokeG, Lavish Thakur" CACHE STRING "LeviLauncher mod author")
set(MOD_VERSION "1.0.4" CACHE STRING "LeviLauncher mod version")
set(MOD_LIBRARY_NAME "TickCommand" CACHE STRING "Native library name; produces lib<name>.so")
set(MOD_ICON "icon.png" CACHE STRING "Package-relative icon path, empty to omit")
set(MOD_ICON_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/resources/pack_icon.png" CACHE FILEPATH
    "Icon file copied into the package for MOD_ICON")
set(MOD_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json" CACHE FILEPATH
    "Project metadata manifest used as the package manifest template")
set(MOD_EXPORTS_MAP "${CMAKE_CURRENT_SOURCE_DIR}/exports.map" CACHE FILEPATH
    "Linker version script restricting exported symbols")

# ---------------------------------------------------------------------------
# Android-only project
# ---------------------------------------------------------------------------
if(NOT ANDROID)
    message(FATAL_ERROR
        "TickCommand is an Android native mod and can only be built with the "
        "Android NDK toolchain.\n"
        "Example:\n"
        "  cmake -S . -B build-arm64-v8a -G Ninja \\\n"
        "    -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \\\n"
        "    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_shared\n"
        "  cmake --build build-arm64-v8a --target levi_package\n"
        "or simply run scripts/build_android.sh")
endif()

if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR
        "Unsupported Android ABI '${CMAKE_ANDROID_ARCH_ABI}'. "
        "TickCommand targets arm64-v8a only (the mod reads 64-bit Minecraft "
        "structures and statically asserts sizeof(void*) == 8).")
endif()

if(CMAKE_ANDROID_API)
    set(TICKCOMMAND_ANDROID_API "${CMAKE_ANDROID_API}")
elseif(ANDROID_PLATFORM_LEVEL)
    set(TICKCOMMAND_ANDROID_API "${ANDROID_PLATFORM_LEVEL}")
elseif(ANDROID_PLATFORM MATCHES "android-([0-9]+)")
    set(TICKCOMMAND_ANDROID_API "${CMAKE_MATCH_1}")
else()
    set(TICKCOMMAND_ANDROID_API "0")
endif()

if(TICKCOMMAND_ANDROID_API LESS 28)
    message(FATAL_ERROR "ANDROID_PLATFORM must be android-28 or newer (got android-${TICKCOMMAND_ANDROID_API}).")
endif()

# ---------------------------------------------------------------------------
# Preloader SDK headers (compile-time ABI verification only)
# ---------------------------------------------------------------------------
set(TICKCOMMAND_PRELOADER_TAG "0.2.2" CACHE STRING "preloader-android release tag to use for ABI checks")
set(TICKCOMMAND_FMT_TAG "11.2.0" CACHE STRING "fmt release matching the version the Preloader SDK builds against")
set(TICKCOMMAND_PRELOADER_SDK_DIR "" CACHE PATH
    "Existing preloader-android checkout; empty means download the pinned tag")
set(TICKCOMMAND_PRELOADER_FMT_INCLUDE "" CACHE PATH
    "Existing fmt include directory; empty means download the pinned release")
option(TICKCOMMAND_REQUIRE_PRELOADER_SDK
    "Fail the build when the Preloader SDK headers cannot be obtained" ON)

function(tickcommand_fetch_tarball url destination)
    file(MAKE_DIRECTORY "${destination}")
    get_filename_component(_archive "${url}" NAME)
    set(_tarball "${destination}/${_archive}")
    message(STATUS "Downloading ${url}")
    file(DOWNLOAD "${url}" "${_tarball}" STATUS _status TLS_VERIFY ON)
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
        list(GET _status 1 _message)
        message(WARNING "Download failed (${url}): ${_message}")
        return()
    endif()
    file(ARCHIVE_EXTRACT INPUT "${_tarball}" DESTINATION "${destination}")
endfunction()

set(TICKCOMMAND_SDK_DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/_preloader_sdk")

if(TICKCOMMAND_PRELOADER_SDK_DIR)
    set(TICKCOMMAND_SDK_INCLUDE_DIR "${TICKCOMMAND_PRELOADER_SDK_DIR}/include")
else()
    set(TICKCOMMAND_SDK_INCLUDE_DIR
        "${TICKCOMMAND_SDK_DOWNLOAD_DIR}/preloader-android-${TICKCOMMAND_PRELOADER_TAG}/include")
    if(NOT EXISTS "${TICKCOMMAND_SDK_INCLUDE_DIR}/pl/memory/Hook.hpp")
        tickcommand_fetch_tarball(
            "https://github.com/LiteLDev/preloader-android/archive/refs/tags/${TICKCOMMAND_PRELOADER_TAG}.tar.gz"
            "${TICKCOMMAND_SDK_DOWNLOAD_DIR}")
    endif()
endif()

# pl/Logger.hpp (pulled in by pl/Mod.hpp) includes <fmt/format.h>; the SDK does
# not vendor fmt, so the ABI check needs the matching fmt headers.
if(TICKCOMMAND_PRELOADER_FMT_INCLUDE)
    set(TICKCOMMAND_FMT_INCLUDE_DIR "${TICKCOMMAND_PRELOADER_FMT_INCLUDE}")
else()
    set(TICKCOMMAND_FMT_INCLUDE_DIR "${TICKCOMMAND_SDK_DOWNLOAD_DIR}/fmt-${TICKCOMMAND_FMT_TAG}/include")
    if(NOT EXISTS "${TICKCOMMAND_FMT_INCLUDE_DIR}/fmt/format.h")
        tickcommand_fetch_tarball(
            "https://github.com/fmtlib/fmt/archive/refs/tags/${TICKCOMMAND_FMT_TAG}.tar.gz"
            "${TICKCOMMAND_SDK_DOWNLOAD_DIR}")
    endif()
endif()

set(TICKCOMMAND_HAVE_PRELOADER_SDK OFF)
if(EXISTS "${TICKCOMMAND_SDK_INCLUDE_DIR}/pl/memory/Hook.hpp")
    if(EXISTS "${TICKCOMMAND_FMT_INCLUDE_DIR}/fmt/format.h")
        message(STATUS "Preloader SDK headers: ${TICKCOMMAND_SDK_INCLUDE_DIR}")
        set(TICKCOMMAND_HAVE_PRELOADER_SDK ON)
    else()
        message(WARNING
            "Preloader SDK headers were found but fmt is missing at "
            "${TICKCOMMAND_FMT_INCLUDE_DIR}; skipping the compile-time ABI checks. "
            "Pass -DTICKCOMMAND_PRELOADER_FMT_INCLUDE=<fmt include dir>.")
    endif()
endif()

if(NOT TICKCOMMAND_HAVE_PRELOADER_SDK)
    if(TICKCOMMAND_REQUIRE_PRELOADER_SDK)
        message(FATAL_ERROR
            "Preloader SDK headers not usable (looked in ${TICKCOMMAND_SDK_INCLUDE_DIR}). "
            "Pass -DTICKCOMMAND_PRELOADER_SDK_DIR=<checkout> and "
            "-DTICKCOMMAND_PRELOADER_FMT_INCLUDE=<fmt include>, or build with "
            "-DTICKCOMMAND_REQUIRE_PRELOADER_SDK=OFF.")
    endif()
    message(WARNING
        "Building without the Preloader SDK ABI static checks. The runtime dlsym "
        "resolution in src/runtime/Host.cpp is unchanged.")
endif()

# ---------------------------------------------------------------------------
# Mod library
# ---------------------------------------------------------------------------
set(TICKCOMMAND_SOURCES
    src/main.cpp
    src/native/Commands.cpp
    src/native/Entity.cpp
    src/native/Image.cpp
    src/native/Sound.cpp
    src/runtime/Host.cpp
    src/runtime/Log.cpp
    src/runtime/Runtime.cpp
    src/tick/Command.cpp
    src/tick/Controller.cpp
)

add_library(${MOD_LIBRARY_NAME} SHARED ${TICKCOMMAND_SOURCES})

if(TICKCOMMAND_HAVE_PRELOADER_SDK)
    # Compile-time ABI assertions against the public SDK. Never linked.
    target_sources(${MOD_LIBRARY_NAME} PRIVATE src/runtime/SdkCompat.cpp)
    # fmt is header-only for the ABI check: nothing from it is emitted, because
    # SdkCompat.cpp only uses decltype/static_assert.
    target_include_directories(${MOD_LIBRARY_NAME} PRIVATE
        "${TICKCOMMAND_SDK_INCLUDE_DIR}"
        "${TICKCOMMAND_FMT_INCLUDE_DIR}")
    target_compile_definitions(${MOD_LIBRARY_NAME} PRIVATE TICKCOMMAND_HAVE_PRELOADER_SDK=1)
endif()

set_target_properties(${MOD_LIBRARY_NAME} PROPERTIES
    OUTPUT_NAME "${MOD_LIBRARY_NAME}"
    PREFIX "lib"
    SUFFIX ".so"
)

target_include_directories(${MOD_LIBRARY_NAME} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_options(${MOD_LIBRARY_NAME} PRIVATE
    $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:
        -fPIC
        -g0
        -fvisibility=hidden
        -fvisibility-inlines-hidden
        -Wno-invalid-offsetof>
    # the original xmake build used -fno-rtti and full optimisation in release
    -fno-rtti
    $<$<CONFIG:Release>:-O2>
)

find_library(TICKCOMMAND_LOG_LIB log REQUIRED)
find_library(TICKCOMMAND_DL_LIB dl REQUIRED)
find_library(TICKCOMMAND_M_LIB m REQUIRED)

target_link_libraries(${MOD_LIBRARY_NAME} PRIVATE
    ${TICKCOMMAND_LOG_LIB}
    ${TICKCOMMAND_DL_LIB}
    ${TICKCOMMAND_M_LIB}
)

# Only the documented lifecycle entry points may be exported.
target_link_options(${MOD_LIBRARY_NAME} PRIVATE
    "-Wl,--version-script=${MOD_EXPORTS_MAP}"
    "-Wl,-z,max-page-size=16384"
    "-Wl,--build-id=none"
    "-Wl,-soname,lib${MOD_LIBRARY_NAME}.so"
)

if(NOT CMAKE_STRIP)
    message(FATAL_ERROR "CMAKE_STRIP is required to strip the generated library.")
endif()

add_custom_command(TARGET ${MOD_LIBRARY_NAME} POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:${MOD_LIBRARY_NAME}>"
    COMMENT "Stripping symbols from $<TARGET_FILE_NAME:${MOD_LIBRARY_NAME}>"
    VERBATIM
)

# ---------------------------------------------------------------------------
# Packaging (.levipack)
# ---------------------------------------------------------------------------
find_package(Python3 3.8 COMPONENTS Interpreter REQUIRED)

set(LEVI_PACKAGE_FILE
    "${CMAKE_BINARY_DIR}/${MOD_ID}-${MOD_VERSION}-${CMAKE_ANDROID_ARCH_ABI}.levipack")

set(_icon_args)
if(NOT MOD_ICON STREQUAL "")
    set(_icon_args --icon "${MOD_ICON_SOURCE}" --icon-entry "${MOD_ICON}")
endif()

add_custom_target(levi_package
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/package_levipack.py"
        package
        --library "$<TARGET_FILE:${MOD_LIBRARY_NAME}>"
        --manifest "${MOD_MANIFEST}"
        --exports-map "${MOD_EXPORTS_MAP}"
        --mod-id "${MOD_ID}"
        --output "${LEVI_PACKAGE_FILE}"
        ${_icon_args}
    DEPENDS ${MOD_LIBRARY_NAME}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Packaging ${MOD_ID} as ${LEVI_PACKAGE_FILE}"
    VERBATIM)

add_custom_target(levi_verify
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/package_levipack.py"
        verify "${LEVI_PACKAGE_FILE}"
    DEPENDS levi_package
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Verifying ${LEVI_PACKAGE_FILE}"
    VERBATIM)

message(STATUS "TickCommand: ABI=${CMAKE_ANDROID_ARCH_ABI} platform=android-${TICKCOMMAND_ANDROID_API} "
               "library=lib${MOD_LIBRARY_NAME}.so package=${LEVI_PACKAGE_FILE}")

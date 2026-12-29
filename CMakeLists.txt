cmake_minimum_required(VERSION 3.25)

project(mote VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(UNIX)
    file(REMOVE "${CMAKE_SOURCE_DIR}/compile_commands.json")
    file(CREATE_LINK
        "${CMAKE_BINARY_DIR}/compile_commands.json"
        "${CMAKE_SOURCE_DIR}/compile_commands.json"
        SYMBOLIC
    )
else()
    add_custom_target(mote_compile_commands ALL
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_BINARY_DIR}/compile_commands.json"
            "${CMAKE_SOURCE_DIR}/compile_commands.json"
        VERBATIM
    )
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(MOTE_BUILD_TESTS "Build Mote tests" ON)
option(MOTE_ENABLE_REMOTE "Enable remote source and account support" ON)
option(MOTE_ENABLE_LTO "Enable link-time optimization" OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

include(FetchContent)
find_package(Threads REQUIRED)

if(MOTE_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT MOTE_IPO_SUPPORTED OUTPUT MOTE_IPO_ERROR)
    if(NOT MOTE_IPO_SUPPORTED)
        message(FATAL_ERROR "LTO requested but not supported: ${MOTE_IPO_ERROR}")
    endif()
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(MOTE_HARDENING_FLAGS
        -fstack-protector-strong
        -fcf-protection=full
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wshadow
        -Wnon-virtual-dtor
    )
    add_link_options(-Wl,-z,relro,-z,now,-z,noexecstack)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(MOTE_HARDENING_FLAGS
        -fstack-protector-strong
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wshadow
    )
endif()

add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:${MOTE_HARDENING_FLAGS}>")
add_compile_definitions(
    MOTE_VERSION="${PROJECT_VERSION}"
)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -include ${CMAKE_SOURCE_DIR}/src/core/safe.hpp")

if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    add_compile_definitions(_FORTIFY_SOURCE=3)
    add_compile_options(-ffunction-sections -fdata-sections)
    if(UNIX)
        add_link_options(-Wl,--gc-sections)
    endif()
endif()

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_JOYSTICK OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
set(SDL_POWER OFF CACHE BOOL "" FORCE)
set(SDL_LIBUDEV OFF CACHE BOOL "" FORCE)
set(SDL_DBUS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz
    URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM
)
FetchContent_MakeAvailable(SDL3)

if(UNIX AND NOT APPLE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(DBUS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(DBUS_ENABLE_MODULAR_TESTS OFF CACHE BOOL "" FORCE)
    set(DBUS_WITH_GLIB OFF CACHE BOOL "" FORCE)
    set(DBUS_BUILD_X11 OFF CACHE BOOL "" FORCE)
    set(DBUS_ENABLE_PKGCONFIG OFF CACHE BOOL "" FORCE)
    set(ENABLE_SYSTEMD OFF CACHE BOOL "" FORCE)
    set(ENABLE_USER_SESSION OFF CACHE BOOL "" FORCE)
    set(DBUS_ENABLE_ANSI OFF CACHE BOOL "" FORCE)
    set(DBUS_ENABLE_VERBOSE_MODE OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        dbus
        URL https://dbus.freedesktop.org/releases/dbus/dbus-1.16.6.tar.xz
        URL_HASH SHA256=b22886548ec21a2a8347b47f32f0b97ec911c4cac86c421dc1e9ac52ed4d354a
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SYSTEM
        SOURCE_DIR "${CMAKE_BINARY_DIR}/_deps/dbus-src"
        PATCH_COMMAND ${CMAKE_COMMAND}
            -DSOURCE_DIR=${CMAKE_BINARY_DIR}/_deps/dbus-src
            -P ${CMAKE_SOURCE_DIR}/cmake/prepare_dbus.cmake
    )
    FetchContent_MakeAvailable(dbus)
    target_include_directories(dbus-1 PUBLIC ${dbus_SOURCE_DIR} ${dbus_BINARY_DIR})
endif()

set(MOTE_MBEDTLS_BINARY_DIR "${CMAKE_BINARY_DIR}/third_party/mbedtls")
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
set(MBEDTLS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(MBEDTLS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(MBEDTLS_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/third_party/mbedtls/include" CACHE PATH "" FORCE)
set(MBEDTLS_LIBRARY "${MOTE_MBEDTLS_BINARY_DIR}/library/libmbedtls.a" CACHE FILEPATH "" FORCE)
set(MBEDX509_LIBRARY "${MOTE_MBEDTLS_BINARY_DIR}/library/libmbedx509.a" CACHE FILEPATH "" FORCE)
set(MBEDCRYPTO_LIBRARY "${MOTE_MBEDTLS_BINARY_DIR}/library/libmbedcrypto.a" CACHE FILEPATH "" FORCE)
set(MBEDTLS_USE_STATIC_LIBS ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/mbedtls ${MOTE_MBEDTLS_BINARY_DIR} EXCLUDE_FROM_ALL)

set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_DISABLE_INTRINSICS OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/opus EXCLUDE_FROM_ALL)
set(INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(INSTALL_CMAKE_PACKAGE_MODULE OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/ogg EXCLUDE_FROM_ALL)
add_subdirectory(third_party/mote_deps)
if(MOTE_ENABLE_REMOTE)
    add_subdirectory(third_party/network)
endif()

add_subdirectory(src)
if(MOTE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

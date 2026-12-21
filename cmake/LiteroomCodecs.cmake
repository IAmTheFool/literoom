# LiteroomCodecs.cmake - the picture-format libraries (zlib, libtiff, libwebp with libwebpmux), included from
# CMakeLists.txt. They are downloaded and built here, the way Catch2 is, on every platform: the same source and
# the same pinned versions on Windows and Linux, nothing to install first, and static libraries that end up
# inside the program (so an installer or a .deb needs no extra files or dependencies).
#
# Defines ONE interface target, literoom_codecs, that carries the libraries; every target that compiles
# Literoom's headers links it.
#
# Each library is built static with its tools, tests, docs, install rules and every codec Literoom does not use
# switched off. The first configure takes a minute or two longer; the next ones reuse the build folder.
# The repositories and tags are cache variables, so a mirror or an offline copy can be used:
#   -DFETCHCONTENT_SOURCE_DIR_LITEROOM_LIBTIFF=<folder>   (likewise _LITEROOM_ZLIB, _LITEROOM_LIBWEBP)
# libtiff comes from the GitHub mirror of the official repository (https://gitlab.com/libtiff/libtiff, same
# tags); point LITEROOM_LIBTIFF_GIT_URL there if you want the original host.

set(LITEROOM_ZLIB_GIT_URL    "https://github.com/madler/zlib.git"            CACHE STRING "zlib repository")
set(LITEROOM_ZLIB_GIT_TAG    "v1.3.1"                                        CACHE STRING "zlib tag")
set(LITEROOM_LIBTIFF_GIT_URL "https://github.com/libsdl-org/libtiff.git"     CACHE STRING "libtiff repository")
set(LITEROOM_LIBTIFF_GIT_TAG "v4.7.2"                                        CACHE STRING "libtiff tag")
set(LITEROOM_LIBWEBP_GIT_URL "https://github.com/webmproject/libwebp.git"    CACHE STRING "libwebp repository")
set(LITEROOM_LIBWEBP_GIT_TAG "v1.5.0"                                        CACHE STRING "libwebp tag")

add_library(literoom_codecs INTERFACE)

include(FetchContent)

# Builds one downloaded dependency without its install rules and as a static library. `name` is the
# FetchContent name; the caller sets the dependency's own cache options first. The old CMake files of zlib and
# libwebp declare an ancient minimum version that CMake 4 refuses unless told it is fine.
macro(_literoom_fetch name url tag)
    FetchContent_Declare(${name}
        GIT_REPOSITORY ${url}
        GIT_TAG        ${tag}
        GIT_SHALLOW    TRUE)
    set(_literoom_saved_skip_install "${CMAKE_SKIP_INSTALL_RULES}")
    set(_literoom_saved_shared "${BUILD_SHARED_LIBS}")
    set(_literoom_saved_policy "${CMAKE_POLICY_VERSION_MINIMUM}")
    set(CMAKE_SKIP_INSTALL_RULES ON)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    FetchContent_MakeAvailable(${name})
    set(CMAKE_SKIP_INSTALL_RULES "${_literoom_saved_skip_install}")
    set(BUILD_SHARED_LIBS "${_literoom_saved_shared}")
    set(CMAKE_POLICY_VERSION_MINIMUM "${_literoom_saved_policy}")
endmacro()

# --------------------------------------------------------------------------- TIFF
# zlib first: libtiff's Deflate codec (what Photoshop and Lightroom write by default).
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
_literoom_fetch(literoom_zlib ${LITEROOM_ZLIB_GIT_URL} ${LITEROOM_ZLIB_GIT_TAG})
# libtiff looks zlib up with find_package(ZLIB); answer it with the target we just built. zlib's own CMake
# builds its headers into two places (the source folder and the generated zconf.h's folder).
set(ZLIB_INCLUDE_DIR "${literoom_zlib_SOURCE_DIR};${literoom_zlib_BINARY_DIR}" CACHE STRING "" FORCE)
set(ZLIB_LIBRARY zlibstatic CACHE STRING "" FORCE)
if(NOT TARGET ZLIB::ZLIB)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
endif()
target_include_directories(zlibstatic INTERFACE
    "$<BUILD_INTERFACE:${literoom_zlib_SOURCE_DIR}>" "$<BUILD_INTERFACE:${literoom_zlib_BINARY_DIR}>")

foreach(_opt tiff-tools tiff-tests tiff-contrib tiff-docs tiff-cxx tiff-opengl tiff-install tiff-deprecated
             jpeg old-jpeg lzma zstd webp lerc jbig libdeflate pixarlog sphinx)
    set(${_opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(zlib ON CACHE BOOL "" FORCE)
set(tiff-static ON CACHE BOOL "" FORCE)
_literoom_fetch(literoom_libtiff ${LITEROOM_LIBTIFF_GIT_URL} ${LITEROOM_LIBTIFF_GIT_TAG})
if(NOT TARGET TIFF::tiff)
    message(FATAL_ERROR "the downloaded libtiff did not define the target TIFF::tiff")
endif()
target_link_libraries(literoom_codecs INTERFACE TIFF::tiff)
message(STATUS "literoom: TIFF (libtiff ${LITEROOM_LIBTIFF_GIT_TAG} with zlib ${LITEROOM_ZLIB_GIT_TAG})")

# --------------------------------------------------------------------------- WebP
foreach(_opt WEBP_BUILD_ANIM_UTILS WEBP_BUILD_CWEBP WEBP_BUILD_DWEBP WEBP_BUILD_GIF2WEBP WEBP_BUILD_IMG2WEBP
             WEBP_BUILD_VWEBP WEBP_BUILD_WEBPINFO WEBP_BUILD_WEBPMUX WEBP_BUILD_EXTRAS)
    set(${_opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(WEBP_BUILD_LIBWEBPMUX ON CACHE BOOL "" FORCE) # the library (ICC profiles), not the tool
_literoom_fetch(literoom_libwebp ${LITEROOM_LIBWEBP_GIT_URL} ${LITEROOM_LIBWEBP_GIT_TAG})
# libwebp's headers are <webp/encode.h>, <webp/mux.h>: they live in src/.
foreach(_t webp libwebpmux)
    if(NOT TARGET ${_t})
        message(FATAL_ERROR "the downloaded libwebp did not define the target '${_t}'")
    endif()
endforeach()
target_include_directories(literoom_codecs INTERFACE "${literoom_libwebp_SOURCE_DIR}/src")
target_link_libraries(literoom_codecs INTERFACE libwebpmux webp)
message(STATUS "literoom: WebP (libwebp ${LITEROOM_LIBWEBP_GIT_TAG})")

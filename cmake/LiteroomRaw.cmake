# LiteroomRaw.cmake - LibRaw, only with LITEROOM_RAW=ON. Fetched at build time like the codecs, but
# built as a SHARED library: it is weak copyleft (LGPL-2.1 / CDDL-1.0) and docs/licenses.md requires
# it to stay a separate, replaceable file. Upstream has no CMake build, so the sources are listed here.
# Defines literoom_raw, which targets link to get the library, the headers and LITEROOM_RAW.
# The demosaic GPL packs are deliberately not fetched.

set(LITEROOM_LIBRAW_GIT_URL "https://github.com/LibRaw/LibRaw.git" CACHE STRING "LibRaw repository")
set(LITEROOM_LIBRAW_GIT_TAG "0.22.3" CACHE STRING "LibRaw tag (check for security releases)")

include(FetchContent)
FetchContent_Declare(literoom_libraw_src
    GIT_REPOSITORY ${LITEROOM_LIBRAW_GIT_URL}
    GIT_TAG        ${LITEROOM_LIBRAW_GIT_TAG}
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(literoom_libraw_src) # no CMakeLists.txt there: download only

file(GLOB_RECURSE _libraw_sources ${literoom_libraw_src_SOURCE_DIR}/src/*.cpp)
list(FILTER _libraw_sources EXCLUDE REGEX "_ph\\.cpp$") # empty stand-ins for cut-down builds

add_library(literoom_libraw SHARED ${_libraw_sources})
set_target_properties(literoom_libraw PROPERTIES OUTPUT_NAME raw POSITION_INDEPENDENT_CODE ON)
target_include_directories(literoom_libraw PUBLIC ${literoom_libraw_src_SOURCE_DIR})
target_compile_definitions(literoom_libraw PRIVATE LIBRAW_BUILDLIB USE_ZLIB) # USE_ZLIB: Deflate DNG
set_target_properties(zlibstatic PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(literoom_libraw PRIVATE zlibstatic)
if(WIN32)
    target_link_libraries(literoom_libraw PRIVATE ws2_32)
endif()
if(MSVC)
    target_compile_options(literoom_libraw PRIVATE /w /bigobj)
else()
    target_compile_options(literoom_libraw PRIVATE -w) # third-party warnings
endif()

add_library(literoom_raw INTERFACE)
target_link_libraries(literoom_raw INTERFACE literoom_libraw)
target_compile_definitions(literoom_raw INTERFACE LITEROOM_RAW)
message(STATUS "literoom: RAW (LibRaw ${LITEROOM_LIBRAW_GIT_TAG}, shared library)")

cmake_minimum_required(VERSION 3.21)
project(literoom VERSION 0.1.0 LANGUAGES CXX)

# Literoom is a 64-bit program: a 24 MP RAW is several hundred MB in memory, and the half-float conversions and
# the render threads assume x64. On Windows the presets leave the architecture to the shell (strategy "external"),
# and a plain "Developer PowerShell for VS" can be a 32-bit one, which would build a 32-bit program without a word.
option(LITEROOM_ALLOW_32BIT "Allow configuring a 32-bit build (not supported)" OFF)
if(CMAKE_SIZEOF_VOID_P EQUAL 4 AND NOT LITEROOM_ALLOW_32BIT)
    message(FATAL_ERROR
        "This would be a 32-bit build (compiler: ${CMAKE_CXX_COMPILER}), and Literoom needs 64-bit.\n"
        "  Windows: close this shell and open \"x64 Native Tools Command Prompt for VS\", or in PowerShell run\n"
        "    & \"<Visual Studio folder>\\Common7\\Tools\\Launch-VsDevShell.ps1\" -Arch amd64 -HostArch amd64\n"
        "  then delete this build folder (its cache remembers the 32-bit compiler) and configure again.\n"
        "  The compiler path should contain Hostx64\\x64, not Hostx86\\x86.")
endif()

# Set before anything is fetched so Catch2 is built with the same settings.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# MSVC: link the C++ runtime statically (no Visual C++ Redistributable needed).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT WIN32)
    enable_language(C)   # only for liteui's vendored Wayland protocol .c files
else()
    enable_language(RC)  # compiles packaging/windows/literoom.rc (the exe's icon)
endif()

# ------------------------------------------------------------------------
# Options
# ------------------------------------------------------------------------
option(LITEROOM_ONNX     "literoom: object selection via ONNX Runtime" OFF)
option(LITEROOM_RAW      "literoom: camera RAW decoding via LibRaw (shared library)" OFF)
option(LITEROOM_LENS_DB  "literoom: lens profiles (downloads the lensfun database, data only)" ON)
option(LITEROOM_TESTS    "literoom: build unit tests (Catch2)" ON)
option(LITEROOM_SANITIZE "literoom: build the tests with AddressSanitizer" OFF)
option(LITEROOM_TSAN     "literoom: build the tests with ThreadSanitizer (not together with LITEROOM_SANITIZE)" OFF)
option(LITEROOM_ODR_TEST "literoom: build the one-definition check (compiles the whole app twice)" ON)
set(ONNXRUNTIME_DIR "" CACHE PATH
    "Unpacked onnxruntime release (the folder containing include/ and lib/)")

# ASan and TSan cannot be linked into one binary.
if(LITEROOM_SANITIZE AND LITEROOM_TSAN)
    message(FATAL_ERROR "LITEROOM_SANITIZE (ASan) and LITEROOM_TSAN (TSan) are mutually exclusive")
endif()

# MSVC's ASan is incompatible with the default /RTC1 runtime checks.
if(LITEROOM_SANITIZE AND MSVC)
    string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
endif()

# ------------------------------------------------------------------------
# Dependencies
# ------------------------------------------------------------------------
add_subdirectory(third_party/liteui)     # provides liteui::liteui
find_package(Threads REQUIRED)           # engine/workers/*.hpp use std::jthread

# ---- Picture formats (engine/io/codec_tiff.hpp, codec_webp.hpp) ----
# Every build reads and writes TIFF and WebP. Nothing has to be installed first: cmake/LiteroomCodecs.cmake
# downloads and builds libtiff (with zlib) and libwebp like Catch2, on every platform, and defines the
# interface target literoom_codecs that every target below links.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/LiteroomCodecs.cmake)

# ---- Camera RAW (engine/raw/raw_decode.hpp), optional ----
# The app opens RAW files view-only until the PV2 pipeline can edit them.
if(LITEROOM_RAW)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/LiteroomRaw.cmake)
endif()

# ------------------------------------------------------------------------
# Application
# ------------------------------------------------------------------------
# All sources live under src/. That folder is the include root, so any file can
# write  #include "engine/mask/mask.hpp"  no matter which folder it sits in.
set(LITEROOM_SRC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Headers are listed only so they show up in the IDE; the compiler finds them
# through #include either way. CONFIGURE_DEPENDS picks up new headers.
file(GLOB_RECURSE LITEROOM_HEADERS CONFIGURE_DEPENDS ${LITEROOM_SRC}/*.hpp)

add_executable(literoom ${LITEROOM_SRC}/main.cpp ${LITEROOM_HEADERS})
target_include_directories(literoom PRIVATE ${LITEROOM_SRC})
target_link_libraries(literoom PRIVATE liteui::liteui Threads::Threads literoom_codecs)
if(LITEROOM_RAW)
    target_link_libraries(literoom PRIVATE literoom_raw)
endif()

# Windows: embed the icon (Explorer, taskbar, Alt-Tab) via the resource file.
# OBJECT_DEPENDS makes a changed .ico trigger a rebuild of the resource.
if(WIN32)
    set(LITEROOM_RC ${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/literoom.rc)
    target_sources(literoom PRIVATE ${LITEROOM_RC})
    set_source_files_properties(${LITEROOM_RC} PROPERTIES
        OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/packaging/icons/literoom.ico)

    # GUI subsystem: no console window. Debug builds keep the console so
    # stdout/stderr stay visible while developing. /ENTRY:mainCRTStartup lets
    # us keep a plain main() instead of WinMain.
    if(MSVC)
        target_link_options(literoom PRIVATE
            $<$<NOT:$<CONFIG:Debug>>:/SUBSYSTEM:WINDOWS>
            $<$<NOT:$<CONFIG:Debug>>:/ENTRY:mainCRTStartup>)
    endif()
endif()

# Same folder tree in Visual Studio's Solution Explorer.
source_group(TREE ${LITEROOM_SRC} FILES ${LITEROOM_SRC}/main.cpp ${LITEROOM_HEADERS})

if(MSVC)
    target_compile_options(literoom PRIVATE /utf-8 /bigobj)
endif()

# ------------------------------------------------------------------------
# Object selection (MobileSAM via ONNX Runtime), optional
# ------------------------------------------------------------------------
if(LITEROOM_ONNX)
    # When a directory is given, search ONLY there so a system copy is never
    # picked up by accident. Results are cached: delete ORT_INCLUDE_DIR /
    # ORT_LIBRARY from the cache if you switch ONNXRUNTIME_DIR.
    set(_ort_search "")
    if(ONNXRUNTIME_DIR)
        set(_ort_search NO_DEFAULT_PATH)
    endif()

    find_path(ORT_INCLUDE_DIR onnxruntime_cxx_api.h
        HINTS ${ONNXRUNTIME_DIR}
        PATH_SUFFIXES include include/onnxruntime
        ${_ort_search})
    find_library(ORT_LIBRARY onnxruntime
        HINTS ${ONNXRUNTIME_DIR}
        PATH_SUFFIXES lib
        ${_ort_search})
    if(NOT ORT_INCLUDE_DIR OR NOT ORT_LIBRARY)
        message(FATAL_ERROR
            "LITEROOM_ONNX is ON but onnxruntime was not found. "
            "Set -DONNXRUNTIME_DIR=<unpacked onnxruntime folder>.")
    endif()

    get_filename_component(_ort_lib_dir "${ORT_LIBRARY}" DIRECTORY)

    # One imported target carries include path, library and the define. Only the
    # app links it: the tests compile without LITEROOM_ONNX.
    add_library(literoom_onnxruntime UNKNOWN IMPORTED)
    set_target_properties(literoom_onnxruntime PROPERTIES
        IMPORTED_LOCATION             "${ORT_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${ORT_INCLUDE_DIR}"
        INTERFACE_COMPILE_DEFINITIONS LITEROOM_ONNX)
    target_link_libraries(literoom PRIVATE literoom_onnxruntime)

    if(WIN32)
        # onnxruntime.dll (and the providers DLL, if shipped) must sit next to the exe.
        foreach(_dll onnxruntime.dll onnxruntime_providers_shared.dll)
            if(EXISTS "${_ort_lib_dir}/${_dll}")
                add_custom_command(TARGET literoom POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                            "${_ort_lib_dir}/${_dll}"
                            $<TARGET_FILE_DIR:literoom>)
            endif()
        endforeach()
    else()
        # Find libonnxruntime.so when running from the build folder.
        set_target_properties(literoom PROPERTIES BUILD_RPATH "${_ort_lib_dir}")
    endif()
    message(STATUS "literoom: ONNX Runtime enabled (${ORT_LIBRARY})")

    # Models: copy models/ next to the executable (ONNX builds only).
    # The app looks in <exe folder>/models (or $LITEROOM_MODELS).
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/models)
        add_custom_command(TARGET literoom POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    ${CMAKE_CURRENT_SOURCE_DIR}/models
                    $<TARGET_FILE_DIR:literoom>/models
            COMMENT "literoom: copying models/")
    endif()
else()
    message(STATUS "literoom: built WITHOUT ONNX (basic object selection only)")
endif()

# ------------------------------------------------------------------------
# Install
# ------------------------------------------------------------------------
include(GNUInstallDirs)

if(LITEROOM_LENS_DB)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/LiteroomLensDb.cmake)
    target_compile_definitions(literoom PRIVATE LITEROOM_LENS_DB_DIR="${LITEROOM_LENS_DB_SOURCE}")
    # Beside the program too, so a copied build folder still finds it.
    add_custom_command(TARGET literoom POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${LITEROOM_LENS_DB_SOURCE} $<TARGET_FILE_DIR:literoom>/lensdb
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LITEROOM_LENS_DB_SOURCE}/../COPYING.CC_BY-SA_3.0
                $<TARGET_FILE_DIR:literoom>/lensdb)
    # Installed: beside the real binary, with the database's license.
    if(LITEROOM_ONNX AND UNIX AND NOT APPLE)
        set(_lensdb_dest lib/literoom/lensdb)
    else()
        set(_lensdb_dest ${CMAKE_INSTALL_BINDIR}/lensdb)
    endif()
    install(DIRECTORY ${LITEROOM_LENS_DB_SOURCE}/ DESTINATION ${_lensdb_dest})
    install(FILES ${LITEROOM_LENS_DB_SOURCE}/../COPYING.CC_BY-SA_3.0 DESTINATION ${_lensdb_dest})
endif()

if(LITEROOM_ONNX AND UNIX AND NOT APPLE)
    # ONNX build on Linux: the app needs libonnxruntime and the models next to
    # it, so it gets a private folder instead of sitting alone in bin/:
    #   bin/literoom                          launcher script (what users run)
    #   lib/literoom/literoom                 the real binary
    #   lib/literoom/libonnxruntime.so*       bundled ONNX Runtime
    #   share/literoom/models/*.onnx          MobileSAM models
    # The launcher finds everything relative to itself, so the same tree works
    # from /usr (the .deb) and from an extracted tarball.
    set(LITEROOM_PRIVATE_DIR lib/literoom)
    install(TARGETS literoom RUNTIME DESTINATION ${LITEROOM_PRIVATE_DIR})
    # Look for libonnxruntime next to the binary. (BUILD_RPATH above points at
    # the build machine's copy; CMake swaps it for this one at install time.)
    set_target_properties(literoom PROPERTIES INSTALL_RPATH "$ORIGIN")

    # GLOB matches the whole symlink chain (libonnxruntime.so -> .so.1 -> .so.1.x.y)
    # and install(FILES) keeps the links as links.
    file(GLOB _ort_libs "${_ort_lib_dir}/libonnxruntime*.so*")
    install(FILES ${_ort_libs} DESTINATION ${LITEROOM_PRIVATE_DIR})
    install(DIRECTORY models/ DESTINATION share/literoom/models FILES_MATCHING PATTERN "*.onnx")
    install(FILES models/LICENSE.txt DESTINATION share/literoom/models) # the models' Apache-2.0 text

    # The app looks for models in <exe folder>/models or $LITEROOM_MODELS; the
    # launcher sets the variable unless the user already did.
    set(_launcher "${CMAKE_CURRENT_BINARY_DIR}/literoom-launcher")
    file(WRITE "${_launcher}"
"#!/bin/sh\n"
"here=\"$(dirname \"$(readlink -f \"$0\")\")\"\n"
"if [ -z \"$LITEROOM_MODELS\" ]; then\n"
"    LITEROOM_MODELS=\"$here/../share/literoom/models\"\n"
"    export LITEROOM_MODELS\n"
"fi\n"
"exec \"$here/../lib/literoom/literoom\" \"$@\"\n")
    install(PROGRAMS "${_launcher}" RENAME literoom DESTINATION ${CMAKE_INSTALL_BINDIR})
else()
    install(TARGETS literoom RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# LibRaw is a separate shared library (docs/licenses.md), installed with the app.
if(LITEROOM_RAW)
    if(WIN32)
        install(TARGETS literoom_libraw RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    elseif(UNIX AND NOT APPLE)
        install(TARGETS literoom_libraw LIBRARY DESTINATION lib/literoom)
        if(LITEROOM_ONNX) # the binary is in lib/literoom too
            set_target_properties(literoom PROPERTIES INSTALL_RPATH "$ORIGIN")
        else()
            set_target_properties(literoom PROPERTIES INSTALL_RPATH "$ORIGIN/../lib/literoom")
        endif()
    endif()
endif()

# License notices (Linux): Literoom's own, the third-party notices page and the license texts it points
# to. Windows gets the same files from literoom.iss. See docs/licenses.md.
if(UNIX AND NOT APPLE)
    install(FILES LICENSE THIRD_PARTY_NOTICES.md DESTINATION share/doc/literoom)
    install(DIRECTORY licenses/ DESTINATION share/doc/literoom/licenses)
endif()

# Linux desktop integration: the menu entry and its icon. The icon name in
# literoom.desktop ("Icon=literoom") is looked up in the hicolor theme, so the
# file must be called literoom.png and sit in a <size>x<size>/apps folder.
if(UNIX AND NOT APPLE)
    install(FILES packaging/linux/literoom.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES packaging/icons/literoom.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps)
endif()

# ------------------------------------------------------------------------
# Packaging (.deb via CPack). The Windows installer is built by Inno Setup
# (packaging/windows/literoom.iss), not CPack.
#   cpack --config build/release/CPackConfig.cmake -G DEB
# The release workflow overrides CPACK_PACKAGE_VERSION with the git tag.
# ------------------------------------------------------------------------
if(UNIX AND NOT APPLE)
    set(CPACK_GENERATOR                    "DEB")
    set(CPACK_PACKAGE_NAME                 "literoom")
    set(CPACK_PACKAGE_VENDOR               "Roshan")
    set(CPACK_PACKAGE_CONTACT              "Roshan <chaudharyroshan2020@gmail.com>")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY  "Lightweight photo editor")
    # Debian packages belong in /usr, not CMake's default /usr/local.
    set(CPACK_PACKAGING_INSTALL_PREFIX     "/usr")
    set(CPACK_DEBIAN_PACKAGE_SECTION       "graphics")
    # Let dpkg-shlibdeps work out "Depends:" (libwayland, cairo, pango, ...)
    # from the libraries the built binary actually links against.
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS     ON)
    # Name the file <name>_<version>_<arch>.deb
    set(CPACK_DEBIAN_FILE_NAME             DEB-DEFAULT)
    include(CPack)   # must come after the install() rules and CPACK_* variables
endif()

# ---- header_check: every src/**/*.hpp must compile as its own TU ----
set(_hc_srcs "")
foreach(_h ${LITEROOM_HEADERS})
    file(RELATIVE_PATH _rel ${LITEROOM_SRC} ${_h})
    string(MAKE_C_IDENTIFIER "${_rel}" _id)
    set(_tu ${CMAKE_BINARY_DIR}/header_check/${_id}.cpp)
    file(GENERATE OUTPUT ${_tu} CONTENT "#include \"${_rel}\"\n")
    list(APPEND _hc_srcs ${_tu})
endforeach()

add_library(header_check OBJECT EXCLUDE_FROM_ALL ${_hc_srcs})
target_include_directories(header_check PRIVATE ${LITEROOM_SRC})
target_compile_features(header_check PRIVATE cxx_std_23)
target_link_libraries(header_check PRIVATE liteui::liteui Threads::Threads literoom_codecs)
if(MSVC)
    target_compile_options(header_check PRIVATE /utf-8 /bigobj)
endif()
# In an ONNX build, give the check the same define and include path as the app,
# so headers with #ifdef LITEROOM_ONNX sections are checked on that side too.
if(LITEROOM_ONNX)
    target_link_libraries(header_check PRIVATE literoom_onnxruntime)
endif()

# tools/perf_bench.cpp: time the render passes with one thread and with all of them (plan.md step 7).
add_executable(literoom_perf_bench tools/perf_bench.cpp)
target_include_directories(literoom_perf_bench PRIVATE ${LITEROOM_SRC})
target_compile_features(literoom_perf_bench PRIVATE cxx_std_23)
target_link_libraries(literoom_perf_bench PRIVATE liteui::liteui Threads::Threads literoom_codecs)
if(MSVC)
    target_compile_options(literoom_perf_bench PRIVATE /utf-8)
endif()

if(LITEROOM_RAW)
    target_link_libraries(header_check PRIVATE literoom_raw)

    # tools/raw_probe.cpp: decode one camera file and write a rough picture of it.
    # tools/profile_fit.cpp: learn a camera's base curve from its RAW + embedded JPEG (camera_profile.hpp).
    add_executable(literoom_profile_fit tools/profile_fit.cpp)
    target_include_directories(literoom_profile_fit PRIVATE ${LITEROOM_SRC})
    target_compile_features(literoom_profile_fit PRIVATE cxx_std_23)
    target_link_libraries(literoom_profile_fit PRIVATE liteui::liteui literoom_raw literoom_codecs)
    if(MSVC)
        target_compile_options(literoom_profile_fit PRIVATE /utf-8)
    endif()

    add_executable(literoom_raw_probe tools/raw_probe.cpp)
    target_include_directories(literoom_raw_probe PRIVATE ${LITEROOM_SRC})
    target_compile_features(literoom_raw_probe PRIVATE cxx_std_23)
    target_link_libraries(literoom_raw_probe PRIVATE liteui::liteui literoom_raw)
    if(MSVC)
        target_compile_options(literoom_raw_probe PRIVATE /utf-8)
    endif()
endif()

# ------------------------------------------------------------------------
# Tests (Catch2 v3)
# ------------------------------------------------------------------------
if(LITEROOM_TESTS)
    include(CTest)
    include(FetchContent)

    # Prefer an installed Catch2 v3, otherwise download a pinned release.
    find_package(Catch2 3 QUIET)
    if(NOT Catch2_FOUND)
        message(STATUS "literoom tests: Catch2 not installed, fetching v3.8.1")
        FetchContent_Declare(
            Catch2
            GIT_REPOSITORY https://github.com/catchorg/Catch2.git
            GIT_TAG        v3.8.1)
        FetchContent_MakeAvailable(Catch2)
        list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
    endif()
    include(Catch)

    # Optional AddressSanitizer for a test target. Sets <env_var> (in the caller)
    # to the ENVIRONMENT list the CTest tests need.
    function(literoom_enable_sanitizers target env_var)
        cmake_parse_arguments(ARG "NO_LEAK_CHECK" "" "" ${ARGN})
        set(${env_var} "" PARENT_SCOPE)
        if(LITEROOM_TSAN)
            # Data races in the worker headers: ctest -L threaded --repeat until-fail:50
            if(MSVC)
                message(WARNING "LITEROOM_TSAN: MSVC has no ThreadSanitizer; ignored for ${target}")
            else()
                target_compile_options(${target} PRIVATE
                    -fsanitize=thread -fno-omit-frame-pointer)
                target_link_options(${target} PRIVATE -fsanitize=thread)
            endif()
            return()
        endif()
        if(NOT LITEROOM_SANITIZE)
            return()
        endif()
        if(MSVC)
            target_compile_options(${target} PRIVATE /fsanitize=address)
            target_link_options(${target} PRIVATE /INCREMENTAL:NO)
        else()
            target_compile_options(${target} PRIVATE
                -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
            if(ARG_NO_LEAK_CHECK)
                set(${env_var} "ASAN_OPTIONS=detect_leaks=0" PARENT_SCOPE)
            endif()
        endif()
    endfunction()

    # ---- literoom_test: one TU that #includes every tests/cases/*.inc ----
    # To add a test: create tests/cases/<name>.inc and #include it from
    # literoom_test.cpp. Nothing to change here.
    file(GLOB LITEROOM_CASES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/cases/*.inc)

    # A case file that its test program does not #include compiles into nothing
    # and its tests silently never run. Fail at configure time instead. A file
    # that is only included by another .inc goes in LITEROOM_CASE_HELPERS.
    #   literoom_check_cases_included(<driver .cpp> <folder name> <case files...>)
    # The driver must contain "<folder name>/<file>.inc" for every case file.
    set(LITEROOM_CASE_HELPERS "")
    function(literoom_check_cases_included driver folder)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${driver})
        file(READ ${driver} _src)
        get_filename_component(_driver_name ${driver} NAME)
        foreach(_case ${ARGN})
            get_filename_component(_case_name ${_case} NAME)
            if(NOT _case_name IN_LIST LITEROOM_CASE_HELPERS)
                string(FIND "${_src}" "\"${folder}/${_case_name}\"" _pos)
                if(_pos EQUAL -1)
                    message(SEND_ERROR
                        "tests/${folder}/${_case_name} is not #included from tests/${_driver_name}: its tests would never run")
                endif()
            endif()
        endforeach()
    endfunction()
    literoom_check_cases_included(${CMAKE_CURRENT_SOURCE_DIR}/tests/literoom_test.cpp
                                  cases ${LITEROOM_CASES})

    add_executable(literoom_test tests/literoom_test.cpp ${LITEROOM_CASES})
    # Cases include headers by src-relative path ("engine/core/pixel_math.hpp") and each
    # other's files from tests/ ("cases/pixel_math.inc").
    target_include_directories(literoom_test PRIVATE ${LITEROOM_SRC}
                                                     ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_compile_features(literoom_test PRIVATE cxx_std_23)
    # literoom_test.cpp defines LITEUI_IMPLEMENTATION once for all cases.
    target_link_libraries(literoom_test PRIVATE Catch2::Catch2WithMain liteui::liteui Threads::Threads literoom_codecs)
    # The fixtures the TIFF / WebP cases decode (tests/fixtures/README.md).
    target_compile_definitions(literoom_test PRIVATE
        LITEROOM_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/generated")
    if(MSVC)
        target_compile_options(literoom_test PRIVATE /utf-8 /bigobj)
    endif()

    if(LITEROOM_RAW)
        target_link_libraries(literoom_test PRIVATE literoom_raw)
        if(WIN32) # the DLL must be next to the test exe before catch_discover_tests runs it
            add_custom_command(TARGET literoom_test POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        $<TARGET_FILE:literoom_libraw> $<TARGET_FILE_DIR:literoom_test>)
        endif()
    endif()

    set(_catch_env "")
    literoom_enable_sanitizers(literoom_test _catch_env NO_LEAK_CHECK)

    # CTest names: literoom_<Catch2 test case name>. Catch2 tags become labels:
    #   ctest -L threaded --repeat until-fail:50
    set(_catch_props TIMEOUT 120)
    if(_catch_env)
        list(APPEND _catch_props ENVIRONMENT "${_catch_env}")
    endif()
    catch_discover_tests(literoom_test TEST_PREFIX "literoom_"
        ADD_TAGS_AS_LABELS
        PROPERTIES ${_catch_props})

    # ---- literoom_controller_test: the controllers, on a whole App with no window ----
    # One TU (tests/controller_test.cpp) that #includes every tests/controller/*.inc,
    # like literoom_test, but a program of its own: the app headers (app/app.hpp) are
    # compiled into this TU only. tests/app_fixture.hpp builds the App (scripted
    # dialogs, a temp folder, pump-until-idle). To add a test: create
    # tests/controller/<n>.inc and #include it from controller_test.cpp.
    # Cases that use a worker thread carry the [threaded] tag, so
    #   ctest -L threaded --repeat until-fail:50     (and LITEROOM_TSAN) cover them.
    file(GLOB LITEROOM_CONTROLLER_CASES CONFIGURE_DEPENDS
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/controller/*.inc)
    literoom_check_cases_included(${CMAKE_CURRENT_SOURCE_DIR}/tests/controller_test.cpp
                                  controller ${LITEROOM_CONTROLLER_CASES})

    add_executable(literoom_controller_test tests/controller_test.cpp
                   tests/app_fixture.hpp ${LITEROOM_CONTROLLER_CASES})
    target_include_directories(literoom_controller_test PRIVATE ${LITEROOM_SRC}
                                                                ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_compile_features(literoom_controller_test PRIVATE cxx_std_23)
    target_link_libraries(literoom_controller_test PRIVATE Catch2::Catch2WithMain liteui::liteui Threads::Threads literoom_codecs)
    if(LITEROOM_RAW)
        target_link_libraries(literoom_controller_test PRIVATE literoom_raw)
    endif()
    if(MSVC)
        target_compile_options(literoom_controller_test PRIVATE /utf-8 /bigobj)
    endif()

    set(_controller_env "")
    literoom_enable_sanitizers(literoom_controller_test _controller_env NO_LEAK_CHECK)

    set(_controller_props TIMEOUT 120)
    if(_controller_env)
        list(APPEND _controller_props ENVIRONMENT "${_controller_env}")
    endif()
    catch_discover_tests(literoom_controller_test TEST_PREFIX "literoom_"
        ADD_TAGS_AS_LABELS
        PROPERTIES ${_controller_props})

    # ---- Golden render test: the refactoring safety net (not Catch2) ----
    # Own executable: compiles src/main.cpp itself (main() renamed) and has its
    # own main() with --record / --dump. One golden file per compiler + config.
    #   cmake --build --preset <p> --target literoom_golden_record   (once, BEFORE refactoring)
    #   ctest --preset <p> -R literoom_golden_render                 (after every step)
    # Skipped (exit code 77) until a golden file for this compiler/config exists.
    # CI can leave it out with:  ctest -LE golden
    # Never sanitized: the fingerprints are float-exact.
    set(GOLDEN_FILE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/render_${CMAKE_CXX_COMPILER_ID}_$<CONFIG>.txt)

    add_executable(literoom_golden_render_test tests/golden_render_test.cpp)
    target_include_directories(literoom_golden_render_test PRIVATE ${LITEROOM_SRC})
    target_compile_features(literoom_golden_render_test PRIVATE cxx_std_23)
    target_link_libraries(literoom_golden_render_test PRIVATE liteui::liteui Threads::Threads literoom_codecs)
    if(MSVC)
        target_compile_options(literoom_golden_render_test PRIVATE /utf-8 /bigobj)
    endif()

    add_test(NAME literoom_golden_render COMMAND literoom_golden_render_test ${GOLDEN_FILE})
    set_tests_properties(literoom_golden_render PROPERTIES
        LABELS golden TIMEOUT 300 SKIP_RETURN_CODE 77)

    add_custom_target(literoom_golden_record
        COMMAND literoom_golden_render_test --record ${GOLDEN_FILE}
        DEPENDS literoom_golden_render_test
        COMMENT "golden: recording render_${CMAKE_CXX_COMPILER_ID}_<config>.txt")

    # ---- PV2 golden: fingerprints of the RAW tone engine, same scheme as above ----
    #   cmake --build --preset <p> --target literoom_pv2_golden_record   (once per compiler/config)
    #   ctest --preset <p> -R literoom_pv2_golden                        (skipped until recorded)
    set(PV2_GOLDEN_FILE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/pv2_${CMAKE_CXX_COMPILER_ID}_$<CONFIG>.txt)
    add_executable(literoom_pv2_golden_test tests/pv2_golden_test.cpp)
    target_include_directories(literoom_pv2_golden_test PRIVATE ${LITEROOM_SRC})
    target_compile_features(literoom_pv2_golden_test PRIVATE cxx_std_23)
    target_link_libraries(literoom_pv2_golden_test PRIVATE liteui::liteui Threads::Threads literoom_codecs)
    if(MSVC)
        target_compile_options(literoom_pv2_golden_test PRIVATE /utf-8 /bigobj)
    endif()
    add_test(NAME literoom_pv2_golden COMMAND literoom_pv2_golden_test ${PV2_GOLDEN_FILE})
    set_tests_properties(literoom_pv2_golden PROPERTIES LABELS golden TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_custom_target(literoom_pv2_golden_record
        COMMAND literoom_pv2_golden_test --record ${PV2_GOLDEN_FILE}
        DEPENDS literoom_pv2_golden_test
        COMMENT "golden: recording pv2_${CMAKE_CXX_COMPILER_ID}_<config>.txt")

    # ---- 24 MP baseline: fingerprints + timings of a large synthetic JPEG ----
    # Own executable like the golden test. Fingerprints are exact (and per compiler + config); timings are
    # machine-specific and only warn (add --strict-timing to make them fail).
    #   cmake --build --preset <p> --target literoom_baseline_record
    #   ctest --preset <p> -R literoom_baseline_24mp                   (after every step; skipped until recorded)
    # Slow (a minute or more), so it carries the `baseline` label: leave it out with  ctest -LE baseline
    set(BASELINE_FILE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/baseline24_${CMAKE_CXX_COMPILER_ID}_$<CONFIG>.txt)

    add_executable(literoom_baseline_24mp tests/baseline_24mp_test.cpp)
    target_include_directories(literoom_baseline_24mp PRIVATE ${LITEROOM_SRC} tests)
    target_compile_features(literoom_baseline_24mp PRIVATE cxx_std_23)
    target_link_libraries(literoom_baseline_24mp PRIVATE liteui::liteui Threads::Threads literoom_codecs)
    if(MSVC)
        target_compile_options(literoom_baseline_24mp PRIVATE /utf-8 /bigobj)
    endif()

    add_test(NAME literoom_baseline_24mp COMMAND literoom_baseline_24mp ${BASELINE_FILE})
    set_tests_properties(literoom_baseline_24mp PROPERTIES
        LABELS baseline TIMEOUT 1800 SKIP_RETURN_CODE 77)

    add_custom_target(literoom_baseline_record
        COMMAND literoom_baseline_24mp --record ${BASELINE_FILE}
        DEPENDS literoom_baseline_24mp
        COMMENT "baseline: recording baseline24_${CMAKE_CXX_COMPILER_ID}_<config>.txt")

    # ---- fixtures: the manifest, every file's license and hash, and "nothing unlisted" (tools/fixtures.py) ----
    # Needs only Python's standard library. Without Python the test is simply not added.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND)
        add_test(NAME literoom_fixtures
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/fixtures.py verify)
        set_tests_properties(literoom_fixtures PROPERTIES LABELS fixtures)
    endif()

    # ---- lut_pane: the LUTs pane's logic without a window (not Catch2) ----
    # Own executable (compiles src/main.cpp itself, own main() on check.hpp).
    add_executable(literoom_lut_pane_test tests/lut_pane_test.cpp)
    target_include_directories(literoom_lut_pane_test PRIVATE ${LITEROOM_SRC}
                                                              ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_compile_features(literoom_lut_pane_test PRIVATE cxx_std_23)
    target_link_libraries(literoom_lut_pane_test PRIVATE liteui::liteui Threads::Threads literoom_codecs)
    if(MSVC)
        target_compile_options(literoom_lut_pane_test PRIVATE /utf-8 /bigobj)
    endif()

    set(_lut_pane_env "")
    literoom_enable_sanitizers(literoom_lut_pane_test _lut_pane_env NO_LEAK_CHECK)

    add_test(NAME literoom_lut_pane COMMAND literoom_lut_pane_test)
    set_tests_properties(literoom_lut_pane PROPERTIES LABELS threaded TIMEOUT 120)
    if(_lut_pane_env)
        set_tests_properties(literoom_lut_pane PROPERTIES ENVIRONMENT "${_lut_pane_env}")
    endif()

    # ---- odr: one object per shared thing, however many .cpp files include the app ----
    # src/app/*.hpp are self-contained and can be included from any .cpp (the
    # header_check target does exactly that), and a `static` object or function in
    # a header is one COPY PER .cpp (two render workers, two `state`s, ...). They are `inline`
    # now; this test keeps it that way. It is an executable of two translation units:
    #   tests/odr_first_tu.cpp   includes src/main.cpp (main() renamed) and has the real
    #                            main(): it compares what both units see
    #   tests/odr_second_tu.cpp  includes src/main.cpp again, without the liteui
    #                            implementation (-> LITEROOM_NO_LITEUI_IMPL)
    if(LITEROOM_ODR_TEST)
        add_executable(literoom_odr_test
            tests/odr_first_tu.cpp
            tests/odr_second_tu.cpp
            tests/odr_probe.hpp)
        target_include_directories(literoom_odr_test PRIVATE ${LITEROOM_SRC}
                                                             ${CMAKE_CURRENT_SOURCE_DIR}/tests)
        target_compile_features(literoom_odr_test PRIVATE cxx_std_23)
        target_link_libraries(literoom_odr_test PRIVATE liteui::liteui Threads::Threads literoom_codecs)
        if(MSVC)
            target_compile_options(literoom_odr_test PRIVATE /utf-8 /bigobj)
        endif()

        add_test(NAME literoom_odr COMMAND literoom_odr_test)
        set_tests_properties(literoom_odr PROPERTIES LABELS odr TIMEOUT 60)
    endif()

    # ---- header_check as a test: every src/**/*.hpp compiles as its own TU ----
    # The header_check target is EXCLUDE_FROM_ALL (122+ extra compiles would slow
    # every normal build), so a plain build and ctest never touch it by themselves.
    # This test builds it, so a missing #include shows up as a failed test:
    #   ctest -L headers --output-on-failure
    # CI builds the target in its own step on one MSVC and one GCC job, and runs
    # ctest -LE headers everywhere so it is not built a second time.
    add_test(NAME literoom_header_check
        COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR}
                --target header_check --config $<CONFIG> --parallel)
    set_tests_properties(literoom_header_check PROPERTIES LABELS headers TIMEOUT 900)
endif()
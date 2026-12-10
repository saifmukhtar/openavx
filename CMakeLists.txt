cmake_minimum_required(VERSION 3.16)

# ==============================================================================
# OpenAVX (Open Audio-Video eXchange)
# Cross-Platform CMake Build System (Linux, macOS, Windows, BSD)
# ==============================================================================
project(openavx
    VERSION 0.5.2
    DESCRIPTION "Open Audio-Video eXchange Library"
    HOMEPAGE_URL "https://github.com/saifmukhtar/openavx"
    LANGUAGES C
)

set(OPENAVX_VERSION_PRERELEASE "" CACHE STRING "Optional prerelease suffix (e.g. alpha.1, beta.2, rc.4)")
if(OPENAVX_VERSION_PRERELEASE)
    if(NOT OPENAVX_VERSION_PRERELEASE MATCHES "^[A-Za-z0-9]+([.-][A-Za-z0-9]+)*$")
        message(FATAL_ERROR "Invalid OPENAVX_VERSION_PRERELEASE '${OPENAVX_VERSION_PRERELEASE}' (expected e.g. alpha.1, beta.2, rc.4)")
    endif()
    set(OPENAVX_FULL_VERSION "${PROJECT_VERSION}-${OPENAVX_VERSION_PRERELEASE}")
    add_compile_definitions(OPENAVX_VERSION_PRERELEASE_STR="${OPENAVX_VERSION_PRERELEASE}")
else()
    set(OPENAVX_FULL_VERSION "${PROJECT_VERSION}")
endif()

# Verify include/openavx.h compile-time version macros match PROJECT_VERSION
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/include/openavx.h" _openavx_h_contents)
string(REGEX MATCH "#define OPENAVX_VERSION_MAJOR ([0-9]+)" _ "${_openavx_h_contents}")
set(_hdr_ver_major "${CMAKE_MATCH_1}")
string(REGEX MATCH "#define OPENAVX_VERSION_MINOR ([0-9]+)" _ "${_openavx_h_contents}")
set(_hdr_ver_minor "${CMAKE_MATCH_1}")
string(REGEX MATCH "#define OPENAVX_VERSION_PATCH ([0-9]+)" _ "${_openavx_h_contents}")
set(_hdr_ver_patch "${CMAKE_MATCH_1}")
string(REGEX MATCH "#define OPENAVX_VERSION_STRING \"([^\"]+)\"" _ "${_openavx_h_contents}")
set(_hdr_ver_string "${CMAKE_MATCH_1}")
if(NOT "${_hdr_ver_major}.${_hdr_ver_minor}.${_hdr_ver_patch}" STREQUAL "${PROJECT_VERSION}"
   OR NOT "${_hdr_ver_string}" STREQUAL "${PROJECT_VERSION}")
    message(FATAL_ERROR
        "Version mismatch: CMake PROJECT_VERSION (${PROJECT_VERSION}) != "
        "include/openavx.h (${_hdr_ver_major}.${_hdr_ver_minor}.${_hdr_ver_patch} / \"${_hdr_ver_string}\")")
endif()

if(NOT CMAKE_CROSSCOMPILING OR DEFINED CMAKE_CXX_COMPILER)
    enable_language(CXX OPTIONAL)
endif()
if(APPLE)
    enable_language(OBJC)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(UNIX AND NOT APPLE)
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
elseif(APPLE)
    set(CMAKE_INSTALL_RPATH "@loader_path/../${CMAKE_INSTALL_LIBDIR}")
endif()

# ------------------------------------------------------------------------------
# Language Standards & Global Definitions
# ------------------------------------------------------------------------------
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN)
    add_compile_options(/W3 /O2)
else()
    add_compile_definitions(_POSIX_C_SOURCE=200809L)
    if(APPLE)
        add_compile_definitions(_DARWIN_C_SOURCE)
    endif()
    add_compile_options(-Wall -Wextra -O3)
    # Enable hardware NEON on 32-bit ARM (armv7l/armhf)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(armv7|armv6|armhf)")
        option(ENABLE_ARM_NEON "Enable ARM NEON hardware acceleration" ON)
        if(ENABLE_ARM_NEON)
            add_compile_options(-mfpu=neon -mfloat-abi=hard)
        endif()
    endif()
endif()

# Standard output directories matching openavx conventions
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/build")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/build")

foreach(CONFIG_TYPE Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER ${CONFIG_TYPE} CONFIG_UPPER)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_CURRENT_BINARY_DIR}/bin")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_CURRENT_BINARY_DIR}/build")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_CURRENT_BINARY_DIR}/build")
endforeach()

# ------------------------------------------------------------------------------
# System Dependencies (Zero External Third-Party Runtime Bloat)
# ------------------------------------------------------------------------------
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

set(SYSTEM_LIBS "")

if(WIN32)
    list(APPEND SYSTEM_LIBS ws2_32 mfuuid bcrypt)
    include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include/compat/win32)
elseif(UNIX)
    # Math library
    find_library(LIBM m)
    if(LIBM)
        list(APPEND SYSTEM_LIBS ${LIBM})
    elseif(NOT APPLE)
        list(APPEND SYSTEM_LIBS m)
    endif()

    # Dynamic loading library (glibc < 2.34 requires libdl; macOS/BSD has it in libc)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND SYSTEM_LIBS ${CMAKE_DL_LIBS})
    endif()
endif()

# ------------------------------------------------------------------------------
# RPATH Configuration (Ensures build tree binaries load our built libopenavx)
# ------------------------------------------------------------------------------
set(CMAKE_SKIP_BUILD_RPATH FALSE)
set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

list(FIND CMAKE_PLATFORM_IMPLICIT_LINK_DIRECTORIES "${CMAKE_INSTALL_FULL_LIBDIR}" is_system_dir)
if(is_system_dir EQUAL -1)
    set(CMAKE_INSTALL_RPATH "${CMAKE_INSTALL_FULL_LIBDIR}")
else()
    set(CMAKE_INSTALL_RPATH "")
endif()

# ------------------------------------------------------------------------------
# Core Shared Library Target: libopenavx
# ------------------------------------------------------------------------------
set(OPENAVX_CORE_SOURCES
    src/avx_instance.c
    src/avx_find.c
    src/avx_send.c
    src/avx_send_client.c
    src/avx_send_profiles.c
    src/avx_send_aux.c
    src/avx_recv.c
    src/avx_socket.c
    src/avx_video_codec.c
    src/avx_video_v4l2.c
    src/avx_video_avcodec.c
    src/avx_video_mf.c
    src/avx_video_vt.c
    src/avx_speedhq.c
    src/avx_fec.c
    src/avx_rate_control.c
    third-party/monocypher/monocypher.c
    src/avx_crypto.c
    src/avx_udp.c
    src/avx_v4l2_sink.c
    src/avx_pipewire_sink.c
    src/avx_virtcam_ipc.c
    src/avx_dshow_sink.c
    src/avx_dal_sink.c
    src/avx_discovery_server.c
    src/avx_color.c
    src/avx_routing.c
    src/avx_simd.c
    src/avx_audio.c
    src/avx_audio_codec.c
    src/avx_rtsp.c
    src/avx_onvif.c
    src/avx_web.c
    src/avx_hdr.c
    src/avx_utilities.c
    src/avx_framesync.c
    src/avx_recv_ex.c
    src/avx_config.c
    src/avx_wire.c
    src/avx_log.c
    src/oavx_pipeline.c
)

add_library(openavx_core OBJECT ${OPENAVX_CORE_SOURCES})
set_target_properties(openavx_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(openavx_core
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/monocypher
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/pipewire/pipewire-0.3
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/pipewire/spa-0.2
        ${CMAKE_CURRENT_SOURCE_DIR}/include/compat
)
target_compile_definitions(openavx_core
    PRIVATE
        OPENAVX_EXPORTS
)

add_library(openavx SHARED $<TARGET_OBJECTS:openavx_core>)
add_library(openavx::openavx ALIAS openavx)

target_include_directories(openavx
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_definitions(openavx
    PRIVATE
        OPENAVX_EXPORTS
)

target_link_libraries(openavx
    PRIVATE
        Threads::Threads
        ${SYSTEM_LIBS}
)

# Platform-specific naming and symbols
if(WIN32)
    set_target_properties(openavx PROPERTIES
        OUTPUT_NAME "openavx"
    )
elseif(APPLE)
    set_target_properties(openavx PROPERTIES
        OUTPUT_NAME "openavx"
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}
        INSTALL_NAME_DIR "@rpath"
        BUILD_WITH_INSTALL_RPATH TRUE
    )
    target_link_libraries(openavx PRIVATE
        "-framework VideoToolbox"
        "-framework CoreMedia"
        "-framework CoreVideo"
        "-framework CoreFoundation"
    )
else()
    set_target_properties(openavx PROPERTIES
        OUTPUT_NAME "openavx"
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}
    )

    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_link_options(openavx PRIVATE "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/openavx.map")
        set_target_properties(openavx PROPERTIES LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/openavx.map")
    endif()
endif()

if(WIN32)
    set(OPENAVX_RC_FILE_TYPE "VFT_DLL")
    set(OPENAVX_RC_DESC "OpenAVX Core Media Transport Library")
    set(OPENAVX_RC_INTERNAL_NAME "openavx")
    set(OPENAVX_RC_ORIGINAL_NAME "openavx.dll")
    set(OPENAVX_RC_ICON_LINE "")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openavx_version.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/openavx_dll.rc"
        @ONLY
    )
    target_sources(openavx PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/openavx_dll.rc")
endif()

# ------------------------------------------------------------------------------
# Unified CLI Broadcast Utilities Suite
# ------------------------------------------------------------------------------
option(BUILD_TOOLS "Build OpenAVX CLI utilities" ON)

if(BUILD_TOOLS)
    if(WIN32)
        add_executable(openavx_cli
            tools/openavx_main.c
            tools/openavx_find.c
            tools/openavx_monitor.c
            tools/avx_audio_output.c
            tools/openavx_router.c
            tools/openavx_test_pattern.c
            tools/openavx_server.c
            tools/openavx_gateway.c
            tools/openavx_virtcam.c
            tools/openavx_tally.c
            tools/openavx_onvif.c
            tools/openavx_capture.c
            tools/openavx_test.c
        )
        target_link_libraries(openavx_cli PRIVATE openavx Threads::Threads ${SYSTEM_LIBS})
    else()
        add_executable(openavx_cli
            tools/openavx_main.c
            tools/openavx_find.c
            tools/openavx_monitor.c
            tools/avx_audio_output.c
            tools/openavx_router.c
            tools/openavx_test_pattern.c
            tools/openavx_server.c
            tools/openavx_gateway.c
            tools/openavx_virtcam.c
            tools/openavx_tally.c
            tools/openavx_onvif.c
            tools/openavx_capture.c
            tools/openavx_test.c
            $<TARGET_OBJECTS:openavx_core>
        )
        target_link_libraries(openavx_cli PRIVATE Threads::Threads ${SYSTEM_LIBS})
        if(APPLE)
            target_sources(openavx_cli PRIVATE tools/openavx_capture_macos.m)
            target_link_libraries(openavx_cli PRIVATE
                "-framework VideoToolbox" "-framework CoreMedia"
                "-framework CoreVideo" "-framework CoreFoundation"
                "-framework CoreGraphics" "-framework AppKit"
                "-weak_framework ScreenCaptureKit"
            )
        endif()
    endif()
    set_target_properties(openavx_cli PROPERTIES
        OUTPUT_NAME "openavx"
    )
    if(WIN32)
        set(OPENAVX_RC_FILE_TYPE "VFT_APP")
        set(OPENAVX_RC_DESC "OpenAVX CLI Utilities")
        set(OPENAVX_RC_INTERNAL_NAME "openavx_cli")
        set(OPENAVX_RC_ORIGINAL_NAME "openavx.exe")
        set(OPENAVX_RC_ICON_LINE "1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/cmake/openavx.ico\"")
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openavx_version.rc.in"
            "${CMAKE_CURRENT_BINARY_DIR}/openavx_cli.rc"
            @ONLY
        )
        target_sources(openavx_cli PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/openavx_cli.rc")
    endif()
    target_include_directories(openavx_cli PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/tools
        ${CMAKE_CURRENT_SOURCE_DIR}/test/fixtures
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/pipewire/pipewire-0.3
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/pipewire/spa-0.2
    )

    # UNIX Build-tree binary symlinks for CLI subcommand entry points
    if(UNIX)
        add_custom_target(openavx_bin_symlinks ALL
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-find"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_find"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-monitor"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_monitor"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-router"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_router"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-test-pattern"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_test_pattern"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-discovery-server"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_discovery_server"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-gateway"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-web-gateway"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_web_gateway"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-virtcam"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_virtcam"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-tally"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_tally"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-onvif"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_onvif"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx-capture"
            COMMAND ${CMAKE_COMMAND} -E create_symlink openavx "${CMAKE_CURRENT_BINARY_DIR}/bin/openavx_capture"
            DEPENDS openavx_cli
        )
    endif()
endif()

# ------------------------------------------------------------------------------
# Verification Test Suites
# ------------------------------------------------------------------------------
option(BUILD_TESTING "Build OpenAVX automated test suites" ON)

if(BUILD_TESTING)
    enable_testing()

    set(OPENAVX_PUBLIC_API_TESTS
        openavx_api_v3_test
        openavx_cpp_test
        oavx_stream_test
        oavx_async_fd_test
        oavx_telemetry_test
        oavx_multiclient_test
        oavx_stream_rudp_test
    )

    macro(add_openavx_test test_name test_source)
        list(FIND OPENAVX_PUBLIC_API_TESTS "${test_name}" _is_pub_test)
        if(WIN32 OR NOT _is_pub_test EQUAL -1)
            add_executable(${test_name} ${test_source} ${ARGN})
            target_link_libraries(${test_name} PRIVATE openavx Threads::Threads ${SYSTEM_LIBS})
        else()
            add_executable(${test_name} ${test_source} ${ARGN} $<TARGET_OBJECTS:openavx_core>)
            target_link_libraries(${test_name} PRIVATE Threads::Threads ${SYSTEM_LIBS})
            if(APPLE)
                target_link_libraries(${test_name} PRIVATE
                    "-framework VideoToolbox" "-framework CoreMedia"
                    "-framework CoreVideo" "-framework CoreFoundation"
                )
            endif()
        endif()
        target_include_directories(${test_name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/tools
            ${CMAKE_CURRENT_SOURCE_DIR}/test/fixtures
            ${CMAKE_CURRENT_SOURCE_DIR}/third-party/monocypher
            ${CMAKE_CURRENT_SOURCE_DIR}/third-party/pipewire/pipewire-0.3
            ${CMAKE_CURRENT_SOURCE_DIR}/third-party/pipewire/spa-0.2
            ${CMAKE_CURRENT_SOURCE_DIR}/include/compat
        )
        if(NOT MSVC)
            target_compile_options(${test_name} PRIVATE -UNDEBUG)
        endif()
        add_test(NAME ${test_name}
            COMMAND ${test_name}
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        )
    endmacro()

    # 1. Foundation and loopback tests
    add_executable(openavx_stream_sender test/openavx_stream_sender.c)
    target_include_directories(openavx_stream_sender PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(openavx_stream_sender PRIVATE openavx Threads::Threads ${SYSTEM_LIBS})

    add_openavx_test(openavx_test test/openavx_test.c)
    add_openavx_test(openavx_loopback_test test/openavx_loopback_test.c)

    # 2. Codec and alpha verification
    add_openavx_test(openavx_speedhq_test test/openavx_speedhq_test.c)
    target_link_libraries(openavx_speedhq_test PRIVATE ${CMAKE_DL_LIBS})
    add_openavx_test(openavx_speedhq_alpha_test test/openavx_speedhq_alpha_test.c)
    add_openavx_test(openavx_compressed_loopback_test test/openavx_compressed_loopback_test.c)

    # 3. Discovery and networking
    add_openavx_test(openavx_discovery_udp_test test/openavx_discovery_udp_test.c)
    add_openavx_test(openavx_discovery_server_test test/openavx_discovery_server_test.c)
    add_openavx_test(openavx_mdns_discovery_test test/openavx_mdns_discovery_test.c)
    add_openavx_test(test_mdns_srv_port test/test_mdns_srv_port.c)

    # 4. Metadata, tally, routing, and color
    add_openavx_test(openavx_metadata_tally_test test/openavx_metadata_tally_test.c)
    add_openavx_test(openavx_alpha_color_test test/openavx_alpha_color_test.c)
    add_openavx_test(test_capture_color test/test_capture_color.c)
    target_include_directories(test_capture_color PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tools
        ${CMAKE_CURRENT_SOURCE_DIR}/third-party/pipewire/spa-0.2
    )
    add_openavx_test(openavx_routing_test test/openavx_routing_test.c)

    # 5. CLI tools verification
    add_openavx_test(openavx_monitor_test test/openavx_monitor_test.c)
    add_openavx_test(openavx_find_test test/openavx_find_test.c)
    add_openavx_test(openavx_test_pattern_test test/openavx_test_pattern_test.c)
    add_openavx_test(openavx_router_test test/openavx_router_test.c)
    add_openavx_test(openavx_gateway_test test/openavx_gateway_test.c)
    add_openavx_test(openavx_tally_test test/openavx_tally_test.c)
    if(BUILD_TOOLS AND UNIX)
        add_dependencies(openavx_monitor_test openavx_bin_symlinks)
        add_dependencies(openavx_find_test openavx_bin_symlinks)
        add_dependencies(openavx_gateway_test openavx_bin_symlinks)
        add_dependencies(openavx_tally_test openavx_bin_symlinks)
    endif()

    # 6. Advanced ecosystem tests
    add_openavx_test(openavx_api_v3_test test/openavx_api_v3_test.c)
    add_openavx_test(openavx_config_test test/openavx_config_test.c)
    add_openavx_test(openavx_platform_test test/openavx_platform_test.c)
    if(CMAKE_CXX_COMPILER_LOADED)
        add_openavx_test(openavx_cpp_test test/openavx_cpp_test.cpp)
        set_tests_properties(openavx_cpp_test PROPERTIES RUN_SERIAL TRUE)
    endif()
    add_openavx_test(openavx_bench test/openavx_bench.c)
    if(WIN32)
        add_executable(openavx_stream_bench test/openavx_stream_bench.c)
        target_link_libraries(openavx_stream_bench PRIVATE openavx Threads::Threads ${SYSTEM_LIBS})
    else()
        add_executable(openavx_stream_bench test/openavx_stream_bench.c $<TARGET_OBJECTS:openavx_core>)
        target_link_libraries(openavx_stream_bench PRIVATE Threads::Threads ${SYSTEM_LIBS})
        if(APPLE)
            target_link_libraries(openavx_stream_bench PRIVATE
                "-framework VideoToolbox" "-framework CoreMedia"
                "-framework CoreVideo" "-framework CoreFoundation"
            )
        endif()
    endif()
    target_include_directories(openavx_stream_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    add_openavx_test(openavx_audio_test test/openavx_audio_test.c)
    add_openavx_test(openavx_rtsp_test test/openavx_rtsp_test.c)
    add_openavx_test(openavx_onvif_test test/openavx_onvif_test.c)
    add_openavx_test(openavx_hdr_test test/openavx_hdr_test.c)
    add_openavx_test(openavx_framesync_util_test test/openavx_framesync_util_test.c)
    add_openavx_test(openavx_ptz_compat_test test/openavx_ptz_compat_test.c)
    add_openavx_test(oavx_stream_test test/oavx_stream_test.c)
    add_openavx_test(oavx_async_fd_test test/oavx_async_fd_test.c)
    add_openavx_test(oavx_telemetry_test test/oavx_telemetry_test.c)
    add_openavx_test(oavx_multiclient_test test/oavx_multiclient_test.c)
    add_openavx_test(openavx_multinic_test test/openavx_multinic_test.c)
    add_openavx_test(openavx_rudp_test test/openavx_rudp_test.c)
    add_openavx_test(openavx_fec_test test/openavx_fec_test.c)
    add_openavx_test(openavx_rate_control_test test/openavx_rate_control_test.c)
    add_openavx_test(openavx_relay_test test/openavx_relay_test.c)
    add_openavx_test(openavx_crypto_test test/openavx_crypto_test.c)
    add_openavx_test(openavx_v4l2_sink_test test/openavx_v4l2_sink_test.c)
    add_openavx_test(openavx_pipewire_sink_test test/openavx_pipewire_sink_test.c)
    add_openavx_test(openavx_virtcam_ipc_test test/openavx_virtcam_ipc_test.c)
    if(APPLE)
        add_openavx_test(openavx_dal_test test/openavx_dal_test.c src/avx_dal_plugin.c)
        set_tests_properties(openavx_dal_test PROPERTIES RUN_SERIAL TRUE)
    endif()
    if(WIN32 OR MINGW)
        add_library(openavx_dshow_filter SHARED
            src/avx_dshow_filter.c
            src/avx_dshow_sink.c
            src/avx_virtcam_ipc.c
            src/avx_log.c
        )
        set_target_properties(openavx_dshow_filter PROPERTIES PREFIX "")
        target_include_directories(openavx_dshow_filter PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_compile_definitions(openavx_dshow_filter PRIVATE OPENAVX_EXPORTS)
        target_link_libraries(openavx_dshow_filter PRIVATE ole32 oleaut32 uuid strmiids)
        add_openavx_test(openavx_dshow_test test/openavx_dshow_test.c)
        target_link_libraries(openavx_dshow_test PRIVATE ole32 oleaut32 uuid strmiids)
    endif()
    add_openavx_test(openavx_ipv6_test test/openavx_ipv6_test.c)
    add_openavx_test(openavx_congestion_test test/openavx_congestion_test.c)
    add_openavx_test(openavx_failover_test test/openavx_failover_test.c)
    add_openavx_test(oavx_stream_rudp_test test/oavx_stream_rudp_test.c)
    add_openavx_test(openavx_audio_codec_test test/openavx_audio_codec_test.c)
    add_openavx_test(openavx_rtsp_server_test test/openavx_rtsp_server_test.c)
    add_openavx_test(openavx_web_server_test test/openavx_web_server_test.c)
    add_openavx_test(openavx_video_decoder_test test/openavx_video_decoder_test.c)
    add_openavx_test(openavx_simulcast_test test/openavx_simulcast_test.c)

    # 7. Permanent 174M Fuzzing Corpus & Crash Artifact Regression Suite
    add_openavx_test(openavx_fuzz_regression_test test/openavx_fuzz_regression_test.c)
    target_compile_definitions(openavx_fuzz_regression_test PRIVATE OPENAVX_PROJECT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

    # 8. Socket Resilience, Signal Safety & Concurrency Audit Proof Suite
    add_openavx_test(openavx_socket_resilience_audit_test test/openavx_socket_resilience_audit_test.c)
    add_openavx_test(openavx_concurrency_audit_test test/openavx_concurrency_audit_test.c)
    add_openavx_test(openavx_simd_audit_test test/openavx_simd_audit_test.c)

    # 9. Extended Regression, Stress & Edge-Case Suite
    add_openavx_test(test_e2ee_v2_hammer test/test_e2ee_v2_hammer.c)
    add_openavx_test(test_fanout_pool_overflow test/test_fanout_pool_overflow.c)
    add_openavx_test(test_malformed_avxa test/test_malformed_avxa.c)
    add_openavx_test(test_hdr_10bit test/test_hdr_10bit.c)
    add_openavx_test(test_framesync_av_sync test/test_framesync_av_sync.c)
    add_openavx_test(test_adaptive_audio test/test_adaptive_audio.c)
    add_openavx_test(test_surround_and_rudp_audio test/test_surround_and_rudp_audio.c)
    add_openavx_test(test_util_edge_cases test/test_util_edge_cases.c)
    add_openavx_test(test_utils_and_jitter test/test_utils_and_jitter.c)
    add_openavx_test(test_video_edge_matrix test/test_video_edge_matrix.c)
    add_openavx_test(test_video_res_simulcast_fuzz test/test_video_res_simulcast_fuzz.c)
    add_openavx_test(test_speedhq_deep test/test_speedhq_deep.c)

    # Prevent network/socket contention during parallel ctest (-j)
    set_tests_properties(
        openavx_test
        openavx_loopback_test
        openavx_speedhq_alpha_test
        openavx_compressed_loopback_test
        openavx_discovery_udp_test
        openavx_discovery_server_test
        openavx_mdns_discovery_test
        test_mdns_srv_port
        openavx_metadata_tally_test
        openavx_alpha_color_test
        test_capture_color
        openavx_monitor_test
        openavx_find_test
        openavx_test_pattern_test
        openavx_router_test
        openavx_hdr_test
        openavx_framesync_util_test
        openavx_ptz_compat_test
        openavx_socket_resilience_audit_test
        openavx_concurrency_audit_test
        openavx_simd_audit_test
        oavx_stream_test
        oavx_stream_rudp_test
        openavx_rudp_test
        openavx_failover_test
        openavx_congestion_test
        openavx_multinic_test
        openavx_ipv6_test
        openavx_audio_codec_test
        openavx_rtsp_server_test
        openavx_web_server_test
        openavx_video_decoder_test
        openavx_fec_test
        openavx_rate_control_test
        openavx_simulcast_test
        openavx_relay_test
        openavx_crypto_test
        openavx_virtcam_ipc_test
        test_e2ee_v2_hammer
        test_fanout_pool_overflow
        test_malformed_avxa
        test_hdr_10bit
        test_framesync_av_sync
        test_adaptive_audio
        test_surround_and_rudp_audio
        test_video_edge_matrix
        test_video_res_simulcast_fuzz
        test_speedhq_deep
        PROPERTIES RUN_SERIAL TRUE
    )
endif()

# ------------------------------------------------------------------------------
# Benchmarks & Stress Harnesses (built when BUILD_BENCHMARKS is ON, not in ctest)
# ------------------------------------------------------------------------------
option(BUILD_BENCHMARKS "Build OpenAVX benchmark and stress harnesses" ON)

if(BUILD_BENCHMARKS)
    macro(add_openavx_benchmark bench_name bench_source)
        if(WIN32)
            add_executable(${bench_name} ${bench_source})
            target_link_libraries(${bench_name} PRIVATE openavx Threads::Threads ${SYSTEM_LIBS})
        else()
            add_executable(${bench_name} ${bench_source} $<TARGET_OBJECTS:openavx_core>)
            target_link_libraries(${bench_name} PRIVATE Threads::Threads ${SYSTEM_LIBS})
            if(APPLE)
                target_link_libraries(${bench_name} PRIVATE
                    "-framework VideoToolbox" "-framework CoreMedia"
                    "-framework CoreVideo" "-framework CoreFoundation"
                )
            endif()
        endif()
        target_include_directories(${bench_name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        )
    endmacro()

    add_openavx_benchmark(audio_bench_pipe benchmark/audio_bench_pipe.c)
    add_openavx_benchmark(test_shq_min benchmark/test_shq_min.c)
    add_openavx_benchmark(test_audio_latency benchmark/test_audio_latency.c)
    add_openavx_benchmark(test_video_latency_4k benchmark/test_video_latency_4k.c)
    add_openavx_benchmark(tsan_audio_stress benchmark/tsan_audio_stress.c)
    add_openavx_benchmark(tsan_video_stress benchmark/tsan_video_stress.c)
    add_openavx_benchmark(test_rudp_fec_rate_control benchmark/test_rudp_fec_rate_control.c)
    add_openavx_benchmark(test_netem_audio benchmark/test_netem_audio.c)
endif()

# ------------------------------------------------------------------------------
# libFuzzer Coverage-Guided Fuzzing Test Targets
# ------------------------------------------------------------------------------
option(ENABLE_FUZZING "Build LLVM libFuzzer security fuzz targets (requires Clang)" OFF)

if(ENABLE_FUZZING)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "libFuzzer requires Clang compiler (pass -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++)")
    endif()

    set(FUZZ_COMPILE_FLAGS "-fsanitize=fuzzer-no-link,address,undefined" "-g" "-O1" "-fno-omit-frame-pointer")
    set(FUZZ_LINK_FLAGS "-fsanitize=fuzzer,address,undefined")

    # Enable coverage-guidance instrumentation across the core library
    target_compile_options(openavx_core PRIVATE ${FUZZ_COMPILE_FLAGS})
    target_link_options(openavx PUBLIC "-fsanitize=fuzzer-no-link,address,undefined")

    macro(add_openavx_fuzz_target target_name target_source)
        add_executable(${target_name} ${target_source} ${ARGN} $<TARGET_OBJECTS:openavx_core>)
        target_include_directories(${target_name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        )
        target_compile_options(${target_name} PRIVATE ${FUZZ_COMPILE_FLAGS})
        target_link_options(${target_name} PRIVATE ${FUZZ_LINK_FLAGS})
        target_link_libraries(${target_name} PRIVATE Threads::Threads ${SYSTEM_LIBS})

        # Add 5-second sanity fuzz run to ctest when testing is enabled
        if(BUILD_TESTING)
            add_test(NAME ${target_name}
                COMMAND ${target_name} -max_total_time=5
            )
        endif()
    endmacro()

    add_openavx_fuzz_target(fuzz_rtsp_sps fuzz/fuzz_rtsp_sps.c)
    add_openavx_fuzz_target(fuzz_rtsp_demuxer fuzz/fuzz_rtsp_demuxer.c)
    add_openavx_fuzz_target(fuzz_speedhq fuzz/fuzz_speedhq.c)
    add_openavx_fuzz_target(fuzz_config fuzz/fuzz_config.c)
    add_openavx_fuzz_target(fuzz_hdr_xml fuzz/fuzz_hdr_xml.c)
    add_openavx_fuzz_target(fuzz_discovery_udp fuzz/fuzz_discovery_udp.c)
    add_openavx_fuzz_target(fuzz_audio_resampler fuzz/fuzz_audio_resampler.c)
    add_openavx_fuzz_target(fuzz_wire_packet fuzz/fuzz_wire_packet.c)
    add_openavx_fuzz_target(fuzz_audio_codec fuzz/fuzz_audio_codec.c)
    add_openavx_fuzz_target(fuzz_rtsp_packetizer fuzz/fuzz_rtsp_packetizer.c)
    add_openavx_fuzz_target(fuzz_fmp4_generator fuzz/fuzz_fmp4_generator.c)
endif()

# ------------------------------------------------------------------------------
# Packaging & Installation
# ------------------------------------------------------------------------------
install(TARGETS openavx
    EXPORT openavxTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

if(BUILD_TOOLS)
    install(TARGETS openavx_cli
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()

# Install public headers
install(FILES
    include/openavx.h
    include/openavx.hpp
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# Install JSON configuration schemas
install(FILES
    schema/v1.0.json
    DESTINATION ${CMAKE_INSTALL_DATADIR}/openavx/schema
)

# Install license, attribution notices, and README
install(FILES
    LICENSE
    EXCEPTION
    NOTICE
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/README.md")
    install(FILES README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md")
    install(FILES CHANGELOG.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
endif()

# Install pkg-config (.pc) specification
set(PREFIX "${CMAKE_INSTALL_PREFIX}")
set(LIBDIR "${CMAKE_INSTALL_FULL_LIBDIR}")
set(INCDIR "${CMAKE_INSTALL_FULL_INCLUDEDIR}")
set(VERSION "${PROJECT_VERSION}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/openavx.pc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/openavx.pc"
    @ONLY
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/openavx.pc"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig"
)

# UNIX Symlink aliases for CLI tools
if(UNIX)
    if(BUILD_TOOLS)
        install(CODE "
            macro(create_bin_symlink target link)
                execute_process(
                    COMMAND \${CMAKE_COMMAND} -E create_symlink \${target} \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/\${link}\"
                )
            endmacro()

            create_bin_symlink(openavx openavx-find)
            create_bin_symlink(openavx openavx_find)
            create_bin_symlink(openavx openavx-monitor)
            create_bin_symlink(openavx openavx_monitor)
            create_bin_symlink(openavx openavx-router)
            create_bin_symlink(openavx openavx_router)
            create_bin_symlink(openavx openavx-test-pattern)
            create_bin_symlink(openavx openavx_test_pattern)
            create_bin_symlink(openavx openavx-discovery-server)
            create_bin_symlink(openavx openavx_discovery_server)
            create_bin_symlink(openavx openavx-gateway)
            create_bin_symlink(openavx openavx_gateway)
            create_bin_symlink(openavx openavx-web-gateway)
            create_bin_symlink(openavx openavx_web_gateway)
            create_bin_symlink(openavx openavx-virtcam)
            create_bin_symlink(openavx openavx_virtcam)
            create_bin_symlink(openavx openavx-tally)
            create_bin_symlink(openavx openavx_tally)
            create_bin_symlink(openavx openavx-capture)
            create_bin_symlink(openavx openavx_capture)
        ")
    endif()
endif()

# CMake Package Export
install(EXPORT openavxTargets
    FILE openavxTargets.cmake
    NAMESPACE openavx::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/openavx
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/openavxConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openavxConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/openavxConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/openavx
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/openavxConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/openavxConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/openavx
)

# ------------------------------------------------------------------------------
# CPack Packaging Configuration (.deb, .rpm, .tar.gz)
# ------------------------------------------------------------------------------
set(CPACK_PACKAGE_NAME "openavx")
set(CPACK_PACKAGE_VENDOR "OpenAVX")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Open Audio-Video eXchange Library")
set(CPACK_PACKAGE_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${PROJECT_VERSION_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH ${PROJECT_VERSION_PATCH})
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_CONTACT "Saif Mukhtar <saifmukhtar@openavx.xyz>")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/saifmukhtar/openavx")

# Standard package filename convention: {project}-{version}-{os}-{arch}[-{variant}]
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(OPENAVX_OS "linux")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(OPENAVX_OS "macos")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(OPENAVX_OS "windows")
else()
    string(TOLOWER "${CMAKE_SYSTEM_NAME}" OPENAVX_OS)
endif()

if(APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES "arm64" AND CMAKE_OSX_ARCHITECTURES MATCHES "x86_64")
    set(OPENAVX_ARCH "universal")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64|x64)$")
    set(OPENAVX_ARCH "x86_64")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    set(OPENAVX_ARCH "arm64")
else()
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" OPENAVX_ARCH)
endif()

if(NOT CPACK_PACKAGE_FILE_NAME)
    set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${OPENAVX_FULL_VERSION}-${OPENAVX_OS}-${OPENAVX_ARCH}")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CPACK_GENERATOR "TGZ;DEB;RPM")
    if(OPENAVX_VERSION_PRERELEASE)
        string(REGEX REPLACE "[^A-Za-z0-9.+~]" "." _openavx_rpm_pre "${OPENAVX_VERSION_PRERELEASE}")
        set(CPACK_DEBIAN_PACKAGE_VERSION "${PROJECT_VERSION}~${OPENAVX_VERSION_PRERELEASE}")
        set(CPACK_RPM_PACKAGE_RELEASE "0.1.${_openavx_rpm_pre}")
    endif()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/cpack/postinst" "#!/bin/sh\nset -e\nif command -v ldconfig >/dev/null 2>&1; then\n    ldconfig\nfi\n")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/cpack/postrm" "#!/bin/sh\nset -e\nif command -v ldconfig >/dev/null 2>&1; then\n    ldconfig\nfi\n")
    file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/cpack/postinst" "${CMAKE_CURRENT_BINARY_DIR}/cpack/postrm"
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
        "${CMAKE_CURRENT_BINARY_DIR}/cpack/postinst;${CMAKE_CURRENT_BINARY_DIR}/cpack/postrm")
    set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE "${CMAKE_CURRENT_BINARY_DIR}/cpack/postinst")
    set(CPACK_RPM_POST_UNINSTALL_SCRIPT_FILE "${CMAKE_CURRENT_BINARY_DIR}/cpack/postrm")
elseif(WIN32)
    set(OPENAVX_WINDOWS_FFMPEG_DIR "" CACHE PATH "Optional directory of Windows FFmpeg DLLs to bundle")
    include(InstallRequiredSystemLibraries)
    set(CPACK_GENERATOR "ZIP;NSIS")
    set(CPACK_PACKAGE_INSTALL_DIRECTORY "OpenAVX")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/EXCEPTION" _openavx_exception_txt)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" _openavx_license_txt)
    set(_openavx_win_license_combined
        "${_openavx_exception_txt}\n\n========================================================================\n\n${_openavx_license_txt}")
    if(OPENAVX_WINDOWS_FFMPEG_DIR AND EXISTS "${OPENAVX_WINDOWS_FFMPEG_DIR}")
        file(GLOB _openavx_win_ffmpeg_dlls "${OPENAVX_WINDOWS_FFMPEG_DIR}/*.dll")
        if(_openavx_win_ffmpeg_dlls)
            install(FILES ${_openavx_win_ffmpeg_dlls} DESTINATION ${CMAKE_INSTALL_BINDIR})
        endif()
        file(GLOB _openavx_win_licenses "${OPENAVX_WINDOWS_FFMPEG_DIR}/*-LICENSE.txt")
        list(SORT _openavx_win_licenses)
        foreach(_openavx_lic_file IN LISTS _openavx_win_licenses)
            install(FILES "${_openavx_lic_file}" DESTINATION ${CMAKE_INSTALL_DOCDIR})
            file(READ "${_openavx_lic_file}" _openavx_extra_license_txt)
            set(_openavx_win_license_combined
                "${_openavx_win_license_combined}\n\n========================================================================\n\n${_openavx_extra_license_txt}")
        endforeach()
    endif()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/cpack/LICENSE_WINDOWS.txt" "${_openavx_win_license_combined}")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_BINARY_DIR}/cpack/LICENSE_WINDOWS.txt")
    set(CPACK_NSIS_DISPLAY_NAME "OpenAVX")
    set(CPACK_NSIS_PACKAGE_NAME "OpenAVX")
    set(CPACK_NSIS_MODIFY_PATH ON)
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_MUI_ICON "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openavx.ico")
    set(CPACK_NSIS_MUI_UNIICON "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openavx.ico")
    set(CPACK_NSIS_INSTALLED_ICON_NAME "bin\\\\openavx.exe")
    set(CPACK_NSIS_URL_INFO_ABOUT "https://github.com/saifmukhtar/openavx")
    set(CPACK_NSIS_HELP_LINK "https://github.com/saifmukhtar/openavx")
    set(CPACK_NSIS_CONTACT "Saif Mukhtar <saifmukhtar@openavx.xyz>")
    file(COPY "${CMAKE_ROOT}/Modules/Internal/CPack/NSIS.template.in"
        DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/cpack")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/cpack/NSIS.InstallOptions.ini.in"
"[Settings]
NumFields=5

[Field 1]
Type=label
Text=Choose how to add @CPACK_PACKAGE_NAME@ to the system PATH:
Left=0
Right=-1
Top=0
Bottom=20

[Field 2]
Type=radiobutton
Text=Do not add @CPACK_PACKAGE_NAME@ to the system PATH
Left=0
Right=-1
Top=20
Bottom=30
State=0

[Field 3]
Type=radiobutton
Text=Add @CPACK_PACKAGE_NAME@ to the system PATH for all users
Left=0
Right=-1
Top=30
Bottom=40
State=1

[Field 4]
Type=radiobutton
Text=Add @CPACK_PACKAGE_NAME@ to the system PATH for current user
Left=0
Right=-1
Top=40
Bottom=50
State=0

[Field 5]
Type=CheckBox
Text=Create @CPACK_PACKAGE_NAME@ Desktop Icon
Left=0
Right=-1
Top=70
Bottom=80
State=0
")
    set(CPACK_MODULE_PATH "${CMAKE_CURRENT_BINARY_DIR}/cpack")
elseif(APPLE)
    set(CPACK_GENERATOR "TGZ;productbuild")
else()
    set(CPACK_GENERATOR "TGZ")
endif()
set(CPACK_SOURCE_GENERATOR "TGZ;TXZ")

include(CPack)

# Changelog

All notable changes to **OpenAVX** are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- **Public API/ABI Stability & Compile-Time Version Macros**:
  - Added `OPENAVX_VERSION_MAJOR`, `OPENAVX_VERSION_MINOR`, `OPENAVX_VERSION_PATCH`, `OPENAVX_VERSION_STRING`, `OPENAVX_VERSION_HEX`, and `OPENAVX_VERSION_CHECK(maj, min, pat)` to `include/openavx.h`, verified against CMake `PROJECT_VERSION` at configure time.
  - Added `struct_size` + `oavx_stream_config_init()` and trailing `reserved[32]` ABI padding across public `oavx_*` structs (`oavx_stream_config_t`, `oavx_video_frame_t`, `oavx_audio_frame_t`, `oavx_wire_profile_t`).
  - Added `passphrase` parameter parity for native E2EE (`X25519 + XChaCha20-Poly1305`) to the C++11 RAII `oavx::Stream` wrapper in `include/openavx.hpp`.
- **Web Preview & Camera Protocols**:
  - Added Opus audio track support in the embedded HTTP fMP4 web preview server (`src/avx_web.c`).
  - Hardened ONVIF Profile S/T (Media1 & Media2) discovery/PTZ and RTSP 1.0 + RTP engine.

### Changed
- **Strict Public / Private API Split**:
  - Installed headers (`install(FILES ...)`) now ship only `include/openavx.h` and `include/openavx.hpp`; internal `avx_*.h` subsystem headers remain in-tree.
  - Restricted `openavx.map` to export only the public `oavx_*` ABI (`libopenavx.so`), while `openavx_cli` and internal unit tests link against `openavx_core` (`OBJECT` library on POSIX/macOS).
  - Moved internal `oavx_log_write` and legacy global `oavx_speedhq_{set,get}_quality` declarations out of `openavx.h` into `include/avx_internal.h`.
  - Fixed standalone `-std=c99` / `-std=c++11` header cleanliness across `include/avx_platform.h` and `include/openavx.hpp`.

### Fixed
- **SpeedHQ High-Frequency 1-px Desync & Attenuation (#26)**:
  - Fixed 4-bit `EOB` bitstream desync in `decode_single_block_c99` (`src/avx_speedhq.c`) when AC coefficient `63` is non-zero, and clamped `ESCAPE` levels to `[-2048, 2047]`.
  - Added orthonormal $\sqrt{2}$ basis normalization (`256, 355, 301, 201, 71`) to `k = 1..7` in both `FDCT` and `IDCT` across Scalar, AVX2, and NEON (`src/avx_simd.c`).
- **Audio Jitter-Buffer Drift Slewing (#22)**:
  - Replaced 2-tap linear interpolation in `avx_audio_jitter_pull` (`src/avx_audio.c`) with a 256-phase, 16-tap Kaiser-windowed sinc interpolator (`beta = 6.0`) plus a zero-overhead direct-copy fast path at integer phase, eliminating high-frequency roll-off on `44.1 -> 48 kHz` streams.

## [0.2.2] - 2026-11-25

### Fixed
- **Windows Networking & Port Allocation**:
  - Use `SO_EXCLUSIVEADDRUSE` on Windows TCP server listeners in `src/avx_socket.c` (`avx_socket_set_server_bind_opts`) instead of `SO_REUSEADDR`, preventing port hijacking across co-located transmitters and restoring dynamic port fallback.
  - Added socket receive timeouts and Win32 socket initialization (`WSAStartup`) / POSIX compat macro fallbacks (`S_ISREG`, `S_ISDIR`, `strcasecmp`) for MSVC.
- **Windows DirectShow, QPC Timer & Portability**:
  - Fixed MSVC `C2375` linkage conflict in `src/avx_dshow_filter.c` using `#pragma comment(linker, "/EXPORT:...")`.
  - Fixed 64-bit `QueryPerformanceCounter` multiplication overflow in `avx_time_ns()` and replaced hardcoded `/tmp` paths with `GetTempPathA()` in `openavx_config_test`.
  - Resolved MSVC Media Foundation, rate control, audio, and SIMD export/linkage issues across tests.
- **macOS & Linux Headless Portability**:
  - Resolved macOS BSD socket / VideoToolbox compatibility and CoreMediaIO DAL struct alignment, plus headless ALSA teardown segfault on Linux.
- **CI & Test Suite Hardening**:
  - Updated `is_emulated_cpu()` in `test/openavx_simd_audit_test.c` to detect `qemu-aarch64` (`CPU implementer: 0x00`) inside `linux/arm64` Docker Buildx containers.
  - Fixed stall-detection and backup-connection sequencing in `test/openavx_failover_test.c` and added CTest timeouts to prevent runner deadlocks.

### Changed
- **Documentation**:
  - Refined `README.md` with an Architecture & CLI overview, minimal C99 library example, accurate multi-platform tarball/GHCR Docker instructions, expanded feature list, Contributing section, and Star History.

## [0.2.1] - 2026-11-24

### Fixed
- **Windows MSVC Compatibility**:
  - Replaced POSIX `<strings.h>` with portable `#include <string.h>` across network and pipeline subsystems.
  - Replaced direct `<pthread.h>` in `src/avx_simd.c` with native Win32 `InitOnceExecuteOnce`.
  - Guarded GCC `__attribute__((target("avx2,fma")))` syntax behind `AVX_TARGET_AVX2` macro for MSVC `cl.exe`.
  - Harmonized `OPENAVX_API` DLL export linkage for `avx_router_get_source` in `include/avx_internal.h`.
- **macOS CoreMediaIO & Timing Portability**:
  - Aligned `CMIOHardwarePlugInInterface` structure members with Apple's native CoreMediaIO SDK (including `DAL_ObjectShow` returning `void`, `DAL_DeviceSuspend`, and `DAL_DeviceResume`).
  - Added portable `nanosleep` fallback for `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)` on macOS and Windows in `test/openavx_stream_bench.c`.
- **CI Test Suite Hardening**:
  - Relaxed real-time client decimation timeouts and thresholds in `oavx_multiclient_test` and `openavx_congestion_test` for shared virtual-CPU runner environments.
  - Added binary search fallback in `openavx_monitor_test` to support headless CTest execution directories.

## [0.2.0] - 2026-11-24

### Added
- **Tri-Platform Virtual Camera Suite**:
  - Linux: Native user-space PipeWire virtual camera sink (`src/avx_pipewire_sink.c`) and V4L2 loopback sink (`src/avx_v4l2_sink.c`).
  - Windows: DirectShow in-process COM virtual camera filter (`src/avx_dshow_filter.c`, `src/avx_dshow_sink.c`) exposing `IBaseFilter`, `IPin`, `IAMStreamConfig`, `IKsPropertySet`, and self-registration COM exports.
  - macOS: CoreMediaIO DAL hardware plug-in (`src/avx_dal_plugin.c`, `src/avx_dal_sink.c`) exposing `CMIOHardwarePlugInInterface`.
  - Cross-platform shared memory ring buffer IPC (`src/avx_virtcam_ipc.c`).
  - `openavx virtcam` CLI with `doctor`, `install`, and embedded HTTP/WebSocket web receiver (`--web 8080`) bridging smartphone cameras into desktop virtual cameras.
- **WAN Transport, RUDP & Pro-Grade Resilience**:
  - SMPTE ST 2022-1 2D XOR Forward Error Correction (FEC) engine for packet recovery over lossy links.
  - Reliable UDP (RUDP) with selective NACK retransmission, dynamic NACK pacing, live RTT telemetry, and BDP queue expansion.
  - Hybrid GCC/BBR adaptive bitrate (ABR) and dynamic FEC rate controller.
  - Centralized WAN discovery and UDP relay server with STUN reflection.
- **End-to-End Encryption (E2EE)**:
  - Native ChaCha20-Poly1305 / XChaCha20 stream encryption with Blake2b key derivation for zero-latency encrypted broadcast links.
- **Pro Audio Engine (Up to 32 Channels)**:
  - 16 and 32-channel pro-audio matrix transport across TCP, RUDP, and IMA ADPCM.
  - Audio channel matrix routing, broadcast Lt/Rt downmixing, and 5.1 surround upmixing.
- **Hardware Video Codecs & Simulcast**:
  - Hardware encoder backends and auto-detection: NVIDIA NVENC, Intel QSV, AMD AMF on Linux/Windows, and Apple VideoToolbox on macOS.
  - On-demand lazy hardware simulcast and dynamic in-flight codec re-negotiation.
  - Native 10-bit `P216` video decoder pipeline with automatic Annex-B / AVCC length-prefix conversion.
- **Live Broadcast Tally & Control**:
  - Tally Command & Control API with Server-Sent Events (SSE) and REST streaming (`openavx tally`).
  - Program (red), Preview (green), and Recording (amber) live tally states with smartphone browser border feedback.
- **Native RFC 2326 RTSP / RTP Subsystem**:
  - Clean-break native implementation of RFC 2326 RTSP 1.0 client/server and RFC 3550/6184/7798/9584 RTP packetization/demuxing (`src/avx_rtsp.c`, `include/avx_rtsp.h`).
- **Alpine Linux & musl Distribution Support**:
  - Full CI build & test container workflow (`alpine:3.20`) and release packaging job generating `openavx-${VERSION}-linux-x86_64-musl.tar.gz`.
  - Configured POSIX thread stack sizes in receiver workers to accommodate musl's default 128KB stack limit.
- **Packaging Standardization & CLI Symlinks**:
  - Standardized cross-platform artifact naming formula to `{project}-{version}-{os}-{arch}[-{variant}].{ext}` with canonical `x86_64` architecture tokens.
  - Added missing `openavx-virtcam` and `openavx-tally` convenience symlinks to CMake install and CPack packaging targets.
- **C99 Portability Compliance**:
  - Refactored 64-bit discrete audio channel mask (`OAVX_AUDIO_MASK_DISCRETE`) to a macro for ISO C99 `-Wpedantic` compliance.
- **Licensing, Attribution & Contributor Governance**:
  - Relicensed project under **GNU AGPLv3 with Section 7 Linking Exception** (`AGPL-3.0-or-later WITH Classpath-exception-2.0`).
  - Established Contributor License Agreement ([`CLA.md`](CLA.md)) with comprehensive multi-tier sublicensing and dual-licensing rights.
  - Integrated automated GitHub Actions CLA Assistant bot ([`.github/workflows/cla.yml`](.github/workflows/cla.yml)) with isolated `cla-signatures` branch storage.
  - Standardized SPDX and Copyright headers across 100% of native source, header, test, and fuzz files.
  - Formalized upstream attribution for FFmpeg SpeedHQ under `LGPL-2.1-or-later` in [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).
  - Uniform `.clang-format` configuration for C99/C++11.
  - Expanded test suite to 54 CTest test targets with 100% pass rate.

### Changed
- Segregated third-party dependencies and platform fallbacks into dedicated `third-party/` directories (`third-party/monocypher/`, `third-party/pipewire/`, `third-party/proprietary/cmio/`).
- Refactored transmitter pipeline into modular companion files (`avx_send_aux.c`, `avx_send_profiles.c`, `avx_send_client.c`).
- Optimized SpeedHQ codec with parallel slice threading and reciprocal fixed-point quantization.
- Expanded WebSocket and HTTP ingress buffer to 16KB for high-framerate smartphone video streaming.

## [0.1.0] - 2026-11-11 (Initial Testing Preview)

> Note: Early `v0.1.0` testing release (not production-ready; API and wire behavior may evolve prior to `1.0.0`).

### Added
- Native C99 library (`libopenavx`) and header-only C++11 RAII wrapper ([`include/openavx.h`](include/openavx.h), [`include/openavx.hpp`](include/openavx.hpp)).
- Zero-dependency IPv4 mDNS/DNS-SD discovery, unicast registry fallback, and standalone TCP discovery server daemon.
- Low-latency TCP framing and fragmented UDP / RUDP selective-NACK transport.
- Standalone C99 SpeedHQ (`SHQ0`–`SHQ5`, `SHQ7`, `SHQ9`, `UYVA`) codecs plus optional runtime `dlopen()` H.264/HEVC/AV1 RTSP decode and Opus audio codec support.
- Runtime-dispatched x86_64 AVX2/FMA and ARM NEON color/alpha/DCT kernels with scalar C99 fallbacks, HDR `<oavx_color_info>` XML metadata, 10-bit `V210`/`P216` packing, and audio resampling/BS.775-3 downmixing.
- Clock-decoupled `avx_framesync`, crosspoint matrix router with tally feedback, HTTP/1.1 fMP4 web preview, and RTSP/RTP bridge.
- Public logging controls in `openavx.h` (`oavx_log_level_e`, `oavx_log_callback_t`, `oavx_set_log_level`, `oavx_get_log_level`, `oavx_set_log_callback`, `oavx_log_write`) backed by [`src/avx_log.c`](src/avx_log.c).
- Unified `openavx` CLI (`find`, `monitor`, `route`, `pattern`, `gateway`, `server`) with shared banners, `stdout`/`stderr` separation, POSIX TTY color gating, live status tickers, `-q`/`--quiet` support, compatibility symlinks, 43 CTest targets, and 11 libFuzzer harnesses.
- Multi-OS CI workflow (`ubuntu-22.04`, `macos-15`, `windows-2025`), multi-platform release automation, issue/PR templates, and governance docs (`SECURITY.md`, `MAINTAINERS.md`, `CODE_OF_CONDUCT.md`, `.github/CODEOWNERS`).

# Changelog

All notable changes to **OpenAVX** are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.5.2] - 2026-12-11

### Added
- **CLI Diagnostic & Loopback Self-Test (`openavx test`, `#59`):**
  - Added `openavx test` to report detected hardware/software video and audio codec backends and run autonomous TCP/RUDP/E2EE v2 loopback diagnostics.
- **Cross-Platform One-Line Installers (`get.openavx.xyz`):**
  - Replaced `distribution/install.sh` with `distribution/openavx.sh` (interactive arrow-key menu, distro/arch/libc detection, `OPENAVX_PREFIX` support, pinned release GPG key verification, `--uninstall` with `install-manifest.txt`, `--alpha`/`--beta`/`--rc` channels, Arch `.pkg.tar.zst` support, and CMake/Make source fallback).
  - Added `distribution/openavx.ps1` for Windows (`https://get.openavx.xyz/win`) with SHA-256 verification, silent `/S` or GUI NSIS install modes, `--uninstall`, `--alpha`/`--beta`/`--rc` channels, automatic `PATH` setup, and CMake source fallback.
- **Self-Contained Windows Bundles & FFmpeg 9.x Support:**
  - Bundled Windows MSVC runtime DLLs, FFmpeg shared codec DLLs (`avcodec`/`avutil`/`swresample`), and `libopus 1.6.1` (`opus.dll`) with combined licenses into Windows `.exe` and `.zip` release packages.
  - Added FFmpeg 9.x (`libavcodec 63` / `libavutil 61`) runtime probing across Linux, macOS, and Windows in `avx_video_avcodec.c` and `avx_audio_codec.c`.
- **Native Prerelease Versioning & Minimal Library `Makefile` (`#61`):**
  - Added `OPENAVX_VERSION_PRERELEASE` support in `CMakeLists.txt`, `include/avx_internal.h`, and `release.yml` (including `.deb` `~prerelease` and `.rpm` `0.1.<prerelease>` formatting), and bumped base version to `0.5.2`.
  - Converted root `Makefile` to a minimal library-only build (`make -j`) and added Arch Linux `.pkg.tar.zst` builds with detached GPG signing (`SHA256SUMS.asc`, `openavx.asc`, `.sig`).

### Changed
- **Release Workflow, CI Hardening & Documentation Polish (`#60`):**
  - Decoupled Linux package builds from the `release` environment so `workflow_dispatch` on `main` tests all platform builds, while `-alpha`/`-beta`/`-rc` tags publish as GitHub prereleases and skip Homebrew tap updates.
  - Added multi-OS ASan/UBSan/TSan pre-checks, GCC `-Werror` hardening flags, `cppcheck`, and 20-minute CI timeouts.
  - Rewrote `README.md`, restructured `BENCHMARK.md`, renamed `DERIVATION.md` to `ARCHITECTURE.md`, and updated community docs, issue templates, and `saifmukhtar@openavx.xyz` contact email.

### Fixed
- **Concurrency Races, Windows Packaging & Android Guard (`#59`, `#60`, `#61`):**
  - Fixed TSan data races across `avx_send`, `avx_recv`, `avx_send_client`, `avx_wire`, VideoToolbox callback, and concurrency audit tests.
  - Fixed Windows NSIS default install directory (`OpenAVX`), NSIS `PATH` radiobutton layout, and `openavx.ps1` menu redraw / `-UseBasicParsing` / `Refresh-SessionPath` order.
  - Guarded POSIX `shm_open`/`shm_unlink` on Android in `avx_virtcam_ipc.c`.

## [0.5.1] - 2026-12-07

### Added
- **CLI System Summary & Codec Backend Listing (`openavx`, `openavx --codecs`):**
  - Bare `openavx` (`openavx.exe`) now prints version, copyright, license, platform/SIMD, and runtime codec status and exits `0`.
  - Added `openavx --codecs` (`-c`) to list all detected video/audio codec backends and mark the active selection.
- **Universal Installer, Alpine `musl`, Homebrew Bottles & Arch `PKGBUILD`:**
  - Added `distribution/install.sh` (prefers `.deb`/`.rpm` on Linux, `brew` on macOS when available, and `.tar.gz` with `SHA256SUMS` verification).
  - Added `linux-x86_64-musl.tar.gz` and `linux-arm64-musl.tar.gz` release builds in `release.yml`.
  - Added `build-homebrew-bottles` in `release.yml` to publish pre-built bottles to `saifmukhtar/homebrew-openavx` Releases.
  - Added `distribution/aur/PKGBUILD` and `.SRCINFO` for Arch Linux, plus OpenAVX logo assets in `assets/` and `README.md`.

### Changed
- **Improved Windows Installation:**
  - Included the AGPLv3 linking `EXCEPTION` above `LICENSE` on the Windows NSIS installer license screen.
  - Defaulted the Windows NSIS installer to adding OpenAVX to `PATH` for all users (with an option for the current user), removing the "do not add to PATH" option.

### Fixed
- **Windows DLL Export:** Exported `avx_video_avcodec_list_candidates` with `OPENAVX_API` in `include/avx_video_codec.h`.

## [0.5.0] - 2026-12-07

### Added
- **10-bit HDR Capture & Hardware Decode (`#50`, `#51`):**
  - Added 10-bit `P010`-to-`P216` screen/video capture and HEVC routing (`#50`).
  - Added 10-bit `P010`-to-`P216` decoded output across VideoToolbox, MediaFoundation, and V4L2 hardware decoders (`#51`).
- **Native Linux ARM64 CI & Release Packaging (`#55`):**
  - Added `ubuntu-22.04-arm` to `ci.yml` and `release.yml` for native ARM64 testing and `.deb`/`.rpm`/`.tar.gz` packages.
- **Windows NSIS Installer, VersionInfo & Icon:**
  - Switched Windows releases to an NSIS `.exe` installer with automatic `PATH` registration (`CPACK_NSIS_MODIFY_PATH`).
  - Added `cmake/openavx_version.rc.in` (`VS_VERSION_INFO`) for `openavx.dll` and `openavx.exe`, plus `cmake/openavx.ico`.
- **Homebrew Tap & Release Automation:**
  - Created `saifmukhtar/homebrew-openavx`, updated `distribution/homebrew/openavx.rb` with `v0.4.1` SHA-256, and added `update-homebrew` to `release.yml`.
- **Installed Docs & Funding Manifest (`#53`):**
  - Installed `LICENSE`, `EXCEPTION`, `NOTICE`, `README.md`, and `CHANGELOG.md` to `${CMAKE_INSTALL_DOCDIR}`, and added `.well-known/funding-manifest-urls`.

### Changed
- **Codebase Formatting & CI Enforcement (`#54`):**
  - Formatted the codebase with `clang-format` (aligned with Ubuntu 22.04 `clang-format-14`) and added `clang-format --dry-run --Werror` to `ci.yml`.
- **Linux `.deb`/`.rpm` & RPATH Polish:**
  - Enabled `CPACK_DEBIAN_PACKAGE_SHLIBDEPS`, added `ldconfig` `postinst`/`postrm` scripts for `.deb` and `.rpm`, and set `$ORIGIN/../lib` (`@loader_path/../lib` on macOS) `CMAKE_INSTALL_RPATH`.
- **CI Runner Consolidation (`#55`):**
  - Consolidated Linux hygiene, sanitizers, MSan, and Alpine `musl` into `linux-checks`, added `ccache` to `cmake-matrix`, and added `--timeout 90` to `release.yml` `ctest` runs.

### Fixed
- **Capture Colorimetry & Win32 WASAPI Recovery (`#49`, `#52`):**
  - Attached `color_transfer`, `color_matrix`, and `color_primaries` metadata during capture (`#49`), and recovered Win32 WASAPI loopback on sleep/wake and device changes (`#52`).
- **mDNS SRV Port Parsing (`#48`):**
  - Parsed DNS RR boundaries properly in mDNS SRV port resolution (`#48`).
- **CI Test Determinism (`#56`):**
  - Replaced blind sleeps with `oavx_stream_get_connection_count` readiness polling in `openavx_video_decoder_test` and `openavx_audio_codec_test`, added RUDP send retries, expanded VideoToolbox warmup frames, and converted `openavx_simd_audit_test` `B-2` speedup `< 2.0x` to `WARN` while keeping strict bitwise parity.

## [0.4.1] - 2026-12-03

### Added
- **Wayland ScreenCast Support (`openavx capture`):**
  - Added `xdg-desktop-portal` (D-Bus) + PipeWire screen capture backend for Linux Wayland sessions in `tools/openavx_capture.c` via runtime `dlopen` (`libdbus-1.so.3` + `libpipewire-0.3.so.0`), with automatic fallback to X11 `XShm`.

## [0.4.0] - 2026-12-02

### Added
- **Cross-Platform Screen & Audio Capture CLI (`openavx capture`)**:
  - Added lightweight screen and system/mic audio capture sender with Linux, Windows, and macOS backends (`#42`).
- **HDR Color Metadata**:
  - Exposed `color_transfer`, `color_matrix`, and `color_primaries` fields on `oavx_video_frame_t`.
- **CI & Static Analysis**:
  - Added MemorySanitizer (MSan) CI verification and manual Coverity Scan GitHub Actions workflow (`coverity.yml`).

### Fixed
- **Hardware Codec Negotiation**:
  - Preferred hardware encoders first (`AV1 > HEVC > H.264`) and respected explicit codec/bitrate caps (`#43`).
- **Coverity Scan Hardening (0 Outstanding Defects)**:
  - Fixed HTTP 431 mutex deadlock (`CID 1690860`) and WebSocket 64-bit `payload_len` wraparound heap-buffer-overflow (`CID 1690848`) in `avx_web_server_worker` (`#44`).
  - Fixed `avx_audio_codec_has_opus()` premature `probed = true` race (`CID 1690923`, `CID 1690892`) and `openavx_tally` 32-bit `hold_sec * 1000` overflow (`CID 1690803`) (`#44`).
  - Zero-initialized `avx_color_info_t` in `oavx_pipeline.c` (`CID 1691180`), added `ftell <= 0` guard in `audio_bench_pipe.c` (`CID 1691179`), and moved `openavx_virtcam` sink/server checks inside `ctx->lock` (`CID 1691178`).

## [0.3.0] - 2026-11-30

### Added
- **Public API/ABI Stability & Compile-Time Version Macros**:
  - Added `OPENAVX_VERSION_MAJOR`, `OPENAVX_VERSION_MINOR`, `OPENAVX_VERSION_PATCH`, `OPENAVX_VERSION_STRING`, `OPENAVX_VERSION_HEX`, and `OPENAVX_VERSION_CHECK(maj, min, pat)` to `include/openavx.h`, verified against CMake `PROJECT_VERSION` at configure time.
  - Added `struct_size` + `oavx_stream_config_init()` and trailing `reserved[32]` ABI padding across public `oavx_*` structs (`oavx_stream_config_t`, `oavx_video_frame_t`, `oavx_audio_frame_t`, `oavx_wire_profile_t`).
  - Added `passphrase` parameter parity for native E2EE (`X25519 + XChaCha20-Poly1305`) to the C++11 RAII `oavx::Stream` wrapper in `include/openavx.hpp`.
  - Added concise docstrings across public APIs in `include/openavx.h`.
- **End-to-End Encryption v2 (E2EE v2)**:
  - Implemented `X25519 + XChaCha20-Poly1305` with optional PSK across TCP and RUDP transports (`#33`, `#34`).
- **Audio & Video Codec / Transport Enhancements**:
  - Added runtime `libavcodec` AAC-LC audio decoding with ADTS framing and Opus RTSP audio decode.
  - Added `FLT_INTERLEAVED`, `S16_INTERLEAVED`, and `S32_INTERLEAVED` audio input support on send (`#10`).
  - Enabled `AVX_AUDIO_RESAMPLE_SINC` in `avx_framesync` (`#19`).
- **Web Preview & Camera Protocols**:
  - Added Opus audio track support in the embedded HTTP fMP4 web preview server (`src/avx_web.c`, `#37`).
  - Hardened ONVIF Profile S/T (Media1 & Media2) CLI/discovery/PTZ and RTSP 1.0 + PCMU gateway/monitor/virtcam ingest (`#35`, `#36`).
- **Regression Tests & Portable Benchmark Suite**:
  - Added 12 portable regression, E2EE, HDR, framesync, adaptive-audio, and fuzz tests in `test/`.
  - Added portable `benchmark/` suite (`test_audio_latency`, `test_video_latency_4k`, `test_rudp_fec_rate_control`, `test_netem_audio`, `tsan_audio_stress`, `tsan_video_stress`, `audio_bench_pipe`, `test_shq_min`) and refreshed `BENCHMARK.md` with Release and `tc netem` packet-loss results.

### Changed
- **Strict Public / Private API Split**:
  - Installed headers (`install(FILES ...)`) now ship only `include/openavx.h` and `include/openavx.hpp`; internal `avx_*.h` subsystem headers remain in-tree.
  - Restricted `openavx.map` to export only the public `oavx_*` ABI (`libopenavx.so`), while `openavx_cli` and internal unit tests link against `openavx_core` (`OBJECT` library on POSIX/macOS).
  - Moved internal `oavx_log_write` and legacy global `oavx_speedhq_{set,get}_quality` declarations out of `openavx.h` into `include/avx_internal.h`.
  - Fixed standalone `-std=c99` / `-std=c++11` header cleanliness across `include/avx_platform.h` and `include/openavx.hpp`.

### Fixed
- **10-bit HDR & Separate-Plane `P216`/`PA16` Encoding**:
  - Fixed out-of-bounds read in `src/avx_video_avcodec.c` 8-bit `YUV420P` fallback when `P216`/`PA16` `planes[0]` and `planes[1]` are separate allocations, and fixed `V210` partial blocks, 10-bit HEVC/AV01 encode, and dynamic RUDP fragments (`#25`).
- **Interlaced Video & Row Strides**:
  - Extended `AVXV` wire header to 40 bytes with flags to preserve `scan_type` (`#30`), fixed `avcodec` BGRA padded row stride (`#31`, `#32`), and fixed BT.709 color matrix (`#8`).
- **SpeedHQ High-Frequency 1-px Desync & Attenuation (#26)**:
  - Fixed 4-bit `EOB` bitstream desync in `decode_single_block_c99` (`src/avx_speedhq.c`) when AC coefficient `63` is non-zero, and clamped `ESCAPE` levels to `[-2048, 2047]`.
  - Added orthonormal $\sqrt{2}$ basis normalization (`256, 355, 301, 201, 71`) to `k = 1..7` in both `FDCT` and `IDCT` across Scalar, AVX2, and NEON (`src/avx_simd.c`).
- **Audio Jitter-Buffer, Bounds & Adaptive Compression**:
  - Replaced 2-tap linear interpolation in `avx_audio_jitter_pull` (`src/avx_audio.c`) with a 256-phase, 16-tap Kaiser-windowed sinc interpolator (`beta = 6.0`) plus a zero-overhead direct-copy fast path at integer phase (`#22`).
  - Enforced `AVXA` wire bounds and NaN/Inf clamping in converters (`#21`), refreshed client `congestion_level` in adaptive audio send (`#15`), and derived RUDP E2EE key from sender handshake name (`#17`).
- **RUDP, Discovery & Concurrency**:
  - Honored `timeout_ms == 0` in RUDP for non-blocking framesync drain (`#28`).
  - Fixed 5 TSan data races in sender lifecycle, client teardown, and config init (`#13`), plus mDNS discovery race and macOS DAL plugin E2E cleanup.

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
  - Formalized upstream attribution for FFmpeg SpeedHQ under `LGPL-2.1-or-later` in [`NOTICE`](NOTICE).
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

[Unreleased]: https://github.com/saifmukhtar/openavx/compare/v0.5.2...HEAD
[0.5.2]: https://github.com/saifmukhtar/openavx/compare/v0.5.1...v0.5.2
[0.5.1]: https://github.com/saifmukhtar/openavx/compare/v0.5.0...v0.5.1
[0.5.0]: https://github.com/saifmukhtar/openavx/compare/v0.4.1...v0.5.0
[0.4.1]: https://github.com/saifmukhtar/openavx/compare/v0.4.0...v0.4.1
[0.4.0]: https://github.com/saifmukhtar/openavx/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/saifmukhtar/openavx/compare/v0.2.2...v0.3.0
[0.2.2]: https://github.com/saifmukhtar/openavx/compare/v0.2.1...v0.2.2
[0.2.1]: https://github.com/saifmukhtar/openavx/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/saifmukhtar/openavx/releases/tag/v0.2.0

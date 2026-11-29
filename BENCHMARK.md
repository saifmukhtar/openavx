<!--
SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
Copyright (c) 2026 Saif Mukhtar
-->

# OpenAVX Performance & Benchmark Specification

This document details empirical benchmarks and performance characteristics for **OpenAVX (Open Audio-Video eXchange)**. All data presented in this document was directly measured on physical hardware running native binaries; no numbers are estimated or synthetic.

---

## 1. Test Rig & Methodology

* **Processor**: `11th Gen Intel(R) Core(TM) i5-11400H @ 2.70GHz` (6 physical cores, 12 logical threads), `x86_64`
* **Operating System**: `Ultramarine Linux 44 (Plasma Edition)` (Linux Kernel `7.3.3-200.fc44.x86_64`)
* **Active SIMD Target**: Hand-vectorized `AVX2 + FMA` vector kernels (ARM64 targets compile equivalent `<arm_neon.h>` vector kernels automatically)
* **Compiler**: `GCC 16.2.1` (`-O3 -DNDEBUG`, `CMAKE_BUILD_TYPE=Release`)
* **Bitwise Verification**: 100% bitwise parity verified against scalar C99 references (`openavx_simd_audit_test` and `openavx_bench`).
* **Cache Isolation**: Full-frame codec tests employ multi-frame cold buffer rings exceeding L3 CPU cache size (16 frames for 1080p, 8 frames for 4K) to prevent synthetic L1/L2 cache pre-warming.

---

## 2. SIMD Vectorization & Pixel Throughput

Measured via `./build/bin/openavx_bench`. Evaluates raw color space conversion, channel swapping, alpha blending, and discrete cosine transform (DCT) performance against scalar C99 reference code.

### 2.1 Video Frame Color Transforms & Compositing

| Operation | Workload / Resolution | Scalar C99 | SIMD (AVX2+FMA) | Speedup | SIMD Frame Time | SIMD Memory Throughput |
|---|---|---:|---:|---:|---:|---:|
| `UYVY -> RGBA` | 1080p Full HD (2.07 MP) | 28.7 FPS | 276.1 FPS | **9.61x** | 3.62 ms | 3.20 GB/s |
| `UYVY -> BGRA` | 1080p Full HD (2.07 MP) | 28.6 FPS | 270.3 FPS | **9.45x** | 3.70 ms | 3.13 GB/s |
| `RGBA -> UYVY` | 1080p Full HD (2.07 MP) | 68.7 FPS | 307.0 FPS | **4.47x** | 3.26 ms | 3.56 GB/s |
| `BGRA -> UYVY` | 1080p Full HD (2.07 MP) | 74.5 FPS | 330.0 FPS | **4.43x** | 3.03 ms | 3.82 GB/s |
| `RGBA <-> BGRA Swap` | 1080p Full HD (2.07 MP) | 601.8 FPS | 586.6 FPS | **0.97x** | 1.70 ms | 9.06 GB/s |
| `RGBA Alpha Blend` | 1080p Full HD (2.07 MP) | 64.9 FPS | 290.0 FPS | **4.47x** | 3.45 ms | 6.72 GB/s |
| `UYVY -> RGBA` | 4K Ultra HD (8.29 MP) | 7.3 FPS | 69.1 FPS | **9.51x** | 14.48 ms | 3.20 GB/s |
| `UYVY -> BGRA` | 4K Ultra HD (8.29 MP) | 7.4 FPS | 68.7 FPS | **9.29x** | 14.55 ms | 3.18 GB/s |
| `RGBA -> UYVY` | 4K Ultra HD (8.29 MP) | 17.9 FPS | 84.0 FPS | **4.71x** | 11.90 ms | 3.90 GB/s |
| `BGRA -> UYVY` | 4K Ultra HD (8.29 MP) | 18.0 FPS | 80.0 FPS | **4.44x** | 12.50 ms | 3.71 GB/s |
| `RGBA <-> BGRA Swap` | 4K Ultra HD (8.29 MP) | 122.4 FPS | 121.1 FPS | **0.99x** | 8.26 ms | 7.49 GB/s |
| `RGBA Alpha Blend` | 4K Ultra HD (8.29 MP) | 16.6 FPS | 68.5 FPS | **4.12x** | 14.60 ms | 6.35 GB/s |

### 2.2 SpeedHQ-2 Discrete Cosine Transform (8x8 Blocks)

Each 1080p video frame consists of 65,280 blocks ($8 \times 8$ coefficients).

| Operation | Block Count | Scalar C99 | SIMD (AVX2+FMA) | Speedup | Latency / Block | 1080p Frame Time |
|---|---|---:|---:|---:|---:|---:|
| `SpeedHQ-2 Forward DCT` | 65,280 blocks (1080p) | 5.17 Mblocks/s | 9.54 Mblocks/s | **1.84x** | 104.8 ns | 6.84 ms |
| `SpeedHQ-2 Inverse DCT` | 65,280 blocks (1080p) | 2.82 Mblocks/s | 9.00 Mblocks/s | **3.19x** | 111.1 ns | 7.25 ms |

---

## 3. Audio Digital Signal Processing (DSP)

Measured via `./build/bin/openavx_bench`. Evaluates sample rate conversion (resampling) and broadcast multi-channel downmixing across 48 kHz 32-bit floating-point planar audio buffers.

### 3.1 Sample Rate Conversion (Resampling: 48 kHz $\to$ 44.1 kHz)

| Algorithm / Filter Mode | Audio Specification | Throughput | Time / 1 sec Audio | Real-Time Factor |
|---|---|---:|---:|---:|
| **Linear Interpolation** | 2-point low-overhead | **74.72 MSamples/s** | 0.64 ms | **1,556.6x Real-Time** |
| **Cubic Catmull-Rom** | 4-point broadcast spline | **61.16 MSamples/s** | 0.78 ms | **1,274.2x Real-Time** |
| **Windowed Blackman Sinc** | 32-point studio master grade | **15.77 MSamples/s** | 3.04 ms | **328.6x Real-Time** |

### 3.2 Broadcast Multi-Channel Downmixing

Evaluates ITU-R BS.775 and ATSC A/52 compliant downmixing across multi-channel surround tracks (48,000 frames per channel = 1.0 second):

| Downmix Configuration | Channel Mapping | Processing Throughput | Memory Bandwidth | Execution Time | Real-Time Factor |
|---|---|---:|---:|---:|---:|
| **7.1 Surround $\to$ Stereo** | 8 ch $\to$ 2 ch (BS.775) | **1,421.45 MSamples/s** | 5.30 GB/s | 0.270 ms | **3,701.7x Real-Time** |
| **5.1 Surround $\to$ Stereo** | 6 ch $\to$ 2 ch (BS.775) | **3,369.80 MSamples/s** | 12.55 GB/s | 0.085 ms | **11,700.7x Real-Time** |
| **5.1 Surround $\to$ Lt/Rt Matrix** | 6 ch $\to$ 2 ch (Dolby ProLogic) | **3,949.33 MSamples/s** | 14.71 GB/s | 0.073 ms | **13,713.0x Real-Time** |
| **Quadraphonic $\to$ Stereo** | 4 ch $\to$ 2 ch | **790.15 MSamples/s** | 2.94 GB/s | 0.243 ms | **4,115.4x Real-Time** |
| **Stereo $\to$ Mono** | 2 ch $\to$ 1 ch | **736.22 MSamples/s** | 2.74 GB/s | 0.130 ms | **7,669.0x Real-Time** |

---

## 4. Network Reliability & Cryptographic Security

Measured via `./build/bin/openavx_bench`. Evaluates SMPTE ST 2022-1 2D XOR Forward Error Correction (FEC) and native XChaCha20-Poly1305 End-to-End Encryption (E2EE).

### 4.1 SMPTE ST 2022-1 2D XOR Forward Error Correction (FEC)

Evaluates parity generation and iterative matrix reconstruction on blocks of 50 fragments ($D=10, L=5$), 1,316 bytes per fragment (65.8 KB media block):

| Operation | Matrix Configuration | Processing Throughput | Latency / 50-Packet Block | Unit Latency |
|---|---|---:|---:|---:|
| **1D Column Parity Generation** | $D=10, L=5$ (10 parity packets) | **8.08 GB/s** | 7.58 $\mu$s | 151.61 ns / fragment |
| **2D Column + Row Parity Generation** | $D=10, L=5$ (15 parity packets) | **3.82 GB/s** | 16.02 $\mu$s | 320.46 ns / fragment |
| **2D Packet Reconstruction** | 10% Burst Packet Loss (5 lost) | **100% Recovery** | 8.85 $\mu$s / block | **1.77 $\mu$s / recovered packet** |

### 4.2 Native End-to-End Encryption (XChaCha20-Poly1305 AEAD)

Evaluates authenticated cipher throughput on standard 1,376-byte media fragments with 32-byte authenticated additional data (AD):

| Cryptographic Operation | Packet Payload Size | Cipher Throughput | Latency / Packet | Packet Processing Rate |
|---|---|---:|---:|---:|
| **XChaCha20-Poly1305 Encrypt** | 1,376 bytes | **0.12 GB/s** | 10.64 $\mu$s | **93.95 Kpkts/sec** |
| **XChaCha20-Poly1305 Decrypt + MAC Auth** | 1,376 bytes | **0.11 GB/s** | 11.62 $\mu$s | **86.05 Kpkts/sec** |

---

## 5. Full-Frame SpeedHQ-2 Codec Throughput

Measured via `./build/bin/openavx_stream_bench --layer 1`. Evaluates cold multi-frame ring buffers rotating through RAM exceeding CPU L3 cache capacity:

| Workload | Quality Profile | Encode Rate | Encode Wall Time | Decode Rate | Decode Wall Time | Compressed Frame Size | Compression Ratio | Wire Bitrate @ 60 FPS |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| **1080p UYVY** | `Q=96` (Studio High) | **43.8 FPS** | 22.82 ms | **109.5 FPS** | 9.13 ms | 477.3 KB | **8.5 : 1** | **234.6 Mbps** |
| **1080p UYVY** | `Q=50` (Balanced) | **100.5 FPS** | 9.95 ms | **262.2 FPS** | 3.81 ms | 102.0 KB | **39.7 : 1** | **50.1 Mbps** |
| **4K UYVY** | `Q=96` (Studio High) | **11.4 FPS** | 87.62 ms | **22.9 FPS** | 43.74 ms | 1840.4 KB | **8.8 : 1** | **904.6 Mbps** |
| **4K UYVY** | `Q=50` (Balanced) | **26.8 FPS** | 37.29 ms | **58.6 FPS** | 17.07 ms | 370.1 KB | **43.8 : 1** | **181.9 Mbps** |

---

## 6. Real-World Pipeline Socket Latency & Wire Bandwidth

Measured via `./build/bin/openavx_stream_bench --layer 2`. Evaluates end-to-end transmit over local loopback (`127.0.0.1`), socket serialization, transport framing, receive decoding, and delivery with synchronous 48 kHz stereo audio:

| Pipeline Scenario | Delivery Rate | Wire Bandwidth | Drops | CPU Load | Jitter | Latency P50 | Latency P95 | Latency P99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **1080p60 Uncompressed (Raw)** | **60.3 FPS** | 2,002.2 Mbps | **0** | 24% | 0.43 ms | **3.29 ms** | 3.92 ms | 6.09 ms |
| **1080p60 UYVY -> BGRA (SIMD)** | **60.3 FPS** | 2,002.8 Mbps | **0** | 25% | 0.29 ms | **3.36 ms** | 3.90 ms | 6.86 ms |
| **1080p60 SpeedHQ-2 -> BGRA (Codec)** | **60.0 FPS** | **52.1 Mbps** | **0** | 326% | 0.65 ms | **15.86 ms** | 21.27 ms | 53.19 ms |
| **4K60 Uncompressed (Raw)** | **60.1 FPS** | 7,980.8 Mbps | **0** | 83% | 1.44 ms | **11.49 ms** | 14.00 ms | 28.78 ms |
| **1080p Raw Line-Rate Burst** | **336.3 FPS** | **11,926.8 Mbps** | 118 | 206% | 13.81 ms | **11.44 ms** | 17.10 ms | 18.21 ms |
| **1080p SpeedHQ-2 Burst** | **87.4 FPS** | **75.9 Mbps** | **0** | 457% | 5.81 ms | **24.79 ms** | 29.13 ms | 30.14 ms |

---

## 7. Multi-Viewer Fanout & Slow-Client Isolation

Measured via `./build/bin/openavx_stream_bench --layer 4`. Evaluates one sender broadcasting simultaneously to multiple independent receivers over TCP sockets:

| Fanout Scenario | Concurrent Viewers | Receiver Delivery | Wire Bandwidth | CPU Load | Dropped Frames |
|---|---:|---:|---:|---:|---:|
| **1080p60 SpeedHQ-2** | 1 Client | 60.0 FPS | 52.1 Mbps | 347% | 0 |
| **1080p60 SpeedHQ-2** | 2 Clients | 59.8 FPS | 103.9 Mbps | 401% | 0 |
| **1080p60 SpeedHQ-2** | 4 Clients | 59.5 FPS | 206.7 Mbps | 630% | 0 |
| **1080p60 SpeedHQ-2** | 8 Clients | 52.7 FPS | 366.0 Mbps | 937% | 0 |
| **Slow-Client Isolation Proof** | **3 Fast + 1 Stalled** | **59.7 FPS (Fast)** | 198.5 Mbps | 503% | **0 on Fast Clients** |

> **Non-blocking Client Isolation**: When one receiver freezes or halts socket read operations, OpenAVX's per-client ring buffer drops packets destined for the stalled client without blocking or lagging any of the other concurrent viewers.

---

## 8. End-to-End Audio Loopback & Algorithmic Delay

Measured via `./build/bin/test_audio_latency` ([benchmark/test_audio_latency.c](benchmark/test_audio_latency.c)). Evaluates 400 loopback frames (960 samples / 20 ms @ 48 kHz S16) across TCP and RUDP (plain and E2EE), plus algorithmic delay using a `1.0f` Dirac impulse at sample `9600`.

### 8.1 End-to-End Audio Loopback Latency (960f / 20ms @ 48kHz S16)

| Pipeline | Samples (`n`) | P50 | P95 | P99 | Max |
|---|---:|---:|---:|---:|---:|
| `TCP_2CH_RAW_AVXA` | 400 | 270.8 $\mu$s | 350.1 $\mu$s | 395.3 $\mu$s | 583.1 $\mu$s |
| `TCP_2CH_OPUS_AVXO` | 400 | 926.7 $\mu$s | 1,177.3 $\mu$s | 1,467.2 $\mu$s | 1,550.9 $\mu$s |
| `TCP_16CH_ADPCM_AVXO` | 400 | 847.1 $\mu$s | 1,016.8 $\mu$s | 1,117.9 $\mu$s | 1,194.4 $\mu$s |
| `RUDP_2CH_RAW` | 400 | 257.5 $\mu$s | 363.8 $\mu$s | 415.0 $\mu$s | 441.9 $\mu$s |
| `RUDP_2CH_E2EE_RAW` | 400 | 284.2 $\mu$s | 399.7 $\mu$s | 476.9 $\mu$s | 1,499.3 $\mu$s |
| `RUDP_2CH_E2EE_OPUS` | 400 | 856.6 $\mu$s | 1,097.9 $\mu$s | 1,172.4 $\mu$s | 1,251.5 $\mu$s |

### 8.2 Impulse / Algorithmic Delay (Silence + `1.0f` Dirac Impulse)

| Pipeline | Peak Amplitude | Output Sample | Expected Sample | Algorithmic Lag |
|---|---:|---:|---:|---:|
| `IMPULSE_TCP_RAW` | 1.000 | 9600 | 9600 | +0.0 samples (+0.00 ms) |
| `IMPULSE_TCP_OPUS` | 0.828 | 9912 | 9600 | +312.0 samples (+6.50 ms) |
| `IMPULSE_FRAMESYNC_48K` | 0.656 | 9600 | 9600 | +0.0 samples (+0.00 ms) |
| `IMPULSE_FRAMESYNC_44_48K` | 0.693 | 9600 | 9600 | +0.0 samples (+0.00 ms) |

---

## 9. 1080p & 4K (`3840x2160`) Video Streaming Latency

Measured via `./build/bin/test_video_latency_4k` ([benchmark/test_video_latency_4k.c](benchmark/test_video_latency_4k.c)) over local loopback (`127.0.0.1`) across SpeedHQ-2, H.264, HEVC, and 10-bit `P216` pipelines.

### 9.1 1080p (`1920x1080`) End-to-End Video Loopback Latency

| Pipeline | Frames (`n`) | P50 | P95 | P99 | Max | FPS |
|---|---:|---:|---:|---:|---:|---:|
| `TCP_1080P_UYVY_RAW` | 27 / 50 | 91.43 ms | 119.75 ms | 127.72 ms | 127.72 ms | 32.1 |
| `TCP_1080P_BGRA_RAW` | 16 / 50 | 238.18 ms | 277.13 ms | 277.13 ms | 277.13 ms | 18.6 |
| `TCP_1080P_SHQ2` | 40 / 40 | 24.91 ms | 27.15 ms | 27.87 ms | 27.87 ms | 25.1 |
| `TCP_1080P_H264` | 40 / 40 | 29.07 ms | 33.78 ms | 34.30 ms | 34.30 ms | 29.2 |
| `TCP_1080P_HEVC` | 40 / 40 | 32.41 ms | 41.71 ms | 44.58 ms | 44.58 ms | 29.3 |
| `RUDP_1080P_H264` | 40 / 40 | 28.87 ms | 36.16 ms | 36.70 ms | 36.70 ms | 29.1 |
| `RUDP_E2EE_1080P_H264` | 40 / 40 | 31.82 ms | 53.81 ms | 53.92 ms | 53.92 ms | 28.9 |
| `RUDP_E2EE_1080P_SHQ2` | 40 / 40 | 26.86 ms | 31.48 ms | 31.85 ms | 31.85 ms | 24.4 |

### 9.2 4K (`3840x2160`) Stress & Large-Frame RUDP

| Pipeline | Frames (`n`) | P50 | P95 | P99 | Max | FPS | Notes |
|---|---:|---:|---:|---:|---:|---:|---|
| `TCP_4K_H264` | 15 / 15 | 209.59 ms | 280.74 ms | 280.74 ms | 280.74 ms | 14.2 | |
| `TCP_4K_HEVC_10BIT` (`P216`) | 15 / 15 | 120.47 ms | 288.15 ms | 288.15 ms | 288.15 ms | 6.3 | True 10-bit 4K `P216` roundtrip |
| `TCP_4K_SHQ2` | 15 / 15 | 89.67 ms | 98.85 ms | 98.85 ms | 98.85 ms | 9.7 | |
| `RUDP_4K_H264` | 15 / 15 | 226.19 ms | 317.04 ms | 317.04 ms | 317.04 ms | 15.1 | |
| `RUDP_4K_UYVY_16MB` | 1 / 5 | 439.38 ms | 439.38 ms | 439.38 ms | 439.38 ms | 2.3 | `16.59 MB` uncompressed frame |
| `RUDP_4K_BGRA_33MB` | 0 / 5 | — | — | — | — | — | `33.18 MB` exceeds `16 MiB` RX buffer cap |

---

## 10. Packet Loss, 2D FEC Recovery & Rate Control (`tc netem`)

Measured on Linux via `unshare -Urn` + `tc qdisc netem` using `./build/bin/test_rudp_fec_rate_control` ([benchmark/test_rudp_fec_rate_control.c](benchmark/test_rudp_fec_rate_control.c)) and `./build/bin/test_netem_audio` ([benchmark/test_netem_audio.c](benchmark/test_netem_audio.c)).

### 10.1 Raw RUDP Fragmentation + 2D XOR FEC (`D=10, L=5`)

| Profile | Case | FEC | Frames (Exact) | Retransmitted | Recovered | SRTT |
|---|---|---:|---:|---:|---:|---:|
| **Baseline** | `RUDP_350KB_NO_FEC` | OFF | 25 / 25 (`25`) | 0 | 0 | 12 ms |
| | `RUDP_350KB_2D_FEC` | ON | 25 / 25 (`25`) | 0 | 0 | 13 ms |
| | `RUDP_1.2MB_NO_FEC` | OFF | 20 / 20 (`20`) | 0 | 0 | 14 ms |
| | `RUDP_1.2MB_2D_FEC` | ON | 20 / 20 (`20`) | 0 | 0 | 17 ms |
| **`10ms +- 5ms, 5% loss`** | `RUDP_350KB_NO_FEC` | OFF | 25 / 25 (`25`) | 1,256 | 1,239 | 30 ms |
| | `RUDP_350KB_2D_FEC` | ON | 25 / 25 (`25`) | 1,261 | 2,248 | 30 ms |
| | `RUDP_1.2MB_NO_FEC` | OFF | 14 / 20 (`14`) | 1,652 | 1,741 | 33 ms |
| | `RUDP_1.2MB_2D_FEC` | ON | **20 / 20 (`20`)** | 1,456 | 3,703 | 35 ms |
| **`15ms +- 10ms, 15% burst`** | `RUDP_350KB_NO_FEC` | OFF | 25 / 25 (`25`) | 689 | 671 | 46 ms |
| | `RUDP_350KB_2D_FEC` | ON | 25 / 25 (`25`) | **556** | 1,557 | 43 ms |
| | `RUDP_1.2MB_NO_FEC` | OFF | 14 / 20 (`14`) | 1,253 | 1,242 | 42 ms |
| | `RUDP_1.2MB_2D_FEC` | ON | **20 / 20 (`20`)** | **539** | 3,222 | 46 ms |

### 10.2 Video Rate Control & Audio Delivery Under `tc netem`

| Profile | Stream | Sent / Recv / Decoded | Congestion Level | Bitrate | FPS |
|---|---|---:|---:|---:|---:|
| **Baseline** | `RUDP_1080P_H264` | 90 / 90 / 90 | 0 | 0.07 Mbps | 22.9 |
| | `RUDP_720P_SHQ2` | 60 / 59 / 59 | 0 | 7.32 Mbps | 25.4 |
| **`10ms +- 5ms, 5% loss`** | `RUDP_1080P_H264` | 90 / 81 / 81 | 1 | 0.04 Mbps | 14.1 |
| | `RUDP_720P_SHQ2` | 60 / 31 / 31 | 2 | 3.54 Mbps | 12.5 |
| **`15ms +- 10ms, 15% burst`** | `RUDP_1080P_H264` | 90 / 30 / 30 | 1 | 0.03 Mbps | 11.2 |
| | `RUDP_720P_SHQ2` | 60 / 31 / 31 | 2 | 3.58 Mbps | 12.6 |

| Profile | Audio Stream | Sent / Recv | Delivery | RMS | Max Step | NaN |
|---|---|---:|---:|---:|---:|---:|
| **Baseline** | `RUDP_RAW` | 120 / 120 | 100.0% | 0.3536 | 0.0288 | 0 |
| | `RUDP_OPUS` | 120 / 119 | 99.2% | 0.3473 | 0.0291 | 0 |
| | `RUDP_E2EE_OPUS` | 120 / 119 | 99.2% | 0.3473 | 0.0291 | 0 |
| | `TCP_OPUS` | 120 / 120 | 100.0% | 0.3527 | 0.0313 | 0 |
| **`10ms +- 5ms, 5% loss`** | `RUDP_RAW` | 120 / 119 | 99.2% | 0.3535 | 0.0288 | 0 |
| | `RUDP_OPUS` | 120 / 119 | 99.2% | 0.3473 | 0.0291 | 0 |
| | `RUDP_E2EE_OPUS` | 120 / 119 | 99.2% | 0.3473 | 0.0291 | 0 |
| | `TCP_OPUS` | 120 / 120 | 100.0% | 0.3527 | 0.0313 | 0 |

### 10.3 Stress Ceiling Sweep (20%–30% Uniform Loss, `15ms +- 10ms`)

Identifies the combined 2D FEC (`D=10, L=5`) + RUDP NACK breaking point when `tc netem` drops media, parity, and NACK packets alike:

| Profile | Case | FEC | Frames (Exact) | Retransmitted | Recovered | SRTT |
|---|---|---:|---:|---:|---:|---:|
| **`15ms +- 10ms, 20% loss`** | `RUDP_350KB_NO_FEC` | OFF | 4 / 25 (`4`) | 2,269 | 2,238 | 40 ms |
| | `RUDP_350KB_2D_FEC` | ON | **15 / 25 (`15`)** | 2,273 | 2,907 | 44 ms |
| | `RUDP_1.2MB_NO_FEC` | OFF | 0 / 20 (`0`) | 1,724 | 1,874 | 41 ms |
| | `RUDP_1.2MB_2D_FEC` | ON | 0 / 20 (`0`) | 2,025 | 3,821 | 40 ms |
| **`15ms +- 10ms, 25% loss`** | `RUDP_350KB_NO_FEC` | OFF | 1 / 25 (`1`) | 2,278 | 2,264 | 44 ms |
| | `RUDP_350KB_2D_FEC` | ON | **10 / 25 (`10`)** | 2,220 | 2,925 | 35 ms |
| | `RUDP_1.2MB_NO_FEC` | OFF | 0 / 20 (`0`) | 2,234 | 2,011 | 45 ms |
| | `RUDP_1.2MB_2D_FEC` | ON | 0 / 20 (`0`) | 1,863 | 3,550 | 45 ms |
| **`15ms +- 10ms, 30% loss`** | `RUDP_350KB_NO_FEC` | OFF | 0 / 25 (`0`) | 2,380 | 2,217 | 38 ms |
| | `RUDP_350KB_2D_FEC` | ON | **1 / 25 (`1`)** | 1,609 | 2,425 | 43 ms |
| | `RUDP_1.2MB_NO_FEC` | OFF | 0 / 20 (`0`) | 1,834 | 1,695 | 48 ms |
| | `RUDP_1.2MB_2D_FEC` | ON | 0 / 20 (`0`) | 1,484 | 2,865 | 42 ms |

---

## 11. How to Reproduce

All benchmarks can be built and run on Linux, macOS, or Windows (see [benchmark/README.md](benchmark/README.md) for standalone harness details):

```bash
# 1. Build OpenAVX with Release optimizations
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

# 2. Run the SIMD, Audio DSP, and FEC micro-benchmarks
./build/bin/openavx_bench

# 3. Run the Full-Frame Codec cold-cache benchmark
./build/bin/openavx_stream_bench --layer 1

# 4. Run the Real Socket Single-Stream latency benchmark
./build/bin/openavx_stream_bench --layer 2

# 5. Run the Transport comparison (TCP vs RUDP)
./build/bin/openavx_stream_bench --layer 3

# 6. Run the Multi-Viewer Fanout & Slow-Client Isolation benchmark
./build/bin/openavx_stream_bench --layer 4

# 7. Run all stream benchmark layers in quick validation mode
./build/bin/openavx_stream_bench --quick --all

# 8. Run the End-to-End Audio and 1080p/4K Video latency benchmarks
./build/bin/test_audio_latency
./build/bin/test_video_latency_4k
```

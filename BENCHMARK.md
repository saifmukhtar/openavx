<!--
SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
Copyright (c) 2026 Saif Mukhtar
-->

# OpenAVX Benchmarks

Empirical measurements from physical hardware running native Release binaries (`no estimated or synthetic numbers`).

---

## 1. Summary & Key Takeaways

| Area | Headline Result (Raw Measured) | Conclusion |
|---|---|---|
| **1080p60 Video Loopback** | **3.29 ms** P50 raw (`2,002.2 Mbps`), **15.86 ms** P50 SpeedHQ-2 (`52.1 Mbps`, `0` drops) | Sub-frame uncompressed transport; SpeedHQ-2 cuts wire bandwidth **38x** while holding 60.0 FPS. |
| **48 kHz Audio Loopback** | **257.5 us** P50 (`RUDP_2CH_RAW`), **284.2 us** P50 with E2EE (`+26.7 us`) | Sub-millisecond audio transport; XChaCha20-Poly1305 encryption adds ~27 us. |
| **Multi-Viewer Fanout** | **4 clients @ 59.5 FPS** (`0` drops); **3 fast + 1 stalled @ 59.7 FPS** (`0` fast-client drops) | Stalled receivers drop only their own ring-buffer frames without blocking fast viewers. |
| **Packet-Loss Recovery (2D FEC)** | **20 / 20** 1.2 MB frames under `15ms +- 10ms, 15% burst` (`14 / 20` without FEC); retransmits cut **57%** (`1,253 -> 539`) | 2D XOR FEC (`D=10, L=5`) recovers 100% of frames up to 15% burst loss; breaking point starts at **>= 20% uniform loss**. |
| **SIMD Color Conversion** | `UYVY -> RGBA` 1080p: **276.1 FPS** (`3.62 ms`, `3.20 GB/s`) vs. **28.7 FPS** scalar | AVX2+FMA delivers up to **9.61x** speedup with bitwise parity against scalar C99. |
| **SpeedHQ-2 Cold-Cache Codec** | 1080p `Q=50`: **100.5 FPS** encode / **262.2 FPS** decode (`50.1 Mbps` @ 60 FPS) | Real-time 1080p60+ software encode/decode without GPU hardware. |

---

## 2. Test Environment

* **CPU:** `11th Gen Intel(R) Core(TM) i5-11400H @ 2.70GHz` (6 cores / 12 threads, `x86_64`)
* **OS:** `Ultramarine Linux 44 (Plasma Edition)` (Linux Kernel `7.3.3-200.fc44.x86_64`)
* **Compiler & Flags:** `GCC 16.2.1`, `-O3 -DNDEBUG` (`CMAKE_BUILD_TYPE=Release`), active `AVX2 + FMA` SIMD (`<arm_neon.h>` on ARM64)
* **Parity & Cache Rules:** 100% bitwise parity verified against scalar C99 (`openavx_simd_audit_test`, `openavx_bench`); full-frame codec tests use cold ring buffers exceeding L3 cache (16 frames at 1080p, 8 frames at 4K).

---

## 3. End-to-End Streaming Latency

### 3.1 Pipeline Socket Latency & Wire Bandwidth (`openavx_stream_bench --layer 2`)

Evaluates end-to-end transmit over `127.0.0.1` (framing, transport, decode, and synchronous 48 kHz stereo audio):

| Pipeline Scenario | Delivery Rate | Wire Bandwidth | Drops | CPU Load | Jitter | Latency P50 | Latency P95 | Latency P99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| **1080p60 Uncompressed (Raw)** | **60.3 FPS** | 2,002.2 Mbps | **0** | 24% | 0.43 ms | **3.29 ms** | 3.92 ms | 6.09 ms |
| **1080p60 UYVY -> BGRA (SIMD)** | **60.3 FPS** | 2,002.8 Mbps | **0** | 25% | 0.29 ms | **3.36 ms** | 3.90 ms | 6.86 ms |
| **1080p60 SpeedHQ-2 -> BGRA (Codec)** | **60.0 FPS** | **52.1 Mbps** | **0** | 326% | 0.65 ms | **15.86 ms** | 21.27 ms | 53.19 ms |
| **4K60 Uncompressed (Raw)** | **60.1 FPS** | 7,980.8 Mbps | **0** | 83% | 1.44 ms | **11.49 ms** | 14.00 ms | 28.78 ms |
| **1080p Raw Line-Rate Burst** | **336.3 FPS** | **11,926.8 Mbps** | 118 | 206% | 13.81 ms | **11.44 ms** | 17.10 ms | 18.21 ms |
| **1080p SpeedHQ-2 Burst** | **87.4 FPS** | **75.9 Mbps** | **0** | 457% | 5.81 ms | **24.79 ms** | 29.13 ms | 30.14 ms |

> **Takeaway:** Uncompressed 1080p60 holds `3.29 ms` median latency at `24%` CPU (`~2.0 Gbps` wire). SpeedHQ-2 drops wire bandwidth to `52.1 Mbps` at `15.86 ms` P50 (`0` drops).

### 3.2 End-to-End Audio Loopback & Algorithmic Delay (`test_audio_latency`)

400 loopback frames (960 samples / 20 ms @ 48 kHz S16) across TCP and RUDP (plain and E2EE), plus `1.0f` Dirac impulse delay at sample `9600`:

| Pipeline | Samples (`n`) | P50 | P95 | P99 | Max |
|---|---:|---:|---:|---:|---:|
| `TCP_2CH_RAW_AVXA` | 400 | 270.8 us | 350.1 us | 395.3 us | 583.1 us |
| `TCP_2CH_OPUS_AVXO` | 400 | 926.7 us | 1,177.3 us | 1,467.2 us | 1,550.9 us |
| `TCP_16CH_ADPCM_AVXO` | 400 | 847.1 us | 1,016.8 us | 1,117.9 us | 1,194.4 us |
| `RUDP_2CH_RAW` | 400 | 257.5 us | 363.8 us | 415.0 us | 441.9 us |
| `RUDP_2CH_E2EE_RAW` | 400 | 284.2 us | 399.7 us | 476.9 us | 1,499.3 us |
| `RUDP_2CH_E2EE_OPUS` | 400 | 856.6 us | 1,097.9 us | 1,172.4 us | 1,251.5 us |

| Impulse Pipeline | Peak Amplitude | Output Sample | Expected Sample | Algorithmic Lag |
|---|---:|---:|---:|---:|
| `IMPULSE_TCP_RAW` | 1.000 | 9600 | 9600 | +0.0 samples (+0.00 ms) |
| `IMPULSE_TCP_OPUS` | 0.828 | 9912 | 9600 | +312.0 samples (+6.50 ms) |
| `IMPULSE_FRAMESYNC_48K` | 0.656 | 9600 | 9600 | +0.0 samples (+0.00 ms) |
| `IMPULSE_FRAMESYNC_44_48K` | 0.693 | 9600 | 9600 | +0.0 samples (+0.00 ms) |

> **Takeaway:** Raw audio transport and `avx_framesync` add `0.00 ms` algorithmic lag; Opus adds `+6.50 ms` (`312` samples). E2EE adds `~27 us` to median raw RUDP audio latency.

### 3.3 Codec & Transport Loopback (`test_video_latency_4k`)

Unlike `openavx_stream_bench` (which paces a continuous 60 FPS stream), `test_video_latency_4k` measures per-frame request/response roundtrips across SpeedHQ-2, H.264, HEVC, and 10-bit `P216` over `127.0.0.1`:

| Resolution / Pipeline | Frames (`n`) | P50 | P95 | P99 | Max | FPS | Notes |
|---|---:|---:|---:|---:|---:|---:|---|
| `TCP_1080P_UYVY_RAW` | 27 / 50 | 91.43 ms | 119.75 ms | 127.72 ms | 127.72 ms | 32.1 | Uncompressed frame roundtrip |
| `TCP_1080P_BGRA_RAW` | 16 / 50 | 238.18 ms | 277.13 ms | 277.13 ms | 277.13 ms | 18.6 | `8.29 MB` uncompressed frame |
| `TCP_1080P_SHQ2` | 40 / 40 | 24.91 ms | 27.15 ms | 27.87 ms | 27.87 ms | 25.1 | |
| `TCP_1080P_H264` | 40 / 40 | 29.07 ms | 33.78 ms | 34.30 ms | 34.30 ms | 29.2 | |
| `TCP_1080P_HEVC` | 40 / 40 | 32.41 ms | 41.71 ms | 44.58 ms | 44.58 ms | 29.3 | |
| `RUDP_1080P_H264` | 40 / 40 | 28.87 ms | 36.16 ms | 36.70 ms | 36.70 ms | 29.1 | |
| `RUDP_E2EE_1080P_H264` | 40 / 40 | 31.82 ms | 53.81 ms | 53.92 ms | 53.92 ms | 28.9 | `+2.95 ms` P50 vs. plain RUDP H.264 |
| `RUDP_E2EE_1080P_SHQ2` | 40 / 40 | 26.86 ms | 31.48 ms | 31.85 ms | 31.85 ms | 24.4 | |
| `TCP_4K_H264` | 15 / 15 | 209.59 ms | 280.74 ms | 280.74 ms | 280.74 ms | 14.2 | |
| `TCP_4K_HEVC_10BIT` (`P216`) | 15 / 15 | 120.47 ms | 288.15 ms | 288.15 ms | 288.15 ms | 6.3 | True 10-bit 4K `P216` roundtrip |
| `TCP_4K_SHQ2` | 15 / 15 | 89.67 ms | 98.85 ms | 98.85 ms | 98.85 ms | 9.7 | |
| `RUDP_4K_H264` | 15 / 15 | 226.19 ms | 317.04 ms | 317.04 ms | 317.04 ms | 15.1 | |
| `RUDP_4K_UYVY_16MB` | 1 / 5 | 439.38 ms | 439.38 ms | 439.38 ms | 439.38 ms | 2.3 | `16.59 MB` uncompressed frame |
| `RUDP_4K_BGRA_33MB` | 0 / 5 | — | — | — | — | — | `33.18 MB` exceeds `16 MiB` RX buffer cap |

> **Takeaway:** Compressed 1080p pipelines achieve 100% frame delivery (`40/40`) around `25–32 ms` P50 in this harness. At 4K, uncompressed `33.18 MB` BGRA exceeds RUDP's `16 MiB` RX buffer cap, so 4K RUDP requires compression (SpeedHQ-2 or H.264/HEVC).

---

## 4. Multi-Viewer Fanout & Slow-Client Isolation

Measured via `./build/bin/openavx_stream_bench --layer 4` (one TCP sender broadcasting `1080p60 SpeedHQ-2` to multiple receivers):

| Fanout Scenario | Concurrent Viewers | Receiver Delivery | Wire Bandwidth | CPU Load | Dropped Frames |
|---|---:|---:|---:|---:|---:|
| **1080p60 SpeedHQ-2** | 1 Client | 60.0 FPS | 52.1 Mbps | 347% | 0 |
| **1080p60 SpeedHQ-2** | 2 Clients | 59.8 FPS | 103.9 Mbps | 401% | 0 |
| **1080p60 SpeedHQ-2** | 4 Clients | 59.5 FPS | 206.7 Mbps | 630% | 0 |
| **1080p60 SpeedHQ-2** | 8 Clients | 52.7 FPS | 366.0 Mbps | 937% | 0 |
| **Slow-Client Isolation** | **3 Fast + 1 Stalled** | **59.7 FPS (Fast)** | 198.5 Mbps | 503% | **0 on Fast Clients** |

> **Takeaway:** Up to 4 concurrent `1080p60` SpeedHQ-2 viewers run at ~60 FPS with `0` drops on this 6-core host, and a completely stalled viewer causes `0` frame drops on healthy viewers.

---

## 5. Packet Loss, 2D FEC & Rate Control (`tc netem`)

Measured on Linux inside an unprivileged network namespace (`unshare -Urn`) with `tc qdisc netem` via `test_rudp_fec_rate_control` and `test_netem_audio`.

### 5.1 RUDP Fragmentation + 2D XOR FEC (`D=10, L=5`)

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

> **Takeaway:** Under both `5%` loss and `15%` burst loss, 2D FEC raises `1.2 MB` frame completion from `14/20` (`70%`) to `20/20` (`100%`) while cutting retransmissions by `57%` (`1,253 -> 539`).

### 5.2 Video Rate Control & Audio Continuity Under `tc netem`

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

> **Takeaway:** Congestion control halves `RUDP_720P_SHQ2` bitrate (`7.32 -> 3.54 Mbps`) under packet loss, while audio maintains `>= 99.2%` delivery with `0` NaNs and stable RMS/step continuity.

<details>
<summary>5.3 Stress Ceiling Sweep (20%–30% Uniform Loss, 15ms +- 10ms)</summary>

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

</details>

---

## 6. Codec, SIMD, Audio DSP & Crypto Throughput

### 6.1 Full-Frame SpeedHQ-2 Cold-Cache Throughput (`openavx_stream_bench --layer 1`)

| Workload | Quality Profile | Encode Rate | Encode Wall Time | Decode Rate | Decode Wall Time | Compressed Frame Size | Compression Ratio | Wire Bitrate @ 60 FPS |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| **1080p UYVY** | `Q=96` (Studio High) | **43.8 FPS** | 22.82 ms | **109.5 FPS** | 9.13 ms | 477.3 KB | **8.5 : 1** | **234.6 Mbps** |
| **1080p UYVY** | `Q=50` (Balanced) | **100.5 FPS** | 9.95 ms | **262.2 FPS** | 3.81 ms | 102.0 KB | **39.7 : 1** | **50.1 Mbps** |
| **4K UYVY** | `Q=96` (Studio High) | **11.4 FPS** | 87.62 ms | **22.9 FPS** | 43.74 ms | 1840.4 KB | **8.8 : 1** | **904.6 Mbps** |
| **4K UYVY** | `Q=50` (Balanced) | **26.8 FPS** | 37.29 ms | **58.6 FPS** | 17.07 ms | 370.1 KB | **43.8 : 1** | **181.9 Mbps** |

### 6.2 2D FEC & XChaCha20-Poly1305 Throughput (`openavx_bench`)

| Subsystem / Operation | Workload | Throughput | Unit Latency |
|---|---|---:|---:|
| **1D Column Parity Gen** | `D=10, L=5` (50 x 1,316 B block) | **8.08 GB/s** | 7.58 us / block (`151.61 ns / fragment`) |
| **2D Column + Row Parity Gen** | `D=10, L=5` (15 parity packets) | **3.82 GB/s** | 16.02 us / block (`320.46 ns / fragment`) |
| **2D Packet Reconstruction** | 10% Burst Loss (5 lost) | **100% Recovery** | 8.85 us / block (`1.77 us / recovered pkt`) |
| **XChaCha20-Poly1305 Encrypt** | 1,376 B payload + 32 B AD | **0.12 GB/s** | 10.64 us / packet (`93.95 Kpkts/sec`) |
| **XChaCha20-Poly1305 Decrypt + Auth** | 1,376 B payload + 32 B AD | **0.11 GB/s** | 11.62 us / packet (`86.05 Kpkts/sec`) |

<details>
<summary>6.3 Full SIMD Color/DCT & Audio DSP Microbenchmark Tables (openavx_bench)</summary>

#### Video Frame Color Transforms & Compositing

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

#### SpeedHQ-2 Discrete Cosine Transform (65,280 x 8x8 Blocks per 1080p Frame)

| Operation | Block Count | Scalar C99 | SIMD (AVX2+FMA) | Speedup | Latency / Block | 1080p Frame Time |
|---|---|---:|---:|---:|---:|---:|
| `SpeedHQ-2 Forward DCT` | 65,280 blocks (1080p) | 5.17 Mblocks/s | 9.54 Mblocks/s | **1.84x** | 104.8 ns | 6.84 ms |
| `SpeedHQ-2 Inverse DCT` | 65,280 blocks (1080p) | 2.82 Mblocks/s | 9.00 Mblocks/s | **3.19x** | 111.1 ns | 7.25 ms |

#### Audio Resampling (48 kHz -> 44.1 kHz) & Surround Downmixing (1.0 s @ 48 kHz)

| Algorithm / Filter Mode | Specification | Throughput | Time / 1 sec Audio | Real-Time Factor |
|---|---|---:|---:|---:|
| **Linear Interpolation** | 2-point low-overhead | **74.72 MSamples/s** | 0.64 ms | **1,556.6x Real-Time** |
| **Cubic Catmull-Rom** | 4-point broadcast spline | **61.16 MSamples/s** | 0.78 ms | **1,274.2x Real-Time** |
| **Windowed Blackman Sinc** | 32-point studio master grade | **15.77 MSamples/s** | 3.04 ms | **328.6x Real-Time** |

| Downmix Configuration | Channel Mapping | Processing Throughput | Memory Bandwidth | Execution Time | Real-Time Factor |
|---|---|---:|---:|---:|---:|
| **7.1 Surround -> Stereo** | 8 ch -> 2 ch (BS.775) | **1,421.45 MSamples/s** | 5.30 GB/s | 0.270 ms | **3,701.7x Real-Time** |
| **5.1 Surround -> Stereo** | 6 ch -> 2 ch (BS.775) | **3,369.80 MSamples/s** | 12.55 GB/s | 0.085 ms | **11,700.7x Real-Time** |
| **5.1 Surround -> Lt/Rt Matrix** | 6 ch -> 2 ch (Dolby ProLogic) | **3,949.33 MSamples/s** | 14.71 GB/s | 0.073 ms | **13,713.0x Real-Time** |
| **Quadraphonic -> Stereo** | 4 ch -> 2 ch | **790.15 MSamples/s** | 2.94 GB/s | 0.243 ms | **4,115.4x Real-Time** |
| **Stereo -> Mono** | 2 ch -> 1 ch | **736.22 MSamples/s** | 2.74 GB/s | 0.130 ms | **7,669.0x Real-Time** |

</details>

---

## 7. How to Reproduce

See [benchmark/README.md](benchmark/README.md) for TSan and Linux `tc netem` setup details.

```bash
# 1. Build Release binaries
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

# 2. Micro-benchmarks (SIMD, Audio DSP, FEC, XChaCha20)
./build/bin/openavx_bench

# 3. Stream benchmarks (Layer 1: Codec, Layer 2: Socket, Layer 3: TCP vs RUDP, Layer 4: Fanout)
./build/bin/openavx_stream_bench --layer 1
./build/bin/openavx_stream_bench --layer 2
./build/bin/openavx_stream_bench --layer 3
./build/bin/openavx_stream_bench --layer 4
./build/bin/openavx_stream_bench --quick --all

# 4. End-to-end audio & 1080p/4K video latency harnesses
./build/bin/test_audio_latency
./build/bin/test_video_latency_4k
```

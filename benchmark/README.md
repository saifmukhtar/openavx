<!--
SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
Copyright (c) 2026 Saif Mukhtar
-->

# OpenAVX Benchmarks & Stress Harnesses

Standalone performance benchmarks, diagnostics, and multi-thread stress harnesses for OpenAVX. These targets are built by default (`BUILD_BENCHMARKS=ON`) but are excluded from `ctest` so CI does not fail on shared-runner timing noise or interactive CLI arguments.

For recorded baseline numbers and hardware methodology, see [BENCHMARK.md](../BENCHMARK.md).

## Harnesses

| Binary | Purpose |
|---|---|
| `test_audio_latency` | Loopback end-to-end audio latency (P50 / P95 / P99 / max in us) and impulse delay. |
| `test_video_latency_4k` | 1080p and 4K (`3840x2160`) video streaming latency (P50 / P95 / P99 / max in ms) and FPS. |
| `audio_bench_pipe` | CLI audio processing/loopback pipe for offline frequency-response and distortion analysis. |
| `test_shq_min` | Minimal 16x16 SpeedHQ (`SHQ2`) encode/decode and `8x8` FDCT/IDCT diagnostic printer. |
| `tsan_audio_stress` | Multi-threaded audio/video producer, compression toggler, and receiver-churn stress test. |
| `tsan_video_stress` | Multi-threaded video framesync, control/telemetry, and receiver-churn stress test. |
| `test_rudp_fec_rate_control` | RUDP fragmentation + 2D FEC recovery and video rate-control benchmark (supports Linux `tc netem`). |
| `test_netem_audio` | Audio delivery, RMS continuity, and framesync concealment benchmark (supports Linux `tc netem`). |

## Build & Run

From the repository root:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Run the standalone latency/diagnostic binaries directly from `build/bin/`:

```bash
./build/bin/test_audio_latency
./build/bin/test_video_latency_4k
./build/bin/test_shq_min
```

### `audio_bench_pipe`

Takes 4 positional arguments (exits `1` if omitted):

```bash
./build/bin/audio_bench_pipe <mode:raw_flt|raw_s16|opus|adpcm10|fs_44_48|fs_96_48> <in_rate> <in_f32> <out_f32>
```

### ThreadSanitizer Stress Runs (`tsan_*_stress`)

Configure with Clang and `-fsanitize=thread` to verify race-freedom under concurrent load:

```bash
cmake -B build-tsan -DCMAKE_C_COMPILER=clang -DCMAKE_C_FLAGS="-fsanitize=thread -g -O1"
cmake --build build-tsan --target tsan_audio_stress tsan_video_stress -j
./build-tsan/bin/tsan_audio_stress
./build-tsan/bin/tsan_video_stress
```

### Linux `tc netem` Packet-Loss Benchmarks

Run `test_rudp_fec_rate_control` and `test_netem_audio` inside an unprivileged Linux network namespace (`unshare -Urn`) to inject delay, jitter, and packet loss:

```bash
./build/bin/test_rudp_fec_rate_control baseline
./build/bin/test_netem_audio baseline

unshare -Urn sh -c '
  ip link set lo up &&
  tc qdisc add dev lo root netem delay 10ms 5ms distribution normal loss 5% &&
  ./build/bin/test_rudp_fec_rate_control "netem: 10ms+-5ms, 5% loss" &&
  ./build/bin/test_netem_audio "netem: 10ms+-5ms, 5% loss" &&
  tc qdisc change dev lo root netem delay 15ms 10ms loss 15% 25% &&
  ./build/bin/test_rudp_fec_rate_control "netem: 15ms+-10ms, 15% burst"
'
```

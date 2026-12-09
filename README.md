<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/openavx-logo-dark.svg">
    <source media="(prefers-color-scheme: light)" srcset="assets/openavx-logo-light.svg">
    <img alt="OpenAVX Logo" src="assets/openavx-logo-light.svg" width="96">
  </picture>
</p>

# OpenAVX

[![CI](https://github.com/saifmukhtar/openavx/actions/workflows/ci.yml/badge.svg)](https://github.com/saifmukhtar/openavx/actions/workflows/ci.yml)
[![Release](https://github.com/saifmukhtar/openavx/actions/workflows/release.yml/badge.svg)](https://github.com/saifmukhtar/openavx/actions/workflows/release.yml)
[![Coverity Scan Build Status](https://img.shields.io/coverity/scan/33422.svg)](https://scan.coverity.com/projects/saifmukhtar-openavx)
[![License: AGPL-3.0-or-later](https://img.shields.io/badge/License-AGPL--3.0--or--later-blue.svg)](LICENSE)
[![Standard: C99 / C++11](https://img.shields.io/badge/Standard-C99%20%7C%20C%2B%2B11-informational.svg)](CONTRIBUTING.md)
[![Platforms: Linux | macOS | Windows](https://img.shields.io/badge/Platforms-Linux%20%7C%20macOS%20%7C%20Windows-lightgrey.svg)](.github/workflows/ci.yml)
[![GitHub Stars](https://img.shields.io/github/stars/saifmukhtar/openavx?style=social)](https://github.com/saifmukhtar/openavx)
[![Architecture diagram](https://gitdiagram.com/diagram-badge.svg)](https://gitdiagram.com/saifmukhtar/openavx?utm_source=readme&utm_medium=badge)

OpenAVX lets you send live video and audio between computers on your local network with almost no delay. You can use it from the command line to turn a phone or network feed into a webcam, preview streams in your terminal, bridge IP cameras to a browser, or embed it directly as a small C/C++ library with no third-party build dependencies.

---

## Install OpenAVX

**Linux / macOS / Unix:**

```sh
curl -fsSL https://get.openavx.xyz | sh
```

**Windows (PowerShell):**

```powershell
irm https://get.openavx.xyz/win | iex
```

*(See [Manual Installation](#manual-installation) below for `.deb`, `.rpm`, Arch, Homebrew, Docker, or building from source.)*

---

## What You Can Do

### 1. Send & Preview a Live Video Stream
Start a test stream on one machine and watch it in another terminal (or preview any RTSP/ONVIF camera):

```bash
# Send a 1080p60 test pattern with audio
openavx pattern -n "Studio CAM" -p bars100 --res 1080p --fps 60

# Watch it live in another terminal
openavx monitor -s "Studio CAM"
```

### 2. Use a Stream or Smartphone as a Webcam
Feed any OpenAVX stream—or your phone's camera with no app required—into OBS Studio, Zoom, Meet, or Teams (via PipeWire/V4L2 on Linux, DirectShow on Windows, CoreMediaIO on macOS):

```bash
# Send a network stream to your virtual webcam
openavx virtcam -s "Studio CAM" -P

# Or turn your phone into a wireless webcam (open http://<lan-ip>:8080/camera on your phone)
openavx virtcam --web 8080
```

### 3. Watch in a Browser or Media Player
Re-stream any OpenAVX feed or IP camera for zero-plugin browser playback or VLC/FFmpeg:

```bash
openavx gateway -s "Studio CAM" --web 8080 --rtsp 8554
# Browser: http://localhost:8080/stream.mp4
# VLC:     rtsp://localhost:8554/live/Studio%20CAM
```

### 4. Discover & Control IP Cameras (ONVIF / RTSP)
Find ONVIF cameras on your network, get their stream URLs, pan/tilt/zoom, and bridge them into OpenAVX or a browser:

```bash
openavx onvif discover
openavx onvif ptz http://192.168.1.50/onvif/ptz_service Profile_1 move --pan 0.5 -u admin -p secret
openavx gateway --source http://192.168.1.50/onvif/device_service -u admin -P secret --web 8080
```

### 5. Route Feeds & Discover Streams Across Subnets
```bash
openavx find                                    # List streams on your local network
openavx route -n "Program Out" -s "Studio CAM"  # Route a source to a named output
openavx tally "Studio CAM" --set pgm            # Set live on-air (PGM/PVW) tally status
openavx server --port 7959                      # Optional directory server across VLANs/subnets
```

---

## CLI Commands

| Command | What it does |
|---|---|
| `openavx pattern` | Generate a test video pattern and audio tone |
| `openavx monitor` | Watch an OpenAVX, `rtsp://`, or ONVIF stream in the terminal |
| `openavx virtcam` | Turn a stream or phone camera (`--web`) into an OS virtual webcam |
| `openavx gateway` | Serve a stream to browsers (`http://.../stream.mp4`) and media players (`rtsp://`) |
| `openavx onvif` | Find ONVIF IP cameras, resolve RTSP URLs, and control PTZ |
| `openavx route` | Route video/audio between named sources and outputs |
| `openavx tally` | Set or check on-air (PGM / PVW / Recording) tally state |
| `openavx find` | Discover active streams on the local network |
| `openavx server` | Run a directory server for networks where multicast discovery is blocked |

---

## Use in C / C++

```c
#include "openavx.h"

int main(void) {
    oavx_context_t *ctx = oavx_context_create();
    oavx_stream_config_t cfg = {
        .name      = "MySource",
        .direction = OAVX_DIR_TRANSMIT,
        .transport = OAVX_TRANSPORT_TCP
    };
    oavx_stream_t *tx = oavx_stream_open(ctx, &cfg);

    /* Send frames with oavx_stream_send_video(tx, &frame); */

    oavx_stream_close(tx);
    oavx_context_destroy(ctx);
    return 0;
}
```

```bash
cc -std=c99 app.c -I/usr/local/include -L/usr/local/lib -lopenavx -o app
```

---

## Architecture

<details>
<summary>View internal architecture diagram</summary>

```mermaid
%% Generated by https://gitdiagram.com/saifmukhtar/openavx
flowchart TD

subgraph group_media["Media Pipeline"]
  node_api["Public Stream API<br/>[oavx_pipeline.c]"]
  node_sender["Stream Sender<br/>[avx_send.c]"]
  node_receiver["Stream Receiver<br/>[avx_recv.c]"]
  node_audio["Audio Engine<br/>[avx_audio.c]"]
  node_audio_codec["Audio Codec<br/>[avx_audio_codec.c]"]
  node_video_codec["Video Codec<br/>[avx_video_codec.c]"]
  node_speedhq["SpeedHQ Codec<br/>[avx_speedhq.c]"]
  node_sync_rate["Sync and Rate Control<br/>[avx_framesync.c]"]
end

subgraph group_transport["Transport and Discovery"]
  node_wire["Wire Framing<br/>[avx_wire.c]"]
  node_udp["UDP and RUDP<br/>[avx_udp.c]"]
  node_fec["FEC Protection<br/>[avx_fec.c]"]
  node_crypto["Encryption<br/>[avx_crypto.c]"]
  node_discovery["Stream Discovery<br/>[avx_find.c]"]
  node_directory["Directory Server"]
end

subgraph group_production["Production Tools"]
  node_cli["CLI Dispatcher<br/>[openavx_main.c]"]
  node_pattern["Pattern Generator"]
  node_router_cli["Router CLI<br/>[openavx_router.c]"]
  node_routing["Matrix Router<br/>[avx_routing.c]"]
  node_tally["Tally Control<br/>[openavx_tally.c]"]
  node_onvif["ONVIF and PTZ<br/>[openavx_onvif.c]"]
end

subgraph group_outputs["Playback and Outputs"]
  node_monitor["Terminal Monitor<br/>[openavx_monitor.c]"]
  node_virtcam["Virtual Camera CLI<br/>[openavx_virtcam.c]"]
  node_gateway["HTTP and RTSP Gateway<br/>[openavx_gateway.c]"]
  node_web["Web and fMP4 Server<br/>[avx_web.c]"]
  node_rtsp["RTSP Server<br/>[avx_rtsp.c]"]
end

subgraph group_platform["Platform Media"]
  node_v4l2["V4L2 Sink<br/>[avx_v4l2_sink.c]"]
  node_pipewire["PipeWire Sink"]
  node_dshow["DirectShow Sink<br/>[avx_dshow_sink.c]"]
  node_dal["CoreMediaIO DAL Sink<br/>[avx_dal_sink.c]"]
end

node_operator(("Operator or SDK"))
node_lan(("LAN Streams"))
node_browser(("Browser or Player"))
node_camera_app(("Camera Applications"))

node_operator -->|"runs commands"| node_cli
node_operator -->|"supplies media"| node_api
node_cli -->|"selects pattern"| node_pattern
node_pattern -.->|"sends frames"| node_api
node_api -->|"dispatches transmit"| node_sender
node_api -->|"polls receive"| node_receiver
node_sender -.->|"frames packets"| node_wire
node_sender -.->|"sends RUDP"| node_udp
node_udp -.->|"protects packets"| node_fec
node_udp -.->|"encrypts traffic"| node_crypto
node_receiver -.->|"parses packets"| node_wire
node_receiver -.->|"synchronizes frames"| node_sync_rate
node_audio -.->|"converts audio"| node_audio_codec
node_video_codec -.->|"supports compression"| node_speedhq
node_receiver -->|"provides frames"| node_monitor
node_receiver -->|"provides stream"| node_virtcam
node_virtcam -.->|"writes video"| node_v4l2
node_virtcam -.->|"writes video"| node_pipewire
node_virtcam -.->|"feeds driver"| node_dshow
node_virtcam -.->|"feeds driver"| node_dal
node_camera_app -->|"consumes camera"| node_virtcam
node_receiver -->|"provides stream"| node_gateway
node_gateway -.->|"serves fMP4"| node_web
node_gateway -.->|"serves RTSP"| node_rtsp
node_browser -->|"plays stream"| node_web
node_browser -->|"requests stream"| node_rtsp
node_cli -->|"selects route"| node_router_cli
node_router_cli -->|"resolves sources"| node_discovery
node_router_cli -->|"sets route"| node_routing
node_routing -->|"receives upstream"| node_receiver
node_routing -->|"forwards frames"| node_sender
node_cli -->|"sets tally"| node_tally
node_cli -->|"controls cameras"| node_onvif
node_discovery -->|"discovers transmitters"| node_lan
node_directory -->|"lists streams"| node_lan

click node_cli "https://github.com/saifmukhtar/openavx/blob/main/tools/openavx_main.c"
click node_pattern "https://github.com/saifmukhtar/openavx/blob/main/tools/openavx_test_pattern.c"
click node_api "https://github.com/saifmukhtar/openavx/blob/main/src/oavx_pipeline.c"
click node_sender "https://github.com/saifmukhtar/openavx/blob/main/src/avx_send.c"
click node_receiver "https://github.com/saifmukhtar/openavx/blob/main/src/avx_recv.c"
click node_audio "https://github.com/saifmukhtar/openavx/blob/main/src/avx_audio.c"
click node_audio_codec "https://github.com/saifmukhtar/openavx/blob/main/src/avx_audio_codec.c"
click node_video_codec "https://github.com/saifmukhtar/openavx/blob/main/src/avx_video_codec.c"
click node_speedhq "https://github.com/saifmukhtar/openavx/blob/main/src/avx_speedhq.c"
click node_sync_rate "https://github.com/saifmukhtar/openavx/blob/main/src/avx_framesync.c"
click node_wire "https://github.com/saifmukhtar/openavx/blob/main/src/avx_wire.c"
click node_udp "https://github.com/saifmukhtar/openavx/blob/main/src/avx_udp.c"
click node_fec "https://github.com/saifmukhtar/openavx/blob/main/src/avx_fec.c"
click node_crypto "https://github.com/saifmukhtar/openavx/blob/main/src/avx_crypto.c"
click node_discovery "https://github.com/saifmukhtar/openavx/blob/main/src/avx_find.c"
click node_directory "https://github.com/saifmukhtar/openavx/blob/main/src/avx_discovery_server.c"
click node_monitor "https://github.com/saifmukhtar/openavx/blob/main/tools/openavx_monitor.c"
click node_virtcam "https://github.com/saifmukhtar/openavx/blob/main/tools/openavx_virtcam.c"
click node_v4l2 "https://github.com/saifmukhtar/openavx/blob/main/src/avx_v4l2_sink.c"
click node_pipewire "https://github.com/saifmukhtar/openavx/blob/main/src/avx_pipewire_sink.c"
click node_dshow "https://github.com/saifmukhtar/openavx/blob/main/src/avx_dshow_sink.c"
click node_dal "https://github.com/saifmukhtar/openavx/blob/main/src/avx_dal_sink.c"
click node_gateway "https://github.com/saifmukhtar/openavx/blob/main/tools/openavx_gateway.c"
click node_web "https://github.com/saifmukhtar/openavx/blob/main/src/avx_web.c"
click node_rtsp "https://github.com/saifmukhtar/openavx/blob/main/src/avx_rtsp.c"
click node_router_cli "https://github.com/saifmukhtar/openavx/blob/main/tools/openavx_router.c"
click node_routing "https://github.com/saifmukhtar/openavx/blob/main/src/avx_routing.c"
click node_tally "https://github.com/saifmukhtar/openavx/blob/main/tools/openavx_tally.c"
click node_onvif "https://github.com/saifmukhtar/openavx/blob/main/tools/openavx_onvif.c"

classDef toneNeutral fill:#f8fafc,stroke:#334155,stroke-width:1.5px,color:#0f172a
classDef toneBlue fill:#dbeafe,stroke:#2563eb,stroke-width:1.5px,color:#172554
classDef toneAmber fill:#fef3c7,stroke:#d97706,stroke-width:1.5px,color:#78350f
classDef toneMint fill:#dcfce7,stroke:#16a34a,stroke-width:1.5px,color:#14532d
classDef toneRose fill:#ffe4e6,stroke:#e11d48,stroke-width:1.5px,color:#881337
classDef toneIndigo fill:#e0e7ff,stroke:#4f46e5,stroke-width:1.5px,color:#312e81
classDef toneTeal fill:#ccfbf1,stroke:#0f766e,stroke-width:1.5px,color:#134e4a
class node_api,node_sender,node_receiver,node_audio,node_audio_codec,node_video_codec,node_speedhq,node_sync_rate,node_browser toneBlue
class node_wire,node_udp,node_fec,node_crypto,node_discovery,node_directory toneAmber
class node_cli,node_pattern,node_router_cli,node_routing,node_tally,node_onvif toneMint
class node_monitor,node_virtcam,node_gateway,node_web,node_rtsp toneRose
class node_v4l2,node_pipewire,node_dshow,node_dal,node_operator,node_lan,node_camera_app toneIndigo
```

</details>

<details>
<summary>Technical highlights & supported codecs</summary>

* **Zero External Build Dependencies**: Written in strict C99 and C++11 using standard system libraries (`libc`, `pthreads`, `libm`, `libdl` / `ws2_32`). Builds with GCC, Clang, or MSVC in seconds.
* **Clean, ABI-Hardened Public SDK**: Installs only [`openavx.h`](include/openavx.h) (`oavx_*` C99 API) and [`openavx.hpp`](include/openavx.hpp) (C++11 RAII wrapper) with `oavx_stream_config_init()`, `OPENAVX_VERSION_*` compile-time macros, and `reserved[32]` forward-compatible struct padding.
* **Low Latency Transport**: Low-overhead TCP stream framing and UDP/RUDP with selective NACK retransmission (measured at ~3.29 ms median loopback transit latency; see [`BENCHMARK.md`](BENCHMARK.md)).
* **Automatic Failover & Auto-Revert**: Instant socket-disconnect failover, configurable stream-stall timeout detection, sender-advised failover metadata, and debounced auto-revert to prevent flapping.
* **Standalone SpeedHQ Codec**: Integrated intra-frame compression (`SHQ0` through `SHQ5`, `SHQ7`, `SHQ9`) with alpha channel support (measured up to 262 FPS software decode at 1080p on reference hardware).
* **Hardware Video Codecs & Simulcast**: H.264, HEVC, and AV1 hardware encode/decode via VideoToolbox (macOS), Media Foundation (Windows), V4L2 M2M (Linux), or optional `libavcodec`, with WAN simulcast support.
* **Hardware SIMD & Color Processing**: Runtime AVX2/FMA and ARM NEON acceleration for `UYVY`, `RGBA`, `BGRA`, and alpha blending, plus `NV12`, 16-bit `P216`, and 10-bit HDR metadata (`BT.709`, `BT.2020`, `HLG`, `PQ`).
* **Frame Synchronizer & Adaptive Rate Control**: Jitter-buffered A/V frame synchronization and congestion-aware bitrate/FEC rate control.
* **Packet Loss Protection (FEC)**: SMPTE ST 2022-1 2D XOR forward error correction (measured up to 8.43 GB/s parity throughput on reference hardware) to reconstruct lost packets without retransmission lag.
* **Native End-to-End Encryption**: Built-in XChaCha20-Poly1305 authenticated encryption (RFC 8439) with session salt derivation and zero external crypto libraries.
* **Broadcast Audio Engine**: Up to 32 audio channels, ITU-R BS.775 surround downmixing (7.1/5.1 to Stereo, 5.1 to Lt/Rt matrix), and Catmull-Rom/Blackman-Sinc sample rate conversion.
* **RTSP 1.0 & HTTP fMP4 Gateway**: Built-in RTSP 1.0 server, zero-plugin browser fragmented MP4 (`fMP4`) playback, and browser smartphone camera ingest.
* **Matrix Routing, Tally, PTZ & Recording**: Crosspoint source switching, PGM/PVW/Recording tally signaling, PTZ camera control, and local disk recording.
* **Virtual Webcam Drivers**: Direct integration with Linux V4L2/PipeWire, Windows DirectShow, and macOS CoreMediaIO DAL.
* **Automatic Discovery**: Local discovery via mDNS/DNS-SD (`224.0.0.251:5353`), plus a centralized TCP directory server for cross-subnet infrastructure.

</details>

---

## Manual Installation

### Pre-built Packages & Binaries

Download pre-compiled binaries and native packages from [GitHub Releases](https://github.com/saifmukhtar/openavx/releases):

* **Debian / Ubuntu (`.deb`):**
  ```bash
  sudo apt install ./openavx-<version>-linux-x86_64.deb
  ```
* **Fedora / RHEL / Rocky (`.rpm`):**
  ```bash
  sudo dnf install ./openavx-<version>-linux-x86_64.rpm
  ```
* **Arch Linux (`.pkg.tar.zst`):**
  ```bash
  curl -fsSLO https://github.com/saifmukhtar/openavx/releases/latest/download/openavx.asc
  gpg --import openavx.asc
  sudo pacman -U openavx-<version>-1-x86_64.pkg.tar.zst
  ```
* **Homebrew (macOS & Linux):**
  ```bash
  brew install saifmukhtar/openavx/openavx
  ```
* **Standalone Tarball:**
  * Linux glibc: `openavx-<version>-linux-x86_64.tar.gz`
  * Alpine musl: `openavx-<version>-linux-x86_64-musl.tar.gz`
  * macOS Universal 2 (`arm64` + `x86_64`): `openavx-<version>-macos-universal.tar.gz`
  ```bash
  sudo tar -xzf openavx-<version>-<platform>.tar.gz --strip-components=1 -C /usr/local/
  ```
* **Windows (`.exe`):** Run `openavx-<version>-windows-x86_64.exe` (adds OpenAVX to `PATH` automatically), or use `irm https://get.openavx.xyz/win | iex`.
* **Verify Release Integrity (GPG + SHA-256):**
  ```bash
  gpg --import openavx.asc
  gpg --verify SHA256SUMS.asc SHA256SUMS
  sha256sum -c --ignore-missing SHA256SUMS
  ```

### Build from Source

**Prerequisites:** C99 compiler (`gcc`, `clang`, or MSVC) and CMake `>= 3.16`.
*(Optional: install `libavcodec` / `ffmpeg-dev` if you want FFmpeg software codec fallback alongside native VideoToolbox, Media Foundation, and V4L2 M2M.)*

```bash
git clone https://github.com/saifmukhtar/openavx.git
cd openavx
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
sudo cmake --install build
sudo ldconfig   # Linux: refresh shared library cache for /usr/local/lib
```

### Docker

Run the discovery directory server in an Alpine container:

```bash
docker run -d --name openavx-discovery --net=host ghcr.io/saifmukhtar/openavx:latest --port 7959
```

---

## Benchmarks

See [`BENCHMARK.md`](BENCHMARK.md) for full empirical benchmarks, glass-to-glass latency distributions (P50/P95/P99), SpeedHQ codec throughput, and reproduction commands.

---

## Documentation

* [`BENCHMARK.md`](BENCHMARK.md) — Comprehensive performance benchmarks, latency distributions, and reproduction guide.
* [`ARCHITECTURE.md`](ARCHITECTURE.md) — Subsystem map, wire framing, runtime plugins, and standards reference.
* [`CONTRIBUTING.md`](CONTRIBUTING.md) — Coding conventions, formatting rules, and pull request steps.
* [`CLA.md`](CLA.md) — Contributor License Agreement terms and automated sign-off instructions.
* [`CHANGELOG.md`](CHANGELOG.md) — Release notes and unreleased development updates.
* [`SECURITY.md`](SECURITY.md) — Vulnerability disclosure policy.
* [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md) — Community standards and behavior expectations.
* [`NOTICE`](NOTICE) — Attribution and notices for vendored and dynamically loaded components.

---

## Contributing

Contributions, bug reports, and feature requests are welcome!

1. Read [`CONTRIBUTING.md`](CONTRIBUTING.md) for C99/C++11 style rules, build checks, and pull request guidelines.
2. Follow the [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md).
3. Sign off on the Contributor License Agreement in [`CLA.md`](CLA.md) when submitting pull requests.

---

## License & Trademark

OpenAVX is licensed under the **GNU Affero General Public License v3 with the Linking Exception** ([AGPL-3.0-or-later WITH Classpath-exception-2.0](LICENSE)).

* **Application Linking**: You may freely link `libopenavx` with independent applications, plugins (including OBS Studio), and commercial software without your own code becoming subject to the AGPL.
* **Core Engine**: Any modifications or improvements made directly to OpenAVX itself must remain open-source under the AGPLv3.
* **Third-Party Notices**: For third-party libraries and compatibility headers included or dynamically referenced by OpenAVX, see [`NOTICE`](NOTICE).
* **Trademark**: The **OpenAVX** name, wordmark, and logo are trademarks of Saif Mukhtar and are **not** granted by the code license. Forks, modified builds, and third-party products may not use the **OpenAVX** name or logo to brand or imply endorsement without prior written permission (factual references such as *"built with OpenAVX"* or *"compatible with OpenAVX"* are permitted).

---

## Star History

<a href="https://www.star-history.com/#saifmukhtar/openavx&Date">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=saifmukhtar/openavx&type=Date&theme=dark" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/svg?repos=saifmukhtar/openavx&type=Date" />
   <img alt="Star History Chart" src="https://api.star-history.com/svg?repos=saifmukhtar/openavx&type=Date" />
 </picture>
</a>

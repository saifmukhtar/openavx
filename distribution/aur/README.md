[← Back to OpenAVX Main README](../../README.md)

# OpenAVX Arch Linux Package

Official Arch Linux `PKGBUILD` and `.SRCINFO` for OpenAVX (`x86_64` and `aarch64`), plus pre-built `.pkg.tar.zst` packages on GitHub Releases.

## Install

### Option 1: One-Line Installer (Recommended)

Detects Arch Linux `x86_64`, verifies SHA-256 + GPG signature, and installs via `pacman -U`:

```sh
curl -fsSL https://get.openavx.xyz | sh
```

### Option 2: Pre-Built `.pkg.tar.zst` from GitHub Releases

Download `openavx-<version>-1-x86_64.pkg.tar.zst`, its `.sig`, and `openavx.asc` from [GitHub Releases](https://github.com/saifmukhtar/openavx/releases/latest), then verify and install:

```sh
curl -fsSLO https://github.com/saifmukhtar/openavx/releases/latest/download/openavx.asc
sudo pacman-key --add openavx.asc
sudo pacman-key --lsign-key "$(gpg --show-keys --with-colons openavx.asc | awk -F: '$1 == "fpr" { print $10; exit }')"
sudo pacman -U openavx-<version>-1-x86_64.pkg.tar.zst
```

### Option 3: Build Locally from `PKGBUILD`

```sh
cd distribution/aur
makepkg -si
```

## Optional Runtime Dependencies

- `ffmpeg`: H.264, HEVC, AV1, and AAC codec support
- `opus`: Opus audio codec support
- `pipewire`: Wayland screen capture and virtual camera support

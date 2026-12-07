#!/bin/sh
set -eu

REPO="saifmukhtar/openavx"
VERSION="${OPENAVX_VERSION:-}"
PREFIX="${OPENAVX_PREFIX:-}"
FORCE_TARBALL=0

usage() {
    cat <<'EOF'
OpenAVX Installer

Usage:
  curl -fsSL https://openavx.xyz/install.sh | sh
  sh install.sh [options]

Options:
  --version <tag>   Install a specific release tag (e.g. v0.5.0)
  --prefix <dir>    Install tarball into <dir> (e.g. ~/.local) instead of system package
  --tarball         Force .tar.gz installation instead of .deb/.rpm
  -h, --help        Show this help message
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --version)
            [ "$#" -ge 2 ] || { echo "error: --version requires an argument" >&2; exit 1; }
            VERSION="$2"
            shift 2
            ;;
        --prefix)
            [ "$#" -ge 2 ] || { echo "error: --prefix requires an argument" >&2; exit 1; }
            PREFIX="$2"
            FORCE_TARBALL=1
            shift 2
            ;;
        --tarball)
            FORCE_TARBALL=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "error: unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

need_cmd() {
    if ! command -v "$1" >/dev/null 2>&1; then
        echo "error: required command not found: $1" >&2
        exit 1
    fi
}

need_cmd curl
need_cmd uname

OS_RAW="$(uname -s)"
ARCH_RAW="$(uname -m)"

case "$OS_RAW" in
    Linux)  OS="linux" ;;
    Darwin) OS="macos" ;;
    *)
        echo "error: unsupported OS: $OS_RAW (use Windows installer on Windows)" >&2
        exit 1
        ;;
esac

case "$ARCH_RAW" in
    x86_64|amd64)  ARCH="x86_64" ;;
    aarch64|arm64) ARCH="arm64" ;;
    *)
        echo "error: unsupported architecture: $ARCH_RAW" >&2
        exit 1
        ;;
esac

LIBC_SUFFIX=""
if [ "$OS" = "linux" ]; then
    if ldd --version 2>&1 | head -n 1 | grep -qi musl; then
        LIBC_SUFFIX="-musl"
        FORCE_TARBALL=1
    fi
fi

if [ "$OS" = "macos" ] && [ "$FORCE_TARBALL" -eq 0 ] && [ -z "$VERSION" ] && [ -z "$PREFIX" ]; then
    if command -v brew >/dev/null 2>&1; then
        echo "==> Installing OpenAVX via Homebrew (saifmukhtar/openavx)..."
        brew tap saifmukhtar/openavx
        brew trust saifmukhtar/openavx
        NONINTERACTIVE=1 brew install saifmukhtar/openavx/openavx
        echo "==> OpenAVX installed via Homebrew."
        if command -v openavx >/dev/null 2>&1; then
            openavx --version || true
        fi
        exit 0
    fi
fi

if [ -z "$VERSION" ]; then
    VERSION="$(curl -fsSLI -o /dev/null -w '%{url_effective}' "https://github.com/${REPO}/releases/latest" | sed 's|.*/||')"
    if [ -z "$VERSION" ] || [ "$VERSION" = "latest" ]; then
        echo "error: failed to resolve latest release tag from GitHub" >&2
        exit 1
    fi
fi

case "$VERSION" in
    v*) VER_NUM="${VERSION#v}" ;;
    *)  VER_NUM="$VERSION"; VERSION="v${VERSION}" ;;
esac

TMPDIR="$(mktemp -d)"
cleanup() {
    rm -rf "$TMPDIR"
}
trap cleanup EXIT INT TERM

BASE_URL="https://github.com/${REPO}/releases/download/${VERSION}"

run_priv() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        echo "error: root privileges required for '$*' (install sudo or pass --prefix ~/.local)" >&2
        exit 1
    fi
}

verify_sha256() {
    file_path="$1"
    asset_name="$2"
    sums_path="$TMPDIR/SHA256SUMS"
    expected="$(awk -v name="$asset_name" '$2 == name { print $1 }' "$sums_path")"
    if [ -z "$expected" ]; then
        echo "error: checksum entry for ${asset_name} not found in SHA256SUMS" >&2
        exit 1
    fi
    if command -v sha256sum >/dev/null 2>&1; then
        actual="$(sha256sum "$file_path" | awk '{ print $1 }')"
    elif command -v shasum >/dev/null 2>&1; then
        actual="$(shasum -a 256 "$file_path" | awk '{ print $1 }')"
    else
        echo "error: neither sha256sum nor shasum found to verify download" >&2
        exit 1
    fi
    if [ "$actual" != "$expected" ]; then
        echo "error: SHA-256 mismatch for ${asset_name}" >&2
        echo "  expected: $expected" >&2
        echo "  actual:   $actual" >&2
        exit 1
    fi
}

PKG_TYPE="tarball"
if [ "$OS" = "linux" ] && [ "$FORCE_TARBALL" -eq 0 ]; then
    if command -v apt-get >/dev/null 2>&1 && command -v dpkg >/dev/null 2>&1; then
        PKG_TYPE="deb"
    elif command -v dnf >/dev/null 2>&1 || command -v yum >/dev/null 2>&1 || command -v rpm >/dev/null 2>&1; then
        PKG_TYPE="rpm"
    fi
fi

if [ "$OS" = "macos" ]; then
    ASSET="openavx-${VER_NUM}-macos-universal.tar.gz"
elif [ "$PKG_TYPE" = "deb" ]; then
    ASSET="openavx-${VER_NUM}-linux-${ARCH}.deb"
elif [ "$PKG_TYPE" = "rpm" ]; then
    ASSET="openavx-${VER_NUM}-linux-${ARCH}.rpm"
else
    ASSET="openavx-${VER_NUM}-linux-${ARCH}${LIBC_SUFFIX}.tar.gz"
fi

echo "==> Installing OpenAVX ${VERSION} (${OS}/${ARCH}, ${PKG_TYPE})..."
curl -fsSL "${BASE_URL}/SHA256SUMS" -o "$TMPDIR/SHA256SUMS"
curl -fsSL "${BASE_URL}/${ASSET}" -o "$TMPDIR/${ASSET}"
verify_sha256 "$TMPDIR/${ASSET}" "$ASSET"
echo "==> Verified SHA-256 checksum for ${ASSET}"

case "$PKG_TYPE" in
    deb)
        run_priv apt-get install -y "$TMPDIR/${ASSET}"
        ;;
    rpm)
        if command -v dnf >/dev/null 2>&1; then
            run_priv dnf install -y "$TMPDIR/${ASSET}"
        elif command -v yum >/dev/null 2>&1; then
            run_priv yum install -y "$TMPDIR/${ASSET}"
        else
            run_priv rpm -Uvh "$TMPDIR/${ASSET}"
        fi
        ;;
    tarball)
        need_cmd tar
        if [ -z "$PREFIX" ]; then
            PREFIX="/usr/local"
        fi
        mkdir -p "$PREFIX" 2>/dev/null || run_priv mkdir -p "$PREFIX"
        if [ -w "$PREFIX" ]; then
            tar -xzf "$TMPDIR/${ASSET}" -C "$PREFIX" --strip-components=1
        else
            run_priv tar -xzf "$TMPDIR/${ASSET}" -C "$PREFIX" --strip-components=1
        fi

        # Rewrite pkg-config prefix if installed outside default build prefix
        for pc_file in "${PREFIX}/lib/pkgconfig/openavx.pc" "${PREFIX}/lib64/pkgconfig/openavx.pc" "${PREFIX}"/lib/*/pkgconfig/openavx.pc; do
            if [ -f "$pc_file" ]; then
                sed "s|^prefix=.*|prefix=${PREFIX}|" "$pc_file" > "$TMPDIR/openavx.pc.tmp"
                if [ -w "$pc_file" ]; then
                    mv "$TMPDIR/openavx.pc.tmp" "$pc_file"
                else
                    run_priv mv "$TMPDIR/openavx.pc.tmp" "$pc_file"
                fi
            fi
        done

        if [ "$OS" = "linux" ] && [ "$(id -u)" -eq 0 ] || { [ "$OS" = "linux" ] && [ "$PREFIX" = "/usr/local" ]; }; then
            if command -v ldconfig >/dev/null 2>&1; then
                run_priv ldconfig || true
            fi
        fi

        case ":${PATH}:" in
            *":${PREFIX}/bin:"*) ;;
            *) echo "==> Note: add ${PREFIX}/bin to your PATH to run 'openavx' directly." ;;
        esac
        ;;
esac

echo "==> OpenAVX ${VERSION} installed."
if [ -n "${PREFIX:-}" ] && [ -x "${PREFIX}/bin/openavx" ]; then
    "${PREFIX}/bin/openavx" --version || true
elif command -v openavx >/dev/null 2>&1; then
    openavx --version || true
fi

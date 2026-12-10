#!/bin/sh
set -eu

REPO="saifmukhtar/openavx"
RELEASE_GPG_FPR="F61631D899E2608E60CE1301C7E8721E4D93520A"
VERSION="${OPENAVX_VERSION:-}"
CUSTOM_PREFIX="${OPENAVX_PREFIX:-}"
UNINSTALL="${OPENAVX_UNINSTALL:-0}"
CHANNEL="${OPENAVX_CHANNEL:-}"
if [ "${OPENAVX_ALPHA:-0}" = "1" ]; then CHANNEL="alpha"; fi
if [ "${OPENAVX_BETA:-0}" = "1" ]; then CHANNEL="beta"; fi
if [ "${OPENAVX_RC:-0}" = "1" ]; then CHANNEL="rc"; fi

for arg in "$@"; do
    case "$arg" in
        --uninstall) UNINSTALL=1 ;;
        --alpha) CHANNEL="alpha" ;;
        --beta) CHANNEL="beta" ;;
        --rc) CHANNEL="rc" ;;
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

# ---------------------------------------------------------------------------
# 1. Detect Architecture, OS, Libc, and Package / Build Capabilities
# ---------------------------------------------------------------------------
ARCH_RAW="$(uname -m)"
case "$ARCH_RAW" in
    x86_64|amd64)  ARCH="x86_64"; ARCH_PREBUILT=1 ;;
    aarch64|arm64) ARCH="arm64";  ARCH_PREBUILT=1 ;;
    armv7*|armhf|arm*) ARCH="arm32"; ARCH_PREBUILT=0 ;;
    i386|i686|x86) ARCH="x86";    ARCH_PREBUILT=0 ;;
    *)             ARCH="$ARCH_RAW"; ARCH_PREBUILT=0 ;;
esac

OS_RAW="$(uname -s)"
LIBC_SUFFIX=""
IS_ANDROID=0
HAS_PREBUILT=0
DISPLAY_OS=""

case "$OS_RAW" in
    Linux)
        if [ "$(uname -o 2>/dev/null || true)" = "Android" ] || [ -n "${TERMUX_VERSION:-}" ]; then
            OS="android"
            DISPLAY_OS="android"
            IS_ANDROID=1
            HAS_PREBUILT=0
        else
            OS="linux"
            DISPLAY_OS="linux"
            if [ -r /etc/os-release ]; then
                distro_id="$(awk -F= '$1 == "ID" { gsub(/"/, "", $2); print $2; exit }' /etc/os-release 2>/dev/null || true)"
                if [ -n "$distro_id" ]; then
                    DISPLAY_OS="$distro_id"
                fi
            fi
            case "$DISPLAY_OS" in
                nixos|guix)
                    echo "error: standard FHS/prebuilt install is not supported on ${DISPLAY_OS}; see the guide:" >&2
                    echo "       https://github.com/${REPO}#readme" >&2
                    exit 1
                    ;;
            esac
            if ldd --version 2>&1 | head -n 1 | grep -qi musl; then
                LIBC_SUFFIX="-musl"
                HAS_PREBUILT="$ARCH_PREBUILT"
            elif { command -v apt-get >/dev/null 2>&1 || command -v apt >/dev/null 2>&1; } && command -v dpkg >/dev/null 2>&1; then
                HAS_PREBUILT="$ARCH_PREBUILT"
            elif command -v dnf >/dev/null 2>&1 || command -v yum >/dev/null 2>&1 || command -v zypper >/dev/null 2>&1 || command -v rpm >/dev/null 2>&1; then
                HAS_PREBUILT="$ARCH_PREBUILT"
            elif command -v pacman >/dev/null 2>&1; then
                HAS_PREBUILT="$ARCH_PREBUILT"
            else
                HAS_PREBUILT=0
            fi
        fi
        ;;
    Darwin)
        OS="macos"
        DISPLAY_OS="macos"
        HAS_PREBUILT="$ARCH_PREBUILT"
        ;;
    *BSD*|DragonFly)
        OS="bsd"
        DISPLAY_OS="bsd"
        HAS_PREBUILT=0
        ;;
    MINGW*|MSYS*|CYGWIN*)
        echo "error: Windows detected ($OS_RAW); download the Windows installer from:" >&2
        echo "       https://github.com/${REPO}/releases/latest" >&2
        exit 1
        ;;
    *)
        OS="$OS_RAW"
        DISPLAY_OS="$OS_RAW"
        HAS_PREBUILT=0
        ;;
esac

NATIVE_PKG=""
if [ "$HAS_PREBUILT" -eq 1 ] && [ -z "$CUSTOM_PREFIX" ]; then
    if [ "$OS" = "macos" ] && command -v brew >/dev/null 2>&1; then
        NATIVE_PKG="brew"
    elif [ "$OS" = "linux" ] && [ -z "$LIBC_SUFFIX" ]; then
        if { command -v apt-get >/dev/null 2>&1 || command -v apt >/dev/null 2>&1; } && command -v dpkg >/dev/null 2>&1; then
            NATIVE_PKG="deb"
        elif command -v dnf >/dev/null 2>&1 || command -v yum >/dev/null 2>&1 || command -v zypper >/dev/null 2>&1 || command -v rpm >/dev/null 2>&1; then
            NATIVE_PKG="rpm"
        elif command -v pacman >/dev/null 2>&1 && [ "$ARCH" = "x86_64" ]; then
            NATIVE_PKG="arch"
        fi
    fi
fi

# ---------------------------------------------------------------------------
# 2. Cleanup & Terminal Arrow-Key Selection Helper (POSIX sh + /dev/tty)
# ---------------------------------------------------------------------------
TMPDIR="$(mktemp -d)"
ORIG_STTY=""
cleanup() {
    if [ -n "$ORIG_STTY" ] && [ -c /dev/tty ]; then
        stty "$ORIG_STTY" </dev/tty 2>/dev/null || true
    fi
    rm -rf "$TMPDIR"
}
trap cleanup EXIT INT TERM

# Usage: select_menu <default_idx> <opt1> <opt2> ...
# Sets MENU_CHOICE (1-based index). Auto-selects <default_idx> if no TTY.
select_menu() {
    default_idx="$1"
    shift
    count="$#"
    if [ "$count" -eq 0 ]; then
        MENU_CHOICE=0
        return
    fi

    if ! (exec </dev/tty) 2>/dev/null || ! command -v stty >/dev/null 2>&1 || ! command -v dd >/dev/null 2>&1; then
        MENU_CHOICE="$default_idx"
        return
    fi

    selected="$default_idx"
    ORIG_STTY="$(stty -g </dev/tty 2>/dev/null || true)"
    if [ -z "$ORIG_STTY" ]; then
        MENU_CHOICE="$default_idx"
        return
    fi

    draw_menu() {
        i=1
        for label in "$@"; do
            if [ "$i" -eq "$selected" ]; then
                printf '  \033[1;36m>\033[0m \033[1m%s\033[0m\n' "$label" >/dev/tty
            else
                printf '    %s\n' "$label" >/dev/tty
            fi
            i=$((i + 1))
        done
    }

    printf '\nChoose installation method (Up/Down arrows + Enter):\n' >/dev/tty
    draw_menu "$@"

    stty -icanon -echo min 1 time 0 </dev/tty 2>/dev/null || {
        ORIG_STTY=""
        MENU_CHOICE="$default_idx"
        return
    }

    while :; do
        c1="$(dd bs=1 count=1 </dev/tty 2>/dev/null | od -An -tu1 | tr -d ' \n')"
        case "$c1" in
            ""|10|13)
                break
                ;;
            27)
                c2="$(dd bs=1 count=1 </dev/tty 2>/dev/null | od -An -tu1 | tr -d ' \n')"
                if [ "$c2" = "91" ] || [ "$c2" = "79" ]; then
                    c3="$(dd bs=1 count=1 </dev/tty 2>/dev/null | od -An -tu1 | tr -d ' \n')"
                    if [ "$c3" = "65" ]; then
                        selected=$((selected > 1 ? selected - 1 : count))
                    elif [ "$c3" = "66" ]; then
                        selected=$((selected < count ? selected + 1 : 1))
                    fi
                fi
                ;;
            107|75) # k / K
                selected=$((selected > 1 ? selected - 1 : count))
                ;;
            106|74) # j / J
                selected=$((selected < count ? selected + 1 : 1))
                ;;
            49|50|51|52|53|54|55|56|57) # 1-9
                num=$((c1 - 48))
                if [ "$num" -le "$count" ]; then
                    selected="$num"
                    break
                fi
                ;;
            3) # Ctrl+C
                stty "$ORIG_STTY" </dev/tty 2>/dev/null || true
                ORIG_STTY=""
                printf '\nAborted.\n' >/dev/tty
                exit 130
                ;;
        esac
        printf '\033[%dA' "$count" >/dev/tty
        draw_menu "$@"
    done

    stty "$ORIG_STTY" </dev/tty 2>/dev/null || true
    ORIG_STTY=""
    printf '\n' >/dev/tty
    MENU_CHOICE="$selected"
}

# ---------------------------------------------------------------------------
# 3. Present Detected Platform & Interactive Arrow Selection
# ---------------------------------------------------------------------------
echo "==> OpenAVX Installer (detected: ${DISPLAY_OS}/${ARCH}${LIBC_SUFFIX})"

find_manifest() {
    for prefix_cand in "$CUSTOM_PREFIX" "/usr/local" "${HOME:-}/.local" "${PREFIX:-}" "/data/data/com.termux/files/usr"; do
        [ -n "$prefix_cand" ] || continue
        if [ -f "${prefix_cand}/share/openavx/install-manifest.txt" ]; then
            echo "${prefix_cand}/share/openavx/install-manifest.txt"
            return 0
        fi
    done
    return 1
}

is_openavx_installed() {
    if command -v brew >/dev/null 2>&1 && brew list --formula openavx >/dev/null 2>&1; then
        return 0
    fi
    if command -v dpkg-query >/dev/null 2>&1 && dpkg-query -W -f='${Status}' openavx 2>/dev/null | grep -q "install ok installed"; then
        return 0
    fi
    if command -v rpm >/dev/null 2>&1 && rpm -q openavx >/dev/null 2>&1; then
        return 0
    fi
    if command -v pacman >/dev/null 2>&1 && pacman -Qq openavx >/dev/null 2>&1; then
        return 0
    fi
    if find_manifest >/dev/null 2>&1; then
        return 0
    fi
    return 1
}

run_priv() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        echo "error: root privileges required for '$*' (install sudo or set OPENAVX_PREFIX=~/.local)" >&2
        exit 1
    fi
}

uninstall_openavx() {
    removed=0
    if command -v brew >/dev/null 2>&1 && brew list --formula openavx >/dev/null 2>&1; then
        echo "==> Uninstalling OpenAVX via Homebrew..."
        brew uninstall openavx
        removed=1
    fi
    if command -v dpkg-query >/dev/null 2>&1 && dpkg-query -W -f='${Status}' openavx 2>/dev/null | grep -q "install ok installed"; then
        echo "==> Uninstalling OpenAVX (.deb)..."
        run_priv apt-get remove -y openavx
        removed=1
    fi
    if command -v rpm >/dev/null 2>&1 && rpm -q openavx >/dev/null 2>&1; then
        echo "==> Uninstalling OpenAVX (.rpm)..."
        if command -v dnf >/dev/null 2>&1; then
            run_priv dnf remove -y openavx
        elif command -v yum >/dev/null 2>&1; then
            run_priv yum remove -y openavx
        else
            run_priv rpm -e openavx
        fi
        removed=1
    fi
    if command -v pacman >/dev/null 2>&1 && pacman -Qq openavx >/dev/null 2>&1; then
        echo "==> Uninstalling OpenAVX (pacman)..."
        run_priv pacman -R --noconfirm openavx
        removed=1
    fi

    manifest="$(find_manifest 2>/dev/null || true)"
    if [ -n "$manifest" ] && [ -f "$manifest" ]; then
        echo "==> Removing files listed in ${manifest}..."
        while IFS= read -r fpath; do
            [ -n "$fpath" ] || continue
            if [ -e "$fpath" ] || [ -L "$fpath" ]; then
                if [ -w "$fpath" ] || [ -w "$(dirname "$fpath")" ]; then
                    rm -f "$fpath"
                else
                    run_priv rm -f "$fpath"
                fi
            fi
        done < "$manifest"
        manifest_dir="$(dirname "$manifest")"
        if [ -w "$manifest" ] || [ -w "$manifest_dir" ]; then
            rm -f "$manifest"
            rmdir "$manifest_dir" 2>/dev/null || true
        else
            run_priv rm -f "$manifest"
            run_priv rmdir "$manifest_dir" 2>/dev/null || true
        fi
        if [ "$OS" = "linux" ] && command -v ldconfig >/dev/null 2>&1; then
            run_priv ldconfig || true
        fi
        removed=1
    fi

    if [ "$removed" -eq 0 ]; then
        echo "==> OpenAVX does not appear to be installed."
    else
        echo "==> OpenAVX uninstalled."
    fi
}

resolve_version() {
    if [ -z "$VERSION" ]; then
        if [ -n "$CHANNEL" ]; then
            case "$CHANNEL" in
                alpha|beta|rc) ;;
                *)
                    echo "error: invalid channel '$CHANNEL' (expected alpha, beta, or rc)" >&2
                    exit 1
                    ;;
            esac
            VERSION="$(curl -fsSL "https://api.github.com/repos/${REPO}/releases?per_page=30" 2>/dev/null | awk -v ch="$CHANNEL" '
                /"tag_name":/ {
                    tag = $0
                    sub(/.*"tag_name":[[:space:]]*"/, "", tag)
                    sub(/".*/, "", tag)
                    if (tag ~ ("-" ch "([.-]|$)")) { print tag; exit }
                }
            ' || true)"
            if [ -z "$VERSION" ]; then
                VERSION="$(curl -fsSL "https://github.com/${REPO}/releases" 2>/dev/null | grep -oE "/${REPO}/releases/tag/v[0-9]+\.[0-9]+\.[0-9]+-${CHANNEL}[^\"' <]*" | head -n 1 | sed 's|.*/||' || true)"
            fi
            if [ -z "$VERSION" ]; then
                echo "error: no ${CHANNEL} release found on GitHub" >&2
                exit 1
            fi
        else
            VERSION="$(curl -fsSLI -o /dev/null -w '%{url_effective}' "https://github.com/${REPO}/releases/latest" | sed 's|.*/||')"
            if [ -z "$VERSION" ] || [ "$VERSION" = "latest" ]; then
                echo "error: failed to resolve latest release tag from GitHub" >&2
                exit 1
            fi
        fi
    fi
    case "$VERSION" in
        v*) VER_NUM="${VERSION#v}" ;;
        *)  VER_NUM="$VERSION"; VERSION="v${VERSION}" ;;
    esac
}

if [ "$UNINSTALL" = "1" ]; then
    uninstall_openavx
    exit 0
fi

resolve_version
echo "==> Target release: ${VERSION}"

INSTALLED_NOW=0
if is_openavx_installed; then
    INSTALLED_NOW=1
fi

ACTION=""
if [ "$HAS_PREBUILT" -eq 1 ]; then
    if [ "$INSTALLED_NOW" -eq 1 ]; then
        select_menu 1 \
            "Install / Update OpenAVX (Recommended)" \
            "Install OpenAVX library only" \
            "Uninstall OpenAVX" \
            "Cancel"
        case "$MENU_CHOICE" in
            1)
                if [ -n "$NATIVE_PKG" ]; then
                    ACTION="$NATIVE_PKG"
                else
                    ACTION="tarball"
                fi
                ;;
            2)
                HAS_PREBUILT=0
                ACTION="source-make"
                ;;
            3) uninstall_openavx; exit 0 ;;
            *) echo "Cancelled."; exit 0 ;;
        esac
    else
        select_menu 1 \
            "Install OpenAVX (Recommended)" \
            "Install OpenAVX library only" \
            "Cancel"
        case "$MENU_CHOICE" in
            1)
                if [ -n "$NATIVE_PKG" ]; then
                    ACTION="$NATIVE_PKG"
                else
                    ACTION="tarball"
                fi
                ;;
            2)
                HAS_PREBUILT=0
                ACTION="source-make"
                ;;
            *) echo "Cancelled."; exit 0 ;;
        esac
    fi
else
    echo "==> No prebuilt binary for ${DISPLAY_OS}/${ARCH}; installing from source."
    if [ "$INSTALLED_NOW" -eq 1 ]; then
        select_menu 1 \
            "Install / Update OpenAVX (Recommended)" \
            "Install OpenAVX library only" \
            "Uninstall OpenAVX" \
            "Cancel"
        case "$MENU_CHOICE" in
            1) ACTION="source-cmake" ;;
            2) ACTION="source-make" ;;
            3) uninstall_openavx; exit 0 ;;
            *) echo "Cancelled."; exit 0 ;;
        esac
    else
        select_menu 1 \
            "Install OpenAVX (Recommended)" \
            "Install OpenAVX library only" \
            "Cancel"
        case "$MENU_CHOICE" in
            1) ACTION="source-cmake" ;;
            2) ACTION="source-make" ;;
            *) echo "Cancelled."; exit 0 ;;
        esac
    fi
fi

# ---------------------------------------------------------------------------
# 4. Privilege, Checksum & Install Helpers
# ---------------------------------------------------------------------------

verify_sums_gpg() {
    if ! command -v gpg >/dev/null 2>&1; then
        return 0
    fi
    if ! curl -fsSL "${BASE_URL}/SHA256SUMS.asc" -o "$TMPDIR/SHA256SUMS.asc" 2>/dev/null; then
        return 0
    fi
    if [ ! -f "$TMPDIR/openavx.asc" ]; then
        if ! curl -fsSL "${BASE_URL}/openavx.asc" -o "$TMPDIR/openavx.asc" 2>/dev/null; then
            echo "error: SHA256SUMS.asc present but openavx.asc could not be downloaded" >&2
            exit 1
        fi
    fi

    gnupg_home="$TMPDIR/gnupg"
    mkdir -p "$gnupg_home"
    chmod 700 "$gnupg_home"

    imported_fpr="$(GNUPGHOME="$gnupg_home" gpg --batch --show-keys --with-colons "$TMPDIR/openavx.asc" 2>/dev/null | awk -F: '$1 == "fpr" { print $10; exit }' || true)"
    if [ "$imported_fpr" != "$RELEASE_GPG_FPR" ]; then
        echo "error: release GPG key fingerprint mismatch" >&2
        echo "  expected: $RELEASE_GPG_FPR" >&2
        echo "  actual:   ${imported_fpr:-none}" >&2
        exit 1
    fi

    GNUPGHOME="$gnupg_home" gpg --batch --quiet --import "$TMPDIR/openavx.asc" 2>/dev/null
    if ! GNUPGHOME="$gnupg_home" gpg --batch --status-fd 1 --verify "$TMPDIR/SHA256SUMS.asc" "$TMPDIR/SHA256SUMS" 2>/dev/null | grep -q "VALIDSIG ${RELEASE_GPG_FPR}"; then
        echo "error: GPG signature verification failed for SHA256SUMS" >&2
        exit 1
    fi
    echo "==> Verified GPG signature for SHA256SUMS (${RELEASE_GPG_FPR})"
}

verify_sha256() {
    file_path="$1"
    asset_name="$2"
    sums_path="$TMPDIR/SHA256SUMS"
    expected="$(awk -v name="$asset_name" '$2 == name || $2 == "./" name { print $1; exit }' "$sums_path")"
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

resolve_asset_from_sums() {
    pattern="$1"
    fallback="$2"
    found="$(awk -v pat="$pattern" '{
        if (NF >= 2) {
            f = $2
            sub(/^\.\//, "", f)
            if (f ~ pat) { print f; exit }
        }
    }' "$TMPDIR/SHA256SUMS" 2>/dev/null || true)"
    if [ -n "$found" ]; then
        echo "$found"
    else
        echo "$fallback"
    fi
}

default_prefix() {
    if [ -n "$CUSTOM_PREFIX" ]; then
        echo "$CUSTOM_PREFIX"
    elif [ "$IS_ANDROID" -eq 1 ] && [ -n "${PREFIX:-}" ]; then
        echo "$PREFIX"
    elif [ "$IS_ANDROID" -eq 1 ] && [ -d "/data/data/com.termux/files/usr" ]; then
        echo "/data/data/com.termux/files/usr"
    else
        echo "/usr/local"
    fi
}

# ---------------------------------------------------------------------------
# 5. Execute Selected Installation Method
# ---------------------------------------------------------------------------
if [ "$ACTION" = "brew" ]; then
    echo "==> Installing OpenAVX via Homebrew (saifmukhtar/openavx)..."
    brew tap saifmukhtar/openavx
    NONINTERACTIVE=1 brew install saifmukhtar/openavx/openavx
    echo "==> OpenAVX installed via Homebrew."
    if command -v openavx >/dev/null 2>&1; then
        openavx --version || true
    fi
    exit 0
fi

BASE_URL="https://github.com/${REPO}/releases/download/${VERSION}"

case "$ACTION" in
    deb|rpm|arch|tarball)
        curl -fsSL "${BASE_URL}/SHA256SUMS" -o "$TMPDIR/SHA256SUMS"
        verify_sums_gpg

        if [ "$OS" = "macos" ]; then
            ASSET="$(resolve_asset_from_sums '^openavx-.*-macos-universal\.tar\.gz$' "openavx-${VER_NUM}-macos-universal.tar.gz")"
        elif [ "$ACTION" = "deb" ]; then
            ASSET="$(resolve_asset_from_sums "^openavx-.*-linux-${ARCH}\\.deb\$" "openavx-${VER_NUM}-linux-${ARCH}.deb")"
        elif [ "$ACTION" = "rpm" ]; then
            ASSET="$(resolve_asset_from_sums "^openavx-.*-linux-${ARCH}\\.rpm\$" "openavx-${VER_NUM}-linux-${ARCH}.rpm")"
        elif [ "$ACTION" = "arch" ]; then
            ASSET="$(resolve_asset_from_sums "^openavx-.*-${ARCH}\\.pkg\\.tar\\.zst\$" "openavx-${VER_NUM}-1-${ARCH}.pkg.tar.zst")"
        else
            ASSET="$(resolve_asset_from_sums "^openavx-.*-linux-${ARCH}${LIBC_SUFFIX}\\.tar\\.gz\$" "openavx-${VER_NUM}-linux-${ARCH}${LIBC_SUFFIX}.tar.gz")"
        fi

        echo "==> Installing OpenAVX ${VERSION} (${ASSET}, ${ACTION})..."
        curl -fsSL "${BASE_URL}/${ASSET}" -o "$TMPDIR/${ASSET}"
        verify_sha256 "$TMPDIR/${ASSET}" "$ASSET"
        echo "==> Verified SHA-256 checksum for ${ASSET}"

        case "$ACTION" in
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
            arch)
                if curl -fsSL "${BASE_URL}/${ASSET}.sig" -o "$TMPDIR/${ASSET}.sig" 2>/dev/null && \
                   curl -fsSL "${BASE_URL}/openavx.asc" -o "$TMPDIR/openavx.asc" 2>/dev/null; then
                    KEY_ID="$(gpg --show-keys --with-colons "$TMPDIR/openavx.asc" 2>/dev/null | awk -F: '$1 == "fpr" { print $10; exit }' || true)"
                    run_priv pacman-key --add "$TMPDIR/openavx.asc" || true
                    if [ -n "$KEY_ID" ]; then
                        run_priv pacman-key --lsign-key "$KEY_ID" || true
                    fi
                fi
                run_priv pacman -U --noconfirm "$TMPDIR/${ASSET}"
                ;;
            tarball)
                need_cmd tar
                INSTALL_PREFIX="$(default_prefix)"
                mkdir -p "$INSTALL_PREFIX" 2>/dev/null || run_priv mkdir -p "$INSTALL_PREFIX"
                if [ -w "$INSTALL_PREFIX" ]; then
                    tar -xzf "$TMPDIR/${ASSET}" -C "$INSTALL_PREFIX" --strip-components=1
                else
                    run_priv tar -xzf "$TMPDIR/${ASSET}" -C "$INSTALL_PREFIX" --strip-components=1
                fi

                manifest_dir="${INSTALL_PREFIX}/share/openavx"
                tar -tzf "$TMPDIR/${ASSET}" | sed -n "s|^[^/]*/\(.*\)|${INSTALL_PREFIX}/\1|p" | grep -v '/$' > "$TMPDIR/install-manifest.txt" || true
                if [ -s "$TMPDIR/install-manifest.txt" ]; then
                    mkdir -p "$manifest_dir" 2>/dev/null || run_priv mkdir -p "$manifest_dir"
                    if [ -w "$manifest_dir" ]; then
                        mv "$TMPDIR/install-manifest.txt" "${manifest_dir}/install-manifest.txt"
                    else
                        run_priv mv "$TMPDIR/install-manifest.txt" "${manifest_dir}/install-manifest.txt"
                    fi
                fi

                for pc_file in "${INSTALL_PREFIX}/lib/pkgconfig/openavx.pc" "${INSTALL_PREFIX}/lib64/pkgconfig/openavx.pc" "${INSTALL_PREFIX}"/lib/*/pkgconfig/openavx.pc; do
                    if [ -f "$pc_file" ]; then
                        sed "s|^prefix=.*|prefix=${INSTALL_PREFIX}|" "$pc_file" > "$TMPDIR/openavx.pc.tmp"
                        if [ -w "$pc_file" ]; then
                            mv "$TMPDIR/openavx.pc.tmp" "$pc_file"
                        else
                            run_priv mv "$TMPDIR/openavx.pc.tmp" "$pc_file"
                        fi
                    fi
                done

                if [ "$OS" = "linux" ] && { [ "$(id -u)" -eq 0 ] || [ "$INSTALL_PREFIX" = "/usr/local" ]; }; then
                    if command -v ldconfig >/dev/null 2>&1; then
                        run_priv ldconfig || true
                    fi
                fi

                case ":${PATH}:" in
                    *":${INSTALL_PREFIX}/bin:"*) ;;
                    *) echo "==> Note: add ${INSTALL_PREFIX}/bin to your PATH to run 'openavx' directly." ;;
                esac
                ;;
        esac
        ;;

    source-cmake|source-make)
        need_cmd tar

        missing_tools=""
        if ! command -v cc >/dev/null 2>&1 && ! command -v clang >/dev/null 2>&1 && ! command -v gcc >/dev/null 2>&1; then
            missing_tools="compiler"
        fi
        if [ "$ACTION" = "source-cmake" ] && ! command -v cmake >/dev/null 2>&1; then
            missing_tools="${missing_tools:+${missing_tools}, }cmake"
        elif [ "$ACTION" = "source-make" ] && ! command -v make >/dev/null 2>&1; then
            missing_tools="${missing_tools:+${missing_tools}, }make"
        fi

        if [ -n "$missing_tools" ]; then
            install_deps() {
                if [ "$IS_ANDROID" -eq 1 ] && command -v pkg >/dev/null 2>&1; then
                    pkg install -y cmake clang make
                elif [ "$OS" = "macos" ]; then
                    if ! command -v cc >/dev/null 2>&1 && ! command -v clang >/dev/null 2>&1; then
                        echo "error: Apple Command Line Tools required (run: xcode-select --install)" >&2
                        return 1
                    fi
                    if command -v brew >/dev/null 2>&1; then
                        brew install cmake
                    else
                        echo "error: install Homebrew or CMake from https://cmake.org/download/" >&2
                        return 1
                    fi
                elif [ "$OS" = "linux" ]; then
                    if command -v apt-get >/dev/null 2>&1; then
                        run_priv apt-get update && run_priv apt-get install -y cmake build-essential
                    elif command -v dnf >/dev/null 2>&1; then
                        run_priv dnf install -y cmake gcc make
                    elif command -v yum >/dev/null 2>&1; then
                        run_priv yum install -y cmake gcc make
                    elif command -v pacman >/dev/null 2>&1; then
                        run_priv pacman -Sy --noconfirm cmake base-devel
                    elif command -v apk >/dev/null 2>&1; then
                        run_priv apk add --no-cache cmake build-base linux-headers
                    elif command -v zypper >/dev/null 2>&1; then
                        run_priv zypper install -y cmake gcc make
                    else
                        echo "error: missing (${missing_tools}); install them with your package manager" >&2
                        return 1
                    fi
                elif [ "$OS" = "bsd" ] && command -v pkg >/dev/null 2>&1; then
                    run_priv pkg install -y cmake gmake
                else
                    echo "error: missing (${missing_tools}); install them manually first" >&2
                    return 1
                fi
            }

            if (exec </dev/tty) 2>/dev/null; then
                printf '==> Missing build tools (%s). Install them now? [Y/n]: ' "$missing_tools" >/dev/tty
                read -r reply </dev/tty || reply="y"
                case "$reply" in
                    ""|y|Y|yes|YES) install_deps ;;
                    *) echo "Cancelled."; exit 1 ;;
                esac
            elif [ "$IS_ANDROID" -eq 1 ] || [ "$(id -u)" -eq 0 ]; then
                echo "==> Installing missing build tools (${missing_tools})..."
                install_deps
            else
                echo "error: missing build tools (${missing_tools}); install cmake and a C compiler, then re-run" >&2
                exit 1
            fi
        fi

        if ! command -v cc >/dev/null 2>&1 && ! command -v clang >/dev/null 2>&1 && ! command -v gcc >/dev/null 2>&1; then
            echo "error: C compiler still not found after dependency setup" >&2
            exit 1
        fi
        if [ "$ACTION" = "source-cmake" ]; then
            need_cmd cmake
        else
            need_cmd make
        fi

        INSTALL_PREFIX="$(default_prefix)"
        JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)"
        SRC_TARBALL="${VERSION}.tar.gz"
        SRC_URL="https://github.com/${REPO}/archive/refs/tags/${SRC_TARBALL}"

        echo "==> Downloading OpenAVX ${VERSION} source..."
        curl -fsSL "$SRC_URL" -o "$TMPDIR/src.tar.gz"
        mkdir -p "$TMPDIR/src"
        tar -xzf "$TMPDIR/src.tar.gz" -C "$TMPDIR/src" --strip-components=1

        if [ "$ACTION" = "source-cmake" ]; then
            echo "==> Building OpenAVX ${VERSION} with CMake..."
            cmake -B "$TMPDIR/src/build" -S "$TMPDIR/src" \
                -DCMAKE_BUILD_TYPE=Release \
                -DCMAKE_C_EXTENSIONS=OFF \
                -DBUILD_TESTING=OFF \
                -DCMAKE_INSTALL_PREFIX="$INSTALL_PREFIX"
            cmake --build "$TMPDIR/src/build" -j"$JOBS"
            mkdir -p "$INSTALL_PREFIX" 2>/dev/null || run_priv mkdir -p "$INSTALL_PREFIX"
            if [ -w "$INSTALL_PREFIX" ]; then
                cmake --install "$TMPDIR/src/build"
            else
                run_priv cmake --install "$TMPDIR/src/build"
            fi
            if [ -f "$TMPDIR/src/build/install_manifest.txt" ]; then
                manifest_dir="${INSTALL_PREFIX}/share/openavx"
                mkdir -p "$manifest_dir" 2>/dev/null || run_priv mkdir -p "$manifest_dir"
                if [ -w "$manifest_dir" ]; then
                    cp "$TMPDIR/src/build/install_manifest.txt" "${manifest_dir}/install-manifest.txt"
                else
                    run_priv cp "$TMPDIR/src/build/install_manifest.txt" "${manifest_dir}/install-manifest.txt"
                fi
            fi
        else
            echo "==> Building minimal libopenavx ${VERSION} with Make..."
            make -C "$TMPDIR/src" -j"$JOBS"
            mkdir -p "$INSTALL_PREFIX" 2>/dev/null || run_priv mkdir -p "$INSTALL_PREFIX"
            if [ -w "$INSTALL_PREFIX" ]; then
                make -C "$TMPDIR/src" PREFIX="$INSTALL_PREFIX" install
            else
                run_priv make -C "$TMPDIR/src" PREFIX="$INSTALL_PREFIX" install
            fi
            manifest_dir="${INSTALL_PREFIX}/share/openavx"
            printf '%s\n' \
                "${INSTALL_PREFIX}/include/openavx.h" \
                "${INSTALL_PREFIX}/include/openavx.hpp" \
                "${INSTALL_PREFIX}/lib/libopenavx.so" \
                "${INSTALL_PREFIX}/lib/libopenavx.dylib" \
                "${INSTALL_PREFIX}/lib/libopenavx.a" \
                "${INSTALL_PREFIX}/lib/pkgconfig/openavx.pc" > "$TMPDIR/install-manifest.txt"
            mkdir -p "$manifest_dir" 2>/dev/null || run_priv mkdir -p "$manifest_dir"
            if [ -w "$manifest_dir" ]; then
                mv "$TMPDIR/install-manifest.txt" "${manifest_dir}/install-manifest.txt"
            else
                run_priv mv "$TMPDIR/install-manifest.txt" "${manifest_dir}/install-manifest.txt"
            fi
        fi

        if [ "$OS" = "linux" ] && { [ "$(id -u)" -eq 0 ] || [ "$INSTALL_PREFIX" = "/usr/local" ]; }; then
            if command -v ldconfig >/dev/null 2>&1; then
                run_priv ldconfig || true
            fi
        fi

        if [ "$ACTION" = "source-cmake" ]; then
            case ":${PATH}:" in
                *":${INSTALL_PREFIX}/bin:"*) ;;
                *) echo "==> Note: add ${INSTALL_PREFIX}/bin to your PATH to run 'openavx' directly." ;;
            esac
        fi
        ;;
esac

echo "==> OpenAVX ${VERSION} installed."
if [ -n "${INSTALL_PREFIX:-}" ] && [ -x "${INSTALL_PREFIX}/bin/openavx" ]; then
    "${INSTALL_PREFIX}/bin/openavx" --version || true
elif command -v openavx >/dev/null 2>&1; then
    openavx --version || true
fi

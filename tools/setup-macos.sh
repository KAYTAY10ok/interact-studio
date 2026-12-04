#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 || $(uname -s) != Darwin ]]; then
    echo 'Usage on macOS: bash tools/setup-macos.sh <dependency-prefix> <Qt-5-prefix>' >&2
    exit 2
fi

mkdir -p "$1"
prefix=$(cd "$1" && pwd -P)
qt_prefix=$(cd "$2" && pwd -P)
staging=$(mktemp -d "${TMPDIR:-/tmp}/interact-deps.XXXXXX")
trap 'rm -rf "$staging"' EXIT

fetch_source() {
    local repository=$1 revision=$2 checksum=$3 destination=$4
    curl -fsSL --retry 3 "https://codeload.github.com/lxqt/$repository/tar.gz/$revision" \
        -o "$staging/source.tar.gz"
    printf '%s  %s\n' "$checksum" "$staging/source.tar.gz" | shasum -a 256 -c -
    mkdir -p "$destination"
    tar -xzf "$staging/source.tar.gz" -C "$destination" --strip-components 1
}

# LXQt Build Tools 0.13.0 and QTermWidget 1.4.0 both support Qt 5.15.
fetch_source lxqt-build-tools 1304079edbe62c8c9e528de8ee0cf1a1119724dc \
    0a5f0a16ad8d9edfc85da2414277c09a57681052d82b2faedab80913c089710f "$staging/lxqt"
fetch_source qtermwidget 58981da1625810aa0a3dcc605bacba73f580ccdd \
    3dbf89156acf68a91788ccf6b81cfd5f46aaa0c4ee8d213ec12d4e015a3d69ca "$staging/qtermwidget"

cmake -S "$staging/lxqt" -B "$staging/lxqt-build" \
    -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_PREFIX_PATH="$qt_prefix" \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build "$staging/lxqt-build" --target install

cmake -S "$staging/qtermwidget" -B "$staging/terminal-build" \
    -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_PREFIX_PATH="$qt_prefix;$prefix" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build "$staging/terminal-build" --parallel 2
cmake --install "$staging/terminal-build"

notices="$prefix/share/qtermwidget5/licenses"
mkdir -p "$notices"
cp "$staging/qtermwidget/"LICENSE* "$staging/qtermwidget/AUTHORS" "$notices/"

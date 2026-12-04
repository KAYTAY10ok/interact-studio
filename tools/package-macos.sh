#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 4 || $(uname -s) != Darwin ]]; then
    echo 'Usage on macOS: bash tools/package-macos.sh <CMake-build-dir> <dependency-prefix> <Qt-5-prefix> <output-dir>' >&2
    exit 2
fi

repo=$(cd "$(dirname "$0")/.." && pwd -P)
build_dir=$(cd "$1" && pwd -P)
deps=$(cd "$2" && pwd -P)
qt_prefix=$(cd "$3" && pwd -P)
mkdir -p "$4"
output=$(cd "$4" && pwd -P)
version=$(cat "$repo/VERSION")
arch=$(uname -m)

case "$arch" in
    arm64)
        rg_target=aarch64-apple-darwin
        rg_sha=378e973289176ca0c6054054ee7f631a065874a352bf43f0fa60ef079b6ba715
        ;;
    x86_64)
        rg_target=x86_64-apple-darwin
        rg_sha=64811cb24e77cac3057d6c40b63ac9becf9082eedd54ca411b475b755d334882
        ;;
    *) echo "Unsupported macOS architecture: $arch" >&2; exit 2 ;;
esac

staging=$(mktemp -d "${TMPDIR:-/tmp}/interact-package.XXXXXX")
trap 'rm -rf "$staging"' EXIT
staging=$(cd "$staging" && pwd -P)
bundle="$staging/Interact Studio.app"
ditto "$build_dir/Interact Studio.app" "$bundle"
exe="$bundle/Contents/MacOS/Interact Studio"
resources="$bundle/Contents/Resources"

# QTermWidget uses these paths when its original install prefix is absent.
for directory in kb-layouts color-schemes; do
    ditto "$deps/share/qtermwidget5/$directory" "$resources/$directory"
done
ditto "$deps/share/qtermwidget5/licenses" "$resources/Licenses/QTermWidget"
cp "$repo/LICENSE" "$resources/Licenses/Interact-Studio.txt"

rg_version=15.1.0
rg_name="ripgrep-$rg_version-$rg_target"
curl -fsSL --retry 3 "https://github.com/BurntSushi/ripgrep/releases/download/$rg_version/$rg_name.tar.gz" \
    -o "$staging/$rg_name.tar.gz"
printf '%s  %s\n' "$rg_sha" "$staging/$rg_name.tar.gz" | shasum -a 256 -c -
tar -xzf "$staging/$rg_name.tar.gz" -C "$staging"
rg_exe="$bundle/Contents/MacOS/rg"
install -m 755 "$staging/$rg_name/rg" "$rg_exe"
mkdir -p "$resources/Licenses/ripgrep"
cp "$staging/$rg_name/"{COPYING,LICENSE-MIT,UNLICENSE} "$resources/Licenses/ripgrep/"

frameworks="$bundle/Contents/Frameworks"
cocoa="$bundle/Contents/PlugIns/platforms/libqcocoa.dylib"
mkdir -p "$(dirname "$cocoa")"
install -m 755 "$qt_prefix/plugins/platforms/libqcocoa.dylib" "$cocoa"
printf '[Paths]\nPlugins = PlugIns\n' > "$resources/qt.conf"
"$qt_prefix/bin/macdeployqt" "$bundle" -no-plugins
plutil -lint "$bundle/Contents/Info.plist"
test "$(lipo -archs "$exe")" = "$arch"
test "$(lipo -archs "$rg_exe")" = "$arch"

library_paths=("$qt_prefix/lib" "$deps/lib")
if command -v brew >/dev/null && [[ "$qt_prefix" == "$(brew --cellar qt@5)/"* ]]; then
    brew_prefix=$(brew --prefix)
    while IFS= read -r formula; do
        library_paths+=("$brew_prefix/opt/$formula/lib")
    done < <(brew deps --installed --formula qt@5)
fi

# Homebrew libraries can use transitive @rpath references that Qt's deployment
# tool leaves unresolved. Give each one a bundle-relative load command.
bundle_dependencies() {
    local binary=$1 libraries identity library dependency suffix directory candidate
    identity=$(otool -D "$binary" | sed -n '2p')
    libraries=$(otool -L "$binary" | sed -n 's/^[[:space:]]*\(.*\) (compatibility version .*/\1/p')
    while IFS= read -r library; do
        if [[ "$library" == "$identity" ]]; then continue; fi
        case "$library" in
            /usr/lib/*|/System/Library/*|'') continue ;;
            @rpath/*)
                suffix=${library#@rpath/}
                dependency="$frameworks/$suffix"
                if [[ ! -f "$dependency" && "$suffix" == *.dylib && "$suffix" != */* ]]; then
                    for directory in "${library_paths[@]}"; do
                        candidate="$directory/$suffix"
                        if [[ ! -f "$candidate" ]]; then continue; fi
                        install -m 755 "$candidate" "$dependency"
                        install_name_tool -id "@rpath/$suffix" "$dependency"
                        bundle_dependencies "$dependency"
                        break
                    done
                fi
                install_name_tool -change "$library" "@executable_path/../Frameworks/$suffix" "$binary"
                ;;
            @executable_path/*) dependency="$bundle/Contents/MacOS/${library#@executable_path/}" ;;
            @loader_path/*) dependency="$(dirname "$binary")/${library#@loader_path/}" ;;
            *) dependency= ;;
        esac
        if [[ -z "$dependency" || ! -f "$dependency" ||
              $(cd "$(dirname "$dependency")" && pwd -P) != "$bundle/Contents/"* ]]; then
            echo "Unbundled dependency in $binary: $library" >&2
            exit 1
        fi
    done <<< "$libraries"
}

while IFS= read -r -d '' binary; do
    if [[ $(file -b "$binary") != Mach-O* ]]; then continue; fi
    bundle_dependencies "$binary"
done < <(find "$bundle/Contents" -type f -print0)

codesign --force --deep --sign - "$bundle"
codesign --verify --deep --strict "$bundle"
clean_path=/usr/bin:/bin:/usr/sbin:/sbin
env -i HOME="$HOME" PATH="$clean_path" QT_QPA_PLATFORM=cocoa "$exe" --version
env -i HOME="$HOME" PATH="$clean_path" "$rg_exe" --version
archive="InteractStudio-v$version-macos-$arch.zip"
ditto -c -k --sequesterRsrc --keepParent "$bundle" "$staging/$archive"
mv -f "$staging/$archive" "$output/$archive"
printf '%s\n' "$output/$archive"

#!/usr/bin/env bash
set -euo pipefail

build_dir="$(realpath "${1:?Usage: appimage.sh BUILD_DIRECTORY OUTPUT_DIRECTORY}")"
mkdir -p "${2:?Missing output directory}"
output_dir="$(realpath "$2")"
work_dir="$(mktemp -d)"
trap 'rm -rf "$work_dir"' EXIT
cd "$work_dir"
mkdir tools

fetch_tool() {
    local url="$1" checksum="$2" file="$3"
    curl --fail --location --retry 3 "$url" --output "$file"
    printf '%s  %s\n' "$checksum" "$file" | sha256sum --check
    chmod +x "$file"
}

fetch_tool https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage \
    c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d tools/linuxdeploy-x86_64.AppImage
fetch_tool https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage \
    15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724 tools/linuxdeploy-plugin-qt-x86_64.AppImage

export APPIMAGE_EXTRACT_AND_RUN=1
export PATH="$work_dir/tools:$PATH"
export QMAKE="$(command -v qmake6)"
DESTDIR="$work_dir/AppDir" cmake --install "$build_dir" --prefix /usr

desktop=AppDir/usr/share/applications/qdisksurfacecheck.desktop
icon=AppDir/usr/share/icons/hicolor/scalable/apps/qdisksurfacecheck.svg
deploy_args=(--appdir AppDir --desktop-file "$desktop" --icon-file "$icon"
    --executable AppDir/usr/bin/qdisksurfacecheck
    --executable AppDir/usr/libexec/qdisksurfacecheck-helper --plugin qt)

./tools/linuxdeploy-x86_64.AppImage "${deploy_args[@]}"

notices=AppDir/usr/share/doc/qdisksurfacecheck/bundled-licenses
mkdir -p "$notices"
cp /usr/share/common-licenses/{GPL-2,GPL-3,LGPL-2.1,LGPL-3} "$notices/"
# Record distribution sources and collect copyright notices for the bundled libraries.
find AppDir/usr -name '*.so*' -printf '%f\n' | sort -u > libraries.txt
dpkg-query -S '*.so*' > owners.txt
awk -F': ' 'NR == FNR { libs[$1] = 1; next }
    { n = split($2, path, "/"); if (path[n] in libs) print $1 }' libraries.txt owners.txt |
    sort -u > packages.txt
: > "$notices/sources.tsv"
while IFS= read -r package; do
    dpkg-query -W -f='${binary:Package}\t${source:Package}\t${source:Version}\n' "$package" >> "$notices/sources.tsv"
    copyright="/usr/share/doc/${package%%:*}/copyright"
    if [[ -f "$copyright" ]]; then
        cp --dereference "$copyright" "$notices/${package%%:*}.copyright"
    fi
done < packages.txt

./tools/linuxdeploy-x86_64.AppImage --appdir AppDir --output appimage
version="$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build_dir/CMakeCache.txt")"
images=(./*.AppImage)
if [[ -z "$version" || "${#images[@]}" -ne 1 || ! -f "${images[0]}" ]]; then
    echo "Expected one AppImage and a CMake project version" >&2
    exit 1
fi
mv "${images[0]}" "$output_dir/qdisksurfacecheck-$version-x86_64.AppImage"

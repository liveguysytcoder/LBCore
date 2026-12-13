#!/usr/bin/env bash
# Makes dist/LBCore-<version>-<platform>.tar.gz (Linux) or .zip (Windows) from a finished build/.
#   bash scripts/release_package.sh <version> linux-x86_64|linux-aarch64|windows-x64
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
version="${1:?version}"; platform="${2:?platform}"
name="LBCore-$version-$platform"
stage="dist/$name"
[ -f LICENSE ] || { echo "error: no LICENSE file in the repository root. Add one before releasing." >&2; exit 1; }

rm -rf "$stage"; mkdir -p "$stage/licenses" "$stage/docs"
cp README.md LICENSE THIRD_PARTY_NOTICES.md "$stage/"
# The file is identical to what the server generates on first run.
tr -d '\r' < packaging/windows/server.properties > "$stage/server.properties"

case "$platform" in
    windows-*)
        cp build/Release/LBCore.exe scripts/start.bat scripts/firewall.ps1 "$stage/"
        cp docs/WINDOWS.md "$stage/docs/" ;;
    *)
        cp build/LBCore "$stage/"; chmod 755 "$stage/LBCore"
        cp docs/LINUX.md "$stage/docs/" ;;
esac

# License texts of what was actually built in.
for dep in .deps/*/; do
    [ -d "$dep" ] || continue
    find "$dep" -type f \( -iname 'LICENSE*' -o -iname 'COPYING*' \) -not -path '*/.git/*' | while read -r f; do
        rel="${f#.deps/}"; cp "$f" "$stage/licenses/${rel//\//_}"
    done
done
if [ -d build/vcpkg_installed ]; then
    for f in build/vcpkg_installed/*/share/*/copyright; do
        [ -f "$f" ] && cp "$f" "$stage/licenses/$(basename "$(dirname "$f")")-copyright.txt"
    done
fi
[ -n "$(ls -A "$stage/licenses")" ] || { echo "error: no third-party license files found" >&2; exit 1; }

cd dist
case "$platform" in
    windows-*) 7z a -tzip "$name.zip" "$name" >/dev/null ;;
    *)         tar -czf "$name.tar.gz" "$name" ;;
esac
ls -l

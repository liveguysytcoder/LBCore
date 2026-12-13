#!/usr/bin/env bash
# CI only (build.yml and release.yml): configure or build in build/, on Linux and Windows.
#   bash scripts/ci_configure_build.sh configure|build
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
mkdir -p logs
root="${GITHUB_WORKSPACE:-$PWD}"
root="${root//\\//}"   # forward slashes for CMake on Windows

case "${1:-}" in
    configure)
        args=(-S . -B build -DCMAKE_BUILD_TYPE=Release
              "-DFETCHCONTENT_SOURCE_DIR_LBCORE_LEVELDB_MCPE=$root/.deps/leveldb")
        if [ "${RUNNER_OS:-}" = "Windows" ]; then
            # No preset: CMakePresets.json names Visual Studio 2022, windows-latest now has 2026.
            # libdatachannel, OpenSSL and zlib come from vcpkg (vcpkg.json).
            args+=(-A x64
                   "-DCMAKE_TOOLCHAIN_FILE=${VCPKG_INSTALLATION_ROOT//\\//}/scripts/buildsystems/vcpkg.cmake"
                   -DVCPKG_MANIFEST_MODE=ON
                   -DVCPKG_TARGET_TRIPLET=x64-windows-static
                   -DCMAKE_POLICY_DEFAULT_CMP0091=NEW
                   '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>')
        else
            args+=("-DFETCHCONTENT_SOURCE_DIR_LBCORE_LIBDATACHANNEL=$root/.deps/libdatachannel")
        fi
        cmake "${args[@]}" 2>&1 | tee logs/1-configure.log ;;
    build)
        cmake --build build --config Release --parallel "$(nproc)" 2>&1 | tee logs/2-build.log ;;
    *) echo "usage: $0 configure|build" >&2; exit 2 ;;
esac

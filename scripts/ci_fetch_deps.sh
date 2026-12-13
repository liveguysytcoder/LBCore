#!/usr/bin/env bash
# Downloads the sources CMake would otherwise fetch, into .deps/, so CI can cache them.
# Repositories, tag and commit are read from CMakeLists.txt (the only place they are pinned).
#   bash scripts/ci_fetch_deps.sh leveldb [libdatachannel]
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

pin() {
    local v
    v="$(sed -nE "s/^set\($1 \"([^\"]*)\".*/\1/p" CMakeLists.txt)"
    [ -n "$v" ] || { echo "error: $1 not found in CMakeLists.txt" >&2; exit 1; }
    printf '%s' "$v"
}

fetch() { # <name> <repo> <tag-or-commit>
    local dir=".deps/$1"
    if [ -f "$dir/.lbcore-complete" ]; then echo "$1: already in $dir"; return; fi
    rm -rf "$dir"
    git init -q "$dir"
    git -C "$dir" remote add origin "$2"
    git -C "$dir" fetch -q --depth 1 origin "$3"
    git -C "$dir" checkout -q FETCH_HEAD
    git -C "$dir" submodule update -q --init --recursive --depth 1
    touch "$dir/.lbcore-complete"
    echo "$1: $(git -C "$dir" rev-parse HEAD)"
}

for dep in "$@"; do
    case "$dep" in
        leveldb)
            repo="$(pin LBCORE_LEVELDB_REPO)"; ref="$(pin LBCORE_LEVELDB_COMMIT)"
            fetch leveldb "$repo" "$ref" ;;
        libdatachannel)
            repo="$(pin LBCORE_LIBDATACHANNEL_REPO)"; ref="$(pin LBCORE_LIBDATACHANNEL_TAG)"
            fetch libdatachannel "$repo" "$ref" ;;
        *) echo "error: unknown dependency $dep" >&2; exit 1 ;;
    esac
done

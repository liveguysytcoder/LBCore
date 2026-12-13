# Changelog: GitHub CI and releases

New
- .github/workflows/build.yml: build, ctest and smoke test on ubuntu-22.04, ubuntu-24.04, ubuntu-24.04-arm, windows-latest.
- .github/workflows/release.yml: on v* tags, packages for linux-x86_64, linux-aarch64, windows-x64, SHA256SUMS, GitHub Release. A tag containing "-" is a pre-release.
- scripts/ci_fetch_deps.sh, ci_configure_build.sh, ci_show_errors.sh, release_package.sh
- README.md (with badge), THIRD_PARTY_NOTICES.md, .gitattributes

Changed
- .github/workflows/windows.yml: manual only, windows-2022, pinned actions, ilammy/msvc-dev-cmd replaced by a script step, duplicate Linux job removed.
- .github/workflows/android.yml: pinned actions, contents: read.

Unchanged: all C++ code, CMake files, both smoke tests.

Action pins
- actions/checkout v7.0.1, actions/cache v6.1.0, actions/upload-artifact v7.0.1, actions/download-artifact v8.0.1

Dates
- GitHub removes ubuntu-22.04 runners on 2027-04-17 (brownouts from 2027-03-23). Change build.yml and release.yml before then.

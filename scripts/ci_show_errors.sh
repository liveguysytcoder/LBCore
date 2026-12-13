#!/usr/bin/env bash
# CI only: after a failed job, print the lines worth pasting back (also into the run's Summary page).
cd "$(dirname "${BASH_SOURCE[0]}")/.."
report() {
    echo "=== PASTE FROM HERE: ${JOB_LABEL:-job} ==="
    shopt -s nullglob
    logs=(logs/*.log)
    if [ ${#logs[@]} -eq 0 ]; then
        echo "No log files: it failed before configure. Copy the red step's last 40 lines."
    else
        echo "--- first error lines ---"
        grep -nE 'CMake Error|fatal error|error:|error [A-Z]+[0-9]+|undefined reference|FAIL|\*\*\*|Killed' "${logs[@]}" | head -n 30
        last="${logs[${#logs[@]}-1]}"
        echo "--- last 30 lines of $last ---"
        tail -n 30 "$last"
    fi
    echo "=== PASTE TO HERE ==="
}
out="$(report)"
printf '%s\n' "$out"
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    { echo '```'; printf '%s\n' "$out"; echo '```'; } >> "$GITHUB_STEP_SUMMARY"
fi

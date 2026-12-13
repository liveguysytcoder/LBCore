#!/usr/bin/env bash
# Smoke test for LBCore on Linux.
#
#   scripts/smoke_test.sh [path/to/LBCore]
#
# Starts the server in a temporary directory, waits for the TCP signaling port,
# asks GET /v1/join, checks the reply is JSON with a "protocol" field, checks
# nethernet_identity.pem was created, stops the server with SIGINT and checks
# it exits with status 0.
#
# The binary is the first argument, else $LBCORE_BIN, else build/LBCore next to
# this script's project root. Set LBCORE_SMOKE_PORT to use another port than
# 19132 (the same port is used for TCP signaling and for WebRTC UDP).
# Exit status: 0 = all checks passed, 1 = a check failed.

set -u -o pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="${1:-${LBCORE_BIN:-$ROOT/build/LBCore}}"
PORT="${LBCORE_SMOKE_PORT:-19132}"
START_TIMEOUT="${LBCORE_SMOKE_START_TIMEOUT:-30}"
STOP_TIMEOUT="${LBCORE_SMOKE_STOP_TIMEOUT:-15}"

fail() { echo "FAIL: $*" >&2; FAILED=1; exit 1; }
pass() { echo "ok:   $*"; }

command -v curl >/dev/null 2>&1 || { echo "FAIL: curl is not installed" >&2; exit 1; }
[ -x "$BIN" ] || { echo "FAIL: server binary not found or not executable: $BIN" >&2; exit 1; }
BIN="$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/lbcore-smoke.XXXXXX")" || exit 1
PID=""
FAILED=0

cleanup() {
    if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null; then
        kill -KILL "$PID" 2>/dev/null
        wait "$PID" 2>/dev/null
    fi
    if [ "$FAILED" -ne 0 ]; then
        echo "--- last lines of lbcore.log.txt (kept in $WORK) ---" >&2
        tail -n 25 "$WORK/lbcore.log.txt" 2>/dev/null >&2
    else
        rm -rf "$WORK"
    fi
}
trap cleanup EXIT

# Own settings so the test does not depend on defaults or on a stray server.properties.
cat > "$WORK/server.properties" <<PROPS
port=$PORT
bind-address=127.0.0.1
webrtc-port=$PORT
webrtc-port-end=$PORT
level-name=SmokeWorld
PROPS

echo "binary: $BIN"
echo "work dir: $WORK  (port $PORT)"

# ---- 1. start ---------------------------------------------------------------
( cd "$WORK" && exec "$BIN" < /dev/null > "$WORK/stdout.txt" 2>&1 ) &
PID=$!

# ---- 2. wait for the TCP port and for the "[READY]" line ---------------------
# (READY is printed after the SIGINT handler is installed, so the signal below
#  cannot be lost.)
up=0
for _ in $(seq 1 $((START_TIMEOUT * 10))); do
    if ! kill -0 "$PID" 2>/dev/null; then
        wait "$PID"; rc=$?
        fail "server exited during startup (status $rc)"
    fi
    if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null \
       && grep -q '^\[READY\] Join with' "$WORK/lbcore.log.txt" 2>/dev/null; then
        up=1; break
    fi
    sleep 0.1
done
[ "$up" -eq 1 ] || fail "TCP port $PORT / [READY] line not seen within ${START_TIMEOUT}s"
pass "server is listening on TCP 127.0.0.1:$PORT"

# ---- 3. GET /v1/join -> JSON with "protocol" ---------------------------------
REPLY="$(curl -s --max-time 5 "http://127.0.0.1:$PORT/v1/join")" || fail "curl failed: GET /v1/join"
[ -n "$REPLY" ] || fail "empty reply from GET /v1/join"
if command -v python3 >/dev/null 2>&1; then
    printf '%s' "$REPLY" | python3 -c '
import json, sys
d = json.load(sys.stdin)
assert isinstance(d, dict) and "protocol" in d
' 2>/dev/null || fail "reply is not a JSON object containing \"protocol\": $REPLY"
else
    printf '%s' "$REPLY" | grep -Eq '^\{.*"protocol":[0-9]+.*\}$' \
        || fail "reply does not look like JSON containing \"protocol\": $REPLY"
fi
pass "GET /v1/join -> $REPLY"

# ---- 4. identity key ---------------------------------------------------------
[ -s "$WORK/nethernet_identity.pem" ] || fail "nethernet_identity.pem was not created"
grep -q 'BEGIN .*PRIVATE KEY' "$WORK/nethernet_identity.pem" || fail "nethernet_identity.pem is not a PEM private key"
pass "nethernet_identity.pem created"

# ---- 5. SIGINT -> clean exit -------------------------------------------------
kill -INT "$PID" || fail "could not send SIGINT"
for _ in $(seq 1 $((STOP_TIMEOUT * 10))); do
    kill -0 "$PID" 2>/dev/null || break
    sleep 0.1
done
if kill -0 "$PID" 2>/dev/null; then
    fail "server still running ${STOP_TIMEOUT}s after SIGINT"
fi
wait "$PID"; RC=$?
PID=""
[ "$RC" -eq 0 ] || fail "server exited with status $RC after SIGINT (expected 0)"
grep -q 'Server stopped' "$WORK/lbcore.log.txt" || fail "no \"Server stopped\" line in the log"
pass "SIGINT -> exit status 0"

echo "SMOKE TEST PASSED"

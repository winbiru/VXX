#!/usr/bin/env bash
set -euo pipefail

if (( $# < 2 )); then
    printf 'Usage: %s LOG_DIRECTORY COMMAND [ARG ...]\n' "$0" >&2
    exit 2
fi

logs=$1
shift
mkdir -p "$logs"
console="$logs/full-console.log"
resources="$logs/runner-resources.log"
: > "$console"
: > "$resources"

snapshot() {
    local label=$1 annotate=${2:-no}
    local timestamp progress load swap free_memory free_disk processes largest github_api message
    timestamp=$(date -u '+%Y-%m-%dT%H:%M:%SZ')
    progress=$(awk '
        $1 == "START" && ($2 == "JIT" || $2 == "INTERPRET") { active[$3] = 1 }
        $2 == "FIXTURE" && $3 == "http" {
            if ($1 == "START") fixture = "starting"
            if ($1 == "READY") fixture = "ready"
            if ($1 == "STOP") fixture = "stopped"
        }
        ($1 == "PASS" || $1 == "FAIL") && $3 ~ /^\([0-9]/ {
            delete active[$2]
            last = $1 " " $2
            completed++
        }
        END {
            for (name in active) pending = pending (pending ? ", " : "") name
            printf "completed=%d; active=%s; last=%s; HTTP fixture=%s", completed,
                pending ? pending : "none", last ? last : "none", fixture ? fixture : "not started"
        }' "$console")
    load=$(sysctl -n vm.loadavg 2>/dev/null || printf 'unavailable')
    swap=$(sysctl -n vm.swapusage 2>/dev/null || printf 'unavailable')
    free_memory=$(memory_pressure -Q 2>/dev/null | awk -F ': ' '/System-wide memory free percentage/ { print $2 }') || true
    free_disk=$(df -Pk "$logs" | awk 'NR == 2 { printf "%.1f GiB", $4 / 1048576 }')
    processes=$(ps -axo pid=,ppid=,rss=,%cpu=,etime=,comm=)

    {
        printf '\n[%s] %s | %s\n' "$timestamp" "$label" "$progress"
        printf 'load=%s | memory free=%s | swap=%s | disk free=%s\n' \
            "$load" "${free_memory:-unavailable}" "$swap" "${free_disk:-unavailable}"
        sysctl hw.memsize hw.ncpu
        vm_stat
        printf 'Top by CPU (PID PPID RSS/KiB CPU/%% ELAPSED COMMAND)\n'
        printf '%s\n' "$processes" | sort -k4,4nr | awk 'NR <= 8'
        printf 'Top by RSS (PID PPID RSS/KiB CPU/%% ELAPSED COMMAND)\n'
        printf '%s\n' "$processes" | sort -k3,3nr | awk 'NR <= 8'
    } 2>&1 | tee -a "$resources"

    if [[ "$annotate" == yes && "${GITHUB_ACTIONS:-}" == true ]]; then
        largest=$(printf '%s\n' "$processes" | sort -k3,3nr | awk 'NR == 1 { printf "PID %s, %.1f MiB", $1, $3 / 1024 }')
        github_api=unavailable
        if [[ -n "${GITHUB_API_URL:-}" ]]; then
            github_api=$(curl --head --silent --show-error --output /dev/null \
                --connect-timeout 3 --max-time 5 --write-out 'HTTP %{http_code}, connect %{time_connect}s' \
                "${GITHUB_API_URL%/}/meta" 2>> "$resources") || github_api="failed ($github_api)"
            printf 'GitHub API probe: %s\n' "$github_api" | tee -a "$resources"
        fi
        message="$timestamp | $label | $progress"
        message+=" | load=$load | memory free=${free_memory:-unavailable} | swap=$swap"
        message+=" | max RSS=$largest | disk free=${free_disk:-unavailable} | GitHub API=$github_api"
        message=${message//%/%25}
        message=${message//$'\r'/%0D}
        message=${message//$'\n'/%0A}
        printf '::notice title=macOS JIT regression checkpoint::%s\n' "$message"
    fi
}

snapshot 'starting regression' || true
(
    sleep_pid=
    trap 'if [[ -n "$sleep_pid" ]]; then kill "$sleep_pid" 2>/dev/null || true; fi; exit 0' TERM
    minute=0
    while true; do
        sleep 60 &
        sleep_pid=$!
        wait "$sleep_pid"
        sleep_pid=
        minute=$((minute + 1))
        # The Actions runner retains at most ten notices per step. Space them
        # more closely around the 111–135 minute window of the lost runners.
        case "$minute" in
            1|30|60|75|90|105|120|135|180|270) snapshot "minute $minute" yes || true ;;
            *) snapshot "minute $minute" || true ;;
        esac
    done
) &
monitor_pid=$!

cleanup() {
    local status=$?
    trap - EXIT
    kill "$monitor_pid" 2>/dev/null || true
    wait "$monitor_pid" 2>/dev/null || true
    snapshot "regression exited with status $status" || true
    exit "$status"
}
trap cleanup EXIT
"$@" 2>&1 | tee -a "$console"

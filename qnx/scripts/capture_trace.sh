#!/bin/sh
# Run on a QNX image with kernel tracing enabled.
set -eu
trace_out=${1:-/tmp/foresight-q8.kev}
duration=${2:-30}
tracelogger -s "$duration" -f "$trace_out"
printf 'Saved %s. Inspect thread scheduling and wakeups in QNX System Profiler.\n' "$trace_out"

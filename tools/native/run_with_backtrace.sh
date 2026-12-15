#!/usr/bin/env bash
# Nakładka na run_with_backtrace.py:
#   tools/native/run_with_backtrace.sh <timeout_s> <bt-prefix> <log-file> -- command args...
#
# Uruchamia komendę z limitem czasu. Po przekroczeniu limitu zapisuje
# <bt-prefix>.bt.txt (gdb: thread apply all bt 40) i <bt-prefix>.threads.txt,
# a następnie kończy grupę procesów i zwraca 124.
set -euo pipefail
if (( $# < 5 )); then
  echo "Uzycie: $0 <timeout_s> <bt-prefix> <log-file> -- <command...>" >&2
  exit 2
fi
TIMEOUT="$1"
BT_PREFIX="$2"
LOG_FILE="$3"
shift 3
if [[ "${1:-}" == "--" ]]; then
  shift
fi
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
exec python3 "$SELF_DIR/run_with_backtrace.py" --timeout "$TIMEOUT" --bt "$BT_PREFIX" --log "$LOG_FILE" -- "$@"

#!/usr/bin/env bash
# Local Blood friction & timing tracker for Switchblade contributors and agents.
# Writes gitignored JSONL to .blood/feedback.jsonl so anyone can audit refusal counts,
# slow compiles/tests, and compiler snags, then file a `blood-feedback` GitHub issue.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/scripts/toolchain.sh"
LOG="$ROOT/.blood/feedback.jsonl"
mkdir -p "$ROOT/.blood"

usage() {
  cat <<'EOF'
usage: scripts/blood-feedback.sh VERB [ARGS]

  log <kind> <ms> <summary>    append a local entry (kind: refusal|slow|bug|ergonomics|run)
  audit                        summarize local refusal counts, slowest runs, and logged snags
  clear                        reset .blood/feedback.jsonl
EOF
}

verb="${1:-audit}"
[ $# -gt 0 ] && shift

case "$verb" in
  log)
    kind="${1:-note}"
    ms="${2:-0}"
    shift 2 2>/dev/null || true
    msg="${*:-}"
    if [ ! -x "$BLOOD" ]; then
      exit 0
    fi
    ensure_std_store >/dev/null 2>&1 || exit 0
    "$BLOOD" run "$ROOT/tools/feedback.blood" -- log "$LOG" "$kind" "$ms" "$msg"
    ;;
  audit)
    if [ ! -f "$LOG" ] || [ ! -s "$LOG" ]; then
      echo "blood-feedback: no local entries yet (.blood/feedback.jsonl)."
      echo "  Log snags with: ./scripts/blood-feedback.sh log refusal|slow|bug|ergonomics <ms> <note>"
      echo "  File issues with: gh issue create -R anomalyco/switchblade --label blood-feedback"
      exit 0
    fi
    if [ ! -x "$BLOOD" ]; then
      echo "blood-feedback.sh: missing compiler ($BLOOD). Run ./scripts/bootstrap.sh first." >&2
      exit 1
    fi
    ensure_std_store
    "$BLOOD" run "$ROOT/tools/feedback.blood" -- audit "$LOG"
    ;;
  clear)
    rm -f "$LOG"
    echo "blood-feedback: cleared .blood/feedback.jsonl"
    ;;
  -h|--help|help)
    usage
    ;;
  *)
    usage >&2
    exit 2
    ;;
esac

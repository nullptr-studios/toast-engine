#!/usr/bin/env bash
# Runs a command and, when it fails, repeats its errors as annotations, so the
# reason shows on the PR itself and not only at the end of a long log.
#
#     bash .github/scripts/logged.sh xmake build -a
#
# --retry tries up to three times, for commands that download things. xmake keeps the
# packages it already installed, so a new try only does what is missing.
#
#     bash .github/scripts/logged.sh --retry xmake f -y

set -uo pipefail

tries=1
if [[ "${1:-}" == "--retry" ]]; then
  tries=3
  shift
fi

log="$(mktemp)"
trap 'rm -f "${log}"' EXIT

for ((try = 1; try <= tries; try++)); do
  "$@" 2>&1 | tee "${log}"
  code="${PIPESTATUS[0]}"
  [[ "${code}" -eq 0 ]] && exit 0
  if ((try < tries)); then
    echo "try ${try} of ${tries} failed (exit ${code}), trying again"
    sleep "${RETRY_DELAY:-15}"
  fi
done

# annotations are one line: no colors, and newlines are escaped
annotate() {
  local text
  text="$(sed -E 's/\x1b\[[0-9;]*m//g; s/\r//g; s/%/%25/g' | cut -c1-400 | awk '{ printf "%s%%0A", $0 }')"
  if [[ -n "${text}" ]]; then
    echo "::error title=$1::${text}"
  fi
}

grep -aiE -A 5 '(error|fatal|raise)[^a-z]*:|undefined reference|cannot find|not found|FAILED' "${log}" | head -n 60 | annotate "first errors"
tail -n 40 "${log}" | annotate "end of the log"
exit "${code}"

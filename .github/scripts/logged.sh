#!/usr/bin/env bash
# Runs a command and, when it fails, repeats its errors as annotations, so the
# reason shows on the PR itself and not only at the end of a long log.
#
#     bash .github/scripts/logged.sh xmake build -a

set -uo pipefail

log="$(mktemp)"
trap 'rm -f "${log}"' EXIT

"$@" 2>&1 | tee "${log}"
code="${PIPESTATUS[0]}"
[[ "${code}" -eq 0 ]] && exit 0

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

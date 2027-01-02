#!/bin/bash
# Keep validate-all.sh and the required CI job on the same entry point.
# See check_wiring.py for the distinction between references and --strict.
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# The Windows Store python3 alias can exist without a runnable interpreter.
for candidate in python3 python; do
    if "$candidate" -c 'import sys; sys.exit(sys.version_info < (3, 9))' >/dev/null 2>&1; then
        exec "$candidate" "$SCRIPT_DIR/check_wiring.py" "$@"
    fi
done
echo "ERROR: check-wiring.sh requires Python 3.9 or newer" >&2
exit 2

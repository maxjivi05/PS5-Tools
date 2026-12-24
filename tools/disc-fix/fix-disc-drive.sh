#!/usr/bin/env bash
exec "${PYTHON:-python3}" -B "$(dirname "$(readlink -f "$0")")/fix-disc-drive.py" "$@"

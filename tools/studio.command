#!/bin/bash
# Double-click in Finder: starts Signal Studio and opens it in the browser. Close this window to stop it.
cd "$(dirname "$0")" || exit 1
(sleep 1; open "http://127.0.0.1:8510") &
exec python3 studio.py "$@"

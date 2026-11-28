#!/usr/bin/env bash
set -euo pipefail

if [ "$EUID" -ne 0 ]; then
    echo "error: uninstall.sh must be run with sudo." >&2
    exit 1
fi

PREFIX="${PREFIX:-/usr/local}"
BINDIR="$PREFIX/bin"
SPP_ROOT="$PREFIX/lib/spp"

echo "Uninstalling S++ toolchain from $PREFIX..."

echo "Removing binaries from $BINDIR..."
rm -f "$BINDIR/sppc" "$BINDIR/spm"

echo "Removing standard library from $SPP_ROOT..."
rm -rf "$SPP_ROOT"

rmdir -p --ignore-fail-on-non-empty "$BINDIR" "$PREFIX/lib" 2>/dev/null || true

echo "Success."
echo "note: remember to remove SPP_HOME from your shell profile if you added it."
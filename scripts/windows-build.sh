#!/usr/bin/env bash
# Run from MSYS2's MSYS shell, not UCRT64 GCC or WSL.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
case "$(uname -s)" in MSYS*|CYGWIN*) ;; *) echo "Use MSYS2's MSYS shell on Windows." >&2; exit 1;; esac
export PATH="/usr/bin:/ucrt64/bin:$PATH"
if [[ "${1:-}" != "--no-install" ]]; then
    echo "Installing required MSYS2 packages (confirm when prompted)..."
    pacman -S --needed gcc make curl mingw-w64-ucrt-x86_64-poppler
fi
for tool in gcc make curl pdftotext; do
    command -v "$tool" >/dev/null || { echo "Missing dependency: $tool" >&2; exit 1; }
done
# The MSYS compiler is necessary because the existing C engine uses POSIX APIs.
case "$(gcc -dumpmachine)" in *msys*|*cygwin*) ;; *) echo "Wrong compiler: use MSYS GCC." >&2; exit 1;; esac
make -j2 CC=/usr/bin/gcc
./scholartrace.exe --help >/dev/null
echo "Build completed. Double-click launch.bat to open ScholarTrace."

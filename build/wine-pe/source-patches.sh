#!/bin/bash
# Apply or revert this repository's changes to the wine submodule's PE sources
# (build/wine-pe/patches/*.patch, see patches/README.md) around a PE build.
#
#   build/wine-pe/source-patches.sh apply     apply each patch not yet applied
#   build/wine-pe/source-patches.sh revert    revert each patch that is applied
#   build/wine-pe/source-patches.sh check     fail unless every patch applies
#                                             to (or is already in) the pin
#
# The submodule pin stays the upstream commit; the patched files are restored
# when the build ends, as build-modules.sh already does for its Makefile.in
# edits. A patch that neither applies nor is already applied stops the build:
# the pinned Wine moved and the patch must be refreshed.
set -eu
R="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
W="$R/wine"
P="$R/build/wine-pe/patches"

applied() { (cd "$W" && git apply --reverse --check "$1" >/dev/null 2>&1); }
applies() { (cd "$W" && git apply --check "$1" >/dev/null 2>&1); }

patches=()
for p in "$P"/*.patch; do [ -f "$p" ] && patches+=("$p"); done
[ ${#patches[@]} -gt 0 ] || exit 0

case "${1:-}" in
    apply)
        for p in "${patches[@]}"; do
            if applied "$p"; then
                echo "wine source patch already applied: $(basename "$p")"
            elif applies "$p"; then
                (cd "$W" && git apply "$p")
                echo "wine source patch applied: $(basename "$p")"
            else
                echo "wine source patch does not apply to the pinned Wine: $(basename "$p")" >&2
                exit 1
            fi
        done
        ;;
    revert)
        for ((i = ${#patches[@]} - 1; i >= 0; i--)); do
            p="${patches[$i]}"
            if applied "$p"; then
                (cd "$W" && git apply --reverse "$p")
                echo "wine source patch reverted: $(basename "$p")"
            fi
        done
        ;;
    check)
        for p in "${patches[@]}"; do
            applied "$p" || applies "$p" || { echo "does not apply: $(basename "$p")" >&2; exit 1; }
        done
        ;;
    *) echo "usage: $0 apply|revert|check" >&2; exit 2 ;;
esac

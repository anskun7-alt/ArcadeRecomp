#!/usr/bin/env bash
# The ways over the launcher's pages with a controller (ag_focus.h): bash scripts/test_focus.sh [page ...]
# page: a file the launcher wrote with NGL_GUI_TEST_SPOTS=file
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
g++ -std=c++17 -Wall -Wextra -Ineogeo-launcher/src -Ineogeo-launcher/third_party/imgui scripts/test_focus.cpp -o "$out/test"
"$out/test" "$@"

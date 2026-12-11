#!/usr/bin/env bash
# JVM unit tests for the app's pure-Java pieces (no device, no Android SDK needed).
#   ./test.sh
# Env overrides: JDK (same default as build.sh).
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
JDK="${JDK:-/mnt/c/Users/user1/Tools/jdk-17}"
X=""; [[ -e "$JDK/bin/javac.exe" ]] && X=".exe"
p() { if [[ -n "$X" ]]; then wslpath -m "$1"; else printf '%s' "$1"; fi; }
OUT="$HERE/build/test-classes"
rm -rf -- "$OUT"; mkdir -p "$OUT"
"$JDK/bin/javac$X" -encoding UTF-8 -d "$(p "$OUT")" \
    "$(p "$HERE/src/dev/larkbridge/journal/PlanTag.java")" \
    "$(p "$HERE/src/dev/larkbridge/journal/RecordingKind.java")" \
    "$(p "$HERE/test/dev/larkbridge/journal/PlanTagTest.java")" \
    "$(p "$HERE/test/dev/larkbridge/journal/RecordingKindTest.java")"
"$JDK/bin/java$X" -cp "$(p "$OUT")" dev.larkbridge.journal.PlanTagTest
"$JDK/bin/java$X" -cp "$(p "$OUT")" dev.larkbridge.journal.RecordingKindTest

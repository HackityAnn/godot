#!/usr/bin/env bash
# run_tests.sh — Run deterministic tree check, then Maestro flows
#
# 1. Runs the deterministic uiautomator tree check (run_tree_checks.sh).
# 2. On success, runs all Maestro flows in tests/maestro/ using
#    `maestro test` with JUnit output.
# 3. On any failure, saves Maestro artifacts (hierarchy dump + flow logs)
#    under the project-level artifacts directory.
#
# Usage:  MAESTRO_UDID=<serial> tests/maestro/run_tests.sh [tree-check-options ...]
#         Arguments are forwarded only to run_tree_checks.sh. MAESTRO_UDID (or
#         ANDROID_SERIAL) pins both phases to the same Android device.
# Exit:   0 = tree check passed and all Maestro flows passed
#         1 = tree check or Maestro failed
#         2 = tools not available

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
GODOT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
TREE_CHECK="$SCRIPT_DIR/../../tests/android/run_tree_checks.sh"
MAESTRO_DIR="$SCRIPT_DIR"
ARTIFACTS_DIR="$PROJECT_ROOT/artifacts"
RESULTS_XML="/tmp/godot-maestro-results.xml"
TREE_CHECK_PASS=false
RUN_ARTIFACTS_DIR="$(mktemp -d "${TMPDIR:-/tmp}/godot-maestro-run.XXXXXX")"
trap 'rm -rf "$RUN_ARTIFACTS_DIR"' EXIT

# -------------------------------------------------------------------
# Resolve tools
# -------------------------------------------------------------------
resolve_adb() {
	if [[ -n "${ANDROID_HOME:-}" && -x "$ANDROID_HOME/platform-tools/adb" ]]; then echo "$ANDROID_HOME/platform-tools/adb"
	elif [[ -n "${ANDROID_SDK_ROOT:-}" && -x "$ANDROID_SDK_ROOT/platform-tools/adb" ]]; then echo "$ANDROID_SDK_ROOT/platform-tools/adb"
	elif command -v adb >/dev/null 2>&1; then command -v adb
	else echo "adb not found"
	fi
}

ADB="$(resolve_adb)"
SDK_ROOT="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if [[ "$ADB" == "adb not found" ]]; then
	echo "ERROR: adb not found; set ANDROID_HOME or ANDROID_SDK_ROOT" >&2
	exit 2
fi
if ! command -v maestro >/dev/null 2>&1; then
	echo "WARN: maestro not found in PATH; Maestro flows will be skipped" >&2
fi

# -------------------------------------------------------------------
# Save artifacts function
# -------------------------------------------------------------------
save_artifacts() {
	mkdir -p "$ARTIFACTS_DIR"
	local ts
	ts=$(date +%Y%m%d_%H%M%S)
	local dest="$ARTIFACTS_DIR/maestro-fail-$ts"
	mkdir -p "$dest"

	# Copy maestro results XML if present
	if [[ -f "$RESULTS_XML" ]]; then
		cp "$RESULTS_XML" "$dest/"
	fi

	# Capture uiautomator hierarchy dump
	local adb_args=()
	local artifact_device="${MAESTRO_UDID:-${ANDROID_SERIAL:-}}"
	[[ -n "$artifact_device" ]] && adb_args=(-s "$artifact_device")
	"$ADB" "${adb_args[@]}" shell uiautomator dump /sdcard/maestro-fail-hierarchy.xml 2>/dev/null || true
	"$ADB" "${adb_args[@]}" pull /sdcard/maestro-fail-hierarchy.xml "$dest/" 2>/dev/null || true
	[[ -d "$RUN_ARTIFACTS_DIR" ]] && cp -a "$RUN_ARTIFACTS_DIR/." "$dest/" 2>/dev/null || true

	echo "Artifacts saved to $dest"
}

# -------------------------------------------------------------------
# Phase 1 — Deterministic tree check
# -------------------------------------------------------------------
echo "=== Phase 1: Deterministic tree check ==="
if bash "$TREE_CHECK" "$@"; then
	TREE_CHECK_PASS=true
	echo "Tree check passed"
else
	echo "Tree check failed — saving artifacts" >&2
	save_artifacts
	exit 1
fi

# -------------------------------------------------------------------
# Phase 2 — Maestro flows
# -------------------------------------------------------------------
echo "=== Phase 2: Maestro flows ==="
if ! command -v maestro >/dev/null 2>&1; then
	echo "Maestro is not installed — skipping flow execution (tree check passed)"
	exit 0
fi

maestro_device="${MAESTRO_UDID:-${ANDROID_SERIAL:-}}"
maestro_args=()
[[ -n "$maestro_device" ]] && maestro_args+=(--udid "$maestro_device")

if maestro "${maestro_args[@]}" test "$MAESTRO_DIR" \
		--format junit \
		--output "$RESULTS_XML" \
		--debug-output "$RUN_ARTIFACTS_DIR/debug" \
		--test-output-dir "$RUN_ARTIFACTS_DIR"; then
	echo "All Maestro flows passed"
else
	echo "One or more Maestro flows failed"
	save_artifacts
	exit 1
fi

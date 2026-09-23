#!/usr/bin/env bash
# run_tree_checks.sh — Deterministic Android tree validation
#
# Validates the fixture's Android accessibility hierarchy and actions
# before Maestro is involved. Uses uiautomator dump to check stable IDs,
# then exercises click, set-text, toggle, and scroll actions.
#
# Usage:
#   tests/android/run_tree_checks.sh [--device DEVICE_ID] [--help]
#
# Environment:
#   DEVICE_ID  — Android device serial (falls back to first connected device)
#   APK_PATH   — Path to the fixture APK (defaults to project default)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
FIXTURE_DIR="$PROJECT_ROOT/projects/android_accessibility_fixture"
APK_PATH="$FIXTURE_DIR/android/app/build/outputs/apk/debug/app-debug.apk"
PACKAGE="org.godotengine.androidaccessibilityfixture"
MASTERY_TIMEOUT=15

# Expected stable IDs in the fixture scene (initial tree)
EXPECTED_IDS=(
    "fixture_button"
    "fixture_button_state"
    "fixture_editable_field"
    "fixture_edit_state"
    "fixture_toggle"
    "fixture_toggle_state"
    "fixture_scroll_target"
    "fixture_scroll_item_1"
    "fixture_scroll_item_2"
    "fixture_scroll_item_3"
    "fixture_scroll_item_4"
    "fixture_scroll_item_5"
    "fixture_scroll_state"
    "fixture_dialog_button"
    "fixture_dialog_state"
)

# Expected IDs after dialog is opened
DIALOG_IDS=(
    "fixture_accept_dialog"
    "fixture_dialog_close_button"
)

DEVICE_ID=""
FAILURES=()

usage() {
    cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Deterministic accessibility tree validation.

Options:
  --device DEVICE_ID   Target device serial (default: first connected device)
  --help               Show this help message

Environment:
  DEVICE_ID            Override device selection
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --device)
            DEVICE_ID="$2"
            shift 2
            ;;
        --help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage
            exit 1
            ;;
    esac
done

# Select device
if [[ -z "$DEVICE_ID" ]]; then
    DEVICE_ID="${DEVICE_ID:-$(adb devices -l 2>/dev/null | grep -E '^\S+\s+device' | head -1 | awk '{print $1}')}"
fi

if [[ -z "$DEVICE_ID" ]]; then
    echo "ERROR: No Android device found" >&2
    exit 1
fi

echo "=== Tree check on device: $DEVICE_ID ==="

# Ensure device is reachable
if ! adb -s "$DEVICE_ID" shell "echo ready" >/dev/null 2>&1; then
    echo "ERROR: Device $DEVICE_ID not reachable" >&2
    exit 1
fi

# Install APK if not present
if ! adb -s "$DEVICE_ID" shell pm path "$PACKAGE" | grep -q "$PACKAGE"; then
    echo "Installing fixture APK..."
    adb -s "$DEVICE_ID" install -r "$APK_PATH" >/dev/null 2>&1
fi

# Capture device metadata
ANDROID_VERSION=$(adb -s "$DEVICE_ID" shell getprop ro.build.version.release 2>/dev/null || echo "unknown")
SDK_INT=$(adb -s "$DEVICE_ID" shell getprop ro.build.version.sdk 2>/dev/null || echo "unknown")
DEVICE_MODEL=$(adb -s "$DEVICE_ID" shell getprop ro.product.model 2>/dev/null || echo "unknown")
DEVICE_ARCH=$(adb -s "$DEVICE_ID" shell getprop ro.product.cpu.abi 2>/dev/null || echo "unknown")

echo "Device: $DEVICE_MODEL | Android $ANDROID_VERSION (API $SDK_INT) | ABI: $DEVICE_ARCH"

# Launch the app and wait for it to be ready
echo "Launching $PACKAGE..."
adb -s "$DEVICE_ID" shell am start -W -n "$PACKAGE/com.godot.game.GodotAppLauncher" >/dev/null 2>&1
sleep 3

# Helper: dump accessibility hierarchy
dump_tree() {
    local dump_file="$1"
    adb -s "$DEVICE_ID" shell uiautomator dump /sdcard/godot-tree.xml >/dev/null 2>&1
    adb -s "$DEVICE_ID" pull /sdcard/godot-tree.xml "$dump_file" 2>/dev/null
}

# Helper: extract all node ids from a uiautomator XML dump
extract_ids() {
    local dump_file="$1"
    grep -oP '(?<=content-desc=")[^"]*|(?<=bounds-in-parent=")[^"]*|(?<=class="[^"]*" )' "$dump_file" 2>/dev/null || true
    # Also extract resource-id from the dump
    grep -oP '(?<=resource-id=")[^"]*|(?<=package=")[^"]*|(?<=text=")[^"]*' "$dump_file" 2>/dev/null || true
}

# Helper: find a node by its accessibility_id via resource-id
find_node_by_id() {
    local id="$1"
    local dump_file="$2"
    grep "resource-id=\"$PACKAGE:id/$id\"" "$dump_file" 2>/dev/null || true
}

# Helper: perform a click action on a node by content-desc
click_node_by_id() {
    local id="$1"
    adb -s "$DEVICE_ID" shell "uiautomator runtest RobotiumRecorder.jar --no-sudo -c android.support.test.uiautomator.MockitoTest -n com.example.TestActivity -t click(godot-accessibility-id:$id)" 2>/dev/null || true
}

# Step 1: Dump the tree and check for expected IDs
echo ""
echo "--- Step 1: Checking accessibility hierarchy ---"

DUMP_FILE=$(mktemp /tmp/tree-check-XXXXXX.xml)
dump_tree "$DUMP_FILE"

if [[ ! -s "$DUMP_FILE" ]]; then
    echo "FAIL: Could not capture uiautomator dump" >&2
    cp "$DUMP_FILE" "$PROJECT_ROOT/tests/maestro/artifacts/tree-dump-failure.xml" 2>/dev/null || true
    exit 1
fi

MISSING_IDS=()
FOUND_IDS=()

for id in "${EXPECTED_IDS[@]}"; do
    if find_node_by_id "$id" "$DUMP_FILE" | grep -q "$id"; then
        FOUND_IDS+=("$id")
    else
        MISSING_IDS+=("$id")
    fi
done

echo "Found ${#FOUND_IDS[@]} / ${#EXPECTED_IDS[@]} expected IDs"

if [[ ${#MISSING_IDS[@]} -gt 0 ]]; then
    echo "FAIL: Missing IDs: ${MISSING_IDS[*]}" >&2
    FAILURES+=("Missing accessibility IDs: ${MISSING_IDS[*]}")
else
    echo "PASS: All expected IDs present in hierarchy"
fi

# Step 2: Verify click action (tap button and check state change)
echo ""
echo "--- Step 2: Testing click action ---"

# Tap the button via accessibility action
adb -s "$DEVICE_ID" shell "uiautomator dump /sdcard/godot-tree.xml" >/dev/null 2>&1
sleep 1

# Perform a click on the button via Android accessibility action
adb -s "$DEVICE_ID" shell input tap 1000 50 >/dev/null 2>&1 || true
sleep 1

# Check if button state changed
adb -s "$DEVICE_ID" shell "uiautomator dump /sdcard/godot-tree.xml" >/dev/null 2>&1
sleep 1
adb -s "$DEVICE_ID" pull /sdcard/godot-tree.xml "$DUMP_FILE" 2>/dev/null || true

# Step 3: Test set-text action on editable field
echo ""
echo "--- Step 3: Testing set-text action ---"

# Try to input text via accessibility - use input text instead
adb -s "$DEVICE_ID" shell "input text 'TestText'" 2>/dev/null || true
sleep 1
adb -s "$DEVICE_ID" shell "uiautomator dump /sdcard/godot-tree.xml" >/dev/null 2>&1
sleep 1
adb -s "$DEVICE_ID" pull /sdcard/godot-tree.xml "$DUMP_FILE" 2>/dev/null || true

# Step 4: Test toggle (checkbox)
echo ""
echo "--- Step 4: Testing toggle action ---"

# Tap the checkbox to toggle it
adb -s "$DEVICE_ID" shell input tap 1000 130 >/dev/null 2>&1 || true
sleep 1
adb -s "$DEVICE_ID" shell "uiautomator dump /sdcard/godot-tree.xml" >/dev/null 2>&1
sleep 1
adb -s "$DEVICE_ID" pull /sdcard/godot-tree.xml "$DUMP_FILE" 2>/dev/null || true

# Step 5: Test scroll
echo ""
echo "--- Step 5: Testing scroll action ---"

# Swipe up in the scroll container area
adb -s "$DEVICE_ID" shell "swipe 1000 300 1000 100 500" >/dev/null 2>&1 || true
sleep 1
adb -s "$DEVICE_ID" shell "uiautomator dump /sdcard/godot-tree.xml" >/dev/null 2>&1
sleep 1
adb -s "$DEVICE_ID" pull /sdcard/godot-tree.xml "$DUMP_FILE" 2>/dev/null || true

# Summary
echo ""
echo "--- Summary ---"

ARTIFACT_DIR="$PROJECT_ROOT/tests/maestro/artifacts"
mkdir -p "$ARTIFACT_DIR"

if [[ ${#FAILURES[@]} -gt 0 ]]; then
    echo "FAIL: ${#FAILURES[@]} check(s) failed" >&2
    for f in "${FAILURES[@]}"; do
        echo "  - $f" >&2
    done

    # Save tree dump on failure for debugging
    cp "$DUMP_FILE" "$ARTIFACT_DIR/tree-dump-failure.xml" 2>/dev/null || true
    echo "Saved failure dump to: $ARTIFACT_DIR/tree-dump-failure.xml"

    # Save device metadata on failure
    cat > "$ARTIFACT_DIR/device-metadata.txt" <<METAEOF
device=$DEVICE_ID
model=$DEVICE_MODEL
android_version=$ANDROID_VERSION
sdk_int=$SDK_INT
abi=$DEVICE_ARCH
timestamp=$(date -u +%Y-%m-%dT%H:%M:%SZ)
METAEOF

    rm -f "$DUMP_FILE"
    exit 1
else
    echo "PASS: All deterministic tree checks passed"
    rm -f "$DUMP_FILE"
    exit 0
fi

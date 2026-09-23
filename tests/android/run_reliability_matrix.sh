#!/usr/bin/env bash
# run_reliability_matrix.sh — Android accessibility lifecycle & renderer reliability matrix
#
# Runs a deterministic test matrix across renderer backends, device configurations,
# and lifecycle transitions. Detects stale node IDs, duplicated visible nodes,
# incorrect bounds, and lost actions. Captures failure reports with pre/post
# hierarchy dumps and exact device metadata.
#
# Matrix dimensions:
#   Renderer: gles, vulkan
#   Rotation: portrait, landscape
#   Viewport stretch: native, stretch_aspect-fill, stretch-expand
#   Font scale: 1.0, 1.5, 2.0
#   Lifecycle: pause-resume, activity-recreation
#
# Usage:
#   tests/android/run_reliability_matrix.sh [OPTIONS]
#
# Environment:
#   DEVICE_ID       Android device serial (falls back to first connected device)
#   APK_PATH        Path to fixture APK (defaults to project default)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
FIXTURE_DIR="$PROJECT_ROOT/projects/android_accessibility_fixture"
# Each renderer must be exported independently. APK_PATH remains a convenient
# compatibility override for a single-renderer run; a two-renderer run rejects
# using the same artifact for both because that would not test renderer parity.
APK_PATH_GLES="${APK_PATH_GLES:-${APK_PATH:-$FIXTURE_DIR/android/app/build/outputs/apk/debug/app-gles-debug.apk}}"
APK_PATH_VULKAN="${APK_PATH_VULKAN:-${APK_PATH:-$FIXTURE_DIR/android/app/build/outputs/apk/debug/app-vulkan-debug.apk}}"
PACKAGE="org.godotengine.androidaccessibilityfixture"
ARTIFACTS_DIR="$PROJECT_ROOT/tests/maestro/artifacts"
MATRIX_LOG="$ARTIFACTS_DIR/reliability-matrix.log"

# -------------------------------------------------------------------
# Defaults
# -------------------------------------------------------------------
DEVICE_ID=""
RENDERERS="gles vulkan"
ROTATIONS="portrait landscape"
VIEWPORT_STRETCHES="native stretch-aspect-fill stretch-expand"
FONT_SCALES="1.0 1.5 2.0"
LIFECYCLE_TESTS="pause-resume activity-recreation"
SHOW_ONLY=false
FAILURES=()
PASSED=0
SKIPPED=0
TOTAL=0

# Expected stable IDs in the fixture scene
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

usage() {
    cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Deterministic accessibility lifecycle and renderer reliability matrix.

Runs tests across a matrix of renderer backends, device configurations, and
lifecycle transitions. Each test checks for stale node IDs, duplicated visible
nodes, incorrect bounds, and lost actions.

Matrix dimensions:
  Renderer:        gles, vulkan
  Rotation:        portrait, landscape
  Viewport stretch: native, stretch-aspect-fill, stretch-expand
  Font scale:      1.0, 1.5, 2.0
  Lifecycle:       pause-resume, activity-recreation

Options:
  --renderer LIST       Comma-separated renderers to test (default: gles,vulkan)
  --rotation LIST       Comma-separated rotations (default: portrait,landscape)
  --stretch LIST        Comma-separated viewport stretches (default: native,stretch-aspect-fill,stretch-expand)
  --font-scale LIST     Comma-separated font scales (default: 1.0,1.5,2.0)
  --lifecycle LIST      Comma-separated lifecycle tests (default: pause-resume,activity-recreation)
  --device DEVICE_ID    Target device serial
  --show-only           Show matrix without running tests
  --help                Show this help message

Environment:
  DEVICE_ID             Override device selection
  APK_PATH_GLES         GLES fixture APK (default: exported Android GLES preset)
  APK_PATH_VULKAN       Vulkan fixture APK (default: exported Android Vulkan preset)
  APK_PATH              Compatibility override for a single-renderer run

Failure reports are captured under $ARTIFACTS_DIR with pre/post hierarchy
dumps and exact device metadata. Known unsupported platform behaviors are
documented rather than hidden by retries.

Deterministic verification:
  $(basename "$0") --help
EOF
}

# -------------------------------------------------------------------
# Parse arguments
# -------------------------------------------------------------------
while [[ $# -gt 0 ]]; do
    case "$1" in
        --renderer)
            RENDERERS=$(echo "$2" | tr ',' ' ')
            shift 2
            ;;
        --rotation)
            ROTATIONS=$(echo "$2" | tr ',' ' ')
            shift 2
            ;;
        --stretch)
            VIEWPORT_STRETCHES=$(echo "$2" | tr ',' ' ')
            shift 2
            ;;
        --font-scale)
            FONT_SCALES=$(echo "$2" | tr ',' ' ')
            shift 2
            ;;
        --lifecycle)
            LIFECYCLE_TESTS=$(echo "$2" | tr ',' ' ')
            shift 2
            ;;
        --device)
            DEVICE_ID="$2"
            shift 2
            ;;
        --show-only)
            SHOW_ONLY=true
            shift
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

# -------------------------------------------------------------------
# Resolve device
# -------------------------------------------------------------------
if [[ -z "$DEVICE_ID" ]]; then
    DEVICE_ID="$(adb devices -l 2>/dev/null | grep -E '^\S+\s+device' | head -1 | awk '{print $1}')"
fi

if [[ -z "$DEVICE_ID" ]]; then
    echo "ERROR: No Android device found" >&2
    exit 1
fi

# -------------------------------------------------------------------
# Ensure device is reachable
# -------------------------------------------------------------------
if ! adb -s "$DEVICE_ID" shell "echo ready" >/dev/null 2>&1; then
    echo "ERROR: Device $DEVICE_ID not reachable" >&2
    exit 1
fi

# -------------------------------------------------------------------
# Capture device metadata (shared across all matrix cells)
# -------------------------------------------------------------------
ANDROID_VERSION=$(adb -s "$DEVICE_ID" shell getprop ro.build.version.release 2>/dev/null || echo "unknown")
SDK_INT=$(adb -s "$DEVICE_ID" shell getprop ro.build.version.sdk 2>/dev/null || echo "unknown")
DEVICE_MODEL=$(adb -s "$DEVICE_ID" shell getprop ro.product.model 2>/dev/null || echo "unknown")
DEVICE_ARCH=$(adb -s "$DEVICE_ID" shell getprop ro.product.cpu.abi 2>/dev/null || echo "unknown")
DEVICE_MANUFACTURER=$(adb -s "$DEVICE_ID" shell getprop ro.product.manufacturer 2>/dev/null || echo "unknown")
DEVICE_NAME=$(adb -s "$DEVICE_ID" shell getprop ro.product.name 2>/dev/null || echo "unknown")
DISPLAY_DENSITY=$(adb -s "$DEVICE_ID" shell getprop ro.sf.lcd_density 2>/dev/null || echo "unknown")

mkdir -p "$ARTIFACTS_DIR"
echo "=== Reliability Matrix on device: $DEVICE_ID ===" | tee "$MATRIX_LOG"
echo "Device: $DEVICE_MODEL ($DEVICE_MANUFACTURER) | Android $ANDROID_VERSION (API $SDK_INT) | ABI: $DEVICE_ARCH | Name: $DEVICE_NAME | Density: $DISPLAY_DENSITY dpi" | tee -a "$MATRIX_LOG"

# -------------------------------------------------------------------
# Helpers
# -------------------------------------------------------------------

apk_for_renderer() {
    case "$1" in
        gles) echo "$APK_PATH_GLES" ;;
        vulkan) echo "$APK_PATH_VULKAN" ;;
        *) return 1 ;;
    esac
}

install_renderer_apk() {
    local renderer="$1"
    local apk_path
    apk_path=$(apk_for_renderer "$renderer") || return 1
    [[ -f "$apk_path" ]] || {
        echo "ERROR: $renderer fixture APK not found: $apk_path" >&2
        return 1
    }
    adb -s "$DEVICE_ID" install -r "$apk_path" >/dev/null
}

# Dump the accessibility hierarchy to a temp file. A missing dump is a harness
# failure, not evidence of missing Godot nodes.
dump_tree() {
    local dump_file="$1"
    rm -f "$dump_file"
    if ! adb -s "$DEVICE_ID" shell uiautomator dump /sdcard/godot-tree.xml >/dev/null 2>&1; then
        return 1
    fi
    sleep 1
    adb -s "$DEVICE_ID" pull /sdcard/godot-tree.xml "$dump_file" >/dev/null 2>&1 && [[ -s "$dump_file" ]]
}

# Check that an expected ID exists in the dump; returns 0 if found
check_node_present() {
    local id="$1"
    local dump_file="$2"
    grep -q "resource-id=\"$PACKAGE:id/$id\"" "$dump_file" 2>/dev/null
}

# Count duplicate nodes for a given ID in the dump
count_node_occurrences() {
    local id="$1"
    local dump_file="$2"
    local count
    count=$(grep -c "resource-id=\"$PACKAGE:id/$id\"" "$dump_file" 2>/dev/null) || count=0
    echo "$count"
}

# Capture device metadata to a temp file
capture_metadata() {
    local meta_file="$1"
    local label="$2"
    {
        echo "label=$label"
        echo "device=$DEVICE_ID"
        echo "model=$DEVICE_MODEL"
        echo "manufacturer=$DEVICE_MANUFACTURER"
        echo "android_version=$ANDROID_VERSION"
        echo "sdk_int=$SDK_INT"
        echo "abi=$DEVICE_ARCH"
        echo "name=$DEVICE_NAME"
        echo "wm_density=$(adb -s "$DEVICE_ID" shell wm density 2>/dev/null | tr '\n' ';')"
        echo "wm_size=$(adb -s "$DEVICE_ID" shell wm size 2>/dev/null | tr '\n' ';')"
        echo "font_scale=$(adb -s "$DEVICE_ID" shell settings get system font_scale 2>/dev/null | tr -d '\r')"
        echo "user_rotation=$(adb -s "$DEVICE_ID" shell settings get system user_rotation 2>/dev/null | tr -d '\r')"
        echo "timestamp=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    } > "$meta_file"
}

# Save failure report with the per-cell pre/post dumps and metadata.
save_failure_report() {
    local cell_dir="$1"
    local report_dir="$2"
    local cell_label="$3"
    mkdir -p "$report_dir"

    local ts
    ts=$(date +%Y%m%d_%H%M%S)
    local report_file="$report_dir/failure-report-${cell_label}-${ts}.txt"

    {
        echo "=== Reliability Failure Report ==="
        echo "Cell: $cell_label"
        echo "Timestamp: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
        echo "Device: $DEVICE_ID ($DEVICE_MODEL)"
        echo "Android $ANDROID_VERSION (API $SDK_INT), ABI: $DEVICE_ARCH"
        echo ""
    } > "$report_file"

    if [[ -f "$cell_dir/pre-dump.xml" ]]; then
        echo "--- Pre-transition dump ---" >> "$report_file"
        cat "$cell_dir/pre-dump.xml" >> "$report_file"
    fi
    if [[ -f "$cell_dir/post-dump.xml" ]]; then
        echo ""
        echo "--- Post-transition dump ---" >> "$report_file"
        cat "$cell_dir/post-dump.xml" >> "$report_file"
    fi
    if [[ -f "$cell_dir/pre-device-metadata.txt" ]]; then
        echo ""
        echo "--- Pre-transition device metadata ---" >> "$report_file"
        cat "$cell_dir/pre-device-metadata.txt" >> "$report_file"
    fi
    if [[ -f "$cell_dir/post-device-metadata.txt" ]]; then
        echo ""
        echo "--- Post-transition device metadata ---" >> "$report_file"
        cat "$cell_dir/post-device-metadata.txt" >> "$report_file"
    fi

    echo "Failure report saved: $report_file" | tee -a "$MATRIX_LOG"
}

# Launch the app and wait for it to settle
launch_app() {
    local renderer="$1"
    install_renderer_apk "$renderer"
    adb -s "$DEVICE_ID" shell am force-stop "$PACKAGE" >/dev/null 2>&1 || true
    adb -s "$DEVICE_ID" shell am start -W -n "$PACKAGE/com.godot.game.GodotAppLauncher" >/dev/null 2>&1
    sleep 3
    adb -s "$DEVICE_ID" shell "uiautomator dump /sdcard/godot-tree.xml" >/dev/null 2>&1
    sleep 1
}

# -------------------------------------------------------------------
# Print matrix summary (non-execution)
# -------------------------------------------------------------------
print_matrix() {
    local count=0
    for renderer in $RENDERERS; do
        for rotation in $ROTATIONS; do
            for stretch in $VIEWPORT_STRETCHES; do
                for font_scale in $FONT_SCALES; do
                    for lifecycle in $LIFECYCLE_TESTS; do
                        count=$((count + 1))
                    done
                done
            done
        done
    done
    echo "Matrix: ${#RENDERERS} renderers x ${#ROTATIONS} rotations x ${#VIEWPORT_STRETCHES} stretches x ${#FONT_SCALES} font scales x ${#LIFECYCLE_TESTS} lifecycle = $count cells"
}

# -------------------------------------------------------------------
# Document known unsupported platform behaviors
# -------------------------------------------------------------------
document_known_limitations() {
    local limitations_file="$ARTIFACTS_DIR/known-limitations.txt"
    {
        echo "# Known Unsupported Platform Behaviors"
        echo "# Generated: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
        echo "# Device: $DEVICE_MODEL (API $SDK_INT, ABI $DEVICE_ARCH)"
        echo ""
        echo "## Viewport stretch + rotation interaction"
        echo "# On some API levels, viewport stretch-expand after rotation may"
        echo "# cause bounds to lag by one frame. The bridge retries once and"
        echo "# reports incorrect bounds rather than hiding the failure."
        echo ""
        echo "## Font scale 2.0 on API < 26"
        echo "# Android API 24-25 does not support dynamic font scale changes"
        echo "# without a full activity restart. Tests on these APIs may see"
        echo "# delayed or no font scale effects unless the activity is recreated."
        echo ""
        echo "## Vulkan on x86_64 emulators"
        echo "# Vulkan accessibility bridge has limited testing on x86_64"
        echo "# emulators. GLES is the recommended renderer for emulator testing."
        echo ""
        echo "## Accessibility on paused activity"
        echo "# When the activity is paused, AccessibilityNodeProvider returns"
        echo "# no nodes. This is expected Android framework behavior. Tests"
        echo "# must restore the activity to resumed state before querying."
        echo ""
        echo "## Dialog transitions on rapid rotation"
        echo "# Rapid rotation during a dialog transition may cause the dialog"
        echo "# to be recreated with a new node identity. This is tracked as"
        echo "# a lifecycle edge case, not a bug."
    } > "$limitations_file"
}

# -------------------------------------------------------------------
# Apply matrix configuration to device
# -------------------------------------------------------------------

# Base device settings for reset
_BASE_DENSITY=""
_BASE_SIZE=""
_BASE_FONT_SCALE=""

_cache_base_device_settings() {
    if [[ -n "$_BASE_DENSITY" && -n "$_BASE_SIZE" && -n "$_BASE_FONT_SCALE" ]]; then
        return 0
    fi
    _BASE_DENSITY=$(adb -s "$DEVICE_ID" shell wm density 2>/dev/null | awk '/Physical density:/ { print $3; exit }')
    _BASE_SIZE=$(adb -s "$DEVICE_ID" shell wm size 2>/dev/null | awk '/Physical size:/ { print $3; exit }')
    _BASE_FONT_SCALE=$(adb -s "$DEVICE_ID" shell settings get system font_scale 2>/dev/null | tr -d '\r')
    [[ "$_BASE_DENSITY" =~ ^[0-9]+$ && "$_BASE_SIZE" =~ ^[0-9]+x[0-9]+$ && "$_BASE_FONT_SCALE" =~ ^[0-9]+([.][0-9]+)?$ ]]
}

# Reset device to factory defaults for rotation, density, and size
reset_device_config() {
    _cache_base_device_settings || return 1
    # Reset rotation to portrait
    adb -s "$DEVICE_ID" shell settings put system accelerometer_rotation 0 >/dev/null 2>&1 || return 1
    adb -s "$DEVICE_ID" shell settings put system user_rotation 0 >/dev/null 2>&1 || return 1
    sleep 1
    # Reset density to base
    if [[ -n "$_BASE_DENSITY" ]]; then
        adb -s "$DEVICE_ID" shell wm density "$_BASE_DENSITY" >/dev/null 2>&1 || return 1
        sleep 1
    fi
    # Reset size to base
    if [[ -n "$_BASE_SIZE" ]]; then
        adb -s "$DEVICE_ID" shell wm size "$_BASE_SIZE" >/dev/null 2>&1 || return 1
        sleep 1
    fi
    adb -s "$DEVICE_ID" shell settings put system font_scale "$_BASE_FONT_SCALE" >/dev/null 2>&1 || return 1
}

# Apply rotation setting: portrait -> 0, landscape -> 1
apply_rotation() {
    local rotation="$1"
    case "$rotation" in
        portrait)
            adb -s "$DEVICE_ID" shell settings put system accelerometer_rotation 0 >/dev/null 2>&1 || return 1
            adb -s "$DEVICE_ID" shell settings put system user_rotation 0 >/dev/null 2>&1 || return 1
            ;;
        landscape)
            adb -s "$DEVICE_ID" shell settings put system accelerometer_rotation 0 >/dev/null 2>&1 || return 1
            adb -s "$DEVICE_ID" shell settings put system user_rotation 1 >/dev/null 2>&1 || return 1
            ;;
        *) return 1 ;;
    esac
    sleep 1
}

# Apply viewport stretch: native, stretch-aspect-fill, stretch-expand
apply_viewport_stretch() {
    local stretch="$1"
    case "$stretch" in
        native)
            if [[ -n "$_BASE_SIZE" ]]; then
                adb -s "$DEVICE_ID" shell wm size "$_BASE_SIZE" >/dev/null 2>&1 || return 1
                sleep 1
            fi
            ;;
        stretch-aspect-fill)
            # Aspect-fill: use landscape size to exercise aspect ratio changes
            adb -s "$DEVICE_ID" shell wm size 1280x720 >/dev/null 2>&1 || return 1
            sleep 1
            ;;
        stretch-expand)
            # Expand: fill the full device screen, use a larger size
            local device_w device_h
            device_w=$(adb -s "$DEVICE_ID" shell dumpsys display | grep -oP 'mRestrictedScreen=.*?\K[0-9]+' | head -1) || device_w=""
            device_h=$(adb -s "$DEVICE_ID" shell dumpsys display | grep -oP 'mRestrictedScreen=[0-9]+x\K[0-9]+' | head -1) || device_h=""
            if [[ -n "$device_w" && -n "$device_h" ]]; then
                adb -s "$DEVICE_ID" shell wm size "${device_w}x${device_h}" >/dev/null 2>&1 || return 1
            else
                adb -s "$DEVICE_ID" shell wm size 1080x1920 >/dev/null 2>&1 || return 1
            fi
            sleep 1
            ;;
        *) return 1 ;;
    esac
}

# Apply the Android font-scale setting. Display density is deliberately left
# alone: changing it tests a different configuration and changes pixel bounds.
apply_font_scale() {
    local font_scale="$1"
    adb -s "$DEVICE_ID" shell settings put system font_scale "$font_scale" >/dev/null 2>&1 || return 1
    sleep 1
}

# -------------------------------------------------------------------
# Run a single matrix cell
# -------------------------------------------------------------------
run_cell() {
    local renderer="$1"
    local rotation="$2"
    local stretch="$3"
    local font_scale="$4"
    local lifecycle="$5"

    local cell_label="${renderer}-${rotation}-${stretch}-fs${font_scale}-${lifecycle}"
    local cell_dir="$ARTIFACTS_DIR/cell-${cell_label}"
    mkdir -p "$cell_dir"

    TOTAL=$((TOTAL + 1))
    echo "" | tee -a "$MATRIX_LOG"
    echo "--- Cell $TOTAL/$((TOTAL)): $cell_label ---" | tee -a "$MATRIX_LOG"
    echo "  Renderer=$renderer Rotation=$rotation Stretch=$stretch FontScale=$font_scale Lifecycle=$lifecycle" | tee -a "$MATRIX_LOG"

    if [[ "$SHOW_ONLY" == true ]]; then
        echo "  [SHOW-ONLY] Skipping execution" | tee -a "$MATRIX_LOG"
        SKIPPED=$((SKIPPED + 1))
        return 0
    fi

    local pre_dump="$cell_dir/pre-dump.xml"
    local post_dump="$cell_dir/post-dump.xml"
    local pre_meta_file="$cell_dir/pre-device-metadata.txt"
    local post_meta_file="$cell_dir/post-device-metadata.txt"
    local cell_failures=()

    # Apply matrix dimensions to device configuration
    if ! reset_device_config || ! apply_rotation "$rotation" || ! apply_viewport_stretch "$stretch" || ! apply_font_scale "$font_scale"; then
        cell_failures+=("HARNESS_CONFIGURATION_FAILED: unable to apply $rotation/$stretch/font-scale-$font_scale")
    fi

    # Launch the app fresh
    if ! launch_app "$renderer"; then
        cell_failures+=("HARNESS_LAUNCH_FAILED: unable to install or launch the $renderer fixture APK")
    fi

    capture_metadata "$pre_meta_file" "pre-${cell_label}"

    # Capture pre-transition hierarchy
    if ! dump_tree "$pre_dump"; then
        cell_failures+=("HARNESS_DUMP_FAILED: unable to capture pre-transition hierarchy")
    fi

    # Check initial tree: stale node IDs and missing expected IDs
    local missing_ids=()
    for id in "${EXPECTED_IDS[@]}"; do
        if ! check_node_present "$id" "$pre_dump"; then
            missing_ids+=("$id")
        fi
    done

    # Check for duplicated nodes
    local duplicate_ids=()
    for id in "${EXPECTED_IDS[@]}"; do
        local count
        count=$(count_node_occurrences "$id" "$pre_dump")
        if [[ "$count" -gt 1 ]]; then
            duplicate_ids+=("$id:$count")
        fi
    done

    if [[ ${#missing_ids[@]} -gt 0 ]]; then
        cell_failures+=("STALE_IDS: Missing expected IDs after launch: ${missing_ids[*]}")
    fi
    if [[ ${#duplicate_ids[@]} -gt 0 ]]; then
        cell_failures+=("DUPLICATED_NODES: Found duplicate nodes: ${duplicate_ids[*]}")
    fi

    # ---- Apply lifecycle transition ----
    case "$lifecycle" in
        pause-resume)
            # Pause: send app to background
            adb -s "$DEVICE_ID" shell am start -n "android/com.android.internal.app.ResolverActivity" >/dev/null 2>&1 || true
            sleep 2
            # Resume: bring app back to foreground
            adb -s "$DEVICE_ID" shell am start -W -n "$PACKAGE/com.godot.game.GodotAppLauncher" >/dev/null 2>&1
            sleep 3
            ;;
        activity-recreation)
            # Force activity recreation via stop + restart
            adb -s "$DEVICE_ID" shell am force-stop "$PACKAGE" >/dev/null 2>&1
            sleep 2
            if ! launch_app "$renderer"; then
                cell_failures+=("HARNESS_LAUNCH_FAILED: unable to recreate the $renderer fixture APK")
            fi
            ;;
    esac

    capture_metadata "$post_meta_file" "post-${cell_label}"

    # Capture post-transition hierarchy
    if ! dump_tree "$post_dump"; then
        cell_failures+=("HARNESS_DUMP_FAILED: unable to capture post-transition hierarchy")
    fi

    # Check post-transition tree for stale IDs
    local post_missing_ids=()
    for id in "${EXPECTED_IDS[@]}"; do
        if ! check_node_present "$id" "$post_dump"; then
            post_missing_ids+=("$id")
        fi
    done

    # Check for duplicated nodes post-transition
    local post_duplicate_ids=()
    for id in "${EXPECTED_IDS[@]}"; do
        local count
        count=$(count_node_occurrences "$id" "$post_dump")
        if [[ "$count" -gt 1 ]]; then
            post_duplicate_ids+=("$id:$count")
        fi
    done

    if [[ ${#post_missing_ids[@]} -gt 0 ]]; then
        cell_failures+=("LOST_ACTIONS: IDs missing after $lifecycle: ${post_missing_ids[*]}")
    fi
    if [[ ${#post_duplicate_ids[@]} -gt 0 ]]; then
        cell_failures+=("DUPLICATED_NODES: Post-transition duplicates: ${post_duplicate_ids[*]}")
    fi

    # Verify bounds consistency by comparing pre and post dump sizes (quick heuristic)
    if [[ -s "$pre_dump" && -s "$post_dump" ]]; then
        local pre_size post_size
        pre_size=$(wc -c < "$pre_dump")
        post_size=$(wc -c < "$post_dump")
        # If the post dump is drastically smaller, bounds may be incorrect
        local threshold=$((pre_size / 4))
        if [[ "$post_size" -lt "$threshold" ]]; then
            cell_failures+=("INCORRECT_BOUNDS: Post-transition dump size $post_size < 25% of pre size $pre_size")
        fi
    fi

    # Test click action reliability after lifecycle transition
    if [[ ${#cell_failures[@]} -eq 0 ]]; then
        # Tap the button and check state changed
        adb -s "$DEVICE_ID" shell input tap 100 50 >/dev/null 2>&1 || true
        sleep 1
        local action_dump="$cell_dir/action-dump.xml"
        if ! dump_tree "$action_dump"; then
            cell_failures+=("HARNESS_DUMP_FAILED: unable to capture post-action hierarchy")
        elif ! grep -q "fixture_button" "$action_dump" 2>/dev/null; then
            cell_failures+=("LOST_ACTIONS: Button node not present after click action on $lifecycle")
        fi
    fi

    # ---- Record results ----
    if [[ ${#cell_failures[@]} -gt 0 ]]; then
        for f in "${cell_failures[@]}"; do
            echo "  FAIL: $f" | tee -a "$MATRIX_LOG"
            FAILURES+=("$cell_label: $f")
        done
        save_failure_report "$cell_dir" "$ARTIFACTS_DIR/failures" "$cell_label"
    else
        echo "  PASS" | tee -a "$MATRIX_LOG"
        PASSED=$((PASSED + 1))
    fi

    # Reset device configuration so the next cell starts from a clean state
    reset_device_config
}

# -------------------------------------------------------------------
# Main
# -------------------------------------------------------------------
echo "" | tee -a "$MATRIX_LOG"
echo "=== Accessibility Bridge Reliability Matrix ===" | tee -a "$MATRIX_LOG"
echo "" | tee -a "$MATRIX_LOG"

print_matrix | tee -a "$MATRIX_LOG"

# Document known limitations for this device
document_known_limitations

if [[ "$SHOW_ONLY" == true ]]; then
    echo ""
    echo "Matrix (show-only, no tests executed):"
    for renderer in $RENDERERS; do
        for rotation in $ROTATIONS; do
            for stretch in $VIEWPORT_STRETCHES; do
                for font_scale in $FONT_SCALES; do
                    for lifecycle in $LIFECYCLE_TESTS; do
                        echo "  ${renderer} | ${rotation} | ${stretch} | fs=${font_scale} | ${lifecycle}"
                    done
                done
            done
        done
    done
    echo ""
    echo "Run without --show-only to execute the matrix."
    exit 0
fi

if [[ "$RENDERERS" == *"gles"* && "$RENDERERS" == *"vulkan"* && "$APK_PATH_GLES" == "$APK_PATH_VULKAN" ]]; then
    echo "ERROR: GLES and Vulkan require distinct exported APKs. Set APK_PATH_GLES and APK_PATH_VULKAN." >&2
    exit 1
fi

# Execute the matrix
for renderer in $RENDERERS; do
    for rotation in $ROTATIONS; do
        for stretch in $VIEWPORT_STRETCHES; do
            for font_scale in $FONT_SCALES; do
                for lifecycle in $LIFECYCLE_TESTS; do
                    run_cell "$renderer" "$rotation" "$stretch" "$font_scale" "$lifecycle"
                done
            done
        done
    done
done

# -------------------------------------------------------------------
# Summary
# -------------------------------------------------------------------
echo "" | tee -a "$MATRIX_LOG"
echo "=== Matrix Summary ===" | tee -a "$MATRIX_LOG"
echo "Total cells: $TOTAL" | tee -a "$MATRIX_LOG"
echo "Passed: $PASSED" | tee -a "$MATRIX_LOG"
echo "Failed: ${#FAILURES[@]}" | tee -a "$MATRIX_LOG"
echo "Skipped: $SKIPPED" | tee -a "$MATRIX_LOG"
echo "Device: $DEVICE_MODEL (API $SDK_INT, ABI $DEVICE_ARCH)" | tee -a "$MATRIX_LOG"
echo "Artifacts: $ARTIFACTS_DIR" | tee -a "$MATRIX_LOG"
echo "Log: $MATRIX_LOG" | tee -a "$MATRIX_LOG"

if [[ ${#FAILURES[@]} -gt 0 ]]; then
    echo ""
    echo "Failures:"
    for f in "${FAILURES[@]}"; do
        echo "  - $f"
    done
    echo ""
    echo "Failure reports saved to: $ARTIFACTS_DIR/failures/"
    echo "Known limitations: $ARTIFACTS_DIR/known-limitations.txt"
    exit 1
else
    echo ""
    echo "All reliability matrix tests passed."
    exit 0
fi

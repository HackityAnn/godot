# Split diff plan — reviewable commits

This document describes how the Android accessibility bridge changes should be split into
reviewable git commits for upstream submission.

---

## Commit 1: Add `android_resource_id.h` validation helper

**Files:** `core/string/android_resource_id.h` (new)

**Purpose:** Small, platform-agnostic validation helper for Android resource ID syntax.
The pattern `[a-z_][a-z0-9_]*` is validated here and reused by the editor warning in
`control.cpp` and the Android adapter runtime guard in the C++ bridge.

**Upstream relevance:** Low — this is a narrow utility used by the Android-specific
`accessibility_id` feature. Could be folded into a later commit if upstream prefers.

---

## Commit 2: Add `accessibility_id` property to Control

**Files:** `scene/gui/control.h`, `scene/gui/control.cpp`

**Purpose:** Introduces `Control.accessibility_id` as a serialized property with getter/setter,
editor validation (invalid ID warning), and duplicate detection among visible controls.
The `update_set_accessibility_id()` accessibility update handler integrates with the existing
accessibility element pipeline.

**Upstream relevance:** High — `accessibility_id` is a cross-platform property that benefits
desktop automation (e.g., Godot Editor testing, headless CI). Android-specific rendering
of the ID happens in the Android bridge.

**Related tests:** `tests/test_accessibility_id.sh` covers GDScript property access, editor
validation, and duplicate detection.

---

## Commit 3: Extend accessibility server for Android adapter

**Files:** `servers/display/accessibility_server.h`, `servers/display/accessibility_server_dummy.h`,
`scene/gui/check_box.{h,cpp}`, `scene/gui/check_button.{h,cpp}`,
`scene/gui/line_edit.cpp`, `scene/gui/scroll_container.cpp`,
`scene/main/scene_tree.{h,cpp}`

**Purpose:** Adds Android-specific action support (text setting, scroll actions) to the
accessibility server. Checkbox and CheckButton expose checked state. LineEdit exposes text
editing. ScrollContainer exposes scroll actions. SceneTree schedules accessibility updates
per frame.

**Upstream relevance:** Medium — these are accessibility feature extensions that benefit all
platforms. The Android adapter wiring is in later commits.

---

## Commit 4: AccessKit driver build plumbing

**Files:** `drivers/SCsub`, `drivers/accesskit/accessibility_server_accesskit.h`,
`drivers/accesskit/accessibility_server_accesskit.cpp`

**Purpose:** Adds the AccessKit driver source to the build system. Implements the C++ AccessKit
adapter including:
- `WindowData` with adapter pointer and virtual-ID mappings
- Role/action mapping tables
- Tree update building with Android-specific fields
- JNI wrappers for `android_create_accessibility_node_info`, `android_find_focus`,
  `android_perform_action`, `android_flush_events`, etc.
- Event queues (`android_queued_events`, `android_java_action_events`)

**Upstream relevance:** Medium — AccessKit is an optional dependency. The driver builds
behind `ACCESSKIT_ENABLED`. Android adapter code is behind `ANDROID_ENABLED`.

---

## Commit 5: Android platform integration — native side

**Files:** `platform/android/detect.py`, `platform/android/display_server_android.{h,cpp}`,
`platform/android/java_godot_wrapper.{h,cpp}`, `platform/android/java_godot_lib_jni.cpp`,
`platform/android/java/lib/src/main/java/org/godotengine/godot/AccessibilityServerAccessKit.java`

**Purpose:** Integrates the AccessKit adapter with the Android platform:
- `DisplayServerAndroid` lifecycle hooks (`window_create` installs bridge, `window_destroy`
  uninstalls)
- JNI entry points mapping Java stubs to native AccessKit methods
- `GodotJavaWrapper` extends with accessibility bridge install/remove interface

**Upstream relevance:** Android-only — this is the platform-specific bridge layer.

---

## Commit 6: Android platform integration — Java bridge

**Files:** `platform/android/java/lib/src/main/java/org/godotengine/godot/Godot.kt`,
`platform/android/java/lib/src/main/java/org/godotengine/godot/GodotRenderView.java`,
`platform/android/java/lib/src/main/java/org/godotengine/godot/GodotGLRenderView.java`,
`platform/android/java/lib/src/main/java/org/godotengine/godot/GodotVulkanRenderView.java`,
`platform/android/java/lib/src/main/java/org/godotengine/godot/GodotAccessibilityBridge.java`,
`platform/android/java/lib/src/main/java/org/godotengine/godot/nativeapi/GodotNativeBridge.kt`

**Purpose:** Creates the Java accessibility bridge:
- `GodotAccessibilityBridge` — `AccessibilityNodeProvider` implementation forwarding through
  JNI
- `GodotRenderView` interface with bridge install/uninstall
- `GodotGLRenderView` and `GodotVulkanRenderView` delegate to shared bridge
- `GodotNativeBridge` declares the JNI interface

**Upstream relevance:** Android-only — Java bridge code.

---

## Commit 7: Documentation and test infrastructure

**Files:** `doc/classes/Control.xml` (extended), `tests/` (new),
`platform/android/ACCESSIBILITY_RATIONALE.md`, `platform/android/ACCESSIBILITY_PR_CHECKLIST.md`

**Purpose:**
- Extends `Control.xml` with Android-specific accessibility guidance
- Test scripts: `tests/preflight.sh`, `tests/test_accessibility_id.sh`,
  `tests/android/run_tree_checks.sh`, `tests/maestro/*.yaml`
- Implementation rationale and PR checklist documents

**Upstream relevance:** High — documentation and tests benefit all contributors.

---

## Merge strategy

1. Each commit should be independently buildable with `accesskit=yes`.
2. Desktop builds must pass (`accesskit=no` or absence of the SDK).
3. Android builds must pass for arm64 and x86_64 debug templates.
4. The `git diff --check` verification must pass on every commit (no trailing whitespace).

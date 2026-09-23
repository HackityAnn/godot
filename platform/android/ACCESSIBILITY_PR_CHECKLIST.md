# PR Checklist — Android accessibility bridge

## Scope

Engine/export-template change exposing `AccessibilityServerAccessKit` as Android virtual views.
Targets Android API 24 minimum. Applies to both GLES and Vulkan render views.

## Commits (split diff plan)

See [ACCESSIBILITY_SPLIT_PLAN.md](ACCESSIBILITY_SPLIT_PLAN.md) — the full commit-level
split is documented there with upstream relevance notes for each commit.

- [ ] Commit 1: `drivers/accesskit/` — C++ AccessKit adapter and build plumbing
- [ ] Commit 2: `scene/gui/control.*` — `accessibility_id` property with editor validation
- [ ] Commit 3: `platform/android/` — native and Java bridge integration
- [ ] Commit 4: `servers/display/` — accessibility server extension
- [ ] Commit 5: `doc/classes/` — API documentation updates

Each commit should compile cleanly with `accesskit=yes`.

## Test matrix results

| Test | Description | Status |
|------|-------------|--------|
| `tests/preflight.sh --check-only` | SDK/NDK/JDK/SCons preflight | To be run on CI |
| `tests/test_accessibility_id.sh` | 5 checks: GDScript access, editor validation, duplicate detection, viewIdResourceName mapping, accessibility_name unchanged | Local: pass pending compile |
| `tests/android/run_tree_checks.sh` | Deterministic uiautomator dump / node actions harness | To be run on Android device/emulator |
| `tests/maestro/*.yaml` | 6 scenarios: tap, toggle, input, scroll, dialog, run script | To be run on Android device/emulator |
| Compile: arm64 debug | `platform/android ... arch=arm64 accesskit=yes` | To be built on CI |
| Compile: x86_64 debug | `platform/android ... arch=x86_64 accesskit=yes` | To be built on CI |

## ABI outputs

Expected native template outputs after successful build:

- `platform/android/java/lib/libs/debug/arm64-v8a/libgodot_android.so`
- `platform/android/java/lib/libs/debug/x86_64/libgodot_android.so`

Both ABIs include the AccessKit Android adapter library.

## Compatibility impact

| Aspect | Impact |
|--------|--------|
| Desktop builds | No change — all Android code behind `ANDROID_ENABLED` guards |
| Non-Android Android builds | No change — bridge installs only when accessibility is enabled |
| Android API level | Targets API 24 minimum (matches Godot baseline). API 28+ features (e.g.,
`AccessibilityNodeProvider.createAccessibilityNodeInfo` with `viewId`) use stable APIs already
available at API 24 |
| Existing export pipeline | No change — `.aar` packaging remains separate from native library build |
| Third-party modules | No ABI change to shared library interface; AccessKit is linked as a driver |
| Godot RID-based accessibility | No change — existing `AccessibilityServerAccessKit` behavior is preserved |

## Known limitations

1. **No desktop accessibility changes** — Desktop platforms see no new behavior. This PR is
   Android-only.
2. **Maestro-dependent validation** — The full test matrix requires an Android device or
   emulator. Headless CI must run the deterministic harness only.
3. **No .aar packaging** — The AAR is built separately via Android Gradle after native
   libraries are compiled. This PR does not modify the packaging pipeline.
4. **Rotation and density edge cases** — Bounds are calculated for the current configuration;
   rapid rotation may cause a frame of stale bounds until the next tree update.
5. **Dialog transitions** — Dialog visibility is tracked but the bridge does not intercept
   Android's built-in dialog handling. Godot dialogs must be explicitly exposed through the
   accessibility tree.
6. **Text input** — `ACTION_SET_TEXT` is supported for editable controls, but soft keyboard
   interaction depends on Android's text insertion event delivery.
7. **Large trees** — Very deep or wide scene trees may cause slow initial snapshot delivery.
   The bridge coalesces updates per engine frame to mitigate this.
8. **AccessKit dependency** — Requires AccessKit SDK installed at `bin/build_deps/accesskit`.
   Build fails if the SDK is absent; `accesskit=no` disables the feature entirely.

## Reviewer notes

- Java files: `GodotAccessibilityBridge.java`, `AccessibilityServerAccessKit.java`,
  `GodotRenderView.java`, `GodotGLRenderView.java`, `GodotVulkanRenderView.java`
- C++ files: `drivers/accesskit/accessibility_server_accesskit.{h,cpp}`, `platform/android/
  java_godot_lib_jni.cpp`, `platform/android/java_godot_wrapper.{h,cpp}`,
  `platform/android/display_server_android.{h,cpp}`
- Scene files: `scene/gui/control.{h,cpp}`, `scene/gui/check_box.{h,cpp}`,
  `scene/gui/check_button.{h,cpp}`, `scene/gui/line_edit.cpp`,
  `scene/gui/scroll_container.cpp`, `scene/main/scene_tree.{h,cpp}`
- Core files: `servers/display/accessibility_server.h`,
  `servers/display/accessibility_server_dummy.h`, `core/string/android_resource_id.h`
- Build files: `drivers/SCsub`, `platform/android/detect.py`
- Documentation: `doc/classes/Control.xml`, `platform/android/ACCESSIBILITY_USER_GUIDE.md`,
  `platform/android/ACCESSIBILITY_RATIONALE.md`, `platform/android/ACCESSIBILITY_PR_CHECKLIST.md`,
  `platform/android/ACCESSIBILITY_SPLIT_PLAN.md`

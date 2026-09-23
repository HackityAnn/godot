# Android accessibility bridge — implementation rationale

This document explains the design and implementation choices behind the Android accessibility
bridge that exposes Godot's `AccessibilityServerAccessKit` tree as Android virtual views.

## Architecture overview

```
Godot Controls
  -> AccessibilityServerAccessKit tree (stable Godot RID identity)
  -> Android AccessKit adapter (native, C API)
  -> GodotAccessibilityBridge on the SurfaceView (Java)
  -> AccessibilityNodeProvider virtual nodes
  -> TalkBack / UIAutomator / Maestro
```

The bridge is an engine/export-template change, not an Android plugin or test overlay. It applies
to both GLES and Vulkan Android render views via shared `GodotAccessibilityBridge` and
`AccessibilityServerAccessKit` classes.

## Choice: Android virtual views via AccessibilityNodeProvider

Android's `AccessibilityNodeProvider` creates virtual child nodes under a host view without
requiring a real view for each control. This approach:

- Keeps the Godot render pipeline (SurfaceView) untouched — no real View hierarchy is built.
- Avoids layout conflicts between Godot's 2D renderer and Android's view system.
- Lets TalkBack and UIAutomator query the full Godot scene tree as virtual nodes.
- Works with both `GodotGLRenderView` and `GodotVulkanRenderView` through a single Java bridge.

The `GodotAccessibilityBridge` class owns an `AccessibilityNodeProvider` and forwards node
queries, actions, and hover events through JNI to the native AccessKit adapter.

## Choice: AccessKit as the shared semantic tree

Godot already maintains an `AccessibilityServerAccessKit` tree with stable RID identities for
every `Control` node. The Android adapter reuses this tree rather than building a parallel
representation:

- The AccessKit C API provides `accesskit_android_adapter` which translates AccessKit node
  data into Android `AccessibilityNodeInfo` structures.
- `WindowData` in `AccessibilityServerAccessKit` holds the adapter pointer, virtual-ID mappings
  (`android_virtual_ids`, `android_rids`), and event queues (`android_queued_events`,
  `android_java_action_events`, `android_initial_tree_update`).
- The same server powers desktop accessibility; Android only adds the bridge layer on top.

This shared-server model means:

- Roles, actions, values, and bounds are defined once in C++.
- The Android adapter maps AccessKit roles to Android equivalents (e.g., `ROLE_BUTTON` ->
  `AccessibilityNodeInfo.ACTION_CLICK`).
- Actions flow from Android through the adapter back to Godot's main-thread action dispatch.

## Threading contract

Android requests nodes on its UI thread while Godot mutates controls on its engine thread.
The contract ensures:

1. No Android framework request synchronously runs Godot scene callbacks or waits for an
   engine frame.
2. AccessKit receives complete tree snapshots from the engine thread.
3. Android reads the latest completed snapshot and receives events only after commitment.
4. Actions are translated by AccessKit then deferred onto Godot's main-thread dispatch.
5. Node updates are coalesced once per engine update boundary.

A missing initial snapshot returns no virtual node and schedules an activation event, prompting
clients to retry rather than observing stale data.

## Stable identifier mapping

`Control.accessibility_id` maps to Android's `viewIdResourceName` convention:

- Valid pattern: `[a-z][a-z0-9_]*` (validated by `core/string/android_resource_id.h`).
- The editor warns on invalid IDs and detects duplicates among visible controls.
- At runtime, the bridge embeds the ID prefix (`"godot-accessibility-id:"`) in the node's
  label for UIAutomator discovery while exposing the raw value as `viewIdResourceName`.

## Correctness guarantees

- Bounds agree with the physical Android screen after viewport stretch, density, insets, and
  rotation.
- Virtual node identity persists while the corresponding `Control` persists.
- Hidden, disabled, checked, selected, text, focus, dialog, and scroll state updates are
  atomic from a client perspective.
- Buttons expose `ACTION_CLICK`; editable controls expose `ACTION_FOCUS` and
  `ACTION_SET_TEXT`; scroll containers expose applicable scroll actions.
- The bridge works with Vulkan and GLES, arm64 hardware, and x86_64 emulators.

## What this does not change

- Desktop accessibility behavior is unaffected (behind `ANDROID_ENABLED` guards).
- Production accessibility does not depend on Maestro.
- Normal touch, keyboard, pointer capture, and rendering behavior is unchanged.
- The bridge is installed only when native accessibility support is enabled.

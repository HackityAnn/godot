# Android Accessibility — User Guide

This guide covers the Android accessibility bridge for Godot projects. It explains
how to expose controls to TalkBack, UIAutomator, and automation tools like Maestro.

## Overview

The Android accessibility bridge exposes Godot's scene tree as virtual Android views.
Every `Control` node that is visible on screen becomes an `AccessibilityNodeInfo`
virtual child of the render `SurfaceView`. The bridge is driven by Godot's existing
`AccessibilityServerAccessKit` tree — no parallel representation is built.

### What you get

- **TalkBack support**: Controls are announced with their `accessibility_name` and
  `accessibility_description` when focused.
- **UIAutomator visibility**: The full hierarchy appears in `uiautomator dump` output
  and can be queried programmatically.
- **Maestro automation**: Stable `accessibility_id` values let Maestro tap, scroll,
  and type into controls without fragile UI selectors.

### Requirements

- Godot export template compiled with `accesskit=yes` for Android.
- Android API 24 or higher (matches the Godot Android baseline).
- Both GLES and Vulkan renderers are supported.

---

## Properties

### `accessibility_name`

The human-readable label reported to assistive apps. On Android this maps to the
`text` property of the virtual view and is read aloud by TalkBack.

**Best practices:**

- Use short, descriptive text that conveys purpose, not visual appearance.
  - Good: `"Submit order"`, `"Close dialog"`, `"Toggle dark mode"`
  - Avoid: `"Button"`, `"The button at the bottom"`, `"OK"`
- Keep names short enough for a single TalkBack announcement.
- Do not include punctuation that interferes with speech synthesis (avoid trailing
  periods, excessive exclamation marks).

```gdscript
# Set in GDScript
$SubmitButton.accessibility_name = "Submit order"

# Set in the inspector
# accessibility_name → "Submit order"
```

### `accessibility_description`

Additional context beyond the name, exposed as `contentDescription` on Android.
Use this for state information or supplementary details that TalkBack reads after the name.

```gdscript
$Slider.accessibility_name = "Volume"
$Slider.accessibility_description = "Current volume: 75 percent"
```

On Android, TalkBack announces both:
> "Volume, Current volume: 75 percent"

### `accessibility_id`

A stable, non-localized identifier for automation. On Android this maps to a qualified
`viewIdResourceName` (e.g., `com.example.app:id/submit_button`).

**Rules:**

- Must match `[a-z][a-z0-9_]*` — starts with a lowercase letter,
  followed by lowercase letters, digits, or underscores.
- Must be unique among all simultaneously visible controls in the scene.
- The editor validates these rules and emits a warning for invalid or duplicate IDs.
- Do not reuse IDs across different scenes; each control needs its own stable ID.

```gdscript
$SubmitButton.accessibility_id = "submit_button"
$CloseDialog.accessibility_id = "close_dialog"
$VolumeSlider.accessibility_id = "volume_slider"
```

---

## Maestro Example

Maestro flows should use `id` selectors for all interactive controls. This is the
most reliable way to locate controls because `accessibility_id` values are stable
across builds and do not depend on translated text or visual layout.

### Full example: Login flow

```yaml
appId: com.example.app
---
- launchApp

# Navigate to the login screen
- tapOn:
    id: "com.example.app:id/email_field"
- setInputText: "user@example.com"
- tapOn:
    id: "com.example.app:id/password_field"
- setInputText: "securepassword"
- tapOn:
    id: "com.example.app:id/login_button"

# Verify successful login
- assertOnScreen:
    text: "Welcome"
```

### Best practices for Maestro

1. **Always use `id` selectors** for buttons, text fields, toggles, and scrollable
   containers. Text selectors should only be used when a test intentionally verifies
   user-facing wording.

2. **Set `accessibility_id` on every interactive control** that your test needs to
   target. Controls without an ID are invisible to `id`-based Maestro actions.

3. **Test the full hierarchy** — if a control is a child of a hidden parent, it
   will not appear in the accessibility tree and Maestro cannot reach it.

4. **Verify TalkBack announcements** separately from automation tests. The Maestro
   `id` approach tests automation compatibility; TalkBack testing validates the
   user-facing experience.

---

## What Each Control Exposes

| Control type | Android action | Notes |
|-------------|---------------|-------|
| Button, LinkButton | `ACTION_CLICK` | Announced as clickable |
| CheckBox, CheckButton | `ACTION_CLICK`, checked state | TalkBack reads "checked" or "not checked" |
| LineEdit, TextEdit | `ACTION_FOCUS`, `ACTION_SET_TEXT` | Soft keyboard appears on focus |
| ScrollContainer | `ACTION_SCROLL_BACKWARD`, `ACTION_SCROLL_FORWARD` | Scroll range exposed |
| Slider | `ACTION_SET_PROGRESS` | Range and current value exposed |
| TabBar, TabContainer | `ACTION_CLICK`, selected state | Tabs announced with "selected" or "not selected" |

---

## Bounds and Layout

Bounds are calculated from each control's rectangle after accounting for:

- Viewport stretch and scaling
- Android display density
- System insets (status bar, navigation bar)
- Device rotation

Bounds update once per engine frame. Rapid rotation may show a single frame of stale
bounds until the next tree update is committed.

---

## Threading Model

- The Godot engine thread builds the accessibility tree snapshot.
- The Android UI thread reads the snapshot and creates virtual views.
- Actions from Android are deferred to the Godot main thread — no synchronous calls
  cross the thread boundary.
- Tree updates are coalesced once per engine update boundary.

This guarantees that Android framework requests never block the game loop.

---

## Troubleshooting

### TalkBack does not announce a control

1. Verify `accessibility_name` is set to a non-empty string.
2. Check that the control and all ancestors are visible (not hidden or with zero size).
3. Run `adb shell uiautomator dump` and confirm the control appears in the XML output.
4. Verify the export template was built with `accesskit=yes`.

### Maestro cannot find a control

1. Ensure the control has a valid `accessibility_id` matching `[a-z][a-z0-9_]*`.
2. Check that the Maestro `appId` matches the app's actual package name.
3. Use the full `viewIdResourceName` format: `com.example.app:id/control_name`.
4. Run `adb shell uiautomator dump` and look for the `viewId` attribute to confirm
   the ID is visible to UIAutomator.

### Control appears with wrong bounds

1. Check that the control's position is set after any viewport/resolution changes.
2. Call `queue_accessibility_update()` after modifying control geometry.
3. Verify the device density and viewport stretch settings are correct.

---

## Related Documentation

- [Implementation rationale](ACCESSIBILITY_RATIONALE.md) — architecture and design decisions.
- [PR checklist](ACCESSIBILITY_PR_CHECKLIST.md) — test matrix, ABI outputs, compatibility.
- [Split diff plan](ACCESSIBILITY_SPLIT_PLAN.md) — reviewable commit structure.

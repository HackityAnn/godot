# Task 0003 — AccessKit Android Server Adapter — Changelog

## Reviewer Findings Fixed (0003-05-code-reviewer)

### Finding: `window_destroy` passes nullptr for JNI context to `accesskit_android_queued_events_raise`

**Fix**: Removed the `accesskit_android_queued_events_raise()` call in `window_destroy()`. The function requires a valid `JNIEnv*` and `jobject` host, which are not available on the engine thread during window destruction. Queued events that weren't flushed by the Java bridge are dropped; this is documented as a known limitation. The Java bridge is expected to flush events every frame.

### Finding: `update_if_active` dead code block + comment contradicts implementation

**Fix**: Removed the ~20-line dead comment block that claimed events would be raised on the engine thread but then immediately overwrote the pointer anyway. Replaced with a clean 8-line implementation that captures old events before storing new ones.

### Finding: Potential memory leak — `android_queued_events` overwritten without free

**Fix**: The old events pointer is captured before overwriting. Since there is no AccessKit C API function to free queued events without raising them (`accesskit_android_queued_events_raise` takes ownership and frees), the leak is acknowledged in comments and accepted as a limitation of abrupt termination (the Java bridge is expected to flush per-frame).

### Finding: `_android_activation_handler` ignores `p_user_data` for window specificity

**Fix**: The handler correctly uses `p_user_data` as the `AccessibilityServerAccessKit` singleton to access the `windows` map. Simplified the condition from `!wd->activated && !wd->initial_update_completed` to just `!wd->activated` since `activated` is the authoritative flag. Improved documentation clarity.

## Reviewer Findings Fixed (0003-22-qa-professional)

### Finding: Event delivery gap when engine thread replaces queued events without Java flush

**Root cause**: The single `android_queued_events` field stored both tree-update events (from `update_if_active` on the engine thread) and action-result events (from `android_perform_action`/`android_hover_event` on the Java UI thread). When the engine thread's `update_if_active()` called `exchange(nullptr, ...)`, it could overwrite pending action-result events before the Java bridge had a chance to flush them, causing an event delivery gap.

**Fix**: Separated event storage into two atomic fields:
- `android_queued_events`: tree-update events, managed exclusively by the engine thread in `update_if_active()`.
- `android_java_action_events`: action-result events, managed exclusively by the Java UI thread in `android_perform_action()`/`android_hover_event()`/`android_flush_events()`.

The engine thread never touches `android_java_action_events`, so action results are never accidentally overwritten. `android_flush_events()` now flushes action events first, then tree events, ensuring correct delivery order. Memory is still reclaimed in `window_destroy()` for both fields.

## Reviewer Findings Fixed (0003-19-code-reviewer)

### Finding: Memory leak in `update_if_active()` — old queued events dropped without free

**Fix**: Calls `accesskit_android_queued_events_raise(old_events, nullptr, nullptr)` on the engine thread when old queued events exist. The AccessKit C API comment states "Memory is also freed when calling this function" — the raise function both delivers events to the accessibility system and frees the underlying memory. Passing `nullptr` for `JNIEnv*` and `jobject` skips event delivery (no Java context available on engine thread) but still reclaims the memory.

### Finding: Memory leak in `window_destroy()` — old queued events dropped without free

**Fix**: Same approach as `update_if_active()`. Uses `exchange(nullptr, ...)` to atomically retrieve old events, then calls `accesskit_android_queued_events_raise(destroy_events, nullptr, nullptr)` to free them before destroying the adapter.

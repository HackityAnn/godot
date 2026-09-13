// Copyright 2025 The AccessKit Authors. All rights reserved.
// Licensed under the Apache License, Version 2.0 (found in
// the LICENSE-APACHE file) or the MIT license (found in
// the LICENSE-MIT file), at your option.

// Derived from the Flutter engine.
// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE.chromium file.

use jni::{JNIEnv, objects::JObject, sys::jint};

use crate::util::*;

// --- Food Forest diagnostic patch (2026-09-09) ------------------------------
// Every JNI call in this file ends in a bare `.unwrap()`. We've reliably
// reproduced a crash here on the register screen's login->register swap
// (abort message: "called `Result::unwrap()` on an `Err` value:
// JavaException"), but that message alone doesn't say which call, or what the
// actual Java exception is. `ExceptionDescribe` prints the live Java stack
// trace straight to logcat (standard JNI, no extra setup) while the exception
// is still pending -- do that right before the equivalent panic so the real
// cause is on record, without otherwise changing behavior (still panics
// after, same as before). Applied to `new_event` and `send_completed_event`
// specifically: every event type in this file funnels through both of them,
// so this covers the full batch regardless of which QueuedEvent variant is
// first in queue, without needing to touch every per-event-type setter call.
fn jni_unwrap<T>(result: jni::errors::Result<T>, env: &mut JNIEnv, where_: &str) -> T {
    match result {
        Ok(v) => v,
        Err(e) => {
            if matches!(env.exception_check(), Ok(true)) {
                eprintln!(
                    "food-forest-accesskit-diag: Java exception pending in {} -- describing:",
                    where_
                );
                let _ = env.exception_describe();
                let _ = env.exception_clear();
            } else {
                eprintln!(
                    "food-forest-accesskit-diag: {} failed with no pending Java exception: {:?}",
                    where_, e
                );
            }
            panic!("food-forest-accesskit-diag: {} -- {:?}", where_, e);
        }
    }
}
// --- end Food Forest diagnostic patch header --------------------------------

fn new_event<'local>(
    env: &mut JNIEnv<'local>,
    host: &JObject,
    virtual_view_id: jint,
    event_type: jint,
) -> JObject<'local> {
    let event_class = jni_unwrap(
        env.find_class("android/view/accessibility/AccessibilityEvent"),
        env,
        "new_event/find_class",
    );
    let event = jni_unwrap(
        jni_unwrap(
            env.call_static_method(
                &event_class,
                "obtain",
                "(I)Landroid/view/accessibility/AccessibilityEvent;",
                &[event_type.into()],
            ),
            env,
            "new_event/obtain",
        )
        .l(),
        env,
        "new_event/obtain.l()",
    );
    let package_name = get_package_name(env, host);
    jni_unwrap(
        env.call_method(
            &event,
            "setPackageName",
            "(Ljava/lang/CharSequence;)V",
            &[(&package_name).into()],
        ),
        env,
        "new_event/setPackageName",
    );
    jni_unwrap(
        env.call_method(
            &event,
            "setSource",
            "(Landroid/view/View;I)V",
            &[host.into(), virtual_view_id.into()],
        ),
        env,
        "new_event/setSource",
    );
    event
}

// Food Forest fix (2026-09-13, ops session, real-crash postmortem): mirrors
// GodotAccessibilityBridge.java's own `flushEvents()` guard (Task 0295 postmortem, see that
// method's doc comment) for the exact same Android API contract --
// ViewParent.requestSendAccessibilityEvent() throws IllegalStateException("Accessibility
// off. Did you forget to check that?") whenever AccessibilityManager.isEnabled() is false.
// That Java-side guard only covers the periodic/reactive tree-update flush; it does nothing
// for this crate's OWN independent call below, reached via AccessKit's `raise()` ->
// `send_simple_event`/`send_window_content_changed` -> here, whenever AccessKit's Rust side
// decides a completed-action event needs to fire. isEnabled() is false by default for any
// real player with no screen reader active -- not just during Maestro/UiAutomator's
// transient on/off toggling -- so this call crashed the app unconditionally on essentially
// every real completed UI action (confirmed live: reproduced deterministically via a direct
// device tap after planting, real device tombstone, this exact function/line). On any
// failure to even perform the check itself, fail safe (assume disabled, skip the event)
// rather than risk a second crash inside the guard.
fn is_accessibility_enabled(env: &mut JNIEnv, host: &JObject) -> bool {
    (|| -> jni::errors::Result<bool> {
        let context = env
            .call_method(host, "getContext", "()Landroid/content/Context;", &[])?
            .l()?;
        let service_name = env.new_string("accessibility")?;
        let manager = env
            .call_method(
                &context,
                "getSystemService",
                "(Ljava/lang/String;)Ljava/lang/Object;",
                &[(&service_name).into()],
            )?
            .l()?;
        if manager.is_null() {
            return Ok(false);
        }
        env.call_method(&manager, "isEnabled", "()Z", &[])?.z()
    })()
    .unwrap_or(false)
}

fn send_completed_event(env: &mut JNIEnv, host: &JObject, event: JObject) {
    let parent = jni_unwrap(
        jni_unwrap(
            env.call_method(host, "getParent", "()Landroid/view/ViewParent;", &[]),
            env,
            "send_completed_event/getParent",
        )
        .l(),
        env,
        "send_completed_event/getParent.l()",
    );
    if parent.is_null() {
        eprintln!(
            "food-forest-accesskit-diag: send_completed_event -- host.getParent() is null (host detached?), skipping this event instead of crashing"
        );
        return;
    }
    if !is_accessibility_enabled(env, host) {
        eprintln!(
            "food-forest-accesskit-diag: send_completed_event -- accessibility not enabled, skipping this event instead of crashing"
        );
        return;
    }
    jni_unwrap(
        env.call_method(
            &parent,
            "requestSendAccessibilityEvent",
            "(Landroid/view/View;Landroid/view/accessibility/AccessibilityEvent;)Z",
            &[host.into(), (&event).into()],
        ),
        env,
        "send_completed_event/requestSendAccessibilityEvent",
    );
}

fn send_simple_event(env: &mut JNIEnv, host: &JObject, virtual_view_id: jint, event_type: jint) {
    let event = new_event(env, host, virtual_view_id, event_type);
    send_completed_event(env, host, event);
}

fn send_window_content_changed(env: &mut JNIEnv, host: &JObject, virtual_view_id: jint) {
    let event = new_event(env, host, virtual_view_id, EVENT_WINDOW_CONTENT_CHANGED);
    env.call_method(
        &event,
        "setContentChangeTypes",
        "(I)V",
        &[CONTENT_CHANGE_TYPE_SUBTREE.into()],
    )
    .unwrap();
    send_completed_event(env, host, event);
}

fn send_text_changed(
    env: &mut JNIEnv,
    host: &JObject,
    virtual_view_id: jint,
    old: String,
    new: String,
) {
    let old_u16 = old.encode_utf16().collect::<Vec<u16>>();
    let new_u16 = new.encode_utf16().collect::<Vec<u16>>();
    let mut i = 0usize;
    while i < old_u16.len() && i < new_u16.len() {
        if old_u16[i] != new_u16[i] {
            break;
        }
        i += 1;
    }
    if i == old_u16.len() && i == new_u16.len() {
        // The text didn't change.
        return;
    }
    let event = new_event(env, host, virtual_view_id, EVENT_VIEW_TEXT_CHANGED);
    let old = env.new_string(old).unwrap();
    env.call_method(
        &event,
        "setBeforeText",
        "(Ljava/lang/CharSequence;)V",
        &[(&old).into()],
    )
    .unwrap();
    let text_list = env
        .call_method(&event, "getText", "()Ljava/util/List;", &[])
        .unwrap()
        .l()
        .unwrap();
    let new = env.new_string(new).unwrap();
    env.call_method(&text_list, "add", "(Ljava/lang/Object;)Z", &[(&new).into()])
        .unwrap();
    // Note: This algorithm, translated from code in Flutter, assumes
    // that the indices are signed.
    let first_difference = i as jint;
    env.call_method(&event, "setFromIndex", "(I)V", &[first_difference.into()])
        .unwrap();
    let mut old_index = (old_u16.len() - 1) as jint;
    let mut new_index = (new_u16.len() - 1) as jint;
    while old_index >= first_difference && new_index >= first_difference {
        if old_u16[old_index as usize] != new_u16[new_index as usize] {
            break;
        }
        old_index -= 1;
        new_index -= 1;
    }
    env.call_method(
        &event,
        "setRemovedCount",
        "(I)V",
        &[(old_index - first_difference + 1).into()],
    )
    .unwrap();
    env.call_method(
        &event,
        "setAddedCount",
        "(I)V",
        &[(new_index - first_difference + 1).into()],
    )
    .unwrap();
    send_completed_event(env, host, event);
}

fn send_text_selection_changed(
    env: &mut JNIEnv,
    host: &JObject,
    virtual_view_id: jint,
    text: String,
    start: jint,
    end: jint,
) {
    let text_u16_len = text.encode_utf16().count();
    let event = new_event(
        env,
        host,
        virtual_view_id,
        EVENT_VIEW_TEXT_SELECTION_CHANGED,
    );
    let text_list = env
        .call_method(&event, "getText", "()Ljava/util/List;", &[])
        .unwrap()
        .l()
        .unwrap();
    let text = env.new_string(text).unwrap();
    env.call_method(
        &text_list,
        "add",
        "(Ljava/lang/Object;)Z",
        &[(&text).into()],
    )
    .unwrap();
    env.call_method(&event, "setFromIndex", "(I)V", &[(start as jint).into()])
        .unwrap();
    env.call_method(&event, "setToIndex", "(I)V", &[(end as jint).into()])
        .unwrap();
    env.call_method(
        &event,
        "setItemCount",
        "(I)V",
        &[(text_u16_len as jint).into()],
    )
    .unwrap();
    send_completed_event(env, host, event);
}

fn send_text_traversed(
    env: &mut JNIEnv,
    host: &JObject,
    virtual_view_id: jint,
    granularity: jint,
    forward: bool,
    segment_start: jint,
    segment_end: jint,
) {
    let event = new_event(
        env,
        host,
        virtual_view_id,
        EVENT_VIEW_TEXT_TRAVERSED_AT_MOVEMENT_GRANULARITY,
    );
    env.call_method(
        &event,
        "setMovementGranularity",
        "(I)V",
        &[granularity.into()],
    )
    .unwrap();
    let action = if forward {
        ACTION_NEXT_AT_MOVEMENT_GRANULARITY
    } else {
        ACTION_PREVIOUS_AT_MOVEMENT_GRANULARITY
    };
    env.call_method(&event, "setAction", "(I)V", &[action.into()])
        .unwrap();
    env.call_method(&event, "setFromIndex", "(I)V", &[segment_start.into()])
        .unwrap();
    env.call_method(&event, "setToIndex", "(I)V", &[segment_end.into()])
        .unwrap();
    send_completed_event(env, host, event);
}

pub(crate) struct ScrollDimension {
    pub(crate) current: jint,
    pub(crate) delta: jint,
    pub(crate) max: Option<jint>,
}

fn send_range_value_changed(
    env: &mut JNIEnv,
    host: &JObject,
    virtual_view_id: jint,
    event_type: jint,
    current: f64,
    min: f64,
    max: f64,
) {
    let event = new_event(env, host, virtual_view_id, event_type);
    let item_index = if max > min && current >= min && current <= max {
        ((current - min) * 100.0 / (max - min)) as jint
    } else {
        0
    };
    env.call_method(&event, "setItemCount", "(I)V", &[100i32.into()])
        .unwrap();
    env.call_method(&event, "setCurrentItemIndex", "(I)V", &[item_index.into()])
        .unwrap();
    send_completed_event(env, host, event);
}

fn send_scrolled(
    env: &mut JNIEnv,
    host: &JObject,
    virtual_view_id: jint,
    x: Option<ScrollDimension>,
    y: Option<ScrollDimension>,
) {
    let event = new_event(env, host, virtual_view_id, EVENT_VIEW_SCROLLED);
    env.call_method(&event, "setScrollable", "(Z)V", &[true.into()])
        .unwrap();
    if let Some(x) = x {
        env.call_method(&event, "setScrollX", "(I)V", &[x.current.into()])
            .unwrap();
        env.call_method(&event, "setScrollDeltaX", "(I)V", &[x.delta.into()])
            .unwrap();
        if let Some(max) = x.max {
            env.call_method(&event, "setMaxScrollX", "(I)V", &[max.into()])
                .unwrap();
        }
    }
    if let Some(y) = y {
        env.call_method(&event, "setScrollY", "(I)V", &[y.current.into()])
            .unwrap();
        env.call_method(&event, "setScrollDeltaY", "(I)V", &[y.delta.into()])
            .unwrap();
        if let Some(max) = y.max {
            env.call_method(&event, "setMaxScrollY", "(I)V", &[max.into()])
                .unwrap();
        }
    }
    send_completed_event(env, host, event);
}

pub(crate) enum QueuedEvent {
    Simple {
        virtual_view_id: jint,
        event_type: jint,
    },
    WindowContentChanged {
        virtual_view_id: jint,
    },
    TextChanged {
        virtual_view_id: jint,
        old: String,
        new: String,
    },
    TextSelectionChanged {
        virtual_view_id: jint,
        text: String,
        start: jint,
        end: jint,
    },
    TextTraversed {
        virtual_view_id: jint,
        granularity: jint,
        forward: bool,
        segment_start: jint,
        segment_end: jint,
    },
    Scrolled {
        virtual_view_id: jint,
        x: Option<ScrollDimension>,
        y: Option<ScrollDimension>,
    },
    RangeValueChanged {
        virtual_view_id: jint,
        event_type: jint,
        current: f64,
        min: f64,
        max: f64,
    },
    InvalidateHost,
}

/// Events generated by a tree update or accessibility action.
#[must_use = "events must be explicitly raised"]
pub struct QueuedEvents(pub(crate) Vec<QueuedEvent>);

impl QueuedEvents {
    /// Raise all queued events.
    ///
    /// The `host` parameter is the Android view for the adapter that
    /// returned this struct. It must be an instance of `android.view.View`
    /// or a subclass.
    ///
    /// This function must be called on the Android UI thread, while not holding
    /// any locks required by the host view's implementations of Android
    /// framework callbacks.
    pub fn raise(self, env: &mut JNIEnv, host: &JObject) {
        for event in self.0 {
            match event {
                QueuedEvent::Simple {
                    virtual_view_id,
                    event_type,
                } => {
                    send_simple_event(env, host, virtual_view_id, event_type);
                }
                QueuedEvent::WindowContentChanged { virtual_view_id } => {
                    send_window_content_changed(env, host, virtual_view_id);
                }
                QueuedEvent::TextChanged {
                    virtual_view_id,
                    old,
                    new,
                } => {
                    send_text_changed(env, host, virtual_view_id, old, new);
                }
                QueuedEvent::TextSelectionChanged {
                    virtual_view_id,
                    text,
                    start,
                    end,
                } => {
                    send_text_selection_changed(env, host, virtual_view_id, text, start, end);
                }
                QueuedEvent::TextTraversed {
                    virtual_view_id,
                    granularity,
                    forward,
                    segment_start,
                    segment_end,
                } => {
                    send_text_traversed(
                        env,
                        host,
                        virtual_view_id,
                        granularity,
                        forward,
                        segment_start,
                        segment_end,
                    );
                }
                QueuedEvent::Scrolled {
                    virtual_view_id,
                    x,
                    y,
                } => {
                    send_scrolled(env, host, virtual_view_id, x, y);
                }
                QueuedEvent::RangeValueChanged {
                    virtual_view_id,
                    event_type,
                    current,
                    min,
                    max,
                } => {
                    send_range_value_changed(
                        env,
                        host,
                        virtual_view_id,
                        event_type,
                        current,
                        min,
                        max,
                    );
                }
                QueuedEvent::InvalidateHost => {
                    env.call_method(host, "invalidate", "()V", &[]).unwrap();
                }
            }
        }
    }
}

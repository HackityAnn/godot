/**************************************************************************/
/*  AccessibilityServerAccessKit.java                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

package org.godotengine.godot;

import android.view.View;
import android.view.accessibility.AccessibilityNodeInfo;
import android.os.Bundle;

import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

/**
 * Java stub for the C++ AccessKit accessibility server JNI methods.
 *
 * All methods are static native calls that forward to the C++
 * AccessibilityServerAccessKit singleton via the AccessKit C API.
 * They are safe to call when the native bridge is unavailable — each
 * method returns early or returns null when the native layer reports
 * an error state.
 *
 * <p>The {@code host} parameter carries the Android {@link View} that owns
 * this bridge instance; it is required for the native AccessKit adapter
 * to create proper {@link AccessibilityNodeInfo} objects with correct
 * context.</p>
 */
@Keep
public final class AccessibilityServerAccessKit {

	private AccessibilityServerAccessKit() {
		// Utility class — not instantiable.
	}

	/**
	 * Creates an {@link AccessibilityNodeInfo} for the virtual view
	 * identified by {@code nodeId} in the window {@code windowId}.
	 *
	 * @param host     the view owning this bridge (for JNI context).
	 * @param windowId the Godot window identifier.
	 * @param nodeId   the virtual view identifier.
	 * @return the node info object, or {@code null} if unavailable.
	 */
	public static native @Nullable AccessibilityNodeInfo androidCreateAccessibilityNodeInfo(
			@NonNull View host,
			int windowId,
			int nodeId
	);

	/**
	 * Finds the currently focused virtual view in the given window.
	 *
	 * @param host      the view owning this bridge (for JNI context).
	 * @param focusType one of {@link android.view.accessibility.AccessibilityNodeInfo#FOCUS_*} constants.
	 * @param windowId  the Godot window identifier.
	 * @return the focused node info, or {@code null}.
	 */
	public static native @Nullable AccessibilityNodeInfo androidFindFocus(
			@NonNull View host,
			int focusType,
			int windowId
	);

	/**
	 * Performs an Android platform action on the given virtual view.
	 *
	 * @param host          the view owning this bridge (for JNI context).
	 * @param nodeId        the virtual view identifier.
	 * @param androidAction the Android action code.
	 * @param arguments     optional Android action arguments.
	 * @param windowId      the Godot window identifier.
	 */
	public static native void androidPerformAction(
			@NonNull View host,
			int nodeId,
			int androidAction,
			@Nullable Bundle arguments,
			int windowId
	);

	/** Dispatches Android ACTION_SET_TEXT through Godot's existing set-value callback. */
	public static native boolean androidPerformSetTextAction(
			@NonNull View host,
			int nodeId,
			@Nullable String text,
			int windowId
	);

	/**
	 * Sends a hover exploration event to the accessibility server.
	 *
	 * @param host     the view owning this bridge (for JNI context).
	 * @param action   An action returned by {@link android.view.MotionEvent#getActionMasked()},
	 *                 such as {@link android.view.MotionEvent#ACTION_HOVER_ENTER},
	 *                 {@link android.view.MotionEvent#ACTION_HOVER_MOVE}, or
	 *                 {@link android.view.MotionEvent#ACTION_HOVER_EXIT}.
	 * @param x        hover X coordinate (in virtual view bounds).
	 * @param y        hover Y coordinate.
	 * @param windowId the Godot window identifier.
	 */
	public static native void androidHoverEvent(
			@NonNull View host,
			int action,
			float x,
			float y,
			int windowId
	);

	/**
	 * Flushes any pending tree-update and action-result events from
	 * the C++ side so that TalkBack / UIAutomator see the latest
	 * accessibility state.
	 *
	 * @param host     the view owning this bridge (for JNI context).
	 * @param windowId the Godot window identifier.
	 */
	public static native boolean androidFlushEvents(
			@NonNull View host,
			int windowId
	);

	/**
	 * Returns the virtual ids of every container whose reported children gained
	 * a genuinely new entry since the last call, clearing the underlying set on
	 * the native side. Empty array if none.
	 *
	 * <p>Task 0295 postmortem (Food Forest, 2026-09-09): AccessKit's own Android
	 * adapter always raises {@code TYPE_WINDOW_CONTENT_CHANGED} scoped to
	 * {@code HOST_VIEW_ID} (-1), a synthetic wrapper root whose own reported
	 * children never change across an ordinary screen swap -- confirmed live
	 * (and against AccessKit's own upstream Rust source) that this alone never
	 * gives Android's client a reason to re-walk anything below it. Call this
	 * right after {@link #androidFlushEvents} and fire one explicit, precisely
	 * targeted {@code TYPE_WINDOW_CONTENT_CHANGED} per returned id.</p>
	 *
	 * @param windowId the Godot window identifier.
	 */
	public static native int[] androidTakeDirtyContainerIds(int windowId);

	/**
	 * Sets the view ID resource name on an Android AccessibilityNodeInfo
	 * based on the Control's accessibility_id property.
	 *
	 * <p>This maps the Godot {@code Control.accessibility_id} string to a
	 * qualified Android resource-style ID ({@code &lt;package&gt;:id/&lt;id&gt;}).
	 * Only non-empty IDs that pass Android resource naming rules are applied.</p>
	 *
	 * @param host     the render view whose Context supplies the package name.
	 * @param nodeInfo the AccessibilityNodeInfo to modify.
	 * @param nodeId   the AccessKit node identifier.
	 * @param windowId the Godot window identifier.
	 */
	public static native void androidSetNodeViewIdResourceName(
			@NonNull View host,
			@NonNull android.view.accessibility.AccessibilityNodeInfo nodeInfo,
			int nodeId,
			int windowId
	);
}

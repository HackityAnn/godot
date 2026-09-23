/**************************************************************************/
/*  GodotRenderView.java                                                  */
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

import org.godotengine.godot.input.GodotInputHandler;

import android.view.SurfaceView;

import androidx.annotation.Keep;
import androidx.annotation.Nullable;

@Keep
public interface GodotRenderView {
	SurfaceView getView();

	/**
	 * Starts the thread that will drive Godot's rendering.
	 */
	void startRenderer();

	/**
	 * Queues a runnable to be run on the rendering thread.
	 */
	void queueOnRenderThread(Runnable event);

	void onActivityPaused();

	void onActivityStopped();

	void onActivityResumed();

	void onActivityStarted();

	boolean blockingExitRenderer(long blockingTimeInMs);

	GodotInputHandler getInputHandler();

	void configurePointerIcon(int pointerType, String imagePath, float hotSpotX, float hotSpotY);

	void setPointerIcon(int pointerType);

	/**
	 * @return true if pointer capture is supported.
	 */
	boolean canCapturePointer();

	// --- Accessibility bridge lifecycle (shared helper) ---

	/**
	 * Installs the Android accessibility bridge on this render view.
	 *
	 * <p>This attaches an {@link android.view.accessibility.AccessibilityNodeProvider}
	 * that exposes the Godot scene tree to TalkBack and UIAutomator.  The default
	 * implementation creates the bridge on first call and installs it.
	 * Idempotent — calling it multiple times has no additional effect.
	 *
	 * <p>Ordinary touch, key, pointer-capture, and rendering behavior is
	 * <strong>not</strong> altered by installing the bridge.</p>
	 */
	default void installAccessibilityBridge() {
		GodotAccessibilityBridge bridge = getAccessibilityBridge();
		if (bridge == null) {
			bridge = GodotAccessibilityBridge.createAndInstall(getView());
			setAccessibilityBridge(bridge);
		}
		bridge.install(getView());
	}

	/**
	 * Removes the Android accessibility bridge from this render view.
	 *
	 * <p>This is idempotent — calling it multiple times or after an
	 * uninstall is safe.  After removal, no accessibility events are
	 * emitted from this view.</p>
	 */
	default void uninstallAccessibilityBridge() {
		GodotAccessibilityBridge bridge = getAccessibilityBridge();
		if (bridge != null) {
			bridge.uninstall(getView());
			setAccessibilityBridge(null);
		}
	}

	// --- Accessors required by default methods ---

	/**
	 * @return The accessibility bridge instance, or {@code null} if not yet created.
	 */
	@Nullable
	GodotAccessibilityBridge getAccessibilityBridge();

	/**
	 * Sets the accessibility bridge instance for this render view.
	 */
	void setAccessibilityBridge(@Nullable GodotAccessibilityBridge bridge);
}

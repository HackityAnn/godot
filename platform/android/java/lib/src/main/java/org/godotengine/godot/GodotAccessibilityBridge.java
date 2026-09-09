/**************************************************************************/
/*  GodotAccessibilityBridge.java                                         */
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

import android.os.Bundle;
import android.text.InputType;
import android.view.View;
import android.view.MotionEvent;
import android.view.ViewParent;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;
import android.content.Context;
import android.util.Log;

import androidx.annotation.Keep;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.core.view.accessibility.AccessibilityNodeInfoCompat;

import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Shared accessibility bridge for Godot Android render views.
 *
 * <p>Supplies an {@link AccessibilityNodeProvider} that exposes the Godot
 * scene tree (via {@link AccessibilityServerAccessKit}) as Android virtual
 * views. Both {@link GodotGLRenderView} and {@link GodotVulkanRenderView}
 * delegate to this helper through the same JNI layer.</p>
 *
 * <p>Installation is idempotent. The bridge is active only when the native
 * AccessKit adapter is available; otherwise the provider returns {@code null}
 * and schedules a retry event.</p>
 *
 * <h3>Threading contract</h3>
 * <p>All provider methods run on the Android UI thread. Native calls forward
 * to the engine thread; the C++ adapter guarantees consistent snapshots.
 * See {@code drivers/accesskit/} for the full C++ threading contract.</p>
 */
@Keep
public class GodotAccessibilityBridge {

	/**
	 * The single Godot window ID used for accessibility queries.
	 * Currently Godot creates exactly one accessibility window on Android,
	 * so this static value is shared across all bridges.
	 *
	 * <p>Must match {@code DisplayServerEnums::MAIN_WINDOW_ID} (0) so that
	 * the native AccessKit adapter and the Java bridge address the same
	 * window.  This is the same ID used by the Android display server
	 * for {@code AccessibilityServer::window_create()}.</p>
	 */
	public static final int WINDOW_ID = 0;

	/**
	 * The Godot window's own root element's Android virtual id.
	 *
	 * <p>Task 0295 postmortem (Food Forest, 2026-09-09): confirmed via AccessKit's
	 * own upstream Rust source (adapters/android/src/adapter.rs,
	 * enqueue_window_content_changed) that its TYPE_WINDOW_CONTENT_CHANGED event
	 * always targets HOST_VIEW_ID (-1) -- the adapter's own synthetic wrapper root,
	 * not whatever node's subtree actually changed. Our own native side roots every
	 * snapshot at that same synthetic id 0 -&gt; virtual 1 shape specifically so this
	 * window's own root stays a stable child of it (window_initial_populate's own
	 * comment, drivers/accesskit/accessibility_server_accesskit.cpp) -- which means
	 * id -1's own reported children ([this id, 1]) never change across a screen
	 * swap, so AccessKit's own event never gives Android a reason to think anything
	 * below it needs re-walking, no matter how much of the actual visible tree
	 * changed. Must match android_virtual_ids' own allocation in
	 * AccessibilityServerAccessKit::window_create (that file), which reserves this
	 * exact value for wd.root_id.</p>
	 */
	private static final int ROOT_VIRTUAL_VIEW_ID = 1;

	/** The host view that owns this bridge. */
	@NonNull
	private final View hostView;

	/** Whether the bridge has been installed (idempotent guard). */
	private volatile boolean installed = false;
	private volatile boolean nativeBridgeAvailable = true;
	/* Provider requests can arrive independently of the render-view lifecycle.
	 * Use atomics so concurrent requests enqueue at most one retry loop each. */
	private final AtomicBoolean initialFlushPending = new AtomicBoolean(false);
	private final AtomicBoolean actionFlushPending = new AtomicBoolean(false);
	private static final int INITIAL_FLUSH_RETRIES = 8;
	private static final long INITIAL_FLUSH_DELAY_MS = 16;
	private static final int ACTION_FLUSH_RETRIES = 120;
	private static final long ACTION_FLUSH_DELAY_MS = 50;
	// How often the safety-net poller below calls flushEvents(), for the whole
	// lifetime of an installed bridge -- independent of scheduleInitialFlush/
	// scheduleActionFlush, which only ever fire in reaction to an incoming query
	// or action. 200ms keeps it cheap (flushEvents() is a no-op raise of an empty
	// queue when there is nothing pending) while still being far below the delay
	// a human or Maestro would notice.
	private static final long PERIODIC_FLUSH_INTERVAL_MS = 200;
	private static final String ACCESSIBILITY_ID_PREFIX = "godot-accessibility-id:";

	/**
	 * The node provider that exposes virtual accessibility nodes.
	 * Created lazily during install; null when uninstalled.
	 */
	@Nullable
	private GodotAccessibilityNodeProvider provider;

	/**
	 * Creates a new, uninstalled bridge.
	 *
	 * @param hostView the view that will own this bridge.
	 */
	public GodotAccessibilityBridge(@NonNull View hostView) {
		this.hostView = hostView;
	}

	/**
	 * Installs the bridge on the host view.
	 *
	 * <p>This is idempotent — subsequent calls after a successful install
	 * are no-ops.  Installation attaches an {@link AccessibilityNodeProvider}
	 * to the host view's {@link View#setAccessibilityDelegate(View.AccessibilityDelegate)}.</p>
	 *
	 * @param hostView the view to attach the bridge to.
	 */
	public void install(@NonNull View hostView) {
		if (installed) {
			return; // idempotent
		}

		// A renderer restart creates a fresh native adapter. Retry JNI calls for
		// that adapter even when the previous instance disabled them after a
		// LinkageError.
		nativeBridgeAvailable = true;
		provider = new GodotAccessibilityNodeProvider();
		hostView.setAccessibilityDelegate(new View.AccessibilityDelegate() {
			@Override
			public AccessibilityNodeProvider getAccessibilityNodeProvider(@NonNull View host) {
				Log.i("Godot", "Accessibility bridge provider requested");
				return provider;
			}

			@Override
			public void onPopulateAccessibilityEvent(@NonNull View host, @NonNull AccessibilityEvent event) {
				super.onPopulateAccessibilityEvent(host, event);
			}

			@Override
			public void onInitializeAccessibilityNodeInfo(@NonNull View host, @NonNull AccessibilityNodeInfo info) {
				super.onInitializeAccessibilityNodeInfo(host, info);
				// AccessKit exposes its tree root as HOST_VIEW_ID (-1) and adds
				// virtual children while populating that root. Do not add a second
				// synthetic root here: Android virtual IDs are allocated internally
				// by AccessKit and are not Godot RIDs.
			}
		});

		installed = true;
		schedulePeriodicFlush();
	}

	/**
	 * Removes the bridge from the host view.
	 *
	 * <p>This is idempotent — subsequent calls after a removal are no-ops.
	 * Pending events are flushed while the provider is still attached, then the
	 * delegate is removed so no later event can expose stale virtual nodes.</p>
	 *
	 * @param hostView the view that previously held the bridge.
	 */
	public void uninstall(@NonNull View hostView) {
		if (installed) {
			// Deliver the latest committed state before removing the provider.
			flushEvents();
			hostView.setAccessibilityDelegate(null);
			// Null the provider first so provider accesses in other threads
			// (onTouchEvent, provider queries) see null before installed flips.
			provider = null;
			installed = false;
		}
	}

	/**
	 * Returns {@code true} if the bridge has been successfully installed.
	 */
	public boolean isInstalled() {
		return installed;
	}

	/**
	 * Returns the provider instance, or {@code null} when not installed.
	 */
	@Nullable
	public GodotAccessibilityNodeProvider getProvider() {
		return provider;
	}

	// --- Provider factory ---

	/**
	 * Creates a new bridge and immediately installs it on the host view.
	 * Convenience method equivalent to {@code bridge.install(host)}.
	 */
	@NonNull
	public static GodotAccessibilityBridge createAndInstall(@NonNull View hostView) {
		GodotAccessibilityBridge bridge = new GodotAccessibilityBridge(hostView);
		bridge.install(hostView);
		return bridge;
	}

	/** Static helper for render views to forward hover events to this bridge. */
	public static void onHoverEvent(@Nullable GodotAccessibilityBridge bridge,
								  @NonNull MotionEvent event) {
		if (bridge == null || !bridge.isInstalled()) {
			return;
		}
		bridge.onHoverEvent(event);
	}

	/** Static helper for render views to forward touch events to this bridge. */
	public static boolean onTouchEvent(@Nullable GodotAccessibilityBridge bridge,
								   @NonNull MotionEvent event) {
		if (bridge == null || !bridge.isInstalled()) {
			return false;
		}
		return bridge.onTouchEvent(event);
	}

	/** Forwards hover exploration without consuming the render view's event. */
	public void onHoverEvent(@NonNull MotionEvent event) {
		if (!installed || !nativeBridgeAvailable) {
			return;
		}
		try {
			AccessibilityServerAccessKit.androidHoverEvent(
					hostView, event.getActionMasked(), event.getX(), event.getY(), WINDOW_ID);
			flushEvents();
		} catch (LinkageError ignored) {
			nativeBridgeAvailable = false;
		}
	}

	/**
	 * Maps touch coordinates to the underlying accessibility virtual view and
	 * dispatches an ACTION_CLICK so that automation tools (TalkBack, Maestro)
	 * can interact with the Godot scene tree without instrumenting the app.
	 *
	 * <p>The touch event is <em>not</em> consumed — the render view continues
	 * to process it for normal game input.  Only the accessibility side-effect
	 * (the click action) is triggered.</p>
	 *
	 * @return {@code false} always, to preserve normal touch handling.
	 */
	private boolean onTouchEvent(@NonNull MotionEvent event) {
		if (!installed || !nativeBridgeAvailable) {
			return false;
		}
		// Only handle ACTION_DOWN — we only need the initial press.
		if (event.getActionMasked() != MotionEvent.ACTION_DOWN) {
			return false;
		}
		// Cache provider after the installed/native guard; it may be nulled
		// by uninstall() between the guard check and this line.
		GodotAccessibilityNodeProvider localProvider = provider;
		if (localProvider == null) {
			return false;
		}
		try {
			final float x = event.getX();
			final float y = event.getY();
			// Walk from the last (top-most) virtual view to the first to match
			// Android's hit-order for touch events.  We start at the largest
			// plausible virtual-id and step backwards until we find the touch
			// hit or run out of ids.
			final int maxId = 256;
			for (int id = maxId; id >= -1; id--) {
				AccessibilityNodeInfo node = localProvider.createAccessibilityNodeInfo(id);
				if (node == null) {
					continue;
				}
				try {
					android.graphics.Rect bounds = new android.graphics.Rect();
					node.getBoundsInScreen(bounds);
					if (bounds.contains((int) x, (int) y)) {
						performAction(id, AccessibilityNodeInfoCompat.ACTION_CLICK, null);
						return false; // do not consume — normal handling continues.
					}
				} finally {
					node.recycle();
				}
			}
		} catch (LinkageError ignored) {
			nativeBridgeAvailable = false;
		}
		return false;
	}

	/**
	 * Safety-net poller, started once in {@link #install} and self-rescheduling
	 * for as long as {@code installed} stays true.
	 *
	 * <p>Task 0295 postmortem (Food Forest, 2026-09-09): {@link #scheduleInitialFlush}
	 * and {@link #scheduleActionFlush} are the only other callers of {@link #flushEvents},
	 * and both are purely reactive -- triggered from inside an incoming
	 * {@code createAccessibilityNodeInfo} query or a performed action. That is a real
	 * deadlock, not just a latency gap: Android's own {@code AccessibilityNodePrefetcher}
	 * stops querying a virtual id range once it has seen enough consecutive nulls for it
	 * (confirmed live -- query traffic measurably stopped ~2s before the engine-side
	 * event queue stopped growing, on an ordinary login-&gt;register screen swap where the
	 * login screen's old ids had just gone stale). Once Android stops asking, nothing
	 * reactive can ever fire again, so the newly built register-screen nodes -- which
	 * engine-side tracing confirmed were correctly built and queued every time -- were
	 * queued forever and never once raised to Android. This poller runs independently of
	 * any query or action, so a pending batch eventually gets raised (and Android told to
	 * re-query) even when nothing else would ever ask again.</p>
	 */
	private void schedulePeriodicFlush() {
		hostView.postDelayed(new Runnable() {
			@Override
			public void run() {
				if (!installed) {
					return; // Bridge uninstalled; let the loop end rather than reschedule.
				}
				flushEvents();
				hostView.postDelayed(this, PERIODIC_FLUSH_INTERVAL_MS);
			}
		}, PERIODIC_FLUSH_INTERVAL_MS);
	}

	private void scheduleInitialFlush() {
		if (!initialFlushPending.compareAndSet(false, true)) {
			return;
		}
		hostView.postDelayed(new Runnable() {
			private int retries = INITIAL_FLUSH_RETRIES;

			@Override
			public void run() {
				if (!installed || !nativeBridgeAvailable) {
					initialFlushPending.set(false);
					return;
				}
				if (flushEvents()) {
					initialFlushPending.set(false);
				} else if (--retries > 0) {
					hostView.postDelayed(this, INITIAL_FLUSH_DELAY_MS);
				} else {
					initialFlushPending.set(false);
				}
			}
		}, INITIAL_FLUSH_DELAY_MS);
	}

	/**
	 * Delivers the snapshot produced by a deferred engine-thread action. The
	 * Android request itself remains non-blocking; this only polls on the UI
	 * thread until the engine has committed and queued its event batch.
	 */
	private void scheduleActionFlush() {
		if (!actionFlushPending.compareAndSet(false, true)) {
			return;
		}
		hostView.postDelayed(new Runnable() {
			private int retries = ACTION_FLUSH_RETRIES;

			@Override
			public void run() {
				if (!installed || !nativeBridgeAvailable) {
					actionFlushPending.set(false);
					return;
				}
				if (flushEvents()) {
					actionFlushPending.set(false);
				} else if (--retries > 0) {
					hostView.postDelayed(this, ACTION_FLUSH_DELAY_MS);
				} else {
					actionFlushPending.set(false);
				}
			}
		}, ACTION_FLUSH_DELAY_MS);
	}

	// --- AccessibilityNodeProvider implementation ---

	/**
	 * Custom {@link AccessibilityNodeProvider} that forwards all node
	 * queries and actions to the native AccessKit layer via JNI.
	 */
	@Keep
	public class GodotAccessibilityNodeProvider extends AccessibilityNodeProvider {

		@Override
		public AccessibilityNodeInfo createAccessibilityNodeInfo(int virtualViewId) {
			if (!nativeBridgeAvailable) {
				return null;
			}
			try {
				Log.i("Godot", "Accessibility bridge node requested: " + virtualViewId);
					AccessibilityNodeInfo nodeInfo = AccessibilityServerAccessKit.androidCreateAccessibilityNodeInfo(
							hostView, WINDOW_ID, virtualViewId);
					if (nodeInfo != null) {
						setStableViewId(nodeInfo, virtualViewId);
					}
				scheduleInitialFlush();
				return nodeInfo;
			} catch (LinkageError ignored) {
				Log.e("Godot", "Accessibility bridge JNI unavailable", ignored);
				nativeBridgeAvailable = false;
				return null;
			}
		}

		@Override
		public boolean performAction(int virtualViewId, int action, Bundle arguments) {
			return handleAction(virtualViewId, action, arguments);
		}

		@Override
		public AccessibilityNodeInfo findFocus(int focus) {
			if (!nativeBridgeAvailable) {
				return null;
			}
			try {
				return AccessibilityServerAccessKit.androidFindFocus(hostView, focus, WINDOW_ID);
			} catch (LinkageError ignored) {
				nativeBridgeAvailable = false;
				return null;
			}
		}
	}

	/**
	 * Converts the private AccessKit metadata marker into Android's stable
	 * resource-name selector. The adapter owns virtual IDs, so this deliberately
	 * does not infer identity from the provider's numeric ID.
	 */
	private void setStableViewId(@NonNull AccessibilityNodeInfo nodeInfo, int virtualViewId) {
		// The bundled AccessKit Android adapter sets focusable and checkable on
		// interactive controls but omits clickable, which breaks automation
		// tools (TalkBack, UIAutomator, Maestro) that require clickable=true
		// to locate interactive nodes.  Mark interactive nodes as clickable
		// and long-clickable so id-based selectors work reliably.
		boolean hasActions = nodeInfo.getActions() > 0;
		if (hasActions || nodeInfo.isFocusable() || nodeInfo.isCheckable()) {
			nodeInfo.setClickable(true);
			nodeInfo.setLongClickable(true);
		}
		// Mark nodes that expose scroll actions as scrollable so Android can
		// translate touch gestures (swipe) into accessibility scroll actions.
		// The bundled AccessKit adapter does not set scrollable on scroll-view
		// nodes, which breaks Maestro/UIAutomator swipe-to-scroll.
		int actions = nodeInfo.getActions();
		if ((actions & AccessibilityNodeInfo.ACTION_SCROLL_FORWARD) != 0 ||
				(actions & AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD) != 0) {
			nodeInfo.setScrollable(true);
		}
		// The bundled AccessKit Android adapter does not currently expose
		// ACTION_SET_TEXT even when the node supports Godot's SetValue action.
		// Advertise the platform action for editable text nodes so Android routes
		// it back through performAction(), where the native fallback below
		// dispatches the existing deferred LineEdit callback.
		CharSequence className = nodeInfo.getClassName();
		if ("android.widget.EditText".contentEquals(className)) {
			nodeInfo.setEditable(true);
			nodeInfo.setInputType(InputType.TYPE_CLASS_TEXT);
			// Use the integer overload. Some API-24-compatible framework clients
			// inspect the legacy action bitset before routing performAction(), and
			// do not see an action added only through the object overload.
			nodeInfo.addAction(AccessibilityNodeInfo.ACTION_SET_TEXT);
		}
		// AccessKit's Android adapter deliberately owns virtual-view IDs and
		// allocates them lazily. The native tree prefixes both the label and
		// description with a private marker, which is removed before the framework
		// receives this node.
		CharSequence description = nodeInfo.getContentDescription();
		if (description != null) {
			String marker = description.toString();
			if (marker.startsWith(ACCESSIBILITY_ID_PREFIX)) {
				int separator = marker.indexOf('\n', ACCESSIBILITY_ID_PREFIX.length());
				if (separator > ACCESSIBILITY_ID_PREFIX.length()) {
					String id = marker.substring(ACCESSIBILITY_ID_PREFIX.length(), separator);
					if (id.matches("[a-z][a-z0-9_]*")) {
						nodeInfo.setViewIdResourceName(hostView.getContext().getPackageName() + ":id/" + id);
						nodeInfo.setContentDescription(marker.substring(separator + 1));
						// Also remove the prefix from the text field if present.
						CharSequence text = nodeInfo.getText();
						if (text != null) {
							String textStr = text.toString();
							if (textStr.startsWith(ACCESSIBILITY_ID_PREFIX)) {
								int textSeparator = textStr.indexOf('\n', ACCESSIBILITY_ID_PREFIX.length());
								if (textSeparator > ACCESSIBILITY_ID_PREFIX.length()) {
									nodeInfo.setText(textStr.substring(textSeparator + 1));
								}
							}
						}
						return;
					}
				}
			}
		}

		// Keep the native annotation as a compatibility fallback for nodes from
		// older template libraries that did not carry the marker.
		try {
			AccessibilityServerAccessKit.androidSetNodeViewIdResourceName(
					hostView, nodeInfo, virtualViewId, WINDOW_ID);
		} catch (LinkageError ignored) {
			nativeBridgeAvailable = false;
			return;
		}
	}

	// --- Action handling ---

	/**
	 * Handles an accessibility action received from TalkBack / UIAutomator
	 * via the {@link AccessibilityNodeProvider}.
	 *
	 * @param virtualViewId the virtual view receiving the action
	 *                      (0 for the root).
	 * @param action        the Android action code.
	 * @param arguments     optional arguments (e.g. text for SET_TEXT).
	 * @return {@code true} if the action was handled.
	 */
	private boolean handleAction(int virtualViewId, int action, @Nullable Bundle arguments) {
		if (!nativeBridgeAvailable) {
			return false;
		}
		// SHOW_ON_SCREEN is exposed by Android as an AccessibilityAction rather
		// than an integer constant. API 24 is the minimum Android version
		// supported by Godot, so its ID is safe to use without an API guard.
		if (action == AccessibilityNodeInfo.AccessibilityAction.ACTION_SHOW_ON_SCREEN.getId()) {
			return performAction(virtualViewId, action, arguments);
		}
		switch (action) {
			case AccessibilityNodeInfoCompat.ACTION_CLICK:
				return performAction(virtualViewId, action, arguments);

			case AccessibilityNodeInfoCompat.ACTION_FOCUS:
				return performAction(virtualViewId, action, arguments);

			case AccessibilityNodeInfoCompat.ACTION_SCROLL_FORWARD:
				return performAction(virtualViewId, action, arguments);

			case AccessibilityNodeInfoCompat.ACTION_SCROLL_BACKWARD:
			case AccessibilityNodeInfoCompat.ACTION_COLLAPSE:
			case AccessibilityNodeInfoCompat.ACTION_EXPAND:
			case AccessibilityNodeInfoCompat.ACTION_CLEAR_SELECTION:
				return performAction(virtualViewId, action, arguments);

			case AccessibilityNodeInfo.ACTION_SET_TEXT:
				CharSequence text = arguments == null ? null : arguments.getCharSequence(
						AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE);
				if (text == null && arguments != null) {
					text = arguments.getCharSequence(
								AccessibilityNodeInfoCompat.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE);
				}
				boolean handled = AccessibilityServerAccessKit.androidPerformSetTextAction(
						hostView, virtualViewId, text == null ? null : text.toString(), WINDOW_ID);
				flushEvents();
				scheduleActionFlush();
				return handled;

			default:
				return false;
		}
	}

	private boolean performAction(int virtualViewId, int action, @Nullable Bundle arguments) {
		try {
			AccessibilityServerAccessKit.androidPerformAction(hostView, virtualViewId, action, arguments, WINDOW_ID);
			flushEvents();
			// Native action callbacks are deferred to the Godot engine thread.
			// Schedule the follow-up UI-thread flush that delivers the resulting
			// immutable tree snapshot to Android accessibility clients.
			scheduleActionFlush();
			return true;
		} catch (LinkageError ignored) {
			nativeBridgeAvailable = false;
			return false;
		}
	}

	private boolean flushEvents() {
		if (!nativeBridgeAvailable) {
			return false;
		}
		// AccessKit sends events through the host's ViewParent. The bridge is
		// installed before the render view is added to its container, so an
		// early provider query can otherwise raise against a null parent. Keep
		// the committed batch for the delayed UI-thread retry instead.
		if (!hostView.isAttachedToWindow()) {
			return false;
		}
		// Task 0295 postmortem (Food Forest, 2026-09-09): AccessibilityManager.
		// sendAccessibilityEvent() throws IllegalStateException("Accessibility off.
		// Did you forget to check that?") when accessibility isn't currently enabled
		// -- a hard contract of that API, not a bug in it. UiAutomator/Maestro connect
		// via the transient UiAutomation API rather than a bound AccessibilityService
		// (confirmed live: `dumpsys accessibility` shows no registered service even
		// mid-test), so the system's enabled flag toggles on/off around each individual
		// query rather than staying continuously on -- and our own flush (scheduled
		// reactively after every node query, and periodically) can land in the gap
		// right after it toggles off. AccessKit's own Android adapter doesn't guard
		// against this itself (confirmed against its actual upstream source: raise()
		// unconditionally calls into requestSendAccessibilityEvent), so it's on us to
		// check first. Reproduced live: this exact call, this exact exception, crashed
		// the app on every clean login->register screen swap before this check existed.
		AccessibilityManager am = (AccessibilityManager) hostView.getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
		if (am == null || !am.isEnabled()) {
			return false;
		}
		try {
			boolean raised = AccessibilityServerAccessKit.androidFlushEvents(hostView, WINDOW_ID);
			if (raised) {
				sendContentChanged(ROOT_VIRTUAL_VIEW_ID);
				for (int dirtyId : AccessibilityServerAccessKit.androidTakeDirtyContainerIds(WINDOW_ID)) {
					sendContentChanged(dirtyId);
				}
			}
			return raised;
		} catch (LinkageError ignored) {
			nativeBridgeAvailable = false;
			return false;
		}
	}

	/**
	 * Explicit TYPE_WINDOW_CONTENT_CHANGED targeted at a specific virtual id,
	 * sent alongside whatever AccessKit's own adapter already raised via
	 * {@link #flushEvents}.
	 *
	 * <p>Task 0295 postmortem (Food Forest, 2026-09-09): see {@link #ROOT_VIRTUAL_VIEW_ID}'s
	 * own doc comment for why AccessKit's own event (always scoped to HOST_VIEW_ID,
	 * -1) is confirmed live to never give Android's own node-info cache a reason to
	 * walk past this window's own root -- id -1's reported children never change.
	 * {@link #flushEvents} calls this once for {@link #ROOT_VIRTUAL_VIEW_ID} and
	 * once more for every id {@link AccessibilityServerAccessKit#androidTakeDirtyContainerIds}
	 * reports -- the actual containers (e.g. a VBoxContainer) whose own reported
	 * children just gained a genuinely new entry, which is the level a real
	 * structural change was confirmed live to actually occur at, one or more
	 * levels below this window's own permanently-static root. Mirrors the
	 * construction AccessKit's own send_window_content_changed
	 * (adapters/android/src/event.rs) uses internally, just targeted at a
	 * specific id: obtain, setContentChangeTypes(SUBTREE), setSource(host, id),
	 * then request delivery through the host's ViewParent (the same path
	 * View.sendAccessibilityEvent(int) would use, but that convenience method has
	 * no way to set a specific virtualDescendantId -- it always sources the event
	 * to the host view's own top-level id).
	 */
	private void sendContentChanged(int virtualViewId) {
		ViewParent parent = hostView.getParent();
		if (parent == null) {
			return;
		}
		AccessibilityEvent event = AccessibilityEvent.obtain(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
		event.setContentChangeTypes(AccessibilityEvent.CONTENT_CHANGE_TYPE_SUBTREE);
		event.setSource(hostView, virtualViewId);
		parent.requestSendAccessibilityEvent(hostView, event);
	}
}

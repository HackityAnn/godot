/**************************************************************************/
/*  accessibility_server_accesskit.cpp                                    */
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

#ifdef ACCESSKIT_ENABLED

#include "accessibility_server_accesskit.h"

#include "core/string/android_resource_id.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/gui/control.h"
#include "servers/display/display_server.h"
#include "servers/text/text_server.h"

_FORCE_INLINE_ accesskit_role AccessibilityServerAccessKit::_accessibility_role(AccessibilityServerEnums::AccessibilityRole p_role) const {
	if (role_map.has(p_role)) {
		return role_map[p_role];
	}
	return ACCESSKIT_ROLE_UNKNOWN;
}

_FORCE_INLINE_ accesskit_action AccessibilityServerAccessKit::_accessibility_action(AccessibilityServerEnums::AccessibilityAction p_action) const {
	if (action_map.has(p_action)) {
		return action_map[p_action];
	}
	return ACCESSKIT_ACTION_CLICK;
}

accesskit_node_id AccessibilityServerAccessKit::_platform_node_id(WindowData *p_wd, const RID &p_rid) {
#ifdef ANDROID_ENABLED
	if (p_wd && p_wd->adapter) {
		MutexLock lock(*p_wd->android_id_mutex);
		if (const int32_t *id = p_wd->android_virtual_ids.getptr(p_rid)) {
			return static_cast<accesskit_node_id>(*id);
		}
		const int32_t id = p_rid == p_wd->root_id ? 1 : p_wd->android_next_virtual_id++;
		// Food Forest postmortem (task 0295, 2026-09-09): chasing a crash where a
		// text-run node ends up with no value on the AccessKit/Rust side despite
		// our own C++ side demonstrably setting (and reading back) that exact
		// value at creation time. A plain monotonic counter can't legitimately
		// mint the same "fresh" id twice -- if this check ever fires, something
		// else is inserting into android_rids directly, or the counter itself
		// got reset/corrupted, and THAT'S the collision, not a coincidence.
		if (const RID *existing = p_wd->android_rids.getptr(id)) {
			print_line(vformat("Accessibility: ID COLLISION -- freshly allocated id %d was already mapped to rid=%d (now reassigning to rid=%d)", id, existing->get_id(), p_rid.get_id()));
		}
		p_wd->android_virtual_ids.insert(p_rid, id);
		p_wd->android_rids.insert(id, p_rid);
		return static_cast<accesskit_node_id>(id);
	}
#endif
	return static_cast<accesskit_node_id>(p_rid.get_id());
}

bool AccessibilityServerAccessKit::window_create(DisplayServerEnums::WindowID p_window_id, void *p_handle) {
	ERR_FAIL_COND_V(windows.has(p_window_id), false);

	WindowData &wd = windows[p_window_id];

	AccessibilityElement *ae = memnew(AccessibilityElement);
	ae->role = ACCESSKIT_ROLE_WINDOW;
	ae->window_id = p_window_id;
	wd.root_id = rid_owner.make_rid(ae);

#ifdef WINDOWS_ENABLED
	wd.adapter = accesskit_windows_subclassing_adapter_new(static_cast<HWND>(p_handle), &_accessibility_initial_tree_update_callback, (void *)(size_t)p_window_id, &_accessibility_action_callback, (void *)(size_t)p_window_id);
#endif
#ifdef MACOS_ENABLED
	wd.adapter = accesskit_macos_subclassing_adapter_for_window(p_handle, &_accessibility_initial_tree_update_callback, (void *)(size_t)p_window_id, &_accessibility_action_callback, (void *)(size_t)p_window_id);
#endif
#ifdef LINUXBSD_ENABLED
	wd.adapter = accesskit_unix_adapter_new(&_accessibility_initial_tree_update_callback, (void *)(size_t)p_window_id, &_accessibility_action_callback, (void *)(size_t)p_window_id, &_accessibility_deactivation_callback, (void *)(size_t)p_window_id);
#endif
#ifdef ANDROID_ENABLED
	wd.adapter = accesskit_android_adapter_new();
	wd.android_id_mutex = memnew(Mutex);
	wd.android_virtual_ids.insert(wd.root_id, 1);
	wd.android_rids.insert(1, wd.root_id);
	wd.android_events_mutex = memnew(Mutex);
	wd.android_java_action_events = memnew(std::atomic<accesskit_android_queued_events *>(nullptr));
	wd.android_initial_tree_update = memnew(std::atomic<accesskit_tree_update *>(nullptr));
#endif
	print_verbose(vformat("Accessibility: window %d adapter created.", p_window_id));

	if (wd.adapter == nullptr) {
		memdelete(ae);
		rid_owner.free(wd.root_id);
		windows.erase(p_window_id);

		return false;
	} else {
		return true;
	}
}

void AccessibilityServerAccessKit::window_destroy(DisplayServerEnums::WindowID p_window_id) {
	WindowData *wd = windows.getptr(p_window_id);
	ERR_FAIL_NULL(wd);

	print_verbose(vformat("Accessibility: window %d adapter destroyed.", p_window_id));

#ifdef WINDOWS_ENABLED
	accesskit_windows_subclassing_adapter_free(wd->adapter);
#endif
#ifdef MACOS_ENABLED
	accesskit_macos_subclassing_adapter_free(wd->adapter);
#endif
#ifdef LINUXBSD_ENABLED
	accesskit_unix_adapter_free(wd->adapter);
#endif
#ifdef ANDROID_ENABLED
	// Queued events can only be consumed by queued_events_raise() with a live
	// Android View and JNIEnv on the UI thread. The Java bridge flushes before
	// it detaches; do not invoke the JNI-only AccessKit entry point here on the
	// engine thread during shutdown. Whatever is still queued at this point is
	// dropped (never raised, never freed -- there is no free function, only
	// _raise consumes one) the same way the single-slot design already accepted
	// losing an unconsumed batch at shutdown; only mid-lifetime drops (the
	// single-slot exchange's actual bug, see android_queued_events_queue's own
	// comment) were the problem this queue fixes.
	{
		MutexLock events_lock(*wd->android_events_mutex);
		wd->android_queued_events_queue.clear();
	}
	wd->android_java_action_events->exchange(nullptr, std::memory_order_acq_rel);
	accesskit_tree_update *initial_tree_update =
		wd->android_initial_tree_update->exchange(nullptr, std::memory_order_acq_rel);
	if (initial_tree_update) {
		accesskit_tree_update_free(initial_tree_update);
	}
	memdelete(wd->android_events_mutex);
	memdelete(wd->android_java_action_events);
	memdelete(wd->android_initial_tree_update);
	accesskit_android_adapter_free(wd->adapter);
#endif
	// free_element(wd->root_id) below recurses through every remaining element
	// (_free_recursive) and, on Android, locks android_id_mutex per element to
	// keep the id maps in lockstep -- it must stay alive until that finishes.
	free_element(wd->root_id);
#ifdef ANDROID_ENABLED
	memdelete(wd->android_id_mutex);
#endif

	windows.erase(p_window_id);
}

void AccessibilityServerAccessKit::_accessibility_deactivation_callback(void *p_user_data) {
	DisplayServerEnums::WindowID window_id = (DisplayServerEnums::WindowID)(size_t)p_user_data;
	WindowData *wd = static_cast<AccessibilityServerAccessKit *>(get_singleton())->windows.getptr(window_id);
	ERR_FAIL_NULL(wd);

	print_verbose(vformat("Accessibility: window %d adapter deactivated.", window_id));

	if (static_cast<AccessibilityServerAccessKit *>(get_singleton())->focus.is_valid()) {
		AccessibilityElement *ae = static_cast<AccessibilityServerAccessKit *>(get_singleton())->rid_owner.get_or_null(static_cast<AccessibilityServerAccessKit *>(get_singleton())->focus);
		if (ae && ae->window_id == window_id) {
			static_cast<AccessibilityServerAccessKit *>(get_singleton())->focus = RID();
		}
	}
	if (wd->deactivate.is_valid()) {
		wd->deactivate.call_deferred(); // Should be called on main thread only.
	}

	wd->activated = false;
	wd->update.clear();
	// Adapter thread: only flag it; the main thread resets in the next tree build.
	static_cast<AccessibilityServerAccessKit *>(get_singleton())->forget_pushed_pending.set();
}

// The adapter's tree is gone (deactivated) or starts over (activated): nothing of this window is
// in it any more, so every element must be sent in full again the next time it is listed.
void AccessibilityServerAccessKit::_forget_pushed() {
	if (!forget_pushed_pending.is_set()) {
		return;
	}
	forget_pushed_pending.clear();
	for (const RID &rid : rid_owner.get_owned_list()) {
		AccessibilityElement *ae = rid_owner.get_or_null(rid);
		if (ae) {
			ae->pushed = false;
		}
	}
}

void AccessibilityServerAccessKit::_accessibility_action_callback(struct accesskit_action_request *p_request, void *p_user_data) {
	DisplayServerEnums::WindowID window_id = (DisplayServerEnums::WindowID)(size_t)p_user_data;
	ERR_FAIL_COND(!static_cast<AccessibilityServerAccessKit *>(get_singleton())->windows.has(window_id));

	RID rid = RID::from_uint64(p_request->target_node);
	AccessibilityElement *ae = static_cast<AccessibilityServerAccessKit *>(get_singleton())->rid_owner.get_or_null(rid);
	ERR_FAIL_NULL(ae);

	Variant rq_data;
	if (!ae->actions.has(p_request->action) && ae->role == ACCESSKIT_ROLE_TEXT_RUN && p_request->action == ACCESSKIT_ACTION_SCROLL_INTO_VIEW) {
		AccessibilityElement *root_ae = static_cast<AccessibilityServerAccessKit *>(get_singleton())->rid_owner.get_or_null(ae->parent);
		ERR_FAIL_NULL(root_ae);
		ae = root_ae;
		rq_data = ae->run;
	}

	if (ae->actions.has(p_request->action)) {
		Callable &cb = ae->actions[p_request->action];
		if (cb.is_valid()) {
			if (p_request->data.has_value) {
				switch (p_request->data.value.tag) {
					case ACCESSKIT_ACTION_DATA_CUSTOM_ACTION: {
						rq_data = p_request->data.value.custom_action;
					} break;
					case ACCESSKIT_ACTION_DATA_VALUE: {
						rq_data = String::utf8(p_request->data.value.value);
					} break;
					case ACCESSKIT_ACTION_DATA_NUMERIC_VALUE: {
						rq_data = p_request->data.value.numeric_value;
					} break;
					case ACCESSKIT_ACTION_DATA_SCROLL_HINT: {
						switch (p_request->data.value.scroll_hint) {
							case ACCESSKIT_SCROLL_HINT_TOP_LEFT: {
								rq_data = AccessibilityServerEnums::SCROLL_HINT_TOP_LEFT;
							} break;
							case ACCESSKIT_SCROLL_HINT_BOTTOM_RIGHT: {
								rq_data = AccessibilityServerEnums::SCROLL_HINT_BOTTOM_RIGHT;
							} break;
							case ACCESSKIT_SCROLL_HINT_TOP_EDGE: {
								rq_data = AccessibilityServerEnums::SCROLL_HINT_TOP_EDGE;
							} break;
							case ACCESSKIT_SCROLL_HINT_BOTTOM_EDGE: {
								rq_data = AccessibilityServerEnums::SCROLL_HINT_BOTTOM_EDGE;
							} break;
							case ACCESSKIT_SCROLL_HINT_LEFT_EDGE: {
								rq_data = AccessibilityServerEnums::SCROLL_HINT_LEFT_EDGE;
							} break;
							case ACCESSKIT_SCROLL_HINT_RIGHT_EDGE: {
								rq_data = AccessibilityServerEnums::SCROLL_HINT_RIGHT_EDGE;
							} break;
							default:
								break;
						}
					} break;
					case ACCESSKIT_ACTION_DATA_SCROLL_UNIT: {
						if (p_request->data.value.scroll_unit == ACCESSKIT_SCROLL_UNIT_ITEM) {
							rq_data = AccessibilityServerEnums::SCROLL_UNIT_ITEM;
						} else if (p_request->data.value.scroll_unit == ACCESSKIT_SCROLL_UNIT_PAGE) {
							rq_data = AccessibilityServerEnums::SCROLL_UNIT_PAGE;
						}
					} break;
					case ACCESSKIT_ACTION_DATA_SCROLL_TO_POINT: {
						rq_data = Point2(p_request->data.value.scroll_to_point.x, p_request->data.value.scroll_to_point.y);
					} break;
					case ACCESSKIT_ACTION_DATA_SET_SCROLL_OFFSET: {
						rq_data = Point2(p_request->data.value.set_scroll_offset.x, p_request->data.value.set_scroll_offset.y);
					} break;
					case ACCESSKIT_ACTION_DATA_SET_TEXT_SELECTION: {
						Dictionary sel;

						RID start_rid = RID::from_uint64(p_request->data.value.set_text_selection.anchor.node);
						AccessibilityElement *start_ae = static_cast<AccessibilityServerAccessKit *>(get_singleton())->rid_owner.get_or_null(start_rid);
						ERR_FAIL_NULL(start_ae);

						RID end_rid = RID::from_uint64(p_request->data.value.set_text_selection.focus.node);
						AccessibilityElement *end_ae = static_cast<AccessibilityServerAccessKit *>(get_singleton())->rid_owner.get_or_null(end_rid);
						ERR_FAIL_NULL(end_ae);

						sel["start_element"] = start_ae->parent;
						sel["start_char"] = (int64_t)p_request->data.value.set_text_selection.anchor.character_index + start_ae->run.x;
						sel["end_element"] = end_ae->parent;
						sel["end_char"] = (int64_t)p_request->data.value.set_text_selection.focus.character_index + end_ae->run.x;
						rq_data = sel;
					} break;
				}
			}

			cb.call_deferred(rq_data);
		}
	}
}

accesskit_tree_update *AccessibilityServerAccessKit::_accessibility_initial_tree_update_callback(void *p_user_data) {
	DisplayServerEnums::WindowID window_id = (DisplayServerEnums::WindowID)(size_t)p_user_data;
	WindowData *wd = static_cast<AccessibilityServerAccessKit *>(get_singleton())->windows.getptr(window_id);
	ERR_FAIL_NULL_V(wd, nullptr);

	accesskit_node *win_node = accesskit_node_new(ACCESSKIT_ROLE_WINDOW);
	accesskit_node_set_label(win_node, "Godot Engine");
	accesskit_node_set_busy(win_node);

	accesskit_node_id win_id = (accesskit_node_id)wd->root_id.get_id();

	accesskit_tree_update *tree_update = accesskit_tree_update_with_capacity_and_focus(1, win_id);

	accesskit_tree_update_set_tree_info(tree_update, accesskit_tree_info_new(win_id));
	accesskit_tree_update_set_tree_id(tree_update, ACCESSKIT_TREE_ID_ROOT);
	accesskit_tree_update_push_node(tree_update, win_id, win_node);

	print_verbose(vformat("Accessibility: window %d adapter activated.", window_id));
	static_cast<AccessibilityServerAccessKit *>(get_singleton())->forget_pushed_pending.set(); // Reset on the main thread.

	if (wd->activate.is_valid()) {
		wd->activate.call_deferred(); // Should be called on main thread only.
	}
	wd->activated = true;

	return tree_update;
}

void AccessibilityServerAccessKit::set_window_callbacks(DisplayServerEnums::WindowID p_window_id, const Callable &p_activate_callable, const Callable &p_deativate_callable) {
	WindowData *wd = static_cast<AccessibilityServerAccessKit *>(get_singleton())->windows.getptr(p_window_id);
	ERR_FAIL_NULL(wd);

	wd->activate = p_activate_callable;
	wd->deactivate = p_deativate_callable;

#ifdef ANDROID_ENABLED
	// Android has no native window-activation callback. Queue the normal Window
	// lifecycle as soon as the main Window attaches so the engine publishes the
	// immutable initial snapshot before UIAutomator first asks the provider.
	// This remains asynchronous; no Android UI-thread request enters the scene.
	if (!wd->initial_update_completed && wd->activate.is_valid()) {
		wd->activate.call_deferred();
	}
#endif
}

void AccessibilityServerAccessKit::window_activation_completed(DisplayServerEnums::WindowID p_window_id) {
	WindowData *wd = static_cast<AccessibilityServerAccessKit *>(get_singleton())->windows.getptr(p_window_id);
	if (!wd) {
		return;
	}


#ifdef ANDROID_ENABLED
	// Android begins Window activation before all scene controls can acquire
	// their accessibility elements. Defer exactly once to the next engine turn;
	// a partial initial update would contain unattached nodes and AccessKit
	// correctly aborts its tree-consistency check.
	if (!wd->android_initial_population_deferred) {
		wd->android_initial_population_deferred = true;
		if (wd->activate.is_valid()) {
			wd->activate.call_deferred();
		}
		return;
	}
	// This callback is dispatched by Window on the engine thread. Materialize
	// the complete initial snapshot here, before advertising the adapter as
	// active: Android's first provider query can then consume that committed
	// snapshot instead of seeing only the bootstrap node.
	window_initial_populate(p_window_id);
	if (!wd->initial_update_completed) {
		// The main Window can attach before it is visible. Keep the adapter
		// inactive in that case so its first non-blocking provider query queues
		// this same engine-thread lifecycle callback again after visibility.
		return;
	}
	print_verbose(vformat("Accessibility: window %d adapter activated.", p_window_id));
	wd->activated = true;
#else
	print_verbose(vformat("Accessibility: window %d adapter initial update completed.", p_window_id));
	wd->initial_update_completed = true;
#endif
}

void AccessibilityServerAccessKit::window_deactivation_completed(DisplayServerEnums::WindowID p_window_id) {
	WindowData *wd = static_cast<AccessibilityServerAccessKit *>(get_singleton())->windows.getptr(p_window_id);
	if (!wd) {
		return;
	}

	print_verbose(vformat("Accessibility: window %d adapter deactivation completed.", p_window_id));

#ifdef DEV_ENABLED
	LocalVector<RID> to_delete;
	for (const RID &rid : rid_owner.get_owned_list()) {
		AccessibilityElement *ae = rid_owner.get_or_null(rid);
		if (rid != wd->root_id && ae && ae->window_id == p_window_id) {
			ERR_PRINT(vformat("Accessibility/BUG: Accessibility element %d was not deleted on window %d adapter deactivation.", rid.get_id(), p_window_id));
			to_delete.push_back(rid);
		}
	}
	for (const RID &rid : to_delete) {
		_free_recursive(wd, rid);
	}
#endif
	wd->initial_update_completed = false;
#ifdef ANDROID_ENABLED
#endif
}

void AccessibilityServerAccessKit::window_initial_populate(DisplayServerEnums::WindowID p_window_id) {
	_forget_pushed();
	WindowData *wd = windows.getptr(p_window_id);
	if (!wd) {
		return;
	}

	// Walk the scene tree rooted at the window's attached instance and queue
	// every visible Control for the accessibility update.  This builds the
	// initial AccessKit node tree synchronously on the engine thread so that
	// the very first Android AccessibilityNodeProvider query sees a fully
	// populated virtual tree rather than an empty one.
	ObjectID oid = DisplayServer::get_singleton()->window_get_attached_instance_id(p_window_id);
	Window *window = Object::cast_to<Window>(ObjectDB::get_instance(oid));
	// The root Window can be attached before it is visible. In that interval
	// get_accessibility_element() deliberately returns an empty RID, so trying
	// to materialize it would publish a root with no descendants. Leave the
	// adapter in its bootstrap state and let the next non-blocking query queue
	// the same zero-argument lifecycle callable after the Window is visible.
	if (!window || !window->is_visible()) {
		return;
	}

	// Queue the root and all descendants.
	window->queue_accessibility_update();
	for (int i = 0; i < window->get_child_count(); i++) {
		_node_recursive_queue_accessibility_update(window->get_child(i));
	}

	// Process the queued notifications immediately on the engine thread
	// so that _ensure_node and all update_set_* calls run before any
	// Android query can fire.  The in_accessibility_update flag must be
	// set so that update_set_* methods (guarded by the same flag) accept
	// calls from _process_accessibility_queue_sync rather than rejecting
	// them as out-of-context mutations.
	SceneTree *tree = window->get_tree();
	if (tree) {
		in_accessibility_update = true;
		tree->_process_accessibility_queue_sync((int)p_window_id);
		in_accessibility_update = false;
	}
	AccessibilityElement *root = rid_owner.get_or_null(wd->root_id);
	if (!root || !root->node) {
		// The callback can run while the Window is entering the tree, before it
		// is visible and able to produce its root node. Leave no partial update
		// behind; a later provider query will defer the normal lifecycle again.
		wd->update.clear();
		return;
	}
	// Publish a complete, immutable initial snapshot before the Java bridge
	// can expose an event. Set the tree before its nodes, as required by the
	// AccessKit initial-update contract.
	accesskit_node_id root_id = _platform_node_id(wd, wd->root_id);
	accesskit_tree_update *initial_tree_update;
#ifdef ANDROID_ENABLED
	// A provider query that races this snapshot (see _android_activation_handler)
	// can already have delivered the bootstrap tree, which AccessKit adapters
	// treat as establishing the tree once and for all: it roots at virtual id 0
	// (the Android host view) with the Godot window (id 1) as its only child,
	// matching how the Java bridge maps HOST_VIEW_ID to ROOT_VIRTUAL_VIEW_ID=1.
	// Rooting this snapshot directly at id 1 instead redeclares the tree's root
	// out from under that already-committed shape; AccessKit's tree-consistency
	// check then finds node 1 reachable from neither the current tree nor this
	// update's own links and aborts the process. Keep the same 0 -> 1 shape here
	// so this snapshot is always a compatible continuation of the bootstrap,
	// whether or not the bootstrap actually ran first.
	accesskit_node *host_node = accesskit_node_new(ACCESSKIT_ROLE_WINDOW);
	accesskit_node_set_label(host_node, "Godot Engine");
	accesskit_node_push_child(host_node, root_id);
	initial_tree_update = accesskit_tree_update_with_capacity_and_focus(wd->update.size() + 1, root_id);
	accesskit_tree_update_set_tree_info(initial_tree_update, accesskit_tree_info_new(0));
	accesskit_tree_update_set_tree_id(initial_tree_update, ACCESSKIT_TREE_ID_ROOT);
	accesskit_tree_update_push_node(initial_tree_update, 0, host_node);
#else
	initial_tree_update = accesskit_tree_update_with_capacity_and_focus(wd->update.size(), root_id);
	accesskit_tree_update_set_tree_info(initial_tree_update, accesskit_tree_info_new(root_id));
	accesskit_tree_update_set_tree_id(initial_tree_update, ACCESSKIT_TREE_ID_ROOT);
#endif
	// Same worklist treatment as _accessibility_build_tree_update's own loop, and for the
	// identical reason (Task 0295 postmortem, 2026-09-09): this is a SEPARATE loop over
	// AccessibilityElement::children with its own unconditional accesskit_node_push_child
	// -- fixing the ongoing-update path alone left this Android-only initial-population
	// path with the same gap, which is exactly why the crash kept reproducing early
	// (small node ids, first tree snapshot) and non-deterministically even after that fix.
	// wd->update is a HashSet; snapshot into a plain, appendable LocalVector so a child
	// newly _ensure_node'd here can be appended for its own turn without invalidating the
	// iteration.
	LocalVector<RID> initial_worklist;
	initial_worklist.reserve(wd->update.size());
	for (const RID &rid : wd->update) {
		initial_worklist.push_back(rid);
	}
	for (uint32_t i = 0; i < initial_worklist.size(); i++) {
		const RID rid = initial_worklist[i]; // A copy: the push_back below can reallocate (see _accessibility_build_tree_update).
		AccessibilityElement *element = rid_owner.get_or_null(rid);
		if (element && element->node) {
			for (const RID &child_rid : element->children) {
				AccessibilityElement *child_element = rid_owner.get_or_null(child_rid);
				if (child_element && !child_element->node && !child_element->pushed) {
					_ensure_node(child_rid, child_element);
					initial_worklist.push_back(child_rid);
#ifdef ANDROID_ENABLED
					{
						MutexLock dirty_lock(*wd->android_events_mutex);
						wd->android_dirty_container_ids.insert((int32_t)_platform_node_id(wd, rid));
					}
#endif
				}
				accesskit_node_push_child(element->node, _platform_node_id(wd, child_rid));
			}
			accesskit_tree_update_push_node(initial_tree_update, _platform_node_id(wd, rid), element->node);
			element->node = nullptr;
			element->pushed = true;
		}
	}
	wd->update.clear();
	// window_initial_populate() overrides a base virtual and must exist (and
	// compile) on every platform, but it is only ever called from Android-
	// guarded code (window_activation_completed()'s own #ifdef ANDROID_ENABLED
	// block) -- the cross-thread handoff below is specifically Android's own
	// JNI UI-thread/engine-thread scheme (see WindowData::android_initial_
	// tree_update's own comment), which does not exist as a field on other
	// platforms. Free the built update immediately there instead: this path
	// is unreachable today, but must not leak initial_tree_update if it ever
	// is.
#ifdef ANDROID_ENABLED
	accesskit_tree_update *old_tree_update =
		wd->android_initial_tree_update->exchange(initial_tree_update, std::memory_order_acq_rel);
	if (old_tree_update) {
		accesskit_tree_update_free(old_tree_update);
	}
#else
	accesskit_tree_update_free(initial_tree_update);
#endif

	// Mark this only after publishing the complete snapshot.
	wd->initial_update_completed = true;
}

void AccessibilityServerAccessKit::_node_recursive_queue_accessibility_update(Node *p_node) {
	if (!p_node) {
		return;
	}
	// Match Window::_accessibility_notify_enter(): every node that can be
	// referenced by a parent must receive an update, including hidden controls.
	// Their normal notifications set hidden state; omitting them leaves a parent
	// edge pointing at a node absent from the initial AccessKit update.
	if (p_node->is_inside_tree() && !p_node->is_part_of_edited_scene()) {
		p_node->queue_accessibility_update();
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_node_recursive_queue_accessibility_update(p_node->get_child(i));
	}
}

RID AccessibilityServerAccessKit::create_element(DisplayServerEnums::WindowID p_window_id, AccessibilityServerEnums::AccessibilityRole p_role) {
	AccessibilityElement *ae = memnew(AccessibilityElement);
	ae->role = _accessibility_role(p_role);
	ae->window_id = p_window_id;
	RID rid = rid_owner.make_rid(ae);

	return rid;
}

RID AccessibilityServerAccessKit::create_sub_element(const RID &p_parent_rid, AccessibilityServerEnums::AccessibilityRole p_role, int p_insert_pos) {
	AccessibilityElement *parent_ae = rid_owner.get_or_null(p_parent_rid);
	ERR_FAIL_NULL_V(parent_ae, RID());

	WindowData *wd = windows.getptr(parent_ae->window_id);
	ERR_FAIL_NULL_V(wd, RID());

	AccessibilityElement *ae = memnew(AccessibilityElement);
	ae->role = _accessibility_role(p_role);
	ae->window_id = parent_ae->window_id;
	ae->parent = p_parent_rid;
	ae->node = accesskit_node_new(ae->role);
	RID rid = rid_owner.make_rid(ae);
	if (p_insert_pos == -1) {
		parent_ae->children.push_back(rid);
	} else {
		parent_ae->children.insert(p_insert_pos, rid);
	}
	wd->update.insert(rid);

	return rid;
}

RID AccessibilityServerAccessKit::create_sub_text_edit_elements(const RID &p_parent_rid, const RID &p_shaped_text, float p_min_height, int p_insert_pos, bool p_is_last_line) {
	AccessibilityElement *parent_ae = rid_owner.get_or_null(p_parent_rid);
	ERR_FAIL_NULL_V(parent_ae, RID());

	WindowData *wd = windows.getptr(parent_ae->window_id);
	ERR_FAIL_NULL_V(wd, RID());

	AccessibilityElement *root_ae = memnew(AccessibilityElement);
	root_ae->role = ACCESSKIT_ROLE_GENERIC_CONTAINER;
	root_ae->window_id = parent_ae->window_id;
	root_ae->parent = p_parent_rid;
	root_ae->node = accesskit_node_new(root_ae->role);
	RID root_rid = rid_owner.make_rid(root_ae);
	if (p_insert_pos == -1) {
		parent_ae->children.push_back(root_rid);
	} else {
		parent_ae->children.insert(p_insert_pos, root_rid);
	}
	wd->update.insert(root_rid);

	float text_width = 0;
	float text_height = p_min_height;
	Vector<int32_t> words;
	int64_t run_count = 0; // Note: runs in visual order.
	const Glyph *gl = nullptr;
	float run_off_x = 0.0;
	Vector2i full_range;

	if (p_shaped_text.is_valid()) {
		text_width = TS->shaped_text_get_size(p_shaped_text).x;
		text_height = MAX(text_height, TS->shaped_text_get_size(p_shaped_text).y);
		words = TS->shaped_text_get_word_breaks(p_shaped_text);
		run_count = TS->shaped_get_run_count(p_shaped_text);
		gl = TS->shaped_text_get_glyphs(p_shaped_text);
		full_range = TS->shaped_text_get_range(p_shaped_text);
	}

	accesskit_rect root_rect;
	root_rect.x0 = 0;
	root_rect.y0 = 0;
	root_rect.x1 = text_width;
	root_rect.y1 = MAX(p_min_height, text_height);
	accesskit_node_set_bounds(root_ae->node, root_rect);

	// Create text element for each run.
	Vector<AccessibilityElement *> text_elements;
	for (int64_t i = 0; i < run_count; i++) {
		const Vector2i range = TS->shaped_get_run_range(p_shaped_text, i);
		const Vector2i gl_range = TS->shaped_get_run_glyph_range(p_shaped_text, i);
		String run_t = TS->shaped_get_run_text(p_shaped_text, i);
		TextServer::Direction dir = TS->shaped_get_run_direction(p_shaped_text, i);

		if (run_t.is_empty()) {
			continue;
		}

		// Split long runs in to < 254 char subruns due to AccessKit limitation.
		Vector<Vector2i> subrun_ranges;
		Vector<Vector<uint8_t>> subrun_word_starts;
		{
			Vector2i cur_range = range;
			bool slice = false;
			do {
				// Word starts.
				Vector<uint8_t> word_starts;
				word_starts.push_back(0);

				slice = false;
				for (int j = 0; j < words.size(); j += 2) {
					if (words[j] <= cur_range.x) {
						continue;
					}
					if (words[j] >= cur_range.y) {
						break;
					}
					int32_t wstart = words[j] - cur_range.x;
					int32_t wend = words[j + 1] - cur_range.x;
					if (wend >= 254) {
						cur_range.y = words[j];
						slice = true;
						break;
					}
					word_starts.push_back(wstart);
				}
				subrun_ranges.push_back(cur_range);
				subrun_word_starts.push_back(word_starts);

				if (slice) {
					cur_range.x = cur_range.y;
					cur_range.y = range.y;
				}
			} while (slice);
		}

		// Process subruns.
		int start, end, delta;
		if (dir == TextServer::DIRECTION_LTR) {
			start = 0;
			end = subrun_ranges.size();
			delta = +1;
		} else {
			start = subrun_ranges.size() - 1;
			end = -1;
			delta = -1;
		}
		for (int rr = start; rr != end; rr += delta) {
			// Word starts.
			const Vector<uint8_t> &word_starts = subrun_word_starts[rr];
			const Vector2i &cur_range = subrun_ranges[rr];

			String sub_t = run_t.substr(cur_range.x - range.x, cur_range.y - cur_range.x);
			if (sub_t.is_empty()) {
				// Food Forest postmortem (task 0295, 2026-09-09): this used to create
				// and register the element (text_elements.push_back) BEFORE this check,
				// so an empty subrun left a genuine, permanently value-less TEXT_RUN node
				// in the tree from its very first build -- not just on a later rebuild.
				// Skip it entirely instead; nothing downstream needs an empty subrun's
				// own node (the run's real content, if any, is covered by its siblings).
				continue;
			}

			AccessibilityElement *ae = memnew(AccessibilityElement);
			ae->role = ACCESSKIT_ROLE_TEXT_RUN;
			ae->window_id = parent_ae->window_id;
			ae->parent = root_rid;
			ae->run = Vector3i(cur_range.x, cur_range.y, i);
			ae->node = accesskit_node_new(ae->role);

			text_elements.push_back(ae);

			// UTF-8 text and char lengths.
			Vector<uint8_t> char_lengths;
			CharString text = sub_t.utf8(&char_lengths);

			ae->value = sub_t;
			accesskit_node_set_value(ae->node, text.ptr());
			accesskit_node_set_character_lengths(ae->node, char_lengths.size(), char_lengths.ptr());
			ae->text_run_data_cached = true;
			ae->text_run_cached_value = sub_t;
			ae->text_run_cached_char_lengths = char_lengths;

			accesskit_node_set_word_starts(ae->node, word_starts.size(), word_starts.ptr());

			// Char widths and positions.
			Vector<float> char_positions;
			Vector<float> char_widths;

			char_positions.resize_initialized(sub_t.length());
			float *positions_ptr = char_positions.ptrw();

			char_widths.resize_initialized(sub_t.length());
			float *widths_ptr = char_widths.ptrw();

			float size_x = 0.0;
			for (int j = gl_range.x; j <= gl_range.y; j += gl[j].count) {
				if (gl[j].start >= ae->run.y || gl[j].start < ae->run.x) {
					continue;
				}

				float advance = 0.0; // Graphame advance.
				for (int k = 0; k < gl[j].count; k++) {
					advance += gl[j + k].advance;
				}
				int chars = gl[j].end - gl[j].start;
				float adv_per_char = advance / (float)chars;

				for (int k = 0; k < chars; k++) {
					int index = gl[j].start + k - ae->run.x;
					ERR_CONTINUE(index < 0 || index >= sub_t.length());
					positions_ptr[index] = size_x + adv_per_char * k;
					widths_ptr[index] = adv_per_char;
				}
				size_x += advance * gl[j].repeat;
			}
			positions_ptr[sub_t.length() - 1] = size_x;
			widths_ptr[sub_t.length() - 1] = 1.0;

			accesskit_node_set_character_positions(ae->node, char_positions.size(), char_positions.ptr());
			accesskit_node_set_character_widths(ae->node, char_widths.size(), char_widths.ptr());
			ae->text_run_cached_char_positions = char_positions;
			ae->text_run_cached_char_widths = char_widths;

			RID font_rid = TS->shaped_get_run_font_rid(p_shaped_text, i);
			if (font_rid != RID()) {
				CharString font_name = TS->font_get_name(font_rid).utf8();
				if (font_name.length() > 0) {
					accesskit_node_set_font_family(ae->node, font_name.ptr());
				}
				if (TS->font_get_style(font_rid).has_flag(TextServer::FONT_ITALIC)) {
					accesskit_node_set_italic(ae->node);
				}
				accesskit_node_set_font_weight(ae->node, TS->font_get_weight(font_rid));
			}
			accesskit_node_set_font_size(ae->node, TS->shaped_get_run_font_size(p_shaped_text, i));
			CharString language = TS->shaped_get_run_language(p_shaped_text, i).utf8();
			if (language.length() > 0) {
				accesskit_node_set_language(ae->node, language.ptr());
			}
			accesskit_node_set_text_direction(ae->node, ACCESSKIT_TEXT_DIRECTION_LEFT_TO_RIGHT);

			accesskit_rect rect;
			rect.x0 = run_off_x;
			rect.y0 = 0;
			rect.x1 = run_off_x + size_x;
			rect.y1 = text_height;
			accesskit_node_set_bounds(ae->node, rect);
			accesskit_node_add_action(ae->node, ACCESSKIT_ACTION_SCROLL_INTO_VIEW);

			run_off_x += size_x;
		}
	}
	if (!p_is_last_line || text_elements.is_empty()) {
		// Add "\n" at the end.
		AccessibilityElement *ae = memnew(AccessibilityElement);
		ae->role = ACCESSKIT_ROLE_TEXT_RUN;
		ae->window_id = parent_ae->window_id;
		ae->parent = root_rid;
		ae->run = Vector3i(full_range.y, full_range.y, run_count);
		ae->node = accesskit_node_new(ae->role);

		text_elements.push_back(ae);

		// Food Forest postmortem (task 0295, 2026-09-09): this trailing marker node
		// is what AccessKit points a caret/selection at when a text field is empty
		// (or at the very end of its content). accesskit_consumer's own text-position
		// math (text.rs, to_global_utf16_index/to_global_usv_index) unconditionally
		// unwraps every text-run's value while walking to the caret's target node --
		// give it the same well-formed single-character marker + character metadata
		// the !p_is_last_line branch already uses, and cache it (text_run_data_cached
		// etc., AccessibilityElement's own fields) so _ensure_node can restore it if
		// this element is ever rebuilt after its first successful push -- see
		// _ensure_node's own comment for why a rebuild needs that cache at all.
		ae->value = String();
		accesskit_node_set_value(ae->node, "\n");

		Vector<uint8_t> char_lengths;
		Vector<float> char_positions;
		Vector<float> char_widths;
		char_lengths.push_back(1);
		char_positions.push_back(0.0);
		char_widths.push_back(1.0);

		accesskit_node_set_character_lengths(ae->node, char_lengths.size(), char_lengths.ptr());
		accesskit_node_set_character_positions(ae->node, char_positions.size(), char_positions.ptr());
		accesskit_node_set_character_widths(ae->node, char_widths.size(), char_widths.ptr());
		accesskit_node_set_text_direction(ae->node, ACCESSKIT_TEXT_DIRECTION_LEFT_TO_RIGHT);
		ae->text_run_data_cached = true;
		ae->text_run_cached_value = "\n";
		ae->text_run_cached_char_lengths = char_lengths;
		ae->text_run_cached_char_positions = char_positions;
		ae->text_run_cached_char_widths = char_widths;

		accesskit_rect rect;
		rect.x0 = run_off_x;
		rect.y0 = 0;
		rect.x1 = run_off_x + 1;
		rect.y1 = text_height;
		accesskit_node_set_bounds(ae->node, rect);
	}

	// Sort runs in logical order.
	struct RunCompare {
		_FORCE_INLINE_ bool operator()(const AccessibilityElement *l, const AccessibilityElement *r) const {
			return l->run.x < r->run.x;
		}
	};
	text_elements.sort_custom<RunCompare>();
	for (int i = 0; i < text_elements.size(); i++) {
		RID rid = rid_owner.make_rid(text_elements[i]);
		root_ae->children.push_back(rid);
		wd->update.insert(rid);

		// Link adjacent TextRuns on the same line.
		if (i > 0) {
			RID prev_rid = root_ae->children[i - 1];
			AccessibilityElement *prev_ae = rid_owner.get_or_null(prev_rid);
			accesskit_node_set_previous_on_line(text_elements[i]->node, _platform_node_id(wd, prev_rid));
			accesskit_node_set_next_on_line(prev_ae->node, _platform_node_id(wd, rid));
		}
	}

	return root_rid;
}

bool AccessibilityServerAccessKit::has_element(const RID &p_id) const {
	return rid_owner.owns(p_id);
}

void AccessibilityServerAccessKit::_free_recursive(WindowData *p_wd, const RID &p_id) {
	if (p_wd && p_wd->update.has(p_id)) {
		p_wd->update.erase(p_id);
	}
	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	for (const RID &rid : ae->children) {
		_free_recursive(p_wd, rid);
	}
	if (ae->node) {
		accesskit_node_free(ae->node);
	}
#ifdef ANDROID_ENABLED
	// Android can prefetch a virtual child after the engine has removed the
	// corresponding Control (notably when a dialog closes). Keep the two
	// identity maps in lockstep with the RID owner so that request is rejected
	// instead of being forwarded to AccessKit with a dangling node ID.
	if (p_wd) {
		MutexLock lock(*p_wd->android_id_mutex);
		if (const int32_t *virtual_id = p_wd->android_virtual_ids.getptr(p_id)) {
			p_wd->android_rids.erase(*virtual_id);
			p_wd->android_virtual_ids.erase(p_id);
		}
	}
#endif
	memdelete(ae);
	rid_owner.free(p_id);
}

void AccessibilityServerAccessKit::free_element(const RID &p_id) {
	ERR_FAIL_COND_MSG(in_accessibility_update, "Element can't be removed inside NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	if (ae) {
		WindowData *wd = windows.getptr(ae->window_id);
		AccessibilityElement *parent_ae = rid_owner.get_or_null(ae->parent);
		if (parent_ae) {
			parent_ae->children.erase(p_id);
		}
		_free_recursive(wd, p_id);
	}
}

void AccessibilityServerAccessKit::element_set_meta(const RID &p_id, const Variant &p_meta) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	ae->meta = p_meta;
}

Variant AccessibilityServerAccessKit::element_get_meta(const RID &p_id) const {
	const AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL_V(ae, Variant());
	return ae->meta;
}

void AccessibilityServerAccessKit::update_set_focus(const RID &p_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	if (p_id.is_valid() && rid_owner.owns(p_id)) {
		focus = p_id;
	} else {
		focus = RID();
	}
}

RID AccessibilityServerAccessKit::get_window_root(DisplayServerEnums::WindowID p_window_id) const {
	const WindowData *wd = windows.getptr(p_window_id);
	ERR_FAIL_NULL_V(wd, RID());

	return wd->root_id;
}

accesskit_tree_update *AccessibilityServerAccessKit::_accessibility_build_tree_update(void *p_user_data) {
	DisplayServerEnums::WindowID window_id = (DisplayServerEnums::WindowID)(size_t)p_user_data;

	ERR_FAIL_COND_V(!static_cast<AccessibilityServerAccessKit *>(get_singleton())->windows.has(window_id), nullptr);
	WindowData &wd = static_cast<AccessibilityServerAccessKit *>(get_singleton())->windows[window_id];

	AccessibilityServerAccessKit *self = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	const bool nodes_only = self->build_nodes_only;
	if (!nodes_only) {
		self->_forget_pushed();
		self->in_accessibility_update = true;
		if (self->update_cb.is_valid()) {
			self->update_cb.call(window_id);
		}
		self->in_accessibility_update = false;
	}

	AccessibilityElement *focus_ae = static_cast<AccessibilityServerAccessKit *>(get_singleton())->rid_owner.get_or_null(static_cast<AccessibilityServerAccessKit *>(get_singleton())->focus);
	uint32_t update_size = wd.update.size();

	accesskit_node_id ac_focus = static_cast<AccessibilityServerAccessKit *>(get_singleton())->_platform_node_id(&wd, wd.root_id);
	if (focus_ae && focus_ae->window_id == window_id) {
		ac_focus = static_cast<AccessibilityServerAccessKit *>(get_singleton())->_platform_node_id(&wd, static_cast<AccessibilityServerAccessKit *>(get_singleton())->focus);
	}
	// A focus move goes out on its own, ahead of the node changes of the same pass. When one
	// update both moves the focus off a node and hides that node's ancestor (a sheet closing
	// under the button that closed it), AccessKit drops the formerly focused node for good: once
	// the ancestor is shown again Godot re-sends the node and its parent lists it, yet the
	// platform adapter never exposes it again. On Linux the AT-SPI tree then misses exactly the
	// control that last had focus (world-farmer's Map layers sheet: its Close button gone after
	// the second open, every run; closed with Escape instead, the clicked toggle went missing).
	// Sent as two updates -- the focus alone while the old focus node is still shown, then the
	// node changes -- it survives (20 open/close rounds, 0 lost). Only when the new focus is
	// already in AccessKit's tree: a focus-only update cannot name a node this pass creates.
	// Linux only: update_if_active sends the held-back second update on that platform alone.
#ifdef LINUXBSD_ENABLED
	if (!nodes_only && update_size > 0 && wd.has_last_sent_focus && ac_focus != wd.last_sent_focus) {
		bool focus_known;
		if (focus_ae && focus_ae->window_id == window_id) {
			focus_known = focus_ae->pushed;
		} else {
			AccessibilityElement *root_ae = self->rid_owner.get_or_null(wd.root_id);
			focus_known = root_ae && root_ae->pushed;
		}
		if (focus_known) {
			wd.nodes_pending_after_focus = true;
			wd.last_sent_focus = ac_focus;
			return accesskit_tree_update_with_focus(ac_focus);
		}
	}
#endif
	wd.last_sent_focus = ac_focus;
	wd.has_last_sent_focus = true;
	accesskit_tree_update *tree_update = (update_size > 0) ? accesskit_tree_update_with_capacity_and_focus(update_size, ac_focus) : accesskit_tree_update_with_focus(ac_focus);

	// Worklist, not a direct `for (const RID &rid : wd.update)`: wd.update is a
	// HashSet, and the loop body below can grow it (via _ensure_node, when a child
	// pulled in through ae->children turns out not to have a node yet) -- inserting
	// into a HashSet while iterating it directly is unsafe (a rehash can invalidate
	// the very iterator driving the loop). Snapshotting into a plain, appendable
	// LocalVector up front and indexing by position sidesteps that -- as long as each
	// element is read by value (see below): appending can reallocate the vector.
	//
	// Task 0295 postmortem (Food Forest, 2026-09-09): the earlier single-level fix in
	// update_add_child (this file) only covered a child pushed there explicitly via a
	// script's own NOTIFICATION_ACCESSIBILITY_UPDATE handling. This loop is the OTHER,
	// more general path: whenever _ensure_node below builds a brand-new node for an
	// element that already has structurally-owned children (AccessibilityElement::children,
	// populated at element-creation time, independent of update_add_child), every one of
	// those children ids gets pushed here unconditionally -- with no guarantee any of them
	// were independently queued (present in wd.update) this pass. A real Food Forest
	// register screen (nested containers: VBoxContainer > LineEdit/Button, multiple
	// levels) reproduced the exact same "children ids which are neither in the current
	// tree nor the ID of another node from the update" SIGABRT through this path, with
	// the update_add_child fix already applied -- a single level of _ensure_node isn't
	// enough when the un-queued gap is N levels deep. Ensuring each child's node here, and
	// pushing any newly-ensured child onto the same worklist so *its* children get the
	// identical treatment, closes the gap transitively rather than one level at a time.
	LocalVector<RID> worklist;
	worklist.reserve(update_size);
	for (const RID &rid : wd.update) {
		worklist.push_back(rid);
	}
	for (uint32_t i = 0; i < worklist.size(); i++) {
		// A copy, never `const RID &`: the loop below appends to `worklist`, and a LocalVector
		// that grows reallocates, leaving a reference to worklist[i] pointing at freed memory.
		// The node was then pushed under a garbage id (seen: 48 instead of the LineEdit text
		// container's real id after typing), which accesskit_consumer rejects with a panic --
		// "TreeUpdate includes N nodes which are neither in the current tree nor a child of
		// another node from the update" -- aborting the process (2026-11-20, Linux/AT-SPI).
		const RID rid = worklist[i];
		AccessibilityElement *ae = static_cast<AccessibilityServerAccessKit *>(get_singleton())->rid_owner.get_or_null(rid);
		if (ae && ae->node) {
			for (const RID &child_rid : ae->children) {
				AccessibilityElement *child_ae = static_cast<AccessibilityServerAccessKit *>(get_singleton())->rid_owner.get_or_null(child_rid);
				// Only a child AccessKit has never seen needs a node here. Re-ensuring a child
				// that is already in the tree builds it BARE (no children, no properties) and
				// pushes that, which drops its whole subtree from AccessKit's tree.
				if (child_ae && !child_ae->node && !child_ae->pushed) {
					static_cast<AccessibilityServerAccessKit *>(get_singleton())->_ensure_node(child_rid, child_ae);
					worklist.push_back(child_rid);
#ifdef ANDROID_ENABLED
					{
						MutexLock dirty_lock(*wd.android_events_mutex);
						wd.android_dirty_container_ids.insert((int32_t)static_cast<AccessibilityServerAccessKit *>(get_singleton())->_platform_node_id(&wd, rid));
					}
#endif
				}
				accesskit_node_push_child(ae->node, static_cast<AccessibilityServerAccessKit *>(get_singleton())->_platform_node_id(&wd, child_rid));
			}
			accesskit_tree_update_push_node(tree_update, static_cast<AccessibilityServerAccessKit *>(get_singleton())->_platform_node_id(&wd, rid), ae->node);
			ae->node = nullptr;
			ae->pushed = true;
		}
	}
	wd.update.clear();

	return tree_update;
}

void AccessibilityServerAccessKit::update_if_active(const Callable &p_callable) {
	ERR_FAIL_COND(!p_callable.is_valid());
	update_cb = p_callable;
	for (KeyValue<DisplayServerEnums::WindowID, WindowData> &window : windows) {
#ifdef WINDOWS_ENABLED
		accesskit_windows_queued_events *events = accesskit_windows_subclassing_adapter_update_if_active(window.value.adapter, _accessibility_build_tree_update, (void *)(size_t)window.key);
		if (events) {
			accesskit_windows_queued_events_raise(events);
		}
#endif
#ifdef MACOS_ENABLED
		accesskit_macos_queued_events *events = accesskit_macos_subclassing_adapter_update_if_active(window.value.adapter, _accessibility_build_tree_update, (void *)(size_t)window.key);
		if (events) {
			accesskit_macos_queued_events_raise(events);
		}
#endif
#ifdef LINUXBSD_ENABLED
		accesskit_unix_adapter_update_if_active(window.value.adapter, _accessibility_build_tree_update, (void *)(size_t)window.key);
		if (window.value.nodes_pending_after_focus) {
			// The first build sent only a focus move; the node changes it held back go out now.
			window.value.nodes_pending_after_focus = false;
			build_nodes_only = true;
			accesskit_unix_adapter_update_if_active(window.value.adapter, _accessibility_build_tree_update, (void *)(size_t)window.key);
			build_nodes_only = false;
		}
#endif
#ifdef ANDROID_ENABLED
	if (window.value.activated) {
			// The engine thread never has a valid JNIEnv or host view —
			// it can only store events for the UI thread to raise.
			accesskit_android_queued_events *queued_events =
				accesskit_android_adapter_update_if_active(
					window.value.adapter, _accessibility_build_tree_update, (void *)(size_t)window.key);
			if (queued_events) {
				// Append, don't replace: see android_queued_events_queue's own comment
				// (WindowData, this file's header) for why a single-slot exchange here
				// silently dropped whichever batch the Java bridge hadn't flushed yet
				// -- losing that batch's "tree changed" notification to Android even
				// though its data had already landed correctly in AccessKit's adapter
				// state. android_flush_events() drains and raises every entry, in order.
				MutexLock events_lock(*window.value.android_events_mutex);
				window.value.android_queued_events_queue.push_back(queued_events);
			}
		}
#endif
	}
	update_cb = Callable();
}

_FORCE_INLINE_ void AccessibilityServerAccessKit::_ensure_node(const RID &p_id, AccessibilityElement *p_ae) {
	if (unlikely(!p_ae->node)) {
		WindowData *wd = windows.getptr(p_ae->window_id);
		ERR_FAIL_NULL(wd);

		wd->update.insert(p_id);
		p_ae->node = accesskit_node_new(p_ae->role);

		// Re-apply stored name if any, so nodes recreated by _ensure_node
		// retain their label even if the caller doesn't re-set all properties.
		String full_name = (p_ae->name + " " + p_ae->name_extra_info).strip_edges();
#ifdef ANDROID_ENABLED
		if (!p_ae->accessibility_id.is_empty()) {
			full_name = "godot-accessibility-id:" + p_ae->accessibility_id + "\n" + full_name;
		}
#endif
		if (!full_name.is_empty()) {
			accesskit_node_set_label(p_ae->node, full_name.utf8().ptr());
		}
#ifndef ANDROID_ENABLED
		// Re-apply the stable automation id too (see update_set_accessibility_id).
		if (!p_ae->accessibility_id.is_empty()) {
			accesskit_node_set_author_id(p_ae->node, p_ae->accessibility_id.utf8().ptr());
		}
#endif

		// Food Forest postmortem (task 0295, 2026-09-09): confirmed live (rid rebuild
		// counts logged and cross-checked against a role filter) that text-run elements
		// built once by create_sub_text_edit_elements -- which, unlike an ordinary
		// Control, never re-describes itself on every NOTIFICATION_ACCESSIBILITY_UPDATE
		// pass -- can get re-queued and rebuilt bare here after their first successful
		// push nulled `node` (ownership transferred to AccessKit). Re-apply the cached
		// value/character metadata the same way `label` is re-applied above, or the
		// rebuilt node silently loses the value accesskit_consumer's own text-position
		// math (text.rs) unconditionally unwraps -- reliably crashing the process.
		if (p_ae->text_run_data_cached) {
			CharString utf8_value = p_ae->text_run_cached_value.utf8();
			accesskit_node_set_value(p_ae->node, utf8_value.ptr());
			accesskit_node_set_character_lengths(p_ae->node, p_ae->text_run_cached_char_lengths.size(), p_ae->text_run_cached_char_lengths.ptr());
			accesskit_node_set_character_positions(p_ae->node, p_ae->text_run_cached_char_positions.size(), p_ae->text_run_cached_char_positions.ptr());
			accesskit_node_set_character_widths(p_ae->node, p_ae->text_run_cached_char_widths.size(), p_ae->text_run_cached_char_widths.ptr());
			accesskit_node_set_text_direction(p_ae->node, ACCESSKIT_TEXT_DIRECTION_LEFT_TO_RIGHT);
		}
	}
}

void AccessibilityServerAccessKit::set_window_rect(DisplayServerEnums::WindowID p_window_id, const Rect2 &p_rect_out, const Rect2 &p_rect_in) {
#ifdef LINUXBSD_ENABLED
	const WindowData *wd = windows.getptr(p_window_id);
	ERR_FAIL_NULL(wd);

	accesskit_rect outer_bounds = { p_rect_out.position.x, p_rect_out.position.y, p_rect_out.position.x + p_rect_out.size.width, p_rect_out.position.y + p_rect_out.size.height };
	accesskit_rect inner_bounds = { p_rect_in.position.x, p_rect_in.position.y, p_rect_in.position.x + p_rect_in.size.width, p_rect_in.position.y + p_rect_in.size.height };
	accesskit_unix_adapter_set_root_window_bounds(wd->adapter, outer_bounds, inner_bounds);
#endif
}

void AccessibilityServerAccessKit::set_window_focused(DisplayServerEnums::WindowID p_window_id, bool p_focused) {
	const WindowData *wd = windows.getptr(p_window_id);
	ERR_FAIL_NULL(wd);

#ifdef LINUXBSD_ENABLED
	accesskit_unix_adapter_update_window_focus_state(wd->adapter, p_focused);
#endif
#ifdef MACOS_ENABLED
	accesskit_macos_queued_events *events = accesskit_macos_subclassing_adapter_update_view_focus_state(wd->adapter, p_focused);
	if (events != nullptr) {
		accesskit_macos_queued_events_raise(events);
	}
#endif
	// Note: On Windows, the subclassing adapter takes care of this.
}

void AccessibilityServerAccessKit::update_set_role(const RID &p_id, AccessibilityServerEnums::AccessibilityRole p_role) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	if (ae->role == _accessibility_role(p_role)) {
		return;
	}
	ae->role = _accessibility_role(p_role);
	_ensure_node(p_id, ae);

	accesskit_node_set_role(ae->node, ae->role);
}

void AccessibilityServerAccessKit::update_set_name(const RID &p_id, const String &p_name) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	ae->name = p_name;
	String full_name = (ae->name + " " + ae->name_extra_info).strip_edges();
#ifdef ANDROID_ENABLED
	if (!ae->accessibility_id.is_empty()) {
		full_name = "godot-accessibility-id:" + ae->accessibility_id + "\n" + full_name;
	}
#endif
	if (!full_name.is_empty()) {
		accesskit_node_set_label(ae->node, full_name.utf8().ptr());
	} else {
		accesskit_node_clear_label(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_braille_label(const RID &p_id, const String &p_name) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_name.is_empty()) {
		accesskit_node_set_braille_label(ae->node, p_name.utf8().ptr());
	} else {
		accesskit_node_clear_braille_label(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_braille_role_description(const RID &p_id, const String &p_description) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_description.is_empty()) {
		accesskit_node_set_braille_role_description(ae->node, p_description.utf8().ptr());
	} else {
		accesskit_node_clear_braille_role_description(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_extra_info(const RID &p_id, const String &p_name_extra_info) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	ae->name_extra_info = p_name_extra_info;
	String full_name = (ae->name + " " + ae->name_extra_info).strip_edges();
#ifdef ANDROID_ENABLED
	if (!ae->accessibility_id.is_empty()) {
		full_name = "godot-accessibility-id:" + ae->accessibility_id + "\n" + full_name;
	}
#endif
	if (!full_name.is_empty()) {
		accesskit_node_set_label(ae->node, full_name.utf8().ptr());
	} else {
		accesskit_node_clear_label(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_accessibility_id(const RID &p_id, const String &p_id_name) {
	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	if (!ae) {
		return;
	}
	ae->accessibility_id = p_id_name;

#ifndef ANDROID_ENABLED
	// Desktop adapters expose AccessKit's author_id as the platform's stable automation id: AT-SPI's
	// AccessibleId on Linux, UIA's AutomationId on Windows. That is what an automation client (the
	// pipelines' Linux flow runner) selects by, the same `accessibility_id` Maestro sees on Android
	// as a resource id.
	_ensure_node(p_id, ae);
	if (p_id_name.is_empty()) {
		accesskit_node_clear_author_id(ae->node);
	} else {
		accesskit_node_set_author_id(ae->node, p_id_name.utf8().ptr());
	}
#endif

#ifdef ANDROID_ENABLED
	// Android's adapter allocates virtual-view IDs lazily, so their numeric
	// values cannot be derived from Godot RIDs. Carry the stable ID in the label
	// that the adapter copies into AccessibilityNodeInfo; Java strips this
	// private prefix before the node is returned to Android clients.
	_ensure_node(p_id, ae);
	String label = (ae->name + " " + ae->name_extra_info).strip_edges();
	if (!p_id_name.is_empty()) {
		label = "godot-accessibility-id:" + p_id_name + "\n" + label;
	}
	if (label.is_empty()) {
		accesskit_node_clear_label(ae->node);
	} else {
		accesskit_node_set_label(ae->node, label.utf8().ptr());
	}
#endif
}

void AccessibilityServerAccessKit::update_set_description(const RID &p_id, const String &p_description) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	String description = p_description;
#ifdef ANDROID_ENABLED
	// Some Android roles (notably Dialog) expose AccessKit's description but
	// not its label. Carry the stable-ID marker through both fields; Java strips
	// it before returning the node, preserving the user-visible description.
	if (!ae->accessibility_id.is_empty()) {
		description = "godot-accessibility-id:" + ae->accessibility_id + "\n" + description;
	}
#endif
	if (!description.is_empty()) {
		accesskit_node_set_description(ae->node, description.utf8().ptr());
	} else {
		accesskit_node_clear_description(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_value(const RID &p_id, const String &p_value) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	// An empty value is still meaningful for editable controls: Android uses
	// the presence of the AccessKit value together with ACTION_SET_VALUE to
	// expose ACTION_SET_TEXT. Keep it distinct from an element that never set
	// a value at all.
	Vector<uint8_t> ch_length;
	ae->value = p_value;
	CharString utf8_value = p_value.utf8(&ch_length);
	accesskit_node_set_value(ae->node, p_value.is_empty() ? "" : utf8_value.ptr());
	accesskit_node_set_character_lengths(ae->node, ch_length.size(), ch_length.ptr());
}

void AccessibilityServerAccessKit::update_set_tooltip(const RID &p_id, const String &p_tooltip) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_tooltip.is_empty()) {
		accesskit_node_set_tooltip(ae->node, p_tooltip.utf8().ptr());
	} else {
		accesskit_node_clear_tooltip(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_bounds(const RID &p_id, const Rect2 &p_rect) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_rect rect;
	rect.x0 = p_rect.position.x;
	rect.y0 = p_rect.position.y;
	rect.x1 = p_rect.position.x + p_rect.size.x;
	rect.y1 = p_rect.position.y + p_rect.size.y;
	accesskit_node_set_bounds(ae->node, rect);
}

void AccessibilityServerAccessKit::update_set_transform(const RID &p_id, const Transform2D &p_transform) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_affine transform = { p_transform.columns[0][0], p_transform.columns[0][1], p_transform.columns[1][0], p_transform.columns[1][1], p_transform.columns[2][0], p_transform.columns[2][1] };
	accesskit_node_set_transform(ae->node, transform);
}

void AccessibilityServerAccessKit::update_add_child(const RID &p_id, const RID &p_child_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_child_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	// _ensure_node on the child too, not just the parent: this is the generic path
	// Node::_notification's NOTIFICATION_ACCESSIBILITY_UPDATE handler uses for every
	// parent-child link (scene/main/node.cpp), and it calls this once per queued child
	// using get_accessibility_element() -- which lazily create_element()s a brand-new,
	// still-nodeless element for a child that has never itself been queued for an
	// accessibility update. Node::_notification only dispatches
	// NOTIFICATION_ACCESSIBILITY_UPDATE to nodes actually present in
	// SceneTree::accessibility_change_queue (scene_tree.cpp's
	// _process_accessibility_changes), not recursively to every descendant of a queued
	// node -- so a brand-new child can be declared as this parent's child here while its
	// own node is never independently built or pushed anywhere this pass. Without this
	// call, _accessibility_build_tree_update's `if (ae && ae->node)` guard (this file,
	// below) silently skips such a child, and the parent still lists its platform id as
	// a child in the tree_update it does push -- producing exactly the AccessKit
	// TreeUpdate-validation panic this fixes: "nodes include N children ids which are
	// neither in the current tree nor the ID of another node from the update" (confirmed
	// live, Android API 34/36 alike: a native SIGABRT inside
	// accesskit_android_adapter_create_accessibility_node_info, deterministic, first
	// reproduced on Food Forest's login/register screen transition). A no-op when the
	// child already has a node (the overwhelmingly common case, since most children are
	// independently queued too) -- _ensure_node only acts when p_ae->node is still null.
	// Not for a child that is already in AccessKit's tree: listing its id is enough, and
	// re-ensuring it here would push it BARE -- no children -- which drops its whole subtree
	// from the tree. With a queued descendant in the same update, accesskit_consumer then
	// panics ("called `Option::unwrap()` on a `None` value", tree.rs process_changes):
	// 2026-11-20, world-farmer on Linux/AT-SPI -- a VBox re-pushed bare under its updated
	// parent dropped its button while the button itself was being updated.
	const bool child_was_new = !other_ae->node && !other_ae->pushed;
	if (child_was_new) {
		_ensure_node(p_child_id, other_ae);
	}
#ifdef ANDROID_ENABLED
	if (child_was_new) {
		// Task 0295 postmortem continued (Food Forest, 2026-09-09): see WindowData::
		// android_dirty_container_ids' own comment. p_id (the parent, not p_child_id)
		// is what needs a targeted content-changed event -- its own reported children
		// just gained a genuinely new entry this pass.
		WindowData *wd = windows.getptr(ae->window_id);
		if (wd) {
			MutexLock dirty_lock(*wd->android_events_mutex);
			wd->android_dirty_container_ids.insert((int32_t)_platform_node_id(wd, p_id));
		}
	}
#endif

	accesskit_node_push_child(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_child_id));
}

void AccessibilityServerAccessKit::update_add_related_controls(const RID &p_id, const RID &p_related_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_related_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_push_controlled(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_related_id));
}

void AccessibilityServerAccessKit::update_add_related_details(const RID &p_id, const RID &p_related_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_related_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_push_detail(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_related_id));
}

void AccessibilityServerAccessKit::update_add_related_described_by(const RID &p_id, const RID &p_related_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_related_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_push_described_by(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_related_id));
}

void AccessibilityServerAccessKit::update_add_related_flow_to(const RID &p_id, const RID &p_related_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_related_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_push_flow_to(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_related_id));
}

void AccessibilityServerAccessKit::update_add_related_labeled_by(const RID &p_id, const RID &p_related_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_related_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_push_labelled_by(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_related_id));
}

void AccessibilityServerAccessKit::update_add_related_radio_group(const RID &p_id, const RID &p_related_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_related_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_push_to_radio_group(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_related_id));
}

void AccessibilityServerAccessKit::update_set_active_descendant(const RID &p_id, const RID &p_other_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_other_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_set_active_descendant(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_other_id));
}

void AccessibilityServerAccessKit::update_set_next_on_line(const RID &p_id, const RID &p_other_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_other_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_set_next_on_line(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_other_id));
}

void AccessibilityServerAccessKit::update_set_previous_on_line(const RID &p_id, const RID &p_other_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_other_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_set_previous_on_line(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_other_id));
}

void AccessibilityServerAccessKit::update_set_member_of(const RID &p_id, const RID &p_group_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_group_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_set_member_of(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_group_id));
}

void AccessibilityServerAccessKit::update_set_in_page_link_target(const RID &p_id, const RID &p_other_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_other_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_set_in_page_link_target(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_other_id));
}

void AccessibilityServerAccessKit::update_set_error_message(const RID &p_id, const RID &p_other_id) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *other_ae = rid_owner.get_or_null(p_other_id);
	ERR_FAIL_NULL(other_ae);
	ERR_FAIL_COND(other_ae->window_id != ae->window_id);
	_ensure_node(p_id, ae);

	accesskit_node_set_error_message(ae->node, _platform_node_id(windows.getptr(ae->window_id), p_other_id));
}

void AccessibilityServerAccessKit::update_set_live(const RID &p_id, AccessibilityServerEnums::AccessibilityLiveMode p_live) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	switch (p_live) {
		case AccessibilityServerEnums::AccessibilityLiveMode::LIVE_OFF: {
			accesskit_node_set_live(ae->node, ACCESSKIT_LIVE_OFF);
		} break;
		case AccessibilityServerEnums::AccessibilityLiveMode::LIVE_POLITE: {
			accesskit_node_set_live(ae->node, ACCESSKIT_LIVE_POLITE);
		} break;
		case AccessibilityServerEnums::AccessibilityLiveMode::LIVE_ASSERTIVE: {
			accesskit_node_set_live(ae->node, ACCESSKIT_LIVE_ASSERTIVE);
		} break;
	}
}

void AccessibilityServerAccessKit::update_add_action(const RID &p_id, AccessibilityServerEnums::AccessibilityAction p_action, const Callable &p_callable) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	ae->actions[_accessibility_action(p_action)] = p_callable;

	accesskit_node_add_action(ae->node, _accessibility_action(p_action));
}

void AccessibilityServerAccessKit::update_add_custom_action(const RID &p_id, int p_action_id, const String &p_action_description) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_action_description.is_empty()) {
		accesskit_custom_action *ca = accesskit_custom_action_new(p_action_id);
		accesskit_custom_action_set_description(ca, p_action_description.utf8().ptr());
		accesskit_node_push_custom_action(ae->node, ca);
	} else {
		String cs_name = vformat("Custom Action %d", p_action_id);
		accesskit_custom_action *ca = accesskit_custom_action_new(p_action_id);
		accesskit_custom_action_set_description(ca, cs_name.utf8().ptr());
		accesskit_node_push_custom_action(ae->node, ca);
	}
}

void AccessibilityServerAccessKit::update_set_table_row_count(const RID &p_id, int p_count) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_row_count(ae->node, p_count);
}

void AccessibilityServerAccessKit::update_set_table_column_count(const RID &p_id, int p_count) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_column_count(ae->node, p_count);
}

void AccessibilityServerAccessKit::update_set_table_row_index(const RID &p_id, int p_index) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_row_index(ae->node, p_index);
}

void AccessibilityServerAccessKit::update_set_table_column_index(const RID &p_id, int p_index) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_column_index(ae->node, p_index);
}

void AccessibilityServerAccessKit::update_set_table_cell_position(const RID &p_id, int p_row_index, int p_column_index) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_row_index(ae->node, p_row_index);
	accesskit_node_set_column_index(ae->node, p_column_index);
}

void AccessibilityServerAccessKit::update_set_table_cell_span(const RID &p_id, int p_row_span, int p_column_span) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_row_span(ae->node, p_row_span);
	accesskit_node_set_column_span(ae->node, p_column_span);
}

void AccessibilityServerAccessKit::update_set_list_item_count(const RID &p_id, int p_size) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_size_of_set(ae->node, p_size);
}

void AccessibilityServerAccessKit::update_set_list_item_index(const RID &p_id, int p_index) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_position_in_set(ae->node, p_index);
}

void AccessibilityServerAccessKit::update_set_list_item_level(const RID &p_id, int p_level) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_level(ae->node, p_level);
}

void AccessibilityServerAccessKit::update_set_list_item_selected(const RID &p_id, bool p_selected) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_selected(ae->node, p_selected);
}

void AccessibilityServerAccessKit::update_set_list_item_expanded(const RID &p_id, bool p_expanded) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_expanded(ae->node, p_expanded);
}

void AccessibilityServerAccessKit::update_set_popup_type(const RID &p_id, AccessibilityServerEnums::AccessibilityPopupType p_popup) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	switch (p_popup) {
		case AccessibilityServerEnums::AccessibilityPopupType::POPUP_MENU: {
			accesskit_node_set_has_popup(ae->node, ACCESSKIT_HAS_POPUP_MENU);
		} break;
		case AccessibilityServerEnums::AccessibilityPopupType::POPUP_LIST: {
			accesskit_node_set_has_popup(ae->node, ACCESSKIT_HAS_POPUP_LISTBOX);
		} break;
		case AccessibilityServerEnums::AccessibilityPopupType::POPUP_TREE: {
			accesskit_node_set_has_popup(ae->node, ACCESSKIT_HAS_POPUP_TREE);
		} break;
		case AccessibilityServerEnums::AccessibilityPopupType::POPUP_DIALOG: {
			accesskit_node_set_has_popup(ae->node, ACCESSKIT_HAS_POPUP_DIALOG);
		} break;
	}
}

void AccessibilityServerAccessKit::update_set_checked(const RID &p_id, bool p_checekd) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (p_checekd) {
		accesskit_node_set_toggled(ae->node, ACCESSKIT_TOGGLED_TRUE);
	} else {
		accesskit_node_set_toggled(ae->node, ACCESSKIT_TOGGLED_FALSE);
	}
}

void AccessibilityServerAccessKit::update_set_num_value(const RID &p_id, double p_position) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_numeric_value(ae->node, p_position);
	ae->value = p_position;
}

void AccessibilityServerAccessKit::update_set_num_range(const RID &p_id, double p_min, double p_max) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_min_numeric_value(ae->node, p_min);
	accesskit_node_set_max_numeric_value(ae->node, p_max);
}

void AccessibilityServerAccessKit::update_set_num_step(const RID &p_id, double p_step) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_numeric_value_step(ae->node, p_step);
}

void AccessibilityServerAccessKit::update_set_num_jump(const RID &p_id, double p_jump) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_numeric_value_jump(ae->node, p_jump);
}

void AccessibilityServerAccessKit::update_set_scroll_x(const RID &p_id, double p_position) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_scroll_x(ae->node, p_position);
}

void AccessibilityServerAccessKit::update_set_scroll_x_range(const RID &p_id, double p_min, double p_max) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_scroll_x_min(ae->node, p_min);
	accesskit_node_set_scroll_x_max(ae->node, p_max);
}

void AccessibilityServerAccessKit::update_set_scroll_y(const RID &p_id, double p_position) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_scroll_y(ae->node, p_position);
}

void AccessibilityServerAccessKit::update_set_scroll_y_range(const RID &p_id, double p_min, double p_max) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_scroll_y_min(ae->node, p_min);
	accesskit_node_set_scroll_y_max(ae->node, p_max);
}

void AccessibilityServerAccessKit::update_set_text_decorations(const RID &p_id, bool p_underline, bool p_strikethrough, bool p_overline, const Color &p_color) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_color color;
	color.red = p_color.get_r8();
	color.blue = p_color.get_b8();
	color.green = p_color.get_g8();
	color.alpha = p_color.get_a8();

	if (p_underline) {
		accesskit_node_set_underline(ae->node, { ACCESSKIT_TEXT_DECORATION_STYLE_SOLID, color });
	} else {
		accesskit_node_clear_underline(ae->node);
	}
	if (p_overline) {
		accesskit_node_set_overline(ae->node, { ACCESSKIT_TEXT_DECORATION_STYLE_SOLID, color });
	} else {
		accesskit_node_clear_overline(ae->node);
	}
	if (p_strikethrough) {
		accesskit_node_set_strikethrough(ae->node, { ACCESSKIT_TEXT_DECORATION_STYLE_SOLID, color });
	} else {
		accesskit_node_clear_strikethrough(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_text_align(const RID &p_id, HorizontalAlignment p_align) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	switch (p_align) {
		case HORIZONTAL_ALIGNMENT_LEFT: {
			accesskit_node_set_text_align(ae->node, ACCESSKIT_TEXT_ALIGN_LEFT);
		} break;
		case HORIZONTAL_ALIGNMENT_CENTER: {
			accesskit_node_set_text_align(ae->node, ACCESSKIT_TEXT_ALIGN_RIGHT);
		} break;
		case HORIZONTAL_ALIGNMENT_RIGHT: {
			accesskit_node_set_text_align(ae->node, ACCESSKIT_TEXT_ALIGN_CENTER);
		} break;
		case HORIZONTAL_ALIGNMENT_FILL: {
			accesskit_node_set_text_align(ae->node, ACCESSKIT_TEXT_ALIGN_JUSTIFY);
		} break;
	}
}

void AccessibilityServerAccessKit::update_set_text_selection(const RID &p_id, const RID &p_text_start_id, int p_start_char, const RID &p_text_end_id, int p_end_char) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	AccessibilityElement *start_ae = rid_owner.get_or_null(p_text_start_id);
	ERR_FAIL_NULL(start_ae);
	ERR_FAIL_COND(start_ae->window_id != ae->window_id);
	AccessibilityElement *end_ae = rid_owner.get_or_null(p_text_end_id);
	ERR_FAIL_NULL(end_ae);
	ERR_FAIL_COND(end_ae->window_id != ae->window_id);

	int start_pos = p_start_char;
	int end_pos = p_end_char;
	RID start_rid;
	RID end_rid;
	for (const RID &rid : start_ae->children) {
		const AccessibilityElement *child_ae = rid_owner.get_or_null(rid);
		if (child_ae && child_ae->role == ACCESSKIT_ROLE_TEXT_RUN) {
			if (p_start_char >= child_ae->run.x && p_start_char <= child_ae->run.y) {
				start_rid = rid;
				start_pos = p_start_char - child_ae->run.x;
				break;
			}
		}
	}
	for (const RID &rid : end_ae->children) {
		const AccessibilityElement *child_ae = rid_owner.get_or_null(rid);
		if (child_ae && child_ae->role == ACCESSKIT_ROLE_TEXT_RUN) {
			if (p_end_char >= child_ae->run.x && p_end_char <= child_ae->run.y) {
				end_rid = rid;
				end_pos = p_end_char - child_ae->run.x;
				break;
			}
		}
	}
	ERR_FAIL_COND(start_rid.is_null() && end_rid.is_null());
	_ensure_node(p_id, ae);

	accesskit_text_selection sel;
	sel.anchor.node = _platform_node_id(windows.getptr(ae->window_id), start_rid);
	sel.anchor.character_index = start_pos;
	sel.focus.node = _platform_node_id(windows.getptr(ae->window_id), end_rid);
	sel.focus.character_index = end_pos;
	accesskit_node_set_text_selection(ae->node, sel);
}

void AccessibilityServerAccessKit::update_set_flag(const RID &p_id, AccessibilityServerEnums::AccessibilityFlags p_flag, bool p_value) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (p_value) {
		ae->flags |= (1ULL << (uint64_t)p_flag);
	} else {
		ae->flags &= ~(1ULL << (uint64_t)p_flag);
	}
	switch (p_flag) {
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_HIDDEN: {
			if (p_value) {
				accesskit_node_set_hidden(ae->node);
			} else {
				accesskit_node_clear_hidden(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_MULTISELECTABLE: {
			if (p_value) {
				accesskit_node_set_multiselectable(ae->node);
			} else {
				accesskit_node_clear_multiselectable(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_REQUIRED: {
			if (p_value) {
				accesskit_node_set_required(ae->node);
			} else {
				accesskit_node_clear_required(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_VISITED: {
			if (p_value) {
				accesskit_node_set_visited(ae->node);
			} else {
				accesskit_node_clear_visited(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_BUSY: {
			if (p_value) {
				accesskit_node_set_busy(ae->node);
			} else {
				accesskit_node_clear_busy(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_MODAL: {
			if (p_value) {
				accesskit_node_set_modal(ae->node);
			} else {
				accesskit_node_clear_modal(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_TOUCH_PASSTHROUGH: {
			if (p_value) {
				accesskit_node_set_touch_transparent(ae->node);
			} else {
				accesskit_node_clear_touch_transparent(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_READONLY: {
			if (p_value) {
				accesskit_node_set_read_only(ae->node);
			} else {
				accesskit_node_clear_read_only(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_DISABLED: {
			if (p_value) {
				accesskit_node_set_disabled(ae->node);
			} else {
				accesskit_node_clear_disabled(ae->node);
			}
		} break;
		case AccessibilityServerEnums::AccessibilityFlags::FLAG_CLIPS_CHILDREN: {
			if (p_value) {
				accesskit_node_set_clips_children(ae->node);
			} else {
				accesskit_node_clear_clips_children(ae->node);
			}
		} break;
	}
}

void AccessibilityServerAccessKit::update_set_classname(const RID &p_id, const String &p_classname) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_classname.is_empty()) {
		accesskit_node_set_class_name(ae->node, p_classname.utf8().ptr());
	} else {
		accesskit_node_clear_class_name(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_placeholder(const RID &p_id, const String &p_placeholder) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_placeholder.is_empty()) {
		accesskit_node_set_placeholder(ae->node, p_placeholder.utf8().ptr());
	} else {
		accesskit_node_clear_placeholder(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_language(const RID &p_id, const String &p_language) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_node_set_language(ae->node, p_language.utf8().ptr());
}

void AccessibilityServerAccessKit::update_set_text_orientation(const RID &p_id, bool p_vertical) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (p_vertical) {
		accesskit_node_set_text_direction(ae->node, ACCESSKIT_TEXT_DIRECTION_TOP_TO_BOTTOM);
	} else {
		accesskit_node_set_text_direction(ae->node, ACCESSKIT_TEXT_DIRECTION_LEFT_TO_RIGHT);
	}
}

void AccessibilityServerAccessKit::update_set_list_orientation(const RID &p_id, bool p_vertical) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (p_vertical) {
		accesskit_node_set_orientation(ae->node, ACCESSKIT_ORIENTATION_VERTICAL);
	} else {
		accesskit_node_set_orientation(ae->node, ACCESSKIT_ORIENTATION_HORIZONTAL);
	}
}

void AccessibilityServerAccessKit::update_set_shortcut(const RID &p_id, const String &p_shortcut) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_shortcut.is_empty()) {
		accesskit_node_set_keyboard_shortcut(ae->node, p_shortcut.utf8().ptr());
	} else {
		accesskit_node_clear_keyboard_shortcut(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_url(const RID &p_id, const String &p_url) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_url.is_empty()) {
		accesskit_node_set_url(ae->node, p_url.utf8().ptr());
	} else {
		accesskit_node_clear_url(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_role_description(const RID &p_id, const String &p_description) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_description.is_empty()) {
		accesskit_node_set_role_description(ae->node, p_description.utf8().ptr());
	} else {
		accesskit_node_clear_role_description(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_state_description(const RID &p_id, const String &p_description) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	if (!p_description.is_empty()) {
		accesskit_node_set_state_description(ae->node, p_description.utf8().ptr());
	} else {
		accesskit_node_clear_state_description(ae->node);
	}
}

void AccessibilityServerAccessKit::update_set_color_value(const RID &p_id, const Color &p_color) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	ae->value = p_color;

	accesskit_color color;
	color.red = p_color.get_r8();
	color.blue = p_color.get_b8();
	color.green = p_color.get_g8();
	color.alpha = p_color.get_a8();

	accesskit_node_set_color_value(ae->node, color);
}

void AccessibilityServerAccessKit::update_set_background_color(const RID &p_id, const Color &p_color) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_color color;
	color.red = p_color.get_r8();
	color.blue = p_color.get_b8();
	color.green = p_color.get_g8();
	color.alpha = p_color.get_a8();

	accesskit_node_set_background_color(ae->node, color);
}

void AccessibilityServerAccessKit::update_set_foreground_color(const RID &p_id, const Color &p_color) {
	ERR_FAIL_COND_MSG(!in_accessibility_update, "Accessibility updates are only allowed inside the NOTIFICATION_ACCESSIBILITY_UPDATE notification.");

	AccessibilityElement *ae = rid_owner.get_or_null(p_id);
	ERR_FAIL_NULL(ae);
	_ensure_node(p_id, ae);

	accesskit_color color;
	color.red = p_color.get_r8();
	color.blue = p_color.get_b8();
	color.green = p_color.get_g8();
	color.alpha = p_color.get_a8();

	accesskit_node_set_foreground_color(ae->node, color);
}

AccessibilityServer *AccessibilityServerAccessKit::create_func(Error &r_error) {
	print_verbose("Accessibility: AccessKit driver loaded.");
	r_error = OK;
	return memnew(AccessibilityServerAccessKit);
}

AccessibilityServerAccessKit::AccessibilityServerAccessKit() {
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_UNKNOWN] = ACCESSKIT_ROLE_UNKNOWN;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_DEFAULT_BUTTON] = ACCESSKIT_ROLE_DEFAULT_BUTTON;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_AUDIO] = ACCESSKIT_ROLE_AUDIO;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_VIDEO] = ACCESSKIT_ROLE_VIDEO;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_STATIC_TEXT] = ACCESSKIT_ROLE_LABEL;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_CONTAINER] = ACCESSKIT_ROLE_GENERIC_CONTAINER;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_PANEL] = ACCESSKIT_ROLE_PANE;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_BUTTON] = ACCESSKIT_ROLE_BUTTON;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_LINK] = ACCESSKIT_ROLE_LINK;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_CHECK_BOX] = ACCESSKIT_ROLE_CHECK_BOX;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_RADIO_BUTTON] = ACCESSKIT_ROLE_RADIO_BUTTON;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_CHECK_BUTTON] = ACCESSKIT_ROLE_SWITCH;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_SCROLL_BAR] = ACCESSKIT_ROLE_SCROLL_BAR;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_SCROLL_VIEW] = ACCESSKIT_ROLE_SCROLL_VIEW;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_SPLITTER] = ACCESSKIT_ROLE_SPLITTER;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_SLIDER] = ACCESSKIT_ROLE_SLIDER;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_SPIN_BUTTON] = ACCESSKIT_ROLE_SPIN_BUTTON;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_PROGRESS_INDICATOR] = ACCESSKIT_ROLE_PROGRESS_INDICATOR;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TEXT_FIELD] = ACCESSKIT_ROLE_TEXT_INPUT;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_MULTILINE_TEXT_FIELD] = ACCESSKIT_ROLE_MULTILINE_TEXT_INPUT;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_COLOR_PICKER] = ACCESSKIT_ROLE_COLOR_WELL;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TABLE] = ACCESSKIT_ROLE_TABLE;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_CELL] = ACCESSKIT_ROLE_CELL;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_ROW] = ACCESSKIT_ROLE_ROW;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_ROW_GROUP] = ACCESSKIT_ROLE_ROW_GROUP;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_ROW_HEADER] = ACCESSKIT_ROLE_ROW_HEADER;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_COLUMN_HEADER] = ACCESSKIT_ROLE_COLUMN_HEADER;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TREE] = ACCESSKIT_ROLE_TREE;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TREE_ITEM] = ACCESSKIT_ROLE_TREE_ITEM;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_LIST] = ACCESSKIT_ROLE_LIST;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_LIST_ITEM] = ACCESSKIT_ROLE_LIST_ITEM;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_LIST_BOX] = ACCESSKIT_ROLE_LIST_BOX;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_LIST_BOX_OPTION] = ACCESSKIT_ROLE_LIST_BOX_OPTION;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TAB_BAR] = ACCESSKIT_ROLE_TAB_LIST;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TAB] = ACCESSKIT_ROLE_TAB;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TAB_PANEL] = ACCESSKIT_ROLE_TAB_PANEL;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_MENU_BAR] = ACCESSKIT_ROLE_MENU_BAR;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_MENU] = ACCESSKIT_ROLE_MENU;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_MENU_ITEM] = ACCESSKIT_ROLE_MENU_ITEM;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_MENU_ITEM_CHECK_BOX] = ACCESSKIT_ROLE_MENU_ITEM_CHECK_BOX;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_MENU_ITEM_RADIO] = ACCESSKIT_ROLE_MENU_ITEM_RADIO;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_IMAGE] = ACCESSKIT_ROLE_IMAGE;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_WINDOW] = ACCESSKIT_ROLE_WINDOW;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TITLE_BAR] = ACCESSKIT_ROLE_TITLE_BAR;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_DIALOG] = ACCESSKIT_ROLE_DIALOG;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TOOLTIP] = ACCESSKIT_ROLE_TOOLTIP;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_REGION] = ACCESSKIT_ROLE_REGION;
	role_map[AccessibilityServerEnums::AccessibilityRole::ROLE_TEXT_RUN] = ACCESSKIT_ROLE_TEXT_RUN;

	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_CLICK] = ACCESSKIT_ACTION_CLICK;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_FOCUS] = ACCESSKIT_ACTION_FOCUS;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_BLUR] = ACCESSKIT_ACTION_BLUR;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_COLLAPSE] = ACCESSKIT_ACTION_COLLAPSE;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_EXPAND] = ACCESSKIT_ACTION_EXPAND;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_DECREMENT] = ACCESSKIT_ACTION_DECREMENT;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_INCREMENT] = ACCESSKIT_ACTION_INCREMENT;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_HIDE_TOOLTIP] = ACCESSKIT_ACTION_HIDE_TOOLTIP;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SHOW_TOOLTIP] = ACCESSKIT_ACTION_SHOW_TOOLTIP;
	//action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_INVALIDATE_TREE] = ACCESSKIT_ACTION_INVALIDATE_TREE;
	//action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_LOAD_INLINE_TEXT_BOXES] = ACCESSKIT_ACTION_LOAD_INLINE_TEXT_BOXES;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SET_TEXT_SELECTION] = ACCESSKIT_ACTION_SET_TEXT_SELECTION;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_REPLACE_SELECTED_TEXT] = ACCESSKIT_ACTION_REPLACE_SELECTED_TEXT;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SCROLL_BACKWARD] = ACCESSKIT_ACTION_SCROLL_UP;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SCROLL_DOWN] = ACCESSKIT_ACTION_SCROLL_DOWN;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SCROLL_FORWARD] = ACCESSKIT_ACTION_SCROLL_DOWN;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SCROLL_LEFT] = ACCESSKIT_ACTION_SCROLL_LEFT;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SCROLL_RIGHT] = ACCESSKIT_ACTION_SCROLL_RIGHT;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SCROLL_UP] = ACCESSKIT_ACTION_SCROLL_UP;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SCROLL_INTO_VIEW] = ACCESSKIT_ACTION_SCROLL_INTO_VIEW;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SCROLL_TO_POINT] = ACCESSKIT_ACTION_SCROLL_TO_POINT;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SET_SCROLL_OFFSET] = ACCESSKIT_ACTION_SET_SCROLL_OFFSET;
	//action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SET_SEQUENTIAL_FOCUS_NAVIGATION_STARTING_POINT] = ACCESSKIT_ACTION_SET_SEQUENTIAL_FOCUS_NAVIGATION_STARTING_POINT;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SET_VALUE] = ACCESSKIT_ACTION_SET_VALUE;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_SHOW_CONTEXT_MENU] = ACCESSKIT_ACTION_SHOW_CONTEXT_MENU;
	action_map[AccessibilityServerEnums::AccessibilityAction::ACTION_CUSTOM] = ACCESSKIT_ACTION_CUSTOM_ACTION;
}

AccessibilityServerAccessKit::~AccessibilityServerAccessKit() {}

void AccessibilityServerAccessKit::register_create_func() {
	register_create_function("accesskit", create_func);
}

#ifdef ANDROID_ENABLED

// Android activation handler: called by the adapter when activation is needed.
accesskit_tree_update *
	AccessibilityServerAccessKit::_android_activation_handler(void *p_user_data) {
	// This callback is invoked by Android on its UI thread. It must not call
	// _accessibility_build_tree_update(), inspect WindowData::update, or touch
	// an AccessKit node, all of which are engine-thread-owned.
	DisplayServerEnums::WindowID window_id = (DisplayServerEnums::WindowID)(size_t)p_user_data;
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	WindowData *wd = srv ? srv->windows.getptr(window_id) : nullptr;
	if (!wd) {
		return nullptr;
	}

	accesskit_tree_update *tree_update =
		wd->android_initial_tree_update->exchange(nullptr, std::memory_order_acq_rel);
	if (tree_update) {
		return tree_update;
	}

	// The engine has not produced its complete snapshot yet. Establish the
	// minimal host -> Godot-root tree so later incremental node updates have a
	// valid root; window_initial_populate() detects this active state and keeps
	// its populated nodes queued for that incremental update.
	accesskit_node *host_node = accesskit_node_new(ACCESSKIT_ROLE_WINDOW);
	accesskit_node_set_label(host_node, "Godot Engine");
	accesskit_node_set_busy(host_node);
	accesskit_node_id root_id = srv->_platform_node_id(wd, wd->root_id);
	tree_update = accesskit_tree_update_with_capacity_and_focus(2, 0);
	accesskit_tree_update_set_tree_info(tree_update, accesskit_tree_info_new(0));
	accesskit_tree_update_set_tree_id(tree_update, ACCESSKIT_TREE_ID_ROOT);
	// accesskit_tree_update_push_node() transfers host_node to the update.
	// Link the Godot root before that transfer; otherwise the update contains
	// node 1 without a parent, which violates AccessKit's tree invariant as
	// soon as Android asks for focus during initial provider activation.
	accesskit_node_push_child(host_node, root_id);
	accesskit_tree_update_push_node(tree_update, 0, host_node);
	accesskit_tree_update_push_node(tree_update, root_id, accesskit_node_new(ACCESSKIT_ROLE_WINDOW));
	accesskit_tree_update_set_focus(tree_update, root_id);
	if (wd->activate.is_valid()) {
		wd->activate.call_deferred();
	}
	return tree_update;
}

// Android action handler: called by the adapter when an action is performed.
// Actions are deferred to the engine thread via call_deferred() to avoid
// blocking the Android UI thread (architecture doc: "Actions are translated
// by AccessKit then deferred onto Godot's normal main-thread dispatch.").
void AccessibilityServerAccessKit::_android_action_handler(
	struct accesskit_action_request *p_request, void *p_user_data) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv) {
		return;
	}
	RID mapped_rid;
	bool found = false;
	DisplayServerEnums::WindowID window_id = DisplayServerEnums::INVALID_WINDOW_ID;
	for (KeyValue<DisplayServerEnums::WindowID, WindowData> &window : srv->windows) {
		// Copy the RID out while still holding android_id_mutex -- a raw getptr()
		// result must not outlive the lock that makes reading it safe against a
		// concurrent _platform_node_id()/_free_recursive() insert/erase on the
		// same map (see WindowData::android_id_mutex's own comment).
		MutexLock lock(*window.value.android_id_mutex);
		if (const RID *ptr = window.value.android_rids.getptr(static_cast<int32_t>(p_request->target_node))) {
			mapped_rid = *ptr;
			found = true;
			window_id = window.key;
			break;
		}
	}
	if (!found) {
		return;
	}

	// AccessKit gives the Android adapter's callback our platform node ID,
	// whereas the shared Godot dispatch path expects a RID. Translate only the
	// target and reuse that path so SET_VALUE and scroll action payloads are
	// preserved and all callbacks remain deferred to the engine thread.
	accesskit_action_request request = *p_request;
	request.target_node = mapped_rid.get_id();
	_accessibility_action_callback(&request, (void *)(size_t)window_id);
}

// JNI: Create accessibility node info for a virtual view.
jobject AccessibilityServerAccessKit::android_create_accessibility_node_info(JNIEnv *p_env,
		jobject p_host, jint p_node_id, jint p_window_id) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv || !p_env || !p_host) {
		return nullptr;
	}
	WindowData *wd = srv->windows.getptr(static_cast<DisplayServerEnums::WindowID>(p_window_id));
	if (!wd || !wd->adapter) {
		return nullptr;
	}
	// Do not let an Android provider request establish the adapter's fallback
	// bootstrap tree while the engine is still assembling the first complete
	// snapshot. That fallback cannot later be replaced by an initial update and
	// turns the first real descendants into unreachable nodes. Java retries
	// after its content-change notification once this engine-thread lifecycle
	// pass has completed.
	if (!wd->initial_update_completed) {
		if (wd->activate.is_valid()) {
			wd->activate.call_deferred();
		}
		return nullptr;
	}
	// p_node_id here is Android's own virtual_view_id (see accesskit.h's own
	// parameter name), not our accesskit_node_id -- AccessKit's Android adapter
	// owns and lazily allocates that id space itself (NodeIdMap::get_or_create_
	// java_id in its upstream adapters/android/src/util.rs), independently of
	// our own android_rids/android_virtual_ids maps (which track our own
	// accesskit_node_id space, used only for accesskit_tree_update_push_node
	// and for translating AccessKit-space callbacks like _android_action_
	// handler's target_node back to a RID). A pre-check against android_rids
	// here was comparing a virtual_view_id against the wrong id space: it
	// happened to pass for ids that coincidentally existed as keys in our own
	// map and incorrectly rejected everything else, which is why newly added
	// controls stopped being discoverable after a screen swap even though the
	// engine had correctly built and declared every one of them (Food Forest
	// task 0295 postmortem, 2026-09-09). The adapter call below already
	// resolves virtual_view_id correctly on its own; no pre-check is needed.
	jobject node_info = accesskit_android_adapter_create_accessibility_node_info(
		wd->adapter, _android_activation_handler, (void *)(size_t)p_window_id,
		p_env, p_host, p_node_id);
	print_line(vformat("Accessibility Android: requested virtual node %d: %s.", p_node_id, node_info ? "present" : "missing"));
	return node_info;
}

// JNI: Find focused node.
jobject AccessibilityServerAccessKit::android_find_focus(JNIEnv *p_env, jobject p_host,
		jint p_focus_type, jint p_window_id) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv || !p_env || !p_host) {
		return nullptr;
	}
	WindowData *wd = srv->windows.getptr(static_cast<DisplayServerEnums::WindowID>(p_window_id));
	if (!wd || !wd->adapter || !wd->initial_update_completed) {
		return nullptr;
	}
	return accesskit_android_adapter_find_focus(
		wd->adapter, _android_activation_handler, (void *)(size_t)p_window_id,
		p_env, p_host, p_focus_type);
}

// JNI: Perform an accessibility action on a node.
void AccessibilityServerAccessKit::android_perform_action(JNIEnv *p_env, jobject p_host,
		jint p_node_id, jint p_android_action, jobject p_android_args, jint p_window_id) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv || !p_env || !p_host) {
		return;
	}
	WindowData *wd = srv->windows.getptr(static_cast<DisplayServerEnums::WindowID>(p_window_id));
	if (!wd || !wd->adapter) {
		return;
	}
	accesskit_android_platform_action *platform_action =
		accesskit_android_platform_action_from_java(p_env, p_android_action, p_android_args);
	if (!platform_action) {
		return;
	}
	accesskit_android_queued_events *action_events =
		accesskit_android_adapter_perform_action(
			wd->adapter, _android_action_handler, (void *)srv,
			p_node_id, platform_action);
	accesskit_android_platform_action_free(platform_action);
	// Retain the returned event batch for the UI thread to raise via
	// android_flush_events().  The engine thread never raises Android
	// framework events directly.
	if (action_events) {
		accesskit_android_queued_events *prev =
			wd->android_java_action_events->exchange(action_events, std::memory_order_acq_rel);
		if (prev) {
			// This JNI call is on the UI thread, so the previous batch can be
			// delivered and released with its required valid JNI context.
			accesskit_android_queued_events_raise(prev, p_env, p_host);
		}
	}
}

bool AccessibilityServerAccessKit::android_perform_set_text_action(JNIEnv *p_env, jobject p_host,
		jint p_node_id, jstring p_text, jint p_window_id) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv || !p_env || !p_host) {
		return false;
	}
	WindowData *wd = srv->windows.getptr(static_cast<DisplayServerEnums::WindowID>(p_window_id));
	if (!wd || !wd->adapter) {
		return false;
	}
	RID rid;
	{
		MutexLock lock(*wd->android_id_mutex);
		const RID *ptr = wd->android_rids.getptr(p_node_id);
		if (!ptr) {
			return false;
		}
		rid = *ptr;
	}
	AccessibilityElement *element = srv->rid_owner.get_or_null(rid);
	if (!element) {
		return false;
	}
	String text;
	if (p_text) {
		const char *text_chars = p_env->GetStringUTFChars(p_text, nullptr);
		if (!text_chars) {
			return false;
		}
		text = String::utf8(text_chars);
		p_env->ReleaseStringUTFChars(p_text, text_chars);
	}
	// Try the direct SET_VALUE callback first.  Editable controls (LineEdit,
	// TextEdit) register this during NOTIFICATION_ACCESSIBILITY_UPDATE so that
	// the Android ACTION_SET_TEXT dispatch reaches the control's set_text()
	// callback without needing a round-trip through the platform adapter.
	Callable *callback = element->actions.getptr(ACCESSKIT_ACTION_SET_VALUE);
	if (!callback || !callback->is_valid()) {
		// Editable controls also expose the standard AccessKit replacement
		// action. Some Android adapter versions omit SET_VALUE while retaining
		// that action, so use it as the platform SET_TEXT fallback.
		callback = element->actions.getptr(ACCESSKIT_ACTION_REPLACE_SELECTED_TEXT);
	}
	if (callback && callback->is_valid()) {
		// The node ID came from the adapter's current immutable snapshot, so
		// this dispatch cannot select a duplicate or hidden control with the
		// same label.
		callback->call_deferred(text);
		return true;
	}
	// Fallback: route through the normal Android action dispatch path so that
	// the platform adapter can translate ACTION_SET_TEXT → SET_VALUE /
	// REPLACE_SELECTED_TEXT even when the direct callback is unavailable.
	android_perform_action(p_env, p_host, p_node_id,
			0x00004000, nullptr, p_window_id);
	return true;
}

// JNI: Handle hover exploration event.
void AccessibilityServerAccessKit::android_hover_event(JNIEnv *p_env, jobject p_host,
		jint p_action, jfloat p_x, jfloat p_y, jint p_window_id) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv || !p_env || !p_host) {
		return;
	}
	WindowData *wd = srv->windows.getptr(static_cast<DisplayServerEnums::WindowID>(p_window_id));
	if (!wd || !wd->adapter) {
		return;
	}
	accesskit_android_queued_events *hover_events =
		accesskit_android_adapter_on_hover_event(
			wd->adapter, _android_activation_handler, (void *)(size_t)p_window_id,
			p_action, p_x, p_y);
	// Retain the returned event batch for the UI thread to raise via
	// android_flush_events().  The engine thread never raises Android
	// framework events directly.
	if (hover_events) {
		accesskit_android_queued_events *prev =
			wd->android_java_action_events->exchange(hover_events, std::memory_order_acq_rel);
		if (prev) {
			accesskit_android_queued_events_raise(prev, p_env, p_host);
		}
	}
}

// JNI: Flush queued events to the Android UI thread.
bool AccessibilityServerAccessKit::android_flush_events(JNIEnv *p_env, jobject p_host, jint p_window_id) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv || !p_env || !p_host) {
		return false;
	}
	WindowData *wd = srv->windows.getptr(static_cast<DisplayServerEnums::WindowID>(p_window_id));
	if (!wd || !wd->adapter) {
		return false;
	}
	bool raised = false;
	// Drain the whole queue under lock, then raise every entry after releasing it --
	// accesskit_android_queued_events_raise re-enters JNI (see WindowData::
	// android_queued_events_queue's own comment for why this is a queue, not a
	// single slot), which must not happen while holding a lock a different thread
	// might need. A local LocalVector swap keeps the critical section trivial.
	LocalVector<accesskit_android_queued_events *> pending_tree_events;
	{
		MutexLock events_lock(*wd->android_events_mutex);
		pending_tree_events = wd->android_queued_events_queue;
		wd->android_queued_events_queue.clear();
	}
	for (accesskit_android_queued_events *tree_events : pending_tree_events) {
		accesskit_android_queued_events_raise(tree_events, p_env, p_host);
		raised = true;
	}
	accesskit_android_queued_events *action_events =
		wd->android_java_action_events->exchange(nullptr, std::memory_order_acq_rel);
	if (action_events) {
		accesskit_android_queued_events_raise(action_events, p_env, p_host);
		raised = true;
	}
	return raised;
}

// JNI: see WindowData::android_dirty_container_ids' own comment. Called from Java
// right after android_flush_events(); returns the ids collected since the last
// call (an empty array if none) and clears the set.
jintArray AccessibilityServerAccessKit::android_take_dirty_container_ids(JNIEnv *p_env, jint p_window_id) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv || !p_env) {
		return p_env ? p_env->NewIntArray(0) : nullptr;
	}
	WindowData *wd = srv->windows.getptr(static_cast<DisplayServerEnums::WindowID>(p_window_id));
	if (!wd) {
		return p_env->NewIntArray(0);
	}
	LocalVector<int32_t> ids;
	{
		MutexLock dirty_lock(*wd->android_events_mutex);
		ids.reserve(wd->android_dirty_container_ids.size());
		for (const int32_t &id : wd->android_dirty_container_ids) {
			ids.push_back(id);
		}
		wd->android_dirty_container_ids.clear();
	}
	jintArray result = p_env->NewIntArray((jsize)ids.size());
	if (!ids.is_empty()) {
		p_env->SetIntArrayRegion(result, 0, (jsize)ids.size(), reinterpret_cast<const jint *>(ids.ptr()));
	}
	return result;
}

// JNI: Set viewIdResourceName on a node info based on Control.accessibility_id.
// All local references are properly deleted on every path to avoid JNI
// local-ref table exhaustion.
void AccessibilityServerAccessKit::android_set_node_view_id_resource_name(JNIEnv *p_env, jobject p_host, jobject p_node_info,
		jint p_node_id, jint p_window_id) {
	AccessibilityServerAccessKit *srv = static_cast<AccessibilityServerAccessKit *>(get_singleton());
	if (!srv || !p_env || !p_host || !p_node_info) {
		return;
	}
	WindowData *wd = srv->windows.getptr(static_cast<DisplayServerEnums::WindowID>(p_window_id));
	if (!wd) {
		return;
	}
	// The adapter returns platform node IDs assigned during tree construction.
	// Do not apply a +1 offset fallback: it aliases dynamic dialog roots to
	// the next static control, breaking stable-ID resolution for dialogs.
	RID rid;
	{
		MutexLock lock(*wd->android_id_mutex);
		const RID *mapped_rid = wd->android_rids.getptr(p_node_id);
		if (!mapped_rid) {
			return;
		}
		rid = *mapped_rid;
	}
	AccessibilityElement *ae = srv->rid_owner.get_or_null(rid);
	if (!ae || ae->accessibility_id.is_empty()) {
		return;
	}
	const String &accessibility_id = ae->accessibility_id;
	// Validate accessibility_id as a valid Android resource ID name.
	// Resource ID names must match [a-z][a-z0-9_]*.
	if (!is_valid_android_resource_id(accessibility_id)) {
		return; // Invalid resource ID name.
	}
	// All local refs tracked and deleted at the end to prevent leaks
	// on every error path in the nested chain.
	jclass host_class = p_env->GetObjectClass(p_host);
		jmethodID get_context_method = p_env->GetMethodID(host_class, "getContext", "()Landroid/content/Context;");
		if (get_context_method) {
			jobject context = p_env->CallObjectMethod(p_host, get_context_method);
			if (context) {
				jclass context_class = p_env->GetObjectClass(context);
				jmethodID get_package_method = p_env->GetMethodID(context_class, "getPackageName", "()Ljava/lang/String;");
				if (get_package_method) {
					jstring package_name = (jstring)p_env->CallObjectMethod(context, get_package_method);
					if (package_name) {
						const char *package_chars = p_env->GetStringUTFChars(package_name, nullptr);
						if (package_chars) {
							const String view_id_resource_name = String::utf8(package_chars) + ":id/" + accessibility_id;
							p_env->ReleaseStringUTFChars(package_name, package_chars);
							jclass node_info_class = p_env->GetObjectClass(p_node_info);
							jmethodID set_view_id_method = p_env->GetMethodID(node_info_class, "setViewIdResourceName", "(Ljava/lang/String;)V");
							if (set_view_id_method) {
								jstring resource_name = p_env->NewStringUTF(view_id_resource_name.utf8().ptr());
								if (resource_name) {
									p_env->CallVoidMethod(p_node_info, set_view_id_method, resource_name);
									p_env->DeleteLocalRef(resource_name);
								}
							}
							p_env->DeleteLocalRef(node_info_class);
						}
						p_env->DeleteLocalRef(package_name);
					}
				}
				p_env->DeleteLocalRef(context_class);
				p_env->DeleteLocalRef(context);
			}
		}
		p_env->DeleteLocalRef(host_class);
	}
#endif // ANDROID_ENABLED

#endif // ACCESSKIT_ENABLED

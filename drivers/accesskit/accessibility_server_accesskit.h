/**************************************************************************/
/*  accessibility_server_accesskit.h                                      */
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

#pragma once

#ifdef ACCESSKIT_ENABLED

#include "core/os/mutex.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid_owner.h"
#include "core/templates/safe_refcount.h"
#include "servers/display/accessibility_server.h"

#include <accesskit.h>

#ifdef ANDROID_ENABLED
#include <jni.h>
#endif

class AccessibilityServerAccessKit : public AccessibilityServer {
	GDSOFTCLASS(AccessibilityServerAccessKit, AccessibilityServer);

	static AccessibilityServer *create_func(Error &r_error);

	struct AccessibilityElement {
		HashMap<accesskit_action, Callable> actions;

		DisplayServerEnums::WindowID window_id = DisplayServerEnums::INVALID_WINDOW_ID;
		RID parent;
		LocalVector<RID> children;
		Vector3i run;
		Variant meta;
		String name;
		String name_extra_info;
		String accessibility_id;
		Variant value;
		int64_t flags = 0;

		accesskit_role role = ACCESSKIT_ROLE_UNKNOWN;
		accesskit_node *node = nullptr;
		// True once this element's node has been pushed to AccessKit (since the adapter last
		// activated): it is in AccessKit's tree, and a parent can list its id without re-sending
		// it. `node == nullptr` alone cannot tell "never built" from "already pushed" (see below).
		bool pushed = false;

		// Food Forest postmortem (task 0295, 2026-09-09): accesskit_tree_update_push_node
		// consumes the node it's given (ownership transfers to AccessKit), so callers
		// correctly null `node` right after a successful push. But _ensure_node's only
		// signal for "does this need building" is `!node` -- indistinguishable from
		// "never built at all". If an element built once by create_sub_text_edit_elements
		// (a synthetic text-run that, unlike an ordinary Control, never re-describes
		// itself on every NOTIFICATION_ACCESSIBILITY_UPDATE pass) is ever re-queued for a
		// later pass, _ensure_node rebuilds a bare node with only the label re-applied --
		// silently dropping value/character metadata, which accesskit_consumer's own
		// text-position math (text.rs) unconditionally unwraps. Reliably reproduced this
		// crashing the whole process the moment anything needed that position. Cache what
		// a rebuilt text-run needs to stay valid, the same way `name`/`accessibility_id`
		// are already cached and re-applied as `label` below.
		bool text_run_data_cached = false;
		String text_run_cached_value;
		Vector<uint8_t> text_run_cached_char_lengths;
		Vector<float> text_run_cached_char_positions;
		Vector<float> text_run_cached_char_widths;
	};
	mutable RID_PtrOwner<AccessibilityElement> rid_owner{ 65536, 1048576 };
	// Set by the adapter's (de)activation callbacks, which may run off the main thread; the next
	// tree build (main thread) clears every element's `pushed` flag.
	SafeFlag forget_pushed_pending;
	void _forget_pushed();

	struct WindowData {
		// Adapter.
#ifdef WINDOWS_ENABLED
		accesskit_windows_subclassing_adapter *adapter = nullptr;
#endif
#ifdef MACOS_ENABLED
		accesskit_macos_subclassing_adapter *adapter = nullptr;
#endif
#ifdef LINUXBSD_ENABLED
		accesskit_unix_adapter *adapter = nullptr;
#endif

		RID root_id;
		bool initial_update_completed = false;
		HashSet<RID> update;
		// The focus the adapter last received, and whether this pass's node changes are still to go
		// out after a focus move that was sent on its own (see _accessibility_build_tree_update).
		accesskit_node_id last_sent_focus = 0;
		bool has_last_sent_focus = false;
		bool nodes_pending_after_focus = false;
		Callable activate;
		Callable deactivate;
		bool activated = false;
	#ifdef ANDROID_ENABLED
		accesskit_android_adapter *adapter = nullptr;
		// Android virtual-view IDs are signed 32-bit values, while Godot RIDs
		// encode their owner in the upper bits. Keep a per-window stable mapping
		// instead of truncating RIDs at the JNI boundary.
		//
		// Unlike every other cross-thread field in this struct, these two maps are
		// genuinely read AND written from both threads -- the engine thread inserts
		// new entries in _platform_node_id() while building a tree update, and the
		// UI thread reads them synchronously in every JNI entry point
		// (android_create_accessibility_node_info/_find_focus/_perform_action) to
		// translate a platform id back to a RID before that entry point can even
		// check whether the id is still live. That doesn't fit the atomic-handoff
		// pattern the rest of this struct uses (there is no single "complete
		// snapshot" moment to hand off -- either side can need to resolve an id at
		// any time), so it gets its own mutex instead. Confirmed live (2026-09-08,
		// task 0295/Food Forest postmortem): unguarded concurrent access here
		// produced a real, if narrow-timing-window, AccessKit TreeUpdate validation
		// panic ("nodes include N children ids which are neither in the current
		// tree nor... this update") -- reproduced deterministically across many
		// runs, then stopped reproducing across further runs once diagnostic
		// logging (incidentally adding I/O-induced thread yields) shifted the
		// interleaving, which is the signature of an unsynchronized data race, not
		// a logic bug in the tree-update construction itself.
		// Pointer, not a value member: WindowData lives in a HashMap<WindowID,
		// WindowData> (this file's `windows`), which needs WindowData to stay
		// copyable/movable the way the std::atomic<T *> fields just above already
		// forced it to be. A Mutex isn't (its underlying std::recursive_mutex has
		// an explicitly deleted copy constructor), so it gets the same
		// memnew/memdelete-at-window-create/destroy treatment as those atomics.
		Mutex *android_id_mutex = nullptr;
		HashMap<RID, int32_t> android_virtual_ids;
		HashMap<int32_t, RID> android_rids;
		int32_t android_next_virtual_id = 2; // Virtual ID 0 is reserved; the window root is 1.
		// Tree-update events: produced by the engine thread in update_if_active(),
		// drained and raised by the Java bridge in android_flush_events().
		//
		// A real FIFO queue, not a single atomic slot -- Task 0295 postmortem
		// (Food Forest, 2026-09-09): the previous single-slot std::atomic exchange
		// silently DROPPED (never raised, never freed -- accesskit_android_queued_
		// events has no free function, only _raise consumes it) any batch still
		// pending when a newer one arrived before the Java-side flush timer caught
		// up. accesskit_android_queued_events_raise is what actually tells Android
		// "the tree changed, re-query" -- a dropped batch's tree DATA was still
		// correctly built and present in AccessKit's own internal adapter state
        // (confirmed live: engine-side tracing showed every node correctly declared
		// every time), but the NOTIFICATION that would make Android re-walk the
		// tree and discover it was gone. Reproduced concretely on a login->register
		// screen swap: two update_if_active passes landed 20ms apart (well inside
		// one throttled flush interval); the first batch -- the one whose raise
		// would have told Android the login screen's old children were replaced by
		// the register screen's new ones -- was silently dropped, and Android's
		// AccessibilityNodePrefetcher kept re-querying the old (now-freed) ids
		// forever, never discovering the new (correctly built) tree at all.
		// android_events_mutex guards this vector; the engine thread appends under
		// lock in update_if_active(), the UI thread drains the whole thing under
		// lock (swapping in an empty vector, raising every entry after releasing
		// the lock -- raising is not itself safe to hold this lock across, it
		// re-enters JNI) in android_flush_events().
		Mutex *android_events_mutex = nullptr;
		LocalVector<accesskit_android_queued_events *> android_queued_events_queue;
		// Task 0295 postmortem continued (Food Forest, 2026-09-09): every id
		// whose ae->children gained a genuinely-new entry during the current
		// engine-thread pass (i.e. _ensure_node had to build that child's node
		// this pass -- see _accessibility_build_tree_update's and
		// window_initial_populate's own worklists). AccessKit's own Android
		// adapter (confirmed via its upstream Rust source,
		// adapters/android/src/adapter.rs's enqueue_window_content_changed) always
		// raises TYPE_WINDOW_CONTENT_CHANGED scoped to HOST_VIEW_ID (-1), a
		// synthetic wrapper root whose own reported children never change across
		// an ordinary screen swap -- so Android's client never gets a reason to
		// re-walk anything below it, no matter how much of the real tree changed.
		// A single extra event scoped to our own window root (virtual id 1) was
		// tried and made no observed difference either: that node's own children
		// (top-level screens) may be equally static, with the real structural
		// change further down (confirmed: VBoxContainer, not the window root,
		// is what actually calls update_add_child for new fields). Recording
		// every such parent here lets android_flush_events() report them to Java
		// so it can fire one precisely-targeted event per dirty parent instead of
		// guessing at a single fixed id. Guarded by android_events_mutex (shared
		// with the events queue above -- both are drained together on flush, no
		// need for a second lock).
		HashSet<int32_t> android_dirty_container_ids;
		// Action-result events: owned by the Java UI thread, written in
		// android_perform_action()/android_hover_event() and flushed in
		// android_flush_events().  The engine thread never touches this
		// field — it exists only so that action-result events are not
		// accidentally overwritten by update_if_active()'s exchange.
		std::atomic<accesskit_android_queued_events *> *android_java_action_events = nullptr;
		// The complete initial tree is built on the engine thread, then handed
		// to the Android adapter exactly once from its UI-thread activation
		// callback. The callback must never inspect WindowData::update or nodes.
		std::atomic<accesskit_tree_update *> *android_initial_tree_update = nullptr;
		bool android_initial_population_deferred = false;
#endif
	};

	RID focus;

	HashMap<DisplayServerEnums::WindowID, WindowData> windows;

	HashMap<AccessibilityServerEnums::AccessibilityRole, accesskit_role> role_map;
	HashMap<AccessibilityServerEnums::AccessibilityAction, accesskit_action> action_map;

	_FORCE_INLINE_ accesskit_role _accessibility_role(AccessibilityServerEnums::AccessibilityRole p_role) const;
	_FORCE_INLINE_ accesskit_action _accessibility_action(AccessibilityServerEnums::AccessibilityAction p_action) const;
	accesskit_node_id _platform_node_id(WindowData *p_wd, const RID &p_rid);

	void _free_recursive(WindowData *p_wd, const RID &p_id);
	_FORCE_INLINE_ void _ensure_node(const RID &p_id, AccessibilityElement *p_ae);

	static void _accessibility_action_callback(struct accesskit_action_request *p_request, void *p_user_data);
	static accesskit_tree_update *_accessibility_initial_tree_update_callback(void *p_user_data);
	static void _accessibility_deactivation_callback(void *p_user_data);
	static accesskit_tree_update *_accessibility_build_tree_update(void *p_user_data);

#ifdef ANDROID_ENABLED
	static accesskit_tree_update *_android_activation_handler(void *p_user_data);
	static void _android_action_handler(struct accesskit_action_request *p_request,
		void *p_user_data);
#endif

	bool in_accessibility_update = false;
	// Set for the second build of a split update: the first already processed the scene.
	bool build_nodes_only = false;
	Callable update_cb;

public:
	bool is_supported() const override { return true; }

	bool window_create(DisplayServerEnums::WindowID p_window_id, void *p_handle) override;
	void window_destroy(DisplayServerEnums::WindowID p_window_id) override;

	RID create_element(DisplayServerEnums::WindowID p_window_id, AccessibilityServerEnums::AccessibilityRole p_role) override;
	RID create_sub_element(const RID &p_parent_rid, AccessibilityServerEnums::AccessibilityRole p_role, int p_insert_pos = -1) override;
	virtual RID create_sub_text_edit_elements(const RID &p_parent_rid, const RID &p_shaped_text, float p_min_height, int p_insert_pos = -1, bool p_is_last_line = false) override;
	bool has_element(const RID &p_id) const override;
	void free_element(const RID &p_id) override;

	void element_set_meta(const RID &p_id, const Variant &p_meta) override;
	Variant element_get_meta(const RID &p_id) const override;

	void update_if_active(const Callable &p_callable) override;

	void update_set_focus(const RID &p_id) override;
	RID get_window_root(DisplayServerEnums::WindowID p_window_id) const override;

	void set_window_rect(DisplayServerEnums::WindowID p_window_id, const Rect2 &p_rect_out, const Rect2 &p_rect_in) override;
	void set_window_focused(DisplayServerEnums::WindowID p_window_id, bool p_focused) override;
	void set_window_callbacks(DisplayServerEnums::WindowID p_window_id, const Callable &p_activate_callable, const Callable &p_deativate_callable) override;
	void window_activation_completed(DisplayServerEnums::WindowID p_window_id) override;
	void window_deactivation_completed(DisplayServerEnums::WindowID p_window_id) override;
	void window_initial_populate(DisplayServerEnums::WindowID p_window_id) override;

	void update_set_role(const RID &p_id, AccessibilityServerEnums::AccessibilityRole p_role) override;
	void update_set_name(const RID &p_id, const String &p_name) override;
	void update_set_braille_label(const RID &p_id, const String &p_name) override;
	void update_set_braille_role_description(const RID &p_id, const String &p_description) override;
	void update_set_extra_info(const RID &p_id, const String &p_name_extra_info) override;
	void update_set_accessibility_id(const RID &p_id, const String &p_id_name) override;
	void update_set_description(const RID &p_id, const String &p_description) override;
	void update_set_value(const RID &p_id, const String &p_value) override;
	void update_set_tooltip(const RID &p_id, const String &p_tooltip) override;
	void update_set_bounds(const RID &p_id, const Rect2 &p_rect) override;
	void update_set_transform(const RID &p_id, const Transform2D &p_transform) override;
	void update_add_child(const RID &p_id, const RID &p_child_id) override;
	void update_add_related_controls(const RID &p_id, const RID &p_related_id) override;
	void update_add_related_details(const RID &p_id, const RID &p_related_id) override;
	void update_add_related_described_by(const RID &p_id, const RID &p_related_id) override;
	void update_add_related_flow_to(const RID &p_id, const RID &p_related_id) override;
	void update_add_related_labeled_by(const RID &p_id, const RID &p_related_id) override;
	void update_add_related_radio_group(const RID &p_id, const RID &p_related_id) override;
	void update_set_active_descendant(const RID &p_id, const RID &p_other_id) override;
	void update_set_next_on_line(const RID &p_id, const RID &p_other_id) override;
	void update_set_previous_on_line(const RID &p_id, const RID &p_other_id) override;
	void update_set_member_of(const RID &p_id, const RID &p_group_id) override;
	void update_set_in_page_link_target(const RID &p_id, const RID &p_other_id) override;
	void update_set_error_message(const RID &p_id, const RID &p_other_id) override;
	void update_set_live(const RID &p_id, AccessibilityServerEnums::AccessibilityLiveMode p_live) override;
	void update_add_action(const RID &p_id, AccessibilityServerEnums::AccessibilityAction p_action, const Callable &p_callable) override;
	void update_add_custom_action(const RID &p_id, int p_action_id, const String &p_action_description) override;
	void update_set_table_row_count(const RID &p_id, int p_count) override;
	void update_set_table_column_count(const RID &p_id, int p_count) override;
	void update_set_table_row_index(const RID &p_id, int p_index) override;
	void update_set_table_column_index(const RID &p_id, int p_index) override;
	void update_set_table_cell_position(const RID &p_id, int p_row_index, int p_column_index) override;
	void update_set_table_cell_span(const RID &p_id, int p_row_span, int p_column_span) override;
	void update_set_list_item_count(const RID &p_id, int p_size) override;
	void update_set_list_item_index(const RID &p_id, int p_index) override;
	void update_set_list_item_level(const RID &p_id, int p_level) override;
	void update_set_list_item_selected(const RID &p_id, bool p_selected) override;
	void update_set_list_item_expanded(const RID &p_id, bool p_expanded) override;
	void update_set_popup_type(const RID &p_id, AccessibilityServerEnums::AccessibilityPopupType p_popup) override;
	void update_set_checked(const RID &p_id, bool p_checekd) override;
	void update_set_num_value(const RID &p_id, double p_position) override;
	void update_set_num_range(const RID &p_id, double p_min, double p_max) override;
	void update_set_num_step(const RID &p_id, double p_step) override;
	void update_set_num_jump(const RID &p_id, double p_jump) override;
	void update_set_scroll_x(const RID &p_id, double p_position) override;
	void update_set_scroll_x_range(const RID &p_id, double p_min, double p_max) override;
	void update_set_scroll_y(const RID &p_id, double p_position) override;
	void update_set_scroll_y_range(const RID &p_id, double p_min, double p_max) override;
	void update_set_text_decorations(const RID &p_id, bool p_underline, bool p_strikethrough, bool p_overline, const Color &p_color) override;
	void update_set_text_align(const RID &p_id, HorizontalAlignment p_align) override;
	void update_set_text_selection(const RID &p_id, const RID &p_text_start_id, int p_start_char, const RID &p_text_end_id, int p_end_char) override;
	void update_set_flag(const RID &p_id, AccessibilityServerEnums::AccessibilityFlags p_flag, bool p_value) override;
	void update_set_classname(const RID &p_id, const String &p_classname) override;
	void update_set_placeholder(const RID &p_id, const String &p_placeholder) override;
	void update_set_language(const RID &p_id, const String &p_language) override;
	void update_set_text_orientation(const RID &p_id, bool p_vertical) override;
	void update_set_list_orientation(const RID &p_id, bool p_vertical) override;
	void update_set_shortcut(const RID &p_id, const String &p_shortcut) override;
	void update_set_url(const RID &p_id, const String &p_url) override;
	void update_set_role_description(const RID &p_id, const String &p_description) override;
	void update_set_state_description(const RID &p_id, const String &p_description) override;
	void update_set_color_value(const RID &p_id, const Color &p_color) override;
	void update_set_background_color(const RID &p_id, const Color &p_color) override;
	void update_set_foreground_color(const RID &p_id, const Color &p_color) override;

#ifdef ANDROID_ENABLED
	// JNI-facing operations exposed to the Android bridge.
	static jobject android_create_accessibility_node_info(JNIEnv *p_env, jobject p_host, jint p_node_id, jint p_window_id);
	static jobject android_find_focus(JNIEnv *p_env, jobject p_host, jint p_focus_type, jint p_window_id);
	static void android_perform_action(JNIEnv *p_env, jobject p_host, jint p_node_id, jint p_android_action, jobject p_android_args, jint p_window_id);
	static bool android_perform_set_text_action(JNIEnv *p_env, jobject p_host, jint p_node_id, jstring p_text, jint p_window_id);
	static void android_hover_event(JNIEnv *p_env, jobject p_host, jint p_action, jfloat p_x, jfloat p_y, jint p_window_id);
	static bool android_flush_events(JNIEnv *p_env, jobject p_host, jint p_window_id);
	// Task 0295 postmortem continued (Food Forest, 2026-09-09): see WindowData::
	// android_dirty_container_ids' own comment. Returns the ids collected since
	// the last call (an empty array if none), clearing the set. Called from Java
	// right after android_flush_events() so it can fire one targeted
	// TYPE_WINDOW_CONTENT_CHANGED per id -- AccessKit's own event, always scoped
	// to HOST_VIEW_ID, isn't enough on its own (confirmed live).
	static jintArray android_take_dirty_container_ids(JNIEnv *p_env, jint p_window_id);
	static void android_set_node_view_id_resource_name(JNIEnv *p_env, jobject p_host, jobject p_node_info, jint p_node_id, jint p_window_id);
#endif

	static void register_create_func();

	AccessibilityServerAccessKit();
	~AccessibilityServerAccessKit();

private:
	static void _node_recursive_queue_accessibility_update(class Node *p_node);
};

#endif // ACCESSKIT_ENABLED

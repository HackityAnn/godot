# AccessKit Android Rust patches (Food Forest task 0295, 2026-09-09)

`bin/build_deps/accesskit/lib/android/x86_64/static/libaccesskit.a` — the static lib
`platform/android/detect.py` links against for `accesskit=yes` Android builds — is normally
just AccessKit's own upstream prebuilt `accesskit-c` release, unmodified. As of this
postmortem it is instead built from the patched sources in this directory, because two real
crashes traced back to the vendored Rust code itself, not anything in our own C++ driver.
`bin/` is gitignored (matches this repo's existing convention for all prebuilt engine
dependencies), so the compiled `.a` isn't tracked -- this directory exists so the patch is
reproducible instead of only living in a deployed binary nobody can trace back to source.

## What's patched, and why

Both patches are diagnostic-first: each was applied together with a custom panic hook
(`accesskit-c/src/android.rs`, `install_diag_panic_hook`) that writes the exact file:line and
payload of any Rust panic into the crash's own `Abort message` field via
`android_set_abort_message` -- that's what actually let these get root-caused precisely,
rather than guessed at. The hook is diagnostic scaffolding, harmless to leave in (same
behavior otherwise, just better crash messages), and left in place.

1. **`accesskit_android/src/event.rs`** -- `new_event`/`send_completed_event` unconditionally
   `.unwrap()`ed every JNI call, including `AccessibilityManager.sendAccessibilityEvent`, which
   has a hard API contract: it throws `IllegalStateException("Accessibility off. Did you
   forget to check that?")` when accessibility isn't currently enabled. UiAutomator/Maestro
   connect via the transient `UiAutomation` API rather than a bound `AccessibilityService`
   (confirmed live: `dumpsys accessibility` shows no registered service even mid-test), so the
   system's enabled flag toggles on/off around each individual query rather than staying
   continuously on -- and our own event flush (reactive + a 200ms periodic timer, see
   `GodotAccessibilityBridge.java`) could land in the gap right after it toggled off,
   reliably crashing the whole app on the login->register screen swap. The actual production
   fix for this lives on the Java side (`GodotAccessibilityBridge.flushEvents()` now checks
   `AccessibilityManager.isEnabled()` before calling into any of this); this crate's own
   `.unwrap()` calls were left as diagnostics (`jni_unwrap()`, printing which call and the
   real Java exception via `ExceptionDescribe` before still panicking) since the Java-side
   guard is the one that actually stops it from happening at all.

2. **`accesskit_consumer/src/tree.rs`** -- `process_changes()`'s several `.unwrap()`s were
   replaced with `.unwrap_or_else(|| panic!(...))` carrying full diagnostic detail (id, map
   sizes, contains_key), and `traverse_unreachable`'s own `nodes.remove(&id).unwrap()` was
   changed to the same `let Some(node) = nodes.remove(&id) else { continue }` pattern its
   sibling function `traverse_subtree`, right below it in the same file, already uses for the
   identical "this id can legitimately already be gone" case. Investigated as a real, still
   plausible latent bug (a node reachable via more than one now-stale parent edge in a single
   update -- exactly the shape a full-tree screen swap produces) but never actually confirmed
   as the live crash's own trigger; kept as a defensive fix since it exactly matches an
   existing, already-accepted pattern in the same file. `text.rs`'s
   `to_global_usv_index`/`to_global_utf16_index` also got the same diagnostic treatment
   (`.unwrap_or_else` dumping every `text_runs()` entry's id/role/has_value before panicking)
   -- this is what actually pinned the live crash down to a text-run node with no value, which
   turned out to be a bug in our OWN C++ driver, not this crate (see below). Left in place
   since it's a strict improvement over a bare `.unwrap()` regardless.

## The actual root cause (fixed in our own C++, not here)

The real, confirmed bug was in `drivers/accesskit/accessibility_server_accesskit.cpp`:
`accesskit_tree_update_push_node()` consumes the node it's given (ownership transfers to
AccessKit), so our code correctly nulls `AccessibilityElement::node` after a successful push.
`_ensure_node()`'s only signal for "does this need building" was `!node` -- indistinguishable
from "never built at all". A synthetic text-run element built once by
`create_sub_text_edit_elements` (which, unlike an ordinary Control, never re-describes itself
on every `NOTIFICATION_ACCESSIBILITY_UPDATE` pass) that got re-queued for a later pass was
silently rebuilt bare, with only its label re-applied -- permanently losing its value, which
is exactly what `text.rs`'s own unwrap above is unwrapping. Fixed by caching what a text-run
needs (value + character metadata) on `AccessibilityElement` itself and having `_ensure_node`
restore it on rebuild, mirroring how `label` was already handled. See that file's own comments
(search `task 0295`) for the full detail. This is why this directory's own Rust patches did
NOT end up being what actually fixed the crash -- they're kept because the diagnostic
improvements are real and the `traverse_unreachable` fix is a legitimate, if unconfirmed,
latent-bug fix, not because they were the live culprit.

## How to rebuild `libaccesskit.a` from this directory

Requires a Rust toolchain with the `x86_64-linux-android`/`aarch64-linux-android` targets
installed (`rustup target add ...`) and an Android NDK (r29 confirmed working; set `CC`/`AR`/
linker via `.cargo/config.toml`'s `[target.x86_64-linux-android]` section, or per env vars,
pointing at the NDK's `toolchains/llvm/prebuilt/linux-x86_64/bin/x86_64-linux-android24-clang`
and `llvm-ar`). From `accesskit-c/`:

```
cargo build --release --target x86_64-linux-android
# output: target/x86_64-linux-android/release/libaccesskit.a
```

Copy that to `bin/build_deps/accesskit/lib/android/x86_64/static/libaccesskit.a`, then a
normal `scons platform=android target=template_debug arch=x86_64 accesskit=yes` picks it up.
`accesskit-c/Cargo.toml`'s own `[patch.crates-io]` section is what redirects the normal
crates.io `accesskit_android`/`accesskit_consumer` dependencies to the patched sources in
`../accesskit_android` and `../accesskit_consumer` (siblings of `accesskit-c/` in this same
directory) instead of the stock crates.

**Known gap, not yet done:** only `x86_64` has been rebuilt and tested (matches this whole
task's own emulator-only testing scope). `arm64-v8a` -- real devices -- still uses the
original, unpatched `libaccesskit.a`. Rebuilding for `aarch64-linux-android` with the same
`cargo build --release --target aarch64-linux-android` should produce it, once cross-toolchain
env vars are pointed at the NDK's `aarch64-linux-android24-clang` instead, but this has not
been done or tested.

## Linux: `accesskit_atspi_common` scroll-reveal patch (world-farmer task 0700, 2026-12-16)

`bin/build_deps/accesskit/lib/linux/x86_64/static/libaccesskit.a` is now ALSO built from this
directory (it was AccessKit's upstream prebuilt; that file is kept beside it as
`libaccesskit.a.upstream-0.23-bak-2026-12-16` for rollback), because of a bug in the AT-SPI
adapter (`accesskit_atspi_common/src/adapter.rs`, unfixed upstream as of 0.21.2):

- `common_filter` excludes the subtree of a node lying outside a `clips_children` parent (Godot
  sets that flag for every Control with `clip_contents`, e.g. a ScrollContainer), unless a
  neighbouring sibling is inside it.
- The adapter re-evaluates a node's filter only in `node_updated`, i.e. only when that node's
  own data changed. Scrolling changes only the scrolled content node, never its descendants.
- So a control that started below a scroll view's fold was never registered on D-Bus once
  scrolled into view: listed under its parent (child lookups filter live) but every call on it
  answered `Unknown object`. AT-SPI clients (the e2e runner, screen readers) could not see it.
  Seen on world-farmer's Settings page (Effects stepper) and tile sheet (strip rows).

The patch: when an updated node's transform, bounds or clips flag changed, `recheck_descendants`
walks its subtree and applies the same add/remove the adapter applies to an updated node whose
filter result changed.

Build (Linux host, no cross toolchain needed):

```
cd misc/accesskit_android_patches/accesskit-c
cargo build --release --target x86_64-unknown-linux-gnu
cp target/x86_64-unknown-linux-gnu/release/libaccesskit.a ../../../bin/build_deps/accesskit/lib/linux/x86_64/static/
cd ../../.. && scons platform=linuxbsd target=template_debug && scons platform=linuxbsd target=template_release
```

This build also carries the patched `accesskit_consumer` above (diagnostic panics only).

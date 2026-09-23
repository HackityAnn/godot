#!/usr/bin/env sh
# Verify local Android build inputs. This script intentionally performs no setup,
# downloads, or source-tree writes, so it is safe for CI and agent preflight use.
# Each check records its own failure so users receive the full prerequisite
# report in one run; do not use `set -e`, which could stop that aggregation.
set -u

if [ "${1:-}" != "--check-only" ] || [ "$#" -ne 1 ]; then
	printf '%s\n' "usage: $0 --check-only" >&2
	exit 64
fi

# Resolve checkout-owned prerequisites from this script rather than the
# caller's current directory. Explicit environment overrides retain their
# documented caller-relative behavior.
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
checkout_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)

missing=0
require_command() {
	if ! command -v "$1" >/dev/null 2>&1; then
		printf '%s\n' "missing required command: $1" >&2
		missing=1
	fi
}

require_directory() {
	if [ ! -d "$1" ]; then
		printf '%s\n' "missing required directory: $1" >&2
		missing=1
	fi
}

require_file() {
	if [ ! -f "$1" ]; then
		printf '%s\n' "missing required file: $1" >&2
		missing=1
	fi
}

require_command java
require_command javac

# Android Gradle in this checkout requires Java 17. Check the runtime used by
# Gradle as well as javac, which distinguishes a full JDK from a runtime-only
# Java installation.
require_java_17() {
	local java_version java_major
	java_version=$($1 -version 2>&1 || true)
	java_major=$(printf '%s\n' "$java_version" | sed -n 's/[^0-9]*\([0-9][0-9]*\).*/\1/p' | head -n 1)
	if [ -z "$java_major" ] || [ "$java_major" -lt 17 ]; then
		printf '%s\n' "Java 17 or newer is required for $1 (found: $java_version)." >&2
		missing=1
	fi
}

if command -v java >/dev/null 2>&1; then
	require_java_17 java
fi
if command -v javac >/dev/null 2>&1; then
	require_java_17 javac
fi

# A checkout-local tooling environment is supported so a reproducible checkout
# does not depend on the caller having installed SCons globally. Prefer a
# globally configured executable when available, then use the bundled console
# script or Python module.
if [ -n "${SCONS:-}" ]; then
	if [ ! -x "$SCONS" ]; then
		printf '%s\n' "missing required SCons executable from SCONS: $SCONS" >&2
		missing=1
	fi
elif command -v scons >/dev/null 2>&1; then
	:
elif [ -x "$checkout_dir/.tooling-venv/bin/scons" ]; then
	:
elif [ -x "$checkout_dir/.tooling-venv/bin/python" ] && "$checkout_dir/.tooling-venv/bin/python" -c 'import SCons' >/dev/null 2>&1; then
	:
else
	printf '%s\n' "missing required command: scons (set SCONS, install it, or provide SCons through .tooling-venv)" >&2
	missing=1
fi

sdk_root=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}
# Android Studio's default Linux install location is useful for a local
# check-only invocation, where there is no way for this child process to
# export ANDROID_HOME back to the caller. Builds still require ANDROID_HOME,
# as Godot's Android SCons platform reads that variable directly.
if [ -z "$sdk_root" ] && [ -d "${HOME:-}/android-sdk" ]; then
	sdk_root=${HOME:-}/android-sdk
fi
if [ -z "$sdk_root" ]; then
	printf '%s\n' "missing Android SDK: set ANDROID_HOME or ANDROID_SDK_ROOT (or install it at \$HOME/android-sdk)" >&2
	missing=1
else
	if [ ! -d "$sdk_root" ]; then
		printf '%s\n' "missing Android SDK at $sdk_root: set ANDROID_HOME or ANDROID_SDK_ROOT to the SDK parent directory" >&2
		missing=1
	elif [ ! -d "$sdk_root/ndk/29.0.14206865" ]; then
		printf '%s\n' "missing NDK 29.0.14206865 under $sdk_root/ndk: install it via SDK Manager or place it at that path" >&2
		missing=1
	fi
fi

if [ "${ACCESSKIT_SDK_PATH+x}" = x ]; then
	accesskit_sdk=$ACCESSKIT_SDK_PATH
	if [ -z "$accesskit_sdk" ]; then
		printf '%s\n' "invalid ACCESSKIT_SDK_PATH: value must name an AccessKit SDK directory" >&2
		missing=1
	fi
else
	accesskit_sdk=$checkout_dir/bin/build_deps/accesskit
fi

if [ -n "${accesskit_sdk:-}" ]; then
	require_directory "$accesskit_sdk"
	require_file "$accesskit_sdk/include/accesskit.h"
	require_file "$accesskit_sdk/lib/android/arm64-v8a/static/libaccesskit.a"
	require_file "$accesskit_sdk/lib/android/x86_64/static/libaccesskit.a"
fi

if [ "$missing" -ne 0 ]; then
	printf '%s\n' "Android build preflight failed; install or configure the listed prerequisites." >&2
	exit 1
fi

printf '%s\n' "Android build preflight passed."

---
title: "0003 — AccessKit Android server adapter"
status: DONE
task_file: 0003-accesskit-android-server-adapter.md
findings_fixed:
  - "window_destroy passes nullptr for JNI context to accesskit_android_queued_events_raise"
  - "update_if_active dead code block + comment contradicts implementation"
  - "Potential memory leak — android_queued_events overwritten without free"
  - "_android_activation_handler ignores p_user_data for window specificity"
verification:
  command: "scons platform=android target=template_debug arch=x86_64 accesskit=yes -n"
  result: PASS
deliverables:
  - "drivers/accesskit/accessibility_server_accesskit.cpp — fixes + ANDROID_ENABLED implementation"
  - "drivers/accesskit/CHANGELOG-0003.md — reviewer findings log"
---

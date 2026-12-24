// SPDX-License-Identifier: GPL-3.0-only
// BOLT's counting needs a library with a start and an end function of its own.
__attribute__((visibility("default"), used)) void nimbus_dt_init(void) {}
__attribute__((visibility("default"), used)) void nimbus_dt_fini(void) {}

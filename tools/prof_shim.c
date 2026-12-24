// SPDX-License-Identifier: GPL-3.0-only
// Lets Kami-No-Shinden write out the counters of a counting core.
int __llvm_profile_write_file(void);
void __llvm_profile_reset_counters(void);
__attribute__((visibility("default"))) int nimbus_prof_flush(void) { return __llvm_profile_write_file(); }
__attribute__((visibility("default"))) void nimbus_prof_reset(void) { __llvm_profile_reset_counters(); }

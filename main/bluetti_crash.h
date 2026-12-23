// What crashed the firmware, kept in memory that survives the restart, for
// EVENTS.TXT: the message (e.g. of an assert), the task, and code addresses
// (scripts: riscv32-esp-elf-addr2line -pfiaC -e <version>.elf <addresses>).
#pragma once
void bluetti_crash_report(void (*line)(const char *));  // once at start-up; nothing if there was no crash

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
namespace mt7697 {
bool recovery_mode();
unsigned early_resets();
void boot_progress(uint32_t uptime_ms);
}

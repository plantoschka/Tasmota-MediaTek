// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace mt7697 {
// Borrow valid Network-owned strings only during synchronous BSP startup.
void stage_station(const char* ssid,const char* password);
bool finish_station_stage();
// Retain manager configuration in RAM, also used by the BSP's first init.
bool prepare_setup_ap(const char* ssid, const char* password, unsigned channel);
// Restore AP settings after set_opmode resets them. Does not reload settings.
bool apply_setup_ap();
}

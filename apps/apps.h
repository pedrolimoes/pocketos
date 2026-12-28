#pragma once
#include "pos/app.h"
#include "pos/link.h"
#include "ui/kit.h"

namespace pos {
// Each function registers one or more apps; register.cpp sets the home order.
void add_agent_hub();
void add_pc_connect();
void add_system_monitor();
void add_media_center();
void add_assistant();
void add_games();    // Game Center
void add_clock();    // clock, alarm, timer, stopwatch
void add_calculator();
void add_calendar();
void add_notes();
void add_flashlight();
void add_files();
void add_decks();    // data-driven control packages
void add_counter();  // sdk/examples, only with POS_SDK_EXAMPLES
void add_wifi_tools();
void add_system_info();
void add_device_manager();
void add_app_center();
void add_app_list();
void add_settings();
void add_setup();    // first-time setup, not listed

// Shared by every screen that needs a computer: builds the offline message and
// returns true when the link is not online.
bool offline_state(lv_obj_t *parent);
std::string make_pin_hash(const std::string &pin);
}  // namespace pos

#include "apps.h"

namespace pos {

// Home screen order.
void register_apps() {
    add_agent_hub();
    add_pc_connect();
    add_system_monitor();
    add_media_center();
    add_games();
    add_assistant();
    add_files();
    add_settings();
    add_app_list();
    add_clock();
    add_notes();
    add_calendar();
    add_calculator();
    add_decks();
    add_flashlight();
    add_wifi_tools();
    add_device_manager();
    add_system_info();
    add_app_center();
    add_setup();
#ifdef POS_SDK_EXAMPLES
    add_counter();
#endif
}

bool offline_state(lv_obj_t *parent) {
    if (link::state() == LinkState::Online) return false;
    if (!link::active())
        ui::empty_state(parent, ICON_LINK, "No computer yet", "Pair a computer that runs the PocketOS companion app.", "Add computer", [] { nav::open("devices"); });
    else if (link::state() == LinkState::Connecting) {
        lv_obj_t *c = ui::empty_state(parent, ICON_MONITOR, "Connecting", link::active()->name);
        ui::spinner(c, 28);
    } else
        ui::empty_state(parent, ICON_UNLINK, link::active()->name + " is offline", link::status_text(), "Try again", [] { link::reconnect(); });
    return true;
}

}  // namespace pos

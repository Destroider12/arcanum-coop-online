#ifndef ARCANUM_UI_SLEEP_UI_H_
#define ARCANUM_UI_SLEEP_UI_H_

#include "game/context.h"
#include "game/timeevent.h"

bool sleep_ui_init(GameInitInfo* init_info);
void sleep_ui_exit(void);
void sleep_ui_reset(void);
void sleep_ui_toggle(int64_t bed_obj);
void sleep_ui_close(void);
bool sleep_ui_is_active(void);
bool sleep_ui_process_callback(TimeEvent* timeevent);
bool sleep_ui_dev_until_healed(void);
bool sleep_ui_dev_press(int hours_value); /* t411u dev */
bool sleep_ui_coop_rest(bool until_healed); /* Coop Middle */

#endif /* ARCANUM_UI_SLEEP_UI_H_ */

// No upstream update feed for a G90 receiver.
#include "update_check.h"
void update_check_start(void) {}
void update_check_get_latest(char *out, int size) { if (out && size > 0) *out = 0; }
bool update_check_available(void) { return false; }
void update_check_get_asset_url(char *out, size_t size) { if (out && size) *out = 0; }
void update_check_now(void) {}
bool update_check_in_progress(void) { return false; }

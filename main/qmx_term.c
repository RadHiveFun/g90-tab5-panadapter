// The G90 bridge accepts CI-V only. Do not open a terminal on the CAT port.
#include "qmx_term.h"
#include <stdio.h>
bool qmx_term_open(void) { return false; }
void qmx_term_close(void) {}
bool qmx_term_is_open(void) { return false; }
bool qmx_term_left_in_menus(void) { return false; }
bool qmx_term_key_checked(const char *name, char *err, size_t n)
{
    if (err && n) snprintf(err, n, "No QMX terminal on G90");
    return false;
}
bool qmx_term_select(const char *label) { return false; }
const ansi_term_t *qmx_term_lock_screen(void) { return NULL; }
void qmx_term_unlock_screen(void) {}

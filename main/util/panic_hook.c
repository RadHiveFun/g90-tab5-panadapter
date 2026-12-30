// See panic_hook.h for why this exists and why it does NOT touch flash.

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_private/panic_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "riscv/rvruntime-frames.h"

#include "panic_hook.h"

static const char *TAG = "panic_hook";

#define PANIC_REC_MAGIC   0x514D5843u   // 'QMXC'
#define PANIC_REC_VERSION 1

// RTC no-init: kept across a warm reset, and NOT zeroed by the startup code.
// Every panic reset is warm, which is the whole basis of this mechanism.
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t uptime_ms;      // how far into the run it died - often the tell
    int32_t  core;
    uint32_t mepc;           // faulting PC: feed to addr2line
    uint32_t mtval;          // faulting address for a load/store fault
    uint32_t mcause;
    uint32_t ra;             // return address: one frame of caller context
    uint32_t sp;
    char     reason[40];     // e.g. "Load access fault", "abort()"
    char     desc[48];
    char     details[96];    // assert text / abort details, the most useful field
    char     task[20];
} panic_rec_t;

static RTC_NOINIT_ATTR panic_rec_t s_rec;

/* ---- T138 breadcrumb ------------------------------------------------------
 * A SECOND, independent RTC record. See panic_hook.h for why the one above
 * cannot cover a hardware-watchdog reset: the panic handler never runs, so
 * nothing written BY a handler exists to be found.
 *
 * Its own magic, so a stale crumb from an older build is ignored rather than
 * mis-read, and so "no crumb" is a real answer rather than an uninitialised
 * one on the first boot after a power cycle. */
#define CRUMB_REC_MAGIC    0x7C8B1380u
#define CRUMB_REC_VERSION  1u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t entered_ms;     // uptime when the stretch began
    uint8_t  core;
    char     site[24];
    char     task[16];
} crumb_rec_t;

static RTC_NOINIT_ATTR crumb_rec_t s_crumb;

/* Depth lives in ORDINARY RAM on purpose. It describes this boot only, and a
 * stale depth carried across a reset would be worse than useless - it would
 * suppress the very first crumb after the crash this exists to catch. */
static portMUX_TYPE s_crumb_mux = portMUX_INITIALIZER_UNLOCKED;
static int          s_crumb_depth;

/* Consumed at boot like the panic record, for the same reason. */
static crumb_rec_t s_prev_crumb;
static bool        s_prev_crumb_valid;

void panic_hook_crumb_enter(const char *site)
{
    /* Everything here must finish BEFORE the caller disables the cache, which
     * it does: this is called on the way in, from ordinary task context. The
     * record itself is RTC RAM, reachable with the cache off. */
    taskENTER_CRITICAL(&s_crumb_mux);
    if (s_crumb_depth++ == 0) {
        s_crumb.magic      = CRUMB_REC_MAGIC;
        s_crumb.version    = CRUMB_REC_VERSION;
        s_crumb.entered_ms = (uint32_t)(esp_timer_get_time() / 1000);
        s_crumb.core       = (uint8_t)xPortGetCoreID();
        size_t i = 0;
        if (site) while (i < sizeof(s_crumb.site) - 1 && site[i]) { s_crumb.site[i] = site[i]; i++; }
        s_crumb.site[i] = '\0';
        s_crumb.task[0] = '\0';
        TaskHandle_t t = xTaskGetCurrentTaskHandle();
        if (t) {
            const char *n = pcTaskGetName(t);
            size_t j = 0;
            if (n) while (j < sizeof(s_crumb.task) - 1 && n[j]) { s_crumb.task[j] = n[j]; j++; }
            s_crumb.task[j] = '\0';
        }
    }
    taskEXIT_CRITICAL(&s_crumb_mux);
}

void panic_hook_crumb_exit(void)
{
    taskENTER_CRITICAL(&s_crumb_mux);
    if (--s_crumb_depth <= 0) {
        s_crumb_depth = 0;
        s_crumb.magic = 0;      /* survived it */
    }
    taskEXIT_CRITICAL(&s_crumb_mux);
}

// Consumed into these at boot so the record can be cleared immediately - a
// second crash during start-up must not be able to overwrite the report we are
// about to print.
static panic_rec_t s_prev;
static bool        s_prev_valid;

// ---------------------------------------------------------------------------
// Panic context. Interrupts are off, the other core is halted, the cache may be
// disabled. Nothing here may allocate, take a lock, log, or touch flash.
// ---------------------------------------------------------------------------

// Bounded copy that tolerates a NULL or unmapped-looking source. A panic
// handler chasing a corrupt pointer would fault again and lose the report
// entirely, so anything outside the plausible address ranges is skipped.
static void IRAM_ATTR safe_copy(char *dst, size_t cap, const char *src)
{
    dst[0] = '\0';
    if (!src) return;
    uintptr_t a = (uintptr_t)src;
    // DROM/IROM/PSRAM/SRAM on the P4. A wild pointer is far likelier to be
    // small or 0xFFFF'FFFF-ish than to land inside one of these.
    if (a < 0x40000000u || a > 0x60000000u) {
        if (a < 0x4FF00000u || a > 0x50100000u) return;
    }
    size_t i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

void __real_esp_panic_handler(panic_info_t *info);

void __wrap_esp_panic_handler(panic_info_t *info)
{
    // Record first, then hand straight over. If anything below were to fault we
    // would lose the panic entirely, so the whole body is defensive and short.
    memset(&s_rec, 0, sizeof(s_rec));
    s_rec.magic     = PANIC_REC_MAGIC;
    s_rec.version   = PANIC_REC_VERSION;
    s_rec.uptime_ms = (uint32_t)(esp_timer_get_time() / 1000);

    if (info) {
        s_rec.core = info->core;
        safe_copy(s_rec.reason, sizeof(s_rec.reason), info->reason);
        safe_copy(s_rec.desc,   sizeof(s_rec.desc),   info->description);

        if (info->frame) {
            const RvExcFrame *f = (const RvExcFrame *)info->frame;
            s_rec.mepc   = (uint32_t)f->mepc;
            s_rec.mtval  = (uint32_t)f->mtval;
            s_rec.mcause = (uint32_t)f->mcause;
            s_rec.ra     = (uint32_t)f->ra;
            s_rec.sp     = (uint32_t)f->sp;
        }
        if (!s_rec.mepc && info->addr) {
            s_rec.mepc = (uint32_t)(uintptr_t)info->addr;
        }
    }

    // The assert string. This is the single most useful field - "assert failed:
    // xQueueSemaphoreTake queue.c:1709" names the bug outright.
    if (g_panic_abort && g_panic_abort_details) {
        safe_copy(s_rec.details, sizeof(s_rec.details), g_panic_abort_details);
    }

    // Which task died. pcTaskGetName() walks no lists and takes no lock for the
    // current TCB, so it is safe here; it is also exactly what identifies a
    // stack-protection fault.
    TaskHandle_t t = xTaskGetCurrentTaskHandle();
    if (t) safe_copy(s_rec.task, sizeof(s_rec.task), pcTaskGetName(t));

    __real_esp_panic_handler(info);
}

// ---------------------------------------------------------------------------
// Next boot.
// ---------------------------------------------------------------------------

bool panic_hook_previous_was_crash(void)
{
    return s_prev_valid;
}

void panic_hook_report_previous(void)
{
    if (s_rec.magic == PANIC_REC_MAGIC && s_rec.version == PANIC_REC_VERSION) {
        s_prev = s_rec;
        s_prev_valid = true;
    }
    // Clear before printing, not after: a crash while reporting must not leave
    // a record that reports itself forever.
    s_rec.magic = 0;

    if (!s_prev_valid) return;

    const panic_rec_t *r = &s_prev;
    ESP_LOGE(TAG, "=== THE PREVIOUS BOOT CRASHED - recovered from RTC memory ===");
    ESP_LOGE(TAG, "  reason : %s%s%s", r->reason[0] ? r->reason : "(unknown)",
             r->desc[0] ? " - " : "", r->desc);
    if (r->details[0]) {
        ESP_LOGE(TAG, "  details: %s", r->details);
    }
    ESP_LOGE(TAG, "  task   : %s   core %d   after %u.%03u s of uptime",
             r->task[0] ? r->task : "(unknown)", (int)r->core,
             (unsigned)(r->uptime_ms / 1000), (unsigned)(r->uptime_ms % 1000));
    ESP_LOGE(TAG, "  MEPC=0x%08x MTVAL=0x%08x MCAUSE=0x%08x RA=0x%08x SP=0x%08x",
             (unsigned)r->mepc, (unsigned)r->mtval, (unsigned)r->mcause,
             (unsigned)r->ra, (unsigned)r->sp);
    ESP_LOGE(TAG, "  decode : riscv32-esp-elf-addr2line -e build-g90/tab5_g90_rx.elf 0x%08x 0x%08x",
             (unsigned)r->mepc, (unsigned)r->ra);
    ESP_LOGE(TAG, "=== end of crash record ===");
}

/* Report a crumb LEFT BEHIND by the previous boot. Called from the same place
 * as the crash report, and deliberately separate from it: these two records
 * answer different questions and are almost never both present. A crumb with
 * no crash record is the T138 shape - the reset took the chip without the
 * panic handler running. */
void panic_hook_report_previous_crumb(void)
{
    if (s_crumb.magic == CRUMB_REC_MAGIC && s_crumb.version == CRUMB_REC_VERSION) {
        s_prev_crumb = s_crumb;
        s_prev_crumb_valid = true;
    }
    /* Clear before printing, for the same reason as the record above: a reset
     * while reporting must not leave a crumb that reports itself for ever. */
    s_crumb.magic = 0;
    s_crumb_depth = 0;

    if (!s_prev_crumb_valid) return;

    const crumb_rec_t *c = &s_prev_crumb;
    ESP_LOGE(TAG, "=== THE PREVIOUS BOOT RESET INSIDE A CACHE-OFF STRETCH ===");
    ESP_LOGE(TAG, "  site   : %s", c->site[0] ? c->site : "(unnamed)");
    ESP_LOGE(TAG, "  task   : %s   core %d   entered at %u.%03u s of uptime",
             c->task[0] ? c->task : "(unknown)", (int)c->core,
             (unsigned)(c->entered_ms / 1000), (unsigned)(c->entered_ms % 1000));
    ESP_LOGE(TAG, "  meaning: the code entered that stretch and never left it. "
                  "With reset_reason=other-watchdog this is the T138 signature - "
                  "the cache or interrupts were held off past INT_WDT stage 2.");
    ESP_LOGE(TAG, "=== end of crumb ===");
}

bool panic_hook_previous_left_crumb(void)
{
    return s_prev_crumb_valid;
}

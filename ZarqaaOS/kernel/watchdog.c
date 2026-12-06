/*
 * Zarqaa OS - task heartbeat watchdog.
 *
 * Tasks opt in with task_watchdog_enable(timeout_ms) and then call
 * task_heartbeat() from their main loop. A watchdog task (QOS_FOREGROUND, so
 * it can still run when background work saturates the CPUs) scans the table
 * every 100 ms; a stalled task is reported once per episode, through the
 * optional handler. Detection only: killing a hung task is policy for the
 * handler (task_kill / restart), never done here.
 */
#include "kernel/scheduler.h"
#include "kernel/sched_internal.h"
#include "zarqaa/string.h"

static watchdog_handler_fn wd_handler;

void watchdog_set_handler(watchdog_handler_fn fn) { wd_handler = fn; }

static void watchdog_main(void *arg) {
    (void)arg;
    for (;;) {
        task_sleep_ms(100);
        uint64_t now = kernel_uptime_ms();
        for (int i = 0; i < MAX_TASKS; i++) {
            struct task_stat st;
            if (!scheduler_get_task_stat(i, &st)) continue;
            if (!st.hb_timeout_ms || st.state == 4) continue;
            uint64_t stalled = now - st.hb_last_ms;
            if (stalled <= st.hb_timeout_ms) continue;
            if (!sched_watchdog_mark(i)) continue;      /* already reported this episode */
            kprintf("[WDOG] task %d '%s' stalled for %lu ms (limit %u ms)\n", st.id, st.name,
                    (unsigned long)stalled, (unsigned)st.hb_timeout_ms);
            watchdog_handler_fn h = wd_handler;
            if (h) h(st.id, st.name, stalled);
        }
    }
}

void watchdog_service_init(void) {
    struct task_attr a = { "watchdog", QOS_FOREGROUND, TASK_AFFINITY_ANY, TASK_FLAG_PROTECTED };
    task_create_ex(watchdog_main, NULL, &a);
}

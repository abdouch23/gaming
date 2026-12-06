/*
 * Scheduler / synchronisation boot-time self test.
 * Compiled in with:  make ZARQAA_EXTRA_CFLAGS=-DZARQAA_SCHED_SELFTEST
 * Prints "[SELFTEST] PASS|FAIL <name> ..." lines on serial and finally
 * "[SELFTEST] DONE passed=N failed=M". tools/run_selftest.py boots it under
 * QEMU with -smp 1/2/4 and parses the result.
 */
#include "kernel/scheduler.h"
#include "kernel/sync.h"
#include "kernel/sched_internal.h"
#include "kernel/cpu_local.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"

#ifdef ZARQAA_SCHED_SELFTEST

extern volatile uint64_t g_sched_cyc_per_ms;
extern volatile int g_kmutex_pi;

static int n_pass, n_fail;
static int ncpu;
static int tcpu;                  /* CPU the contention scenarios are pinned to */

static void report(bool ok, const char *name, const char *fmt, unsigned long a, unsigned long b, unsigned long c) {
    kprintf("[SELFTEST] %s %s ", ok ? "PASS" : "FAIL", name);
    kprintf(fmt, a, b, c);
    kprintf("\n");
    if (ok) n_pass++; else n_fail++;
}

static inline uint64_t tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}
static uint64_t cpm(void) { return g_sched_cyc_per_ms ? g_sched_cyc_per_ms : 2000000ull; }

static void busy_ms(uint32_t ms) {
    uint64_t end = tsc() + (uint64_t)ms * cpm();
    while (tsc() < end) __asm__ volatile("pause");
}

static void dump_tasks(const char *why) {
    kprintf("[SELFTEST] INFO task dump (%s)\n", why);
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task_stat st;
        if (!scheduler_get_task_stat(i, &st)) continue;
        kprintf("[SELFTEST] INFO   slot %d id %d %s state=%d qos=%d/%d cpu=%d\n", i, st.id, st.name, st.state, st.base_qos, st.eff_qos, st.cpu);
    }
}

static bool wait_for(volatile int *v, int target, uint32_t timeout_ms) {
    uint64_t end = kernel_uptime_ms() + timeout_ms;
    while (*v < target) {
        if (kernel_uptime_ms() > end) { dump_tasks("wait_for timeout"); return false; }
        task_sleep_ms(1);
    }
    return true;
}

static int spawn(void (*fn)(void *), void *arg, const char *name, enum qos_class q, int cpu) {
    struct task_attr a = { name, q, cpu, 0 };
    return task_create_ex(fn, arg, &a);
}

/* ---- 1. event ping-pong: lost wakeups, cross CPU ---------------------------- */
static kevent_t pp_a, pp_b;
static volatile int pp_count, pp_done, pp_fail;
#define PP_ITERS 3000

static void pp_ping(void *arg) {
    (void)arg;
    for (int i = 0; i < PP_ITERS; i++) {
        kevent_signal(&pp_b);
        if (!kevent_wait_ms(&pp_a, 3000)) { pp_fail = 1; break; }
        pp_count++;
    }
    pp_done++;
    task_exit();
}
static void pp_pong(void *arg) {
    (void)arg;
    for (int i = 0; i < PP_ITERS; i++) {
        if (!kevent_wait_ms(&pp_b, 3000)) { pp_fail = 1; break; }
        kevent_signal(&pp_a);
    }
    pp_done++;
    task_exit();
}

static void test_pingpong(int cpu_a, int cpu_b, const char *name) {
    kevent_init(&pp_a, false); kevent_init(&pp_b, false);
    pp_count = pp_done = pp_fail = 0;
    uint64_t t0 = kernel_uptime_ms();
    spawn(pp_ping, 0, "pp_ping", QOS_FOREGROUND, cpu_a);
    spawn(pp_pong, 0, "pp_pong", QOS_FOREGROUND, cpu_b);
    bool fin = wait_for(&pp_done, 2, 30000);
    report(fin && !pp_fail && pp_count == PP_ITERS, name, "iterations=%lu/%lu ms=%lu",
           (unsigned long)pp_count, PP_ITERS, (unsigned long)(kernel_uptime_ms() - t0));
}

/* ---- 2. semaphore producers/consumers --------------------------------------- */
static ksem_t sem;
static volatile int sem_consumed, sem_done;
#define SEM_PROD 3
#define SEM_PER 400
static void sem_producer(void *arg) {
    (void)arg;
    for (int i = 0; i < SEM_PER; i++) { ksem_post(&sem); if ((i & 15) == 0) task_sleep_ms(1); }
    sem_done++;
    task_exit();
}
static void sem_consumer(void *arg) {
    (void)arg;
    for (;;) {
        if (!ksem_wait_ms(&sem, 1500)) break;
        __sync_fetch_and_add(&sem_consumed, 1);
    }
    sem_done++;
    task_exit();
}
static void test_sem(void) {
    ksem_init(&sem, 0);
    sem_consumed = sem_done = 0;
    for (int i = 0; i < 3; i++) spawn(sem_consumer, 0, "sem_c", QOS_DEFAULT, TASK_AFFINITY_ANY);
    for (int i = 0; i < SEM_PROD; i++) spawn(sem_producer, 0, "sem_p", QOS_DEFAULT, TASK_AFFINITY_ANY);
    bool fin = wait_for(&sem_done, SEM_PROD + 3, 15000);
    report(fin && sem_consumed == SEM_PROD * SEM_PER, "ksem_contention", "consumed=%lu/%lu timeouts_ok=%lu",
           (unsigned long)sem_consumed, SEM_PROD * SEM_PER, (unsigned long)fin);
    /* timed wait accuracy / trywait */
    ksem_t s2; ksem_init(&s2, 0);
    uint64_t t0 = kernel_uptime_ms();
    bool got = ksem_wait_ms(&s2, 30);
    uint64_t dt = kernel_uptime_ms() - t0;
    report(!got && dt >= 30 && dt < 60 && !ksem_trywait(&s2), "ksem_timeout", "elapsed_ms=%lu got=%lu %lu", (unsigned long)dt, got, 0);
}

/* ---- 3. mutex mutual exclusion under cross-CPU contention -------------------- */
static kmutex_t mx;
static volatile long mx_counter;
static volatile int mx_done;
#define MX_TASKS 4
#define MX_ITERS 1500
static void mx_worker(void *arg) {
    (void)arg;
    for (int i = 0; i < MX_ITERS; i++) {
        kmutex_lock(&mx);
        long v = mx_counter;
        if ((i & 63) == 0) task_sleep_ms(1);       /* hold across a block to force contention */
        mx_counter = v + 1;
        kmutex_unlock(&mx);
    }
    mx_done++;
    task_exit();
}
static void test_mutex(void) {
    kmutex_init(&mx);
    mx_counter = 0; mx_done = 0;
    for (int i = 0; i < MX_TASKS; i++) spawn(mx_worker, 0, "mx_w", QOS_DEFAULT, TASK_AFFINITY_ANY);
    bool fin = wait_for(&mx_done, MX_TASKS, 30000);
    report(fin && mx_counter == MX_TASKS * MX_ITERS, "kmutex_exclusion", "counter=%lu/%lu trylock_free=%lu",
           (unsigned long)mx_counter, MX_TASKS * MX_ITERS, (unsigned long)(kmutex_trylock(&mx) && (kmutex_unlock(&mx), 1)));
}

/* ---- 4. priority inheritance: measured inversion ------------------------------ */
static kmutex_t pi_m;
static volatile int pi_l_has_lock, pi_done;
static volatile uint64_t pi_latency_ms;
static void pi_low(void *arg) {
    (void)arg;
    kmutex_lock(&pi_m);
    scheduler_set_current_qos(QOS_BACKGROUND);     /* the low-priority lock holder */
    pi_l_has_lock = 1;
    busy_ms(60);                                   /* critical section: 60 ms of work */
    kmutex_unlock(&pi_m);
    pi_done++;
    task_exit();
}
static void pi_med(void *arg) { (void)arg; busy_ms(300); pi_done++; task_exit(); }
static void pi_high(void *arg) {
    (void)arg;
    uint64_t t0 = kernel_uptime_ms();
    kmutex_lock(&pi_m);
    pi_latency_ms = kernel_uptime_ms() - t0;
    kmutex_unlock(&pi_m);
    pi_done++;
    task_exit();
}
static uint64_t run_inversion(int pi_on) {
    g_kmutex_pi = pi_on;
    kmutex_init(&pi_m);
    pi_l_has_lock = pi_done = 0; pi_latency_ms = 0;
    spawn(pi_low, 0, "pi_low", QOS_DEFAULT, tcpu);
    wait_for(&pi_l_has_lock, 1, 2000);
    spawn(pi_med, 0, "pi_med1", QOS_DEFAULT, tcpu);
    spawn(pi_med, 0, "pi_med2", QOS_DEFAULT, tcpu);
    task_sleep_ms(5);
    spawn(pi_high, 0, "pi_high", QOS_INTERACTIVE, tcpu);
    wait_for(&pi_done, 4, 20000);
    g_kmutex_pi = 1;
    return pi_latency_ms;
}
static void test_pi(void) {
    uint64_t without = run_inversion(0);
    uint64_t with = run_inversion(1);
    report(with < 200 && without > 2 * with, "priority_inheritance",
           "high_wait_ms with_pi=%lu without_pi=%lu limit<200 ratio>2", (unsigned long)with, (unsigned long)without, 0);
}

/* ---- 5. sleep accuracy -------------------------------------------------------- */
static void test_sleep(void) {
    static const uint32_t ms[3] = { 10, 50, 120 };
    bool ok = true; unsigned long worst = 0;
    for (int i = 0; i < 3; i++) {
        uint64_t t0 = tsc();
        task_sleep_ms(ms[i]);
        uint64_t dms = (tsc() - t0) / cpm();
        unsigned long over = dms > ms[i] ? (unsigned long)(dms - ms[i]) : 0;
        if (dms + 1 < ms[i] || over > 20) ok = false;
        if (over > worst) worst = over;
    }
    report(ok, "task_sleep_ms", "worst_overshoot_ms=%lu (limit 20) %lu %lu", worst, 0, 0);
}

/* ---- 6. kparallel_for ------------------------------------------------------------ */
#define PAR_N (1u << 18)
static uint32_t par_out[PAR_N];
static void par_fn(size_t b, size_t e, void *ctx) {
    (void)ctx;
    for (size_t i = b; i < e; i++) {
        uint32_t x = (uint32_t)i * 2654435761u;
        for (int k = 0; k < 40; k++) x = x * 1664525u + 1013904223u;
        par_out[i] = x;
    }
}
static uint64_t par_sum(void) {
    uint64_t s = 0;
    for (size_t i = 0; i < PAR_N; i++) s = s * 31 + par_out[i];
    return s;
}
static void test_parallel(void) {
    memset(par_out, 0, sizeof(par_out));
    uint64_t t0 = tsc();
    par_fn(0, PAR_N, 0);
    uint64_t seq = tsc() - t0;
    uint64_t ref = par_sum();
    memset(par_out, 0, sizeof(par_out));
    uint64_t best = ~0ull;
    bool correct = true;
    for (int r = 0; r < 3; r++) {
        memset(par_out, 0, sizeof(par_out));
        t0 = tsc();
        kparallel_for(PAR_N, 0, par_fn, 0);
        uint64_t d = tsc() - t0;
        if (par_sum() != ref) correct = false;
        if (d < best) best = d;
    }
    unsigned long x100 = (unsigned long)(seq * 100 / (best ? best : 1));
    report(correct, "kparallel_correct", "checksum_match=%lu cpus=%lu %lu", correct, (unsigned long)ncpu, 0);
    if (ncpu >= 2)
        report(x100 >= 125, "kparallel_speedup", "speedup_x100=%lu (need>=125) seq_ms=%lu", x100, (unsigned long)(seq / cpm()), 0);
    else
        kprintf("[SELFTEST] SKIP kparallel_speedup (1 CPU: falls back to sequential, ratio_x100=%lu)\n", x100);
}

/* ---- 7. QoS ordering: interactive wake latency under background load ---------------- */
static volatile int lat_stop, lat_done;
static unsigned long lat_samples[40];
static void hog(void *arg) {
    (void)arg;
    while (!lat_stop) __asm__ volatile("pause");
    lat_done++;
    task_exit();
}
static void lat_probe(void *arg) {
    (void)arg;
    for (int i = 0; i < 40; i++) {
        task_sleep_ms(5);
        lat_samples[i] = task_wake_latency_us();       /* wake event -> running */
    }
    lat_done++;
    task_exit();
}
static void lat_sort(unsigned long *v, int n) {
    for (int i = 1; i < n; i++) { unsigned long x = v[i]; int j = i - 1; while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; } v[j + 1] = x; }
}
static void run_latency(enum qos_class hogq, enum qos_class probeq, const char *name, bool check) {
    lat_stop = 0; lat_done = 0;
    for (int i = 0; i < 2; i++) spawn(hog, 0, "hog", hogq, tcpu);
    task_sleep_ms(30);
    spawn(lat_probe, 0, "lat_probe", probeq, tcpu);
    wait_for(&lat_done, 1, 20000);
    lat_stop = 1;
    wait_for(&lat_done, 3, 3000);
    lat_sort(lat_samples, 40);
    unsigned long p50 = lat_samples[20], p90 = lat_samples[36], mx = lat_samples[39];
    kprintf("[SELFTEST] INFO %s wake-to-run us: p50=%lu p90=%lu max=%lu\n", name, p50, p90, mx);
    if (check) report(p90 < 2000 && mx < 10000, name, "p50_us=%lu p90_us=%lu max_us=%lu limit p90<2000 max<10000", p50, p90, mx);
}
static void test_qos(void) {
    /* control: same class as the hogs -> latency is bounded only by the slice */
    run_latency(QOS_DEFAULT, QOS_DEFAULT, "qos_control_same_class", false);
    run_latency(QOS_BACKGROUND, QOS_INTERACTIVE, "qos_interactive_vs_background", true);
}

/* ---- 8. wakeups from IRQ context ------------------------------------------------------ */
static kevent_t irq_ev;
static volatile int irq_ready;
void sched_selftest_irq_hook(void) {
    if (irq_ready) kevent_signal(&irq_ev);          /* runs in the PIT interrupt */
}
static void test_irq_signal(void) {
    kevent_init(&irq_ev, false);
    irq_ready = 1;
    int got = 0;
    for (int i = 0; i < 100; i++) if (kevent_wait_ms(&irq_ev, 200)) got++;
    irq_ready = 0;
    report(got == 100, "kevent_signal_from_irq", "wakeups=%lu/100 %lu %lu", (unsigned long)got, 0, 0);
}

/* ---- 9. kill a blocked task ---------------------------------------------------------------- */
static kevent_t kill_ev;
static volatile int kill_started;
static void kill_victim(void *arg) { (void)arg; kill_started = 1; kevent_wait(&kill_ev); kill_started = 2; task_exit(); }
static void test_kill_blocked(void) {
    kevent_init(&kill_ev, false);
    kill_started = 0;
    int id = spawn(kill_victim, 0, "kill_victim", QOS_DEFAULT, TASK_AFFINITY_ANY);
    wait_for(&kill_started, 1, 2000);
    task_sleep_ms(20);
    bool k = task_kill(id);
    bool gone = false;
    for (int i = 0; i < 300 && !gone; i++) {
        task_sleep_ms(10);
        gone = true;
        for (int s = 0; s < MAX_TASKS; s++) { struct task_stat st; if (scheduler_get_task_stat(s, &st) && st.id == id) gone = false; }
    }
    kevent_signal(&kill_ev);   /* must not touch the dead waiter */
    report(k && gone && kill_started == 1, "kill_blocked_task", "killed=%lu reaped=%lu ran_past_wait=%lu", k, gone, kill_started == 2);
}

/* ---- 10. accounting, pressure handler, watchdog ------------------------------------------------ */
static volatile int pr_called;
static size_t pr_handler(void *ctx, int level, size_t want) { (void)ctx; (void)level; (void)want; pr_called++; return 0; }
static volatile int wd_hits;
static void wd_handler_fn(int id, const char *name, uint64_t ms) { (void)id; (void)name; (void)ms; wd_hits++; }
static void wd_task(void *arg) { (void)arg; task_watchdog_enable(50); task_sleep_ms(500); task_exit(); }
static void test_services(void) {
    int me = task_current_id();
    size_t before = task_mem_used(me);
    void *p = kmalloc(1 << 20);
    size_t mid = task_mem_used(me);
    kfree(p);
    size_t after = task_mem_used(me);
    report(p && mid - before >= (1 << 20) && after == before, "task_mem_accounting", "delta_bytes=%lu after_free_delta=%lu free_kib=%lu",
           (unsigned long)(mid - before), (unsigned long)(after - before), (unsigned long)(kmem_free_bytes() >> 10));

    int h = mem_pressure_register("selftest", pr_handler, 0);
    pr_called = 0;
    mem_pressure_run(MEM_PRESSURE_LOW, 4096);
    mem_pressure_unregister(h);
    report(h >= 0 && pr_called == 1, "pressure_handler", "calls=%lu handle=%lu %lu", (unsigned long)pr_called, (unsigned long)h, 0);

    watchdog_set_handler(wd_handler_fn);
    wd_hits = 0;
    spawn(wd_task, 0, "wd_task", QOS_DEFAULT, TASK_AFFINITY_ANY);
    task_sleep_ms(600);
    watchdog_set_handler(0);
    report(wd_hits == 1, "watchdog_stall_detected", "reports=%lu (expected 1) %lu %lu", (unsigned long)wd_hits, 0, 0);
}

/* ---- 11. OOM victim policy ----------------------------------------------------------------------- */
static kevent_t oom_ev;
static volatile int oom_ready;
static void oom_task(void *arg) {
    size_t sz = (size_t)arg;
    void *p = kmalloc(sz);
    oom_ready++;
    kevent_wait(&oom_ev);                           /* a kill unwinds out of here */
    kfree(p);
    task_exit();
}
static int oom_spawn(size_t kib, enum qos_class q, uint32_t flags, const char *name) {
    struct task_attr a = { name, q, TASK_AFFINITY_ANY, flags };
    return task_create_ex(oom_task, (void *)(kib * 1024), &a);
}
static void test_oom_policy(void) {
    kevent_init(&oom_ev, true);
    oom_ready = 0;
    int prot = oom_spawn(8192, QOS_BACKGROUND, TASK_FLAG_KILLABLE | TASK_FLAG_PROTECTED, "oom_prot");
    int inter = oom_spawn(8192, QOS_INTERACTIVE, TASK_FLAG_KILLABLE, "oom_inter");
    int plain = oom_spawn(8192, QOS_BACKGROUND, 0, "oom_notkillable");
    int dflt = oom_spawn(4096, QOS_DEFAULT, TASK_FLAG_KILLABLE, "oom_default");
    int bgsmall = oom_spawn(1024, QOS_BACKGROUND, TASK_FLAG_KILLABLE, "oom_bg_small");
    int bgbig = oom_spawn(2048, QOS_BACKGROUND, TASK_FLAG_KILLABLE, "oom_bg_big");
    wait_for(&oom_ready, 6, 3000);
    int first = sched_oom_pick_and_kill();      /* lowest QoS, biggest heap: bg_big */
    task_sleep_ms(60);
    int second = sched_oom_pick_and_kill();     /* then bg_small */
    task_sleep_ms(60);
    int third = sched_oom_pick_and_kill();      /* then default; never prot/inter/plain */
    task_sleep_ms(60);
    int fourth = sched_oom_pick_and_kill();     /* nothing killable left */
    kevent_signal(&oom_ev);
    task_sleep_ms(200);
    report(first == bgbig && second == bgsmall && third == dflt && fourth == 0 && prot && inter && plain,
           "oom_policy_order", "victims=%lu,%lu,%lu (bg_big, bg_small, default; then none)", (unsigned long)first, (unsigned long)second, (unsigned long)third);
    (void)fourth;
}

static void selftest_main(void *arg) {
    (void)arg;
    /* APs finish bring-up asynchronously. */
    uint64_t end = kernel_uptime_ms() + 8000;
    while (scheduler_online_cpus() < get_cpu_count() && kernel_uptime_ms() < end) task_sleep_ms(10);
    ncpu = scheduler_online_cpus();
    tcpu = ncpu > 1 ? 1 : 0;
    kprintf("[SELFTEST] START cpus=%d registered=%d tsc_per_ms=%lu\n", ncpu, get_cpu_count(), (unsigned long)cpm());

    test_pingpong(TASK_AFFINITY_ANY, TASK_AFFINITY_ANY, "kevent_pingpong_any");
    test_pingpong(0, ncpu > 1 ? 1 : 0, "kevent_pingpong_cross_cpu");
    test_pingpong(tcpu, tcpu, "kevent_pingpong_same_cpu");
    test_sem();
    test_mutex();
    test_sleep();
    test_irq_signal();
    test_kill_blocked();
    test_parallel();
    test_pi();
    test_qos();
    test_services();
    test_oom_policy();

    kprintf("[SELFTEST] DONE passed=%d failed=%d cpus=%d\n", n_pass, n_fail, ncpu);
    task_exit();
}

void sched_selftest_start(void) {
    struct task_attr a = { "selftest", QOS_INTERACTIVE, TASK_AFFINITY_ANY, TASK_FLAG_PROTECTED };
    task_create_ex(selftest_main, 0, &a);
}
#endif

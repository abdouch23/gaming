#!/usr/bin/env python3
"""Static invariants for the QoS scheduler and the kernel sync API.

Runtime behaviour is covered by the boot-time self test
(make ZARQAA_EXTRA_CFLAGS=-DZARQAA_SCHED_SELFTEST, tools/run_selftest.py);
this check keeps the structure that the self test and the other tracks rely on
from silently disappearing.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read(p):
    with open(os.path.join(ROOT, p), errors="replace") as f:
        return f.read()


failed = 0


def check(cond, msg):
    global failed
    print(("PASS " if cond else "FAIL ") + msg)
    if not cond:
        failed += 1


sched = read("kernel/scheduler.c")
sync = read("kernel/sync.c")
sync_h = read("include/kernel/sync.h")
sched_h = read("include/kernel/scheduler.h")
selftest = read("kernel/sched_selftest.c")
isr = read("kernel/isr.asm")
makefile = read("Makefile")
mem = read("kernel/mempressure.c")

# Public API symbols
for sym in ["task_create_ex", "task_set_qos", "scheduler_set_current_qos", "task_current_id",
            "task_sleep_ms", "kparallel_for", "task_heartbeat", "task_watchdog_enable",
            "watchdog_set_handler", "task_mem_used", "kmem_free_bytes",
            "mem_pressure_register", "kernel_uptime_ms", "task_wake_latency_us"]:
    check(re.search(r"\b" + sym + r"\s*\(", sched_h) is not None, f"scheduler.h declares {sym}")
for sym in ["kevent_init", "kevent_wait", "kevent_signal", "ksem_init", "ksem_wait", "ksem_post",
            "kmutex_init", "kmutex_lock", "kmutex_unlock"]:
    check(re.search(r"\b" + sym + r"\s*\(", sync_h) is not None, f"sync.h declares {sym}")
    check(re.search(r"^\w[\w \*]*\b" + sym + r"\s*\(", sync, re.M) is not None, f"sync.c defines {sym}")
check(all(q in sched_h for q in ["QOS_INTERACTIVE", "QOS_FOREGROUND", "QOS_DEFAULT", "QOS_BACKGROUND", "QOS_IDLE"]),
      "five QoS classes exist")
enum_body = sched_h[sched_h.index("enum qos_class {"):]
order = [enum_body.index(q) for q in ["QOS_IDLE", "QOS_BACKGROUND", "QOS_DEFAULT", "QOS_FOREGROUND", "QOS_INTERACTIVE"]]
check(order == sorted(order), "QoS classes are ordered idle < background < default < foreground < interactive")

# Design invariants
check("LOCK ORDER" in sched, "scheduler.c documents the lock order")
check("tasks_lock" in sched and "sleep_lock" in sched and "rq_lock" in sched, "lock order names every lock level")
check("pi_boost" in sync and "top_qos" in sync, "kmutex implements priority inheritance")
check("g_kmutex_pi" in sync, "priority inheritance has a test knob for the control run")
check("sched_post_switch" in isr and "sched_post_switch" in sched, "ISR epilogue releases the previous task after the stack switch")
check("TASK_BLOCKING" in sched and "TASK_LEAVE_BLOCK" in sched, "blocking state machine present")
check("fxsave64" in sched and "fxrstor64" in sched, "SSE state is saved per task on switch")
check("no-sse" in sched and "no-sse" in sync, "scheduler/sync code is compiled without SSE (ISR safe)")
check("lapic_timer_disarm" in sched, "idle application CPUs disarm their timer (tickless idle)")
check(re.search(r"scheduler_switch_task[\s\S]{0,6000}tasks_lock", sched[sched.index("uint64_t scheduler_switch_task"):sched.index("void sched_post_switch")]) is None,
      "switch path does not take the global tasks lock")
check("kpar" in sync and "QOS_INTERACTIVE" in sync and "scheduler_online_cpus() <= 1" not in sync and "ncpu <= 1" in sync,
      "kparallel_for uses interactive per-CPU workers with a single-CPU fallback")
check("TASK_FLAG_PROTECTED" in sched and "TASK_FLAG_KILLABLE" in sched and "QOS_INTERACTIVE" in sched[sched.index("sched_oom_pick_and_kill"):],
      "OOM policy spares protected and interactive tasks")
check("MEM_PRESSURE_LOW" in mem and "mempressure_note" in mem, "memory pressure watermark handling present")

# Self test coverage
check("ZARQAA_SCHED_SELFTEST" in selftest, "self test is behind -DZARQAA_SCHED_SELFTEST")
for name in ["kevent_pingpong", "ksem_contention", "kmutex_exclusion", "priority_inheritance", "task_sleep_ms",
             "kparallel_correct", "kparallel_speedup", "qos_interactive_vs_background", "kevent_signal_from_irq",
             "kill_blocked_task", "oom_policy_order", "task_mem_accounting", "pressure_handler", "watchdog_stall_detected"]:
    check(name in selftest, f"self test covers {name}")
check("[SELFTEST] DONE" in selftest or "DONE passed" in selftest, "self test prints a DONE line")
check("sched_selftest.c" in makefile and "sync.c" in makefile and "watchdog.c" in makefile and "mempressure.c" in makefile,
      "Makefile builds the new kernel sources")
check(os.path.exists(os.path.join(ROOT, "tools/run_selftest.py")), "tools/run_selftest.py exists")
check("--smp" in read("tools/qemu_shot.py"), "qemu_shot.py accepts --smp")

print("sched checks: " + ("FAIL" if failed else "PASS"))
sys.exit(1 if failed else 0)

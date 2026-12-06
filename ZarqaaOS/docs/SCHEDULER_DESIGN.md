# ZarqaaOS scheduler and kernel sync design

This is the reasoning behind `kernel/scheduler.c`, `kernel/sync.c`, `kernel/watchdog.c` and
`kernel/mempressure.c`, and the OS lessons each choice borrows.

## QoS classes (macOS GCD / Android cgroups / Windows priority classes)
`QOS_INTERACTIVE > QOS_FOREGROUND > QOS_DEFAULT > QOS_BACKGROUND > QOS_IDLE`, strictly ordered
per CPU. Callers say what the work *means* to the user instead of picking numbers. Slices shrink
with class (2/4/8/16/16 ms).

## Inside a class: EEVDF-style virtual deadlines (Linux 6.6, Stoica & Abdel-Wahab)
Every task has a virtual runtime that advances with the CPU time it consumes. A task is *eligible*
when its virtual runtime is not above the class average; among eligible tasks the earliest virtual
deadline (`vruntime + slice`) runs. Short slices therefore mean earlier deadlines, which is what
gives interactive work low latency without a separate "interactive boost" heuristic. A task that
wakes up has its virtual runtime clamped to within a few slices of the class minimum, so sleeping
neither earns unbounded credit nor carries old debt.

The pick is a single pass over the CPU's queue (at most `RQ_CAPACITY` = 64 entries) with five class
accumulators, i.e. a small constant, not a heap: with <= 64 tasks per CPU a heap costs more than
it saves. The whole thing is bounded and there is no global lock.

**Starvation aging** (Windows, Solaris): strict classes would let a busy desktop loop lock background
work out of a CPU for ever, so a runnable task that waited 250 ms gets one full slice.

## Blocking, wakeups, no lost wakeups (Linux `set_current_state`, futex, Solaris turnstiles)
`kevent`/`ksem`/`kmutex` queues sit behind per-object spinlocks. A waiter publishes `BLOCKING` while
still holding the object lock and re-checks its condition afterwards; a waker either flips
`BLOCKING -> RUNNING` (the task never left its CPU) or, if the task already left, requeues it.
The previous task is only released by `sched_post_switch()` in the ISR epilogue, *after* the stack
switch, so another CPU can never resume a task whose stack this CPU is still using (this replaces
the old "wait for the next tick" trick and works on tickless CPUs).
Wakeups are IRQ-safe, send a reschedule IPI (vector 48) to idle CPUs or CPUs running a lower class.

## Priority inheritance in `kmutex` (Mars Pathfinder, 1997)
A waiter donates its QoS to the owner, transitively along chains of mutexes (depth 8), and the boost
ends at unlock. Hand-off goes to the highest-QoS waiter. `self test: priority_inheritance` measures an
actual inversion with and without inheritance.

## Locking (Linux per-CPU runqueues; Solaris dispatcher locks)
Order: `tasks_lock` -> object locks -> `sleep_lock` -> `cpu->rq_lock` -> leaf locks (heap, pmm, IPI).
The switch path takes only its own `rq_lock` (plus one victim's lock while stealing, never nested).
`tasks_lock` is gone from the hot path.

## Affinity, balancing, idle (Linux wake-affine + idle balance, Cilk work stealing)
A woken task returns to its previous CPU (cache warm) unless another CPU is strictly less loaded.
An idle CPU steals one *cold* task (ran > 300 us ago) from the most loaded CPU, or a hot one if
the victim's queue is long. Busy CPUs kick idle ones when stealable work is waiting.
`kernel_main` (the desktop loop) is pinned to the BSP because legacy IRQs land there.
Application CPUs are **tickless**: the LAPIC timer is armed per slice and disarmed when idle;
idle is `hlt`. The BSP keeps the 1 kHz PIT because it is also the system timebase; the uptime
clock itself is TSC-based after calibration so it does not drift when an emulator drops PIT ticks.

## SSE state is per task
The kernel runs SIMD code in tasks (renderer, apps). `fxsave64`/`fxrstor64` happen on every switch
and scheduler/sync code is built `no-sse` so it cannot clobber a preempted task's registers.

## Parallel loops (OpenMP / GCD `dispatch_apply` / Cilk)
`kparallel_for` wakes one pinned `QOS_INTERACTIVE` worker per other CPU; the caller works too and
chunks are claimed from a shared counter, so a slow or late worker costs nothing.

## Watchdog, memory accounting, pressure, OOM (Android lmkd, Linux PSI/OOM, Windows memory notifications)
* Tasks opt into heartbeats; a watchdog task reports stalls (detection only).
* Every `kmalloc` block records its owner (slot + generation), so `task_mem_used()` is exact and
  stays correct if a block is freed by a different task. Page counts are net per task.
* Low watermarks raise a flag (any context); the BSP tick wakes the reclaim task, which runs
  registered handlers in task context before allocations fail. `kmalloc` gets one synchronous
  handler pass before returning NULL, only from a sleepable context.
* OOM kills one task per 500 ms, only tasks that opted in (`TASK_FLAG_KILLABLE`), never
  `TASK_FLAG_PROTECTED` tasks or `QOS_INTERACTIVE` ones (compositor), lowest QoS first, biggest heap first.

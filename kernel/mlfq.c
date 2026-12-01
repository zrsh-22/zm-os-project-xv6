// Multi-Level Feedback Queue scheduling policy (SCHEDULER=MLFQ).
//
//   Queue 1  MLFQ_RR    round robin, time slice QUANTUM_RR ticks
//   Queue 2  MLFQ_SJF   approximate shortest job first (burst time and
//                       confidence, see mlfq_pick_sjf())
//   Queue 3  MLFQ_FCFS  first come first served, no clock preemption
//
// New processes start in queue 3; init and the shell start in queue 1.
// A process that stays RUNNABLE for AGING_THRESHOLD ticks is promoted by
// one queue. Processes are never demoted.
//
// Locking: p->lock protects every scheduling field of struct proc.
// mlfq_lock serializes scheduling decisions (mlfq_pick) and protects
// rr_last and lcg_state. Lock order: mlfq_lock, then a p->lock. No code
// ever acquires mlfq_lock while holding a p->lock, and mlfq_pick holds
// at most one p->lock at a time while scanning, so it cannot deadlock
// with wait_lock / tickslock users (tickslock -> p->lock is the order
// already used by clockintr()/wakeup()).

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sched.h"

#ifdef SCHEDULER_MLFQ

// Linear congruential generator for the Q2 lottery:
//   x(n+1) = (a * x(n) + c) mod m
// a and c are the classic ANSI C / glibc constants and m = 2^31. By the
// Hull-Dobell theorem the period is the full m (c is odd, a - 1 is
// divisible by 4), so every state is visited. The low bits of a
// power-of-two LCG are weak, so lcg_rand100() uses bits 16..30. All
// intermediate values fit in 64 bits (a * x < 2^62).
#define LCG_A    1103515245ULL
#define LCG_C    12345ULL
#define LCG_M    (1ULL << 31)
#define LCG_SEED 1ULL

static struct spinlock mlfq_lock;
static int rr_last = NPROC - 1;      // proc[] slot of the last Q1 dispatch
static uint64 lcg_state = LCG_SEED;

// A Q2 candidate, a snapshot taken while scanning the process table.
struct sjf_cand {
  int burst;
  int conf;
  int pid;
  int slot;
};

void
sched_init(void)
{
  initlock(&mlfq_lock, "mlfq");
}

// Current time in ticks. Read without tickslock because the callers may
// already hold it (clockintr() -> wakeup()); a 32-bit load is atomic.
static uint
now(void)
{
  return __atomic_load_n(&ticks, __ATOMIC_RELAXED);
}

// ---- hooks called from proc.c / trap.c ---------------------------------

// A new process (allocproc): queue 3, default burst time and confidence.
// p->lock held.
void
sched_proc_init(struct proc *p)
{
  sched_init_fields(p, MLFQ_FCFS);
  p->qtime = now();
}

// init and the shell are the exceptions: they start in queue 1.
// p->lock held.
void
sched_system_proc(struct proc *p)
{
  p->queue = MLFQ_RR;
  p->qtime = now();
}

// p is about to become RUNNABLE (new, yielded, woken up, killed while
// sleeping). It (re)enters its queue now: this is the "last time it
// entered the queue" that FCFS orders by, and the waiting time starts
// from zero again. p->lock held.
void
sched_make_runnable(struct proc *p)
{
  p->qtime = now();
  p->wait = 0;
  p->qticks = 0;
}

// Called once per clock tick by clockintr() on CPU 0, before the
// sleepers on &ticks are woken (so a process that becomes RUNNABLE in
// this tick is not charged for it). Counts waiting time and ages.
// May hold tickslock (order tickslock -> p->lock, as in wakeup()).
void
sched_tick(uint t)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE) {
      p->wait++;
      if (p->queue > MLFQ_RR && p->wait >= AGING_THRESHOLD) {
        p->queue--;   // promote: 3 -> 2 -> 1
        p->wait = 0;  // waiting restarts in the new queue
        p->qtime = t; // entered the new queue now
      }
    }
    release(&p->lock);
  }
}

// Called by usertrap()/kerneltrap() on a timer interrupt for the process
// running on this CPU. Counts one tick of its time slice and says
// whether it must now give up the CPU.
int
sched_should_yield(void)
{
  struct proc *p = myproc();
  int yield_now;
  int q, used;

  acquire(&p->lock);
  p->qticks++;
  q = p->queue;
  used = p->qticks;
  switch (q) {
  case MLFQ_RR:
    yield_now = used >= QUANTUM_RR;
    break;
  case MLFQ_SJF:
    yield_now = QUANTUM_SJF > 0 && used >= QUANTUM_SJF;
    break;
  default: // MLFQ_FCFS: not preempted by the clock (unless FCFS_QUANTUM)
    yield_now = FCFS_QUANTUM > 0 && used >= FCFS_QUANTUM;
    break;
  }
  release(&p->lock);

#ifdef SCHED_DEBUG
  // Temporary diagnostics: enable with  make ... SCHED_DEBUG=1
  printk("[cpu%d] pid %d q%d ran %d tick(s)%s\n", cpuid(), p->pid, q, used,
         yield_now ? " -> yield" : "");
#endif
  return yield_now;
}

// ---- the policy --------------------------------------------------------

// Next number in 0..99. mlfq_lock held.
static int
lcg_rand100(void)
{
  lcg_state = (LCG_A * lcg_state + LCG_C) % LCG_M;
  return (int)((lcg_state >> 16) % 100);
}

// Approximate SJF over the n candidates c[0..n-1]; returns the slot of
// the winner. Candidates are examined in ascending burst time (ties:
// lower pid). For each one a random number r in 0..99 is drawn; if
// r <= its confidence it wins, otherwise the next candidate is
// examined. The last candidate wins without a draw.
// c is sorted in place, but that is only our private copy: the process
// table is never reordered. mlfq_lock held.
static int
mlfq_pick_sjf(struct sjf_cand *c, int n)
{
  int i, j;

  for (i = 1; i < n; i++) { // insertion sort, n <= NPROC
    struct sjf_cand t = c[i];
    for (j = i - 1; j >= 0 && (c[j].burst > t.burst ||
                               (c[j].burst == t.burst && c[j].pid > t.pid));
         j--)
      c[j + 1] = c[j];
    c[j + 1] = t;
  }
  for (i = 0; i < n - 1; i++)
    if (lcg_rand100() <= c[i].conf)
      return c[i].slot;
  return c[n - 1].slot;
}

// Choose the next process to run: the highest non-empty queue wins.
//   Q1: the RUNNABLE process that follows the last one dispatched from
//       Q1 in table order (round robin, remembered in rr_last).
//   Q2: the lottery in mlfq_pick_sjf().
//   Q3: the process that entered the queue earliest (ties: lower pid).
// Returns with the chosen process's p->lock held (state still RUNNABLE,
// waiting time and time slice reset), or 0 if nothing is RUNNABLE.
struct proc *
mlfq_pick(void)
{
  struct proc *p;
  struct sjf_cand cand[NPROC];
  int ncand = 0;
  int rr_slot = -1, rr_dist = NPROC;
  int fcfs_slot = -1, fcfs_pid = 0;
  uint fcfs_time = 0;
  int slot, i;

  acquire(&mlfq_lock);

  // Snapshot of every RUNNABLE process. Only the scheduler turns a
  // RUNNABLE process into RUNNING, and decisions are serialized by
  // mlfq_lock, so a candidate stays RUNNABLE until we pick it.
  for (i = 0; i < NPROC; i++) {
    p = &proc[i];
    acquire(&p->lock);
    if (p->state == RUNNABLE) {
      if (p->queue == MLFQ_RR) {
        int d = (i - rr_last - 1 + NPROC) % NPROC; // distance after rr_last
        if (d < rr_dist) {
          rr_dist = d;
          rr_slot = i;
        }
      } else if (p->queue == MLFQ_SJF) {
        cand[ncand].burst = p->burst;
        cand[ncand].conf = p->conf;
        cand[ncand].pid = p->pid;
        cand[ncand].slot = i;
        ncand++;
      } else if (fcfs_slot < 0 || (int)(p->qtime - fcfs_time) < 0 ||
                 (p->qtime == fcfs_time && p->pid < fcfs_pid)) {
        fcfs_slot = i;
        fcfs_time = p->qtime;
        fcfs_pid = p->pid;
      }
    }
    release(&p->lock);
  }

  if (rr_slot >= 0)
    slot = rr_slot;
  else if (ncand > 0)
    slot = mlfq_pick_sjf(cand, ncand);
  else
    slot = fcfs_slot;

  if (slot < 0) {
    release(&mlfq_lock);
    return 0;
  }

  p = &proc[slot];
  acquire(&p->lock);
  if (p->state != RUNNABLE) { // cannot happen; be safe
    release(&p->lock);
    release(&mlfq_lock);
    return 0;
  }
  p->wait = 0; // it got its turn
  p->qticks = 0;
  if (p->queue == MLFQ_RR)
    rr_last = slot;
  release(&mlfq_lock);
  return p;
}

#endif // SCHEDULER_MLFQ

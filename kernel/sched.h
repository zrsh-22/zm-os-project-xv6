// Compile-time scheduler selection and the interface between the generic
// process code (proc.c, trap.c) and the scheduling policy.
//
// The policy is chosen with   make qemu SCHEDULER=RR|MLFQ|CFS
// (default RR), which defines SCHEDULER_RR, SCHEDULER_MLFQ or
// SCHEDULER_CFS for every file. Include this file after proc.h.
//
// Every policy provides the same small set of hooks below, plus its own
// scheduler() loop:
//   RR    scheduler() in proc.c (the original xv6 code); the hooks are
//         the no-op inline functions in this file.
//   MLFQ  scheduler() in proc.c, the policy and hooks in mlfq.c.
//   CFS   scheduler() in proc.c (shared with MLFQ), the policy and hooks
//         in cfs.c.
// All hooks are called with the relevant p->lock held, except where noted.

#ifndef SCHED_H
#define SCHED_H

#include "pinfo.h" // SJF_DEFAULT_BURST, SJF_DEFAULT_CONF

#if (defined(SCHEDULER_RR) + defined(SCHEDULER_MLFQ) + defined(SCHEDULER_CFS)) != 1
#error "define exactly one of SCHEDULER_RR, SCHEDULER_MLFQ, SCHEDULER_CFS (make SCHEDULER=...)"
#endif

// ---- constants (MLFQ) ------------------------------------------------

#define MLFQ_RR   1 // queue 1: round robin, highest priority
#define MLFQ_SJF  2 // queue 2: approximate shortest job first
#define MLFQ_FCFS 3 // queue 3: first come first served, lowest priority

#define QUANTUM_RR 5 // Q1 time slice, in clock ticks

// Q2 time slice in ticks: the SJF lottery is re-run after this many
// ticks. 0 would mean "run until it blocks" (no clock preemption).
#define QUANTUM_SJF 1

// Q3 (FCFS) time slice in ticks. The project text says the clock never
// takes a queue-3 process off the CPU, so the default 0 means exactly
// that. A value N > 0 (make ... FCFS_QUANTUM=N) makes queue 3 give up the
// CPU after N ticks and re-enter at the back of the queue. It exists only
// to run programs that need clock preemption between equal processes
// (e.g. usertests on one CPU, where "killstatus" and "preempt" hang with
// a queue-3 busy loop) and is NOT part of the specified MLFQ.
#ifndef FCFS_QUANTUM
#define FCFS_QUANTUM 0
#endif

// A process that stays RUNNABLE this many ticks without running is
// promoted one queue up. Can be overridden: make ... AGING=100
#ifndef AGING_THRESHOLD
#define AGING_THRESHOLD 800
#endif

// ---- constants (CFS) -------------------------------------------------

#define CFS_NICE0_WEIGHT 1024 // weight of nice 0: the reference weight
#define CFS_LATENCY      12   // L: scheduling period, in ticks
#define CFS_MIN_GRAN     2    // minimum time slice, in ticks

// Length of one clock tick in r_time() units. trap.c programs the timer
// with r_time() + 1000000 and CFS charges CPU time in r_time() units.
#define CFS_TICK_TIME 1000000

// ---- scheduler name, shown at boot -----------------------------------

#if defined(SCHEDULER_RR)
#define SCHEDULER_NAME "RR"
#elif defined(SCHEDULER_MLFQ)
#define SCHEDULER_NAME "MLFQ"
#elif defined(SCHEDULER_CFS)
#define SCHEDULER_NAME "CFS"
#endif

// ---- hooks -------------------------------------------------------------

// Reset all scheduling fields of p. queue is 0 when MLFQ is not used.
static inline void
sched_init_fields(struct proc *p, int queue)
{
  p->queue = queue;
  p->qtime = 0;
  p->wait = 0;
  p->qticks = 0;
  p->burst = SJF_DEFAULT_BURST;
  p->conf = SJF_DEFAULT_CONF;
  p->nice = 0;
  p->weight = CFS_NICE0_WEIGHT; // weight of nice 0
  p->vruntime = 0;
  p->cfs_start = 0;
  p->slice = 0;
}

#if defined(SCHEDULER_RR)

static inline void sched_init(void) {}
static inline void sched_proc_init(struct proc *p) { sched_init_fields(p, 0); }
static inline void sched_system_proc(struct proc *p) {}
static inline void sched_make_runnable(struct proc *p) {}
static inline void sched_tick(uint now) {}
static inline void sched_stopped(struct proc *p) {}
// Original xv6: every clock tick ends the time slice.
static inline int sched_should_yield(void) { return 1; }

#elif defined(SCHEDULER_MLFQ)

void sched_init(void);           // once, from procinit()
void sched_proc_init(struct proc *p); // allocproc(): new process, queue 3
void sched_system_proc(struct proc *p); // init and the shell: queue 1
void sched_make_runnable(struct proc *p); // p is becoming RUNNABLE
void sched_tick(uint now);       // once per clock tick (aging)
int sched_should_yield(void);    // timer interrupt on a running process
struct proc *mlfq_pick(void);    // used by scheduler()
static inline void sched_stopped(struct proc *p) {}
#define sched_pick mlfq_pick

#elif defined(SCHEDULER_CFS)

void sched_init(void);                   // once, from procinit()
void sched_proc_init(struct proc *p);    // allocproc(): nice 0, vruntime 0
static inline void sched_system_proc(struct proc *p) {}
void sched_make_runnable(struct proc *p); // vruntime = max(vruntime, min)
static inline void sched_tick(uint now) {}
int sched_should_yield(void);    // timer interrupt: charge time, slice over?
void sched_stopped(struct proc *p); // p just stopped running: charge time
struct proc *cfs_pick(void);     // used by scheduler()
#define sched_pick cfs_pick

#endif

#endif

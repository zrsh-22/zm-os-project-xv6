// Completely Fair Scheduler, simplified (SCHEDULER=CFS).
//
// Every process has a virtual runtime (vruntime). The scheduler always
// runs the RUNNABLE process with the smallest vruntime (ties: smaller
// pid). A process that runs for t ticks with weight w advances its
// vruntime by  t * 1024 / w,  so heavier processes (lower nice) advance
// more slowly and are chosen more often.
//
// Fixed point: vruntime is kept in units of 1/CFS_SCALE (1/1000) of a
// weighted tick, so the division by the weight does not throw away the
// fraction. CPU time is measured with the hardware timer r_time(), whose
// tick is CFS_TICK_TIME units:
//     vruntime += d * 1024 * CFS_SCALE / (weight * CFS_TICK_TIME)
// With d < 2^64 / 1024e3 (about 20 days) the product cannot overflow.
//
// Time slice: slice = max(CFS_MIN_GRAN, CFS_LATENCY * w / sum of the
// weights of the RUNNABLE processes), in ticks, fixed at dispatch time.
//
// Locking: p->lock protects the CFS fields of a process. cfs_lock
// serializes scheduling decisions (cfs_pick); lock order is cfs_lock,
// then one p->lock. min_vruntime is written only under cfs_lock but is
// read by hooks that already hold a p->lock, so it is accessed with
// atomic loads/stores; those hooks never take cfs_lock or a second
// p->lock, hence no lock-order cycle.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "sched.h"

// Weight for each nice value, NICE_MIN (-20) .. NICE_MAX (19): the
// table of the Linux kernel (sched_prio_to_weight). Each step is about
// 1.25 times the next one; nice 0 is 1024, -5 is 3121, 5 is 335 and 10
// is 110, as in the project text. All weights are positive.
static const int weights[NICE_MAX - NICE_MIN + 1] = {
  // clang-format off
  /* -20 */ 88761, 71755, 56483, 46273, 36291,
  /* -15 */ 29154, 23254, 18705, 14949, 11916,
  /* -10 */  9548,  7620,  6100,  4904,  3906,
  /*  -5 */  3121,  2501,  1991,  1586,  1277,
  /*   0 */  1024,   820,   655,   526,   423,
  /*   5 */   335,   272,   215,   172,   137,
  /*  10 */   110,    87,    70,    56,    45,
  /*  15 */    36,    29,    23,    18,    15,
  // clang-format on
};

// Weight of a nice value. nice must be in NICE_MIN..NICE_MAX (callers
// validate); anything else gets the weight of nice 0.
int
nice_to_weight(int nice)
{
  if (nice < NICE_MIN || nice > NICE_MAX)
    return CFS_NICE0_WEIGHT;
  return weights[nice - NICE_MIN];
}

#ifdef SCHEDULER_CFS

static struct spinlock cfs_lock;

// Smallest vruntime among the RUNNABLE and RUNNING processes, as last
// seen by cfs_pick(); never decreases. New and woken-up processes start
// no lower than this (see sched_make_runnable()).
static uint64 min_vruntime;

void
sched_init(void)
{
  initlock(&cfs_lock, "cfs");
}

// A new process (allocproc): nice 0, weight 1024, vruntime 0.
// p->lock held. (It is raised to min_vruntime when it becomes RUNNABLE.)
void
sched_proc_init(struct proc *p)
{
  sched_init_fields(p, 0);
}

// Charge p for the CPU time since its last accounting point.
// p->lock held.
static void
cfs_account(struct proc *p)
{
  uint64 t = r_time();
  uint64 d = t - p->cfs_start;

  p->cfs_start = t;
  p->vruntime += d * CFS_NICE0_WEIGHT * CFS_SCALE /
                 ((uint64)p->weight * CFS_TICK_TIME);
}

// p is about to become RUNNABLE: new process, woken up, or preempted.
// Fairness rule: vruntime = max(vruntime, min_vruntime), so a process
// that was created late or slept for a long time cannot come back with
// a tiny vruntime and monopolize the CPU. A process that just yields
// keeps what it has accumulated (the max changes nothing for it).
// p->lock held.
void
sched_make_runnable(struct proc *p)
{
  uint64 m = __atomic_load_n(&min_vruntime, __ATOMIC_RELAXED);

  if (p->vruntime < m)
    p->vruntime = m;
  p->qticks = 0;
}

// Timer interrupt for the process running on this CPU: charge it for the
// time it has used and say whether its slice is over.
int
sched_should_yield(void)
{
  struct proc *p = myproc();
  int over;

  acquire(&p->lock);
  cfs_account(p);
  p->qticks++;
  over = p->qticks >= p->slice;
  release(&p->lock);
  return over;
}

// scheduler() calls this right after a process gave up the CPU (yield,
// sleep or exit), with p->lock still held, to charge the last piece of
// its run, which may be shorter than a tick.
void
sched_stopped(struct proc *p)
{
  cfs_account(p);
}

// Choose the RUNNABLE process with the smallest vruntime (ties: smaller
// pid). Returns with its p->lock held, or 0 if nothing is RUNNABLE.
struct proc *
cfs_pick(void)
{
  struct proc *p;
  int best = -1, i;
  uint64 best_vr = 0, low = ~0ULL;
  int best_pid = 0;
  uint64 sumw = 0;
  int slice;

  acquire(&cfs_lock);

  // One pass, one p->lock at a time. Only the scheduler turns RUNNABLE
  // into RUNNING and decisions are serialized, so the best candidate is
  // still RUNNABLE when we lock it below.
  for (i = 0; i < NPROC; i++) {
    p = &proc[i];
    acquire(&p->lock);
    if (p->state == RUNNABLE) {
      sumw += p->weight;
      if (best < 0 || p->vruntime < best_vr ||
          (p->vruntime == best_vr && p->pid < best_pid)) {
        best = i;
        best_vr = p->vruntime;
        best_pid = p->pid;
      }
    }
    if ((p->state == RUNNABLE || p->state == RUNNING) && p->vruntime < low)
      low = p->vruntime;
    release(&p->lock);
  }

  if (best < 0) {
    release(&cfs_lock);
    return 0;
  }

  // min_vruntime only moves forward.
  if (low > __atomic_load_n(&min_vruntime, __ATOMIC_RELAXED))
    __atomic_store_n(&min_vruntime, low, __ATOMIC_RELAXED);

  p = &proc[best];
  acquire(&p->lock);
  if (p->state != RUNNABLE) { // cannot happen; be safe
    release(&p->lock);
    release(&cfs_lock);
    return 0;
  }
  slice = (int)(CFS_LATENCY * (uint64)p->weight / sumw);
  if (slice < CFS_MIN_GRAN)
    slice = CFS_MIN_GRAN;
  p->slice = slice;
  p->qticks = 0;
  p->cfs_start = r_time(); // accounting starts now
  release(&cfs_lock);
  return p;
}

#endif // SCHEDULER_CFS

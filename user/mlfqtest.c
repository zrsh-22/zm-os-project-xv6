// mlfqtest: tests and demonstrations for the MLFQ scheduler (Part 2).
//
//   mlfqtest                 same as "basic" followed by "fcfs"   (seconds)
//   mlfqtest basic [cpus]    queue assignment, defaults, setsjf, waiting time
//   mlfqtest fcfs  [cpus]    Q3 runs in arrival order, and by its LAST entry
//   mlfqtest aging [T] [cpus]  Q3 -> Q2 -> Q1 promotion after T ticks each,
//                              waiting time reset, RR in Q1
//   mlfqtest rr    [T] [cpus]  Q1 round robin: runs of 5 ticks (QUANTUM_RR)
//   mlfqtest sjf   [T] [cpus]  Q2, confidence 100: strict shortest-burst order
//   mlfqtest conf  [T] [cpus]  Q2: confidence 0 delays the shortest job;
//                              confidence 50 is shown for information
//
// T is the aging threshold the kernel was built with (default 800; use
// make ... AGING=100 for a quick run and pass 100 here). cpus is the
// CPUS value of the run (default 1). The scenarios that need processes
// to wait behind each other (fcfs, aging, rr, sjf, conf) are only asserted
// when cpus == 1; with more CPUs they still run and print what happened.
//
// Why a "hog" process is used: new processes start in queue 3, which is
// first come first served and is not preempted by the clock. A process
// that runs for a long time therefore keeps the other queue-3 processes
// waiting long enough to be aged. The hog also acts as the observer: it
// calls getprocs() while running (that never blocks) and prints the
// timeline only at the very end, because blocking (e.g. on the console)
// would let the next queue-3 process run.
//
// Measuring "work": work(ipt * n) is about n clock ticks of CPU, where
// ipt (iterations per tick) is measured by calibrate(). Orders are taken
// from the order of messages in a pipe, never from uptime() values: two
// processes can finish within the same tick, and then a comparison of
// tick numbers cannot tell which one finished first.
//
// Timing-dependent checks use generous bounds; see the report.

#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define QUANTUM_RR      5   // kernel/sched.h
#define DEFAULT_AGING   800 // kernel/sched.h
#define MAX_SAMPLES     16
#define STATE_SLEEPING  2   // enum procstate (kernel/proc.h)

static int failures;
static int cpus = 1;
static int T = DEFAULT_AGING;
static uint64 ipt; // busy-loop iterations per clock tick (calibrate())

static struct pinfo tab[NPROC];

struct rec { // what a victim reports through a pipe
  int idx;
  int pid;
  int t_first, q_first, wait_first, burst_first, conf_first;
  int t_fin;
  int rank; // position in which the record arrived (filled in by the parent)
};

struct sample { // one observation made by the hog
  int e;
  int q1, w1, q2, w2;
};

static void
check(int ok, const char *msg)
{
  printf("  %s %s\n", ok ? "ok:  " : "FAIL:", msg);
  if (!ok)
    failures++;
}

static int
snapshot(void)
{
  int n = getprocs(tab, NPROC);
  if (n < 0) {
    printf("mlfqtest: getprocs failed\n");
    exit(1);
  }
  return n;
}

static struct pinfo *
lookup(int n, int pid)
{
  for (int i = 0; i < n; i++)
    if (tab[i].pid == pid)
      return &tab[i];
  return 0;
}

static void
work(uint64 iters)
{
  volatile uint64 x = 0;
  while (x < iters)
    x++;
}

// Busy-loop iterations per tick, measured over 3 ticks. The loop that is
// timed must be the same kind of loop that work() runs: no system call
// per iteration (uptime() is only read once per CHUNK iterations).
// Counting iterations of a loop that calls uptime() every time would
// give a number far too small, and work(ipt * n) would then take only a
// small fraction of n ticks.
#define CHUNK 100000

static void
calibrate(void)
{
  uint64 iters = 0;
  int t0 = uptime();
  while (uptime() == t0)
    ;
  int start = uptime();
  while (uptime() < start + 3) {
    work(CHUNK);
    iters += CHUNK;
  }
  ipt = iters / 3;
  if (ipt < CHUNK)
    ipt = CHUNK;
}

// Spin for ticks clock ticks (CPU-bound, no blocking).
static void
spin(int ticks)
{
  int end = uptime() + ticks;
  while (uptime() < end)
    work(ipt / 20);
}

static int
queue_of_self(void)
{
  int n = snapshot();
  struct pinfo *me = lookup(n, getpid());
  return me ? me->queue : -1;
}

// Returns 1 if the kernel runs MLFQ (queue numbers are reported).
static int
is_mlfq(void)
{
  if (queue_of_self() > 0)
    return 1;
  printf("mlfqtest: the kernel was not built with SCHEDULER=MLFQ; skipped\n");
  return 0;
}

static void
runps(void)
{
  if (fork() == 0) {
    char *argv[] = {"ps", 0};
    exec("ps", argv);
    printf("mlfqtest: exec ps failed\n");
    exit(1);
  }
  wait(0);
}

// ---- basic ---------------------------------------------------------------

static void
test_basic(void)
{
  int n, pid, fds[2], st;
  struct pinfo *me, *p;

  printf("test_basic\n");
  n = snapshot();
  me = lookup(n, getpid());
  check(me != 0 && me->queue == 3, "a new process (this one) starts in queue 3");
  check(me != 0 && me->burst == SJF_DEFAULT_BURST &&
          me->confidence == SJF_DEFAULT_CONF,
        "default burst time 2 and confidence 50");
  check(me != 0 && me->wait_time == 0, "a running process has waiting time 0");
  p = lookup(n, 1);
  check(p != 0 && p->queue == 1, "init is in queue 1");
  p = me ? lookup(n, me->ppid) : 0;
  check(p != 0 && strcmp(p->name, "sh") == 0 && p->queue == 1,
        "the shell is in queue 1");

  // A child sleeping on a pipe: new process in queue 3 with defaults,
  // even though the parent changes its own burst time and confidence.
  check(setsjf(getpid(), 9, 10) == 0, "setsjf on self succeeds");
  pipe(fds);
  pid = fork();
  if (pid == 0) {
    char c;
    close(fds[1]);       // so the read below sees EOF when the parent closes
    read(fds[0], &c, 1); // sleeps until then
    exit(0);
  }
  pause(2);
  n = snapshot();
  p = lookup(n, pid);
  check(p != 0 && p->queue == 3, "forked child starts in queue 3");
  check(p != 0 && p->burst == SJF_DEFAULT_BURST &&
          p->confidence == SJF_DEFAULT_CONF,
        "child does not inherit the parent's burst/confidence");
  me = lookup(n, getpid());
  check(me != 0 && me->burst == 9 && me->confidence == 10,
        "setsjf values are visible through getprocs");
  setsjf(getpid(), SJF_DEFAULT_BURST, SJF_DEFAULT_CONF);

  check(setsjf(pid, 7, 90) == 0, "setsjf(child, 7, 90) succeeds");
  n = snapshot();
  p = lookup(n, pid);
  check(p != 0 && p->burst == 7 && p->confidence == 90, "child now 7 / 90");
  check(setsjf(pid, 0, 50) == -1, "burst 0 rejected");
  check(setsjf(pid, 5, 101) == -1, "confidence 101 rejected");
  check(setsjf(pid, 5, -1) == -1, "confidence -1 rejected");
  check(setsjf(0, 5, 50) == -1, "pid 0 rejected");
  check(setsjf(99999, 5, 50) == -1, "unknown pid rejected");

  printf("--- ps (the sleeping child is in queue 3; init and sh in 1):\n");
  runps();
  printf("---\n");

  // The child has been blocked in read() all this time: waiting time
  // counts only RUNNABLE ticks, so it must still be 0 after 20 more.
  spin(20);
  n = snapshot();
  p = lookup(n, pid);
  check(p != 0 && p->state == STATE_SLEEPING && p->wait_time == 0,
        "a SLEEPING process does not accumulate waiting time");
  close(fds[0]);
  close(fds[1]);
  wait(&st);

  // Waiting time grows only while RUNNABLE. With one CPU a freshly forked
  // child cannot run while we spin (queue 3 is not preempted), so it is
  // RUNNABLE for exactly as long as we spin.
  if (cpus == 1) {
    pipe(fds);
    pid = fork();
    if (pid == 0) {
      int q, w;
      struct pinfo *mine;
      n = snapshot();
      mine = lookup(n, getpid());
      q = mine ? mine->queue : -1;
      w = mine ? mine->wait_time : -1;
      close(fds[1]);
      char c;
      read(fds[0], &c, 1);
      exit(q == 3 && w == 0 ? 0 : 1); // waiting time was reset when it ran
    }
    int t0 = uptime();
    spin(10);
    int elapsed = uptime() - t0;
    n = snapshot();
    p = lookup(n, pid);
    printf("  child waited: wait_time=%d after %d ticks\n",
           p ? p->wait_time : -1, elapsed);
    check(p != 0 && p->wait_time >= 8 && p->wait_time <= elapsed + 2,
          "a RUNNABLE process accumulates waiting time");
    close(fds[0]);
    close(fds[1]);
    wait(&st);
    check(st == 0, "waiting time is 0 as soon as the process runs");
  }
}

// ---- fcfs ----------------------------------------------------------------

static void
test_fcfs(void)
{
  int fds[2], pids[4], order[4], i, n;

  printf("test_fcfs\n");
  calibrate();
  pipe(fds);
  for (i = 0; i < 4; i++) {
    pids[i] = fork();
    if (pids[i] == 0) {
      char c = i;
      work(ipt * 8); // about 8 ticks of CPU
      write(fds[1], &c, 1);
      exit(0);
    }
  }
  n = snapshot();
  int allq3 = 1;
  for (i = 0; i < 4; i++) {
    struct pinfo *p = lookup(n, pids[i]);
    if (!p || p->queue != 3)
      allq3 = 0;
  }
  check(allq3, "four new children are in queue 3");
  for (i = 0; i < 4; i++)
    wait(0);
  for (i = 0; i < 4; i++) {
    char c = -1;
    read(fds[0], &c, 1);
    order[i] = c;
  }
  printf("  completion order of children created 0,1,2,3:");
  for (i = 0; i < 4; i++)
    printf(" %d", order[i]);
  printf("\n");
  if (cpus == 1)
    check(order[0] == 0 && order[1] == 1 && order[2] == 2 && order[3] == 3,
          "queue 3 ran the children in arrival order (FCFS)");
  else
    printf("  (order is not asserted with %d CPUs)\n", cpus);
  close(fds[0]);
  close(fds[1]);
}

// FCFS orders queue-3 processes by their LAST entry into the queue, not
// by creation time. A, B, C are created in this order. A runs first and
// blocks; B runs and wakes A up (A re-enters the queue behind C, which
// has been waiting since its creation); so the completion order must be
// B, C, A. Ordering by creation time would put A first.
static void
test_fcfs_reentry(void)
{
  int gate[2], res[2], pids[3], i, order[3];

  printf("test_fcfs_reentry\n");
  calibrate();
  pipe(gate);
  pipe(res);
  for (i = 0; i < 3; i++) {
    pids[i] = fork();
    if (pids[i] == 0) {
      char c = i;
      char g = 'g';
      if (i == 0) { // A: block at once, wait for B's signal
        close(gate[1]);
        read(gate[0], &g, 1);
      } else if (i == 1) { // B: compute, wake A up, compute some more
        work(ipt * 6);
        write(gate[1], &g, 1);
        work(ipt * 4);
      } else { // C: compute
        work(ipt * 3);
      }
      write(res[1], &c, 1);
      exit(0);
    }
  }
  for (i = 0; i < 3; i++)
    wait(0);
  for (i = 0; i < 3; i++) {
    char c = -1;
    read(res[0], &c, 1);
    order[i] = c;
  }
  printf("  completion order (A=0 created first, B=1, C=2):");
  for (i = 0; i < 3; i++)
    printf(" %d", order[i]);
  printf("\n");
  if (cpus == 1)
    check(order[0] == 1 && order[1] == 2 && order[2] == 0,
          "FCFS uses the last queue entry: B, C, then A (re-entered later)");
  else
    printf("  (order is not asserted with %d CPUs)\n", cpus);
  close(gate[0]);
  close(gate[1]);
  close(res[0]);
  close(res[1]);
}

// ---- hog + victims scenarios -----------------------------------------------

// Create the hog and nvict victims. hog_ticks is how long the hog runs.
// Victims run work_ticks of CPU once they get the CPU and report a rec.
// The hog samples victim 0 and 1 every T/4 ticks.
// Returns the pipe: results[0] hog's samples, results[1] victims' records.
static int vpid[3];

static void
hog_main(int hog_ticks, int ctl_fd, int smp_fd, int nvict)
{
  struct sample s[MAX_SAMPLES];
  int ns = 0, interval = T / 4, e;
  int t0, n;
  struct pinfo *a, *b;

  read(ctl_fd, vpid, sizeof(vpid)); // victims' pids, sent before we run
  if (interval < 1)
    interval = 1;
  t0 = uptime();
  int next = 0;
  for (;;) {
    e = uptime() - t0;
    if (e >= next && ns < MAX_SAMPLES) {
      n = snapshot();
      a = lookup(n, vpid[0]);
      b = nvict > 1 ? lookup(n, vpid[1]) : 0;
      s[ns].e = e;
      s[ns].q1 = a ? a->queue : -1;
      s[ns].w1 = a ? a->wait_time : -1;
      s[ns].q2 = b ? b->queue : -1;
      s[ns].w2 = b ? b->wait_time : -1;
      ns++;
      next += interval;
    }
    if (e >= hog_ticks)
      break;
    work(ipt / 20);
  }
  write(smp_fd, &ns, sizeof(ns));
  write(smp_fd, s, ns * sizeof(s[0]));
  exit(0);
}

static void
victim_main(int idx, int work_ticks, int res_fd, int start_fd)
{
  struct rec r;
  char who = idx;
  int n = snapshot();
  struct pinfo *me = lookup(n, getpid());

  write(start_fd, &who, 1); // message order = order of first dispatch
  r.idx = idx;
  r.pid = getpid();
  r.t_first = uptime();
  r.q_first = me ? me->queue : -1;
  r.wait_first = me ? me->wait_time : -1;
  r.burst_first = me ? me->burst : -1;
  r.conf_first = me ? me->confidence : -1;
  work(ipt * work_ticks);
  r.t_fin = uptime();
  write(res_fd, &r, sizeof(r)); // message order = order of completion
  exit(0);
}

// Run one scenario: a hog (queue 3, runs hog_ticks ticks and observes)
// and nvict victims that wait behind it and are aged. Fills recs[idx]
// (with .rank = completion order), start_order[] (victim indexes in the
// order they were first dispatched) and the hog's samples; returns the
// number of samples. If bursts is not null the parent sets each
// victim's burst time and confidence with setsjf() before anything runs.
static int
scenario(int hog_ticks, int nvict, int work_ticks, int *bursts, int *confs,
         struct rec *recs, int *start_order, struct sample *smp)
{
  int ctl[2], res[2], smpp[2], strt[2], i, ns = 0;

  calibrate();
  pipe(ctl);
  pipe(res);
  pipe(smpp);
  pipe(strt);
  if (fork() == 0)
    hog_main(hog_ticks, ctl[0], smpp[1], nvict);
  for (i = 0; i < nvict; i++) {
    vpid[i] = fork();
    if (vpid[i] == 0)
      victim_main(i, work_ticks, res[1], strt[1]);
  }
  if (bursts)
    for (i = 0; i < nvict; i++)
      if (setsjf(vpid[i], bursts[i], confs[i]) != 0)
        printf("mlfqtest: setsjf failed for pid %d\n", vpid[i]);
  write(ctl[1], vpid, sizeof(vpid)); // the hog starts when we block below
  for (i = 0; i < nvict + 1; i++)
    wait(0);
  read(smpp[0], &ns, sizeof(ns));
  read(smpp[0], smp, ns * sizeof(smp[0]));
  for (i = 0; i < nvict; i++) {
    char who = -1;
    read(strt[0], &who, 1);
    start_order[i] = who;
  }
  for (i = 0; i < nvict; i++) {
    struct rec r;
    read(res[0], &r, sizeof(r));
    r.rank = i;
    recs[r.idx] = r;
  }
  for (i = 0; i < 2; i++) {
    close(ctl[i]);
    close(res[i]);
    close(smpp[i]);
    close(strt[i]);
  }
  return ns;
}

static void
test_aging(void)
{
  struct rec recs[3];
  struct sample smp[MAX_SAMPLES];
  int start_order[3];
  int ns, i;

  printf("test_aging (T=%d, hog runs %d ticks: wall time about %d s)\n", T,
         T * 5 / 2, T * 5 / 2 / 10);
  ns = scenario(T * 5 / 2, 2, 40, 0, 0, recs, start_order, smp);

  printf("  timeline seen by the hog (victims V1, V2 are RUNNABLE, waiting):\n");
  printf("  %8s  %-14s %-14s\n", "ticks", "V1 queue/wait", "V2 queue/wait");
  for (i = 0; i < ns; i++)
    printf("  %8d  q%d  wait=%-6d q%d  wait=%-6d\n", smp[i].e, smp[i].q1,
           smp[i].w1, smp[i].q2, smp[i].w2);
  printf("  victims when they first ran: V1 q%d wait=%d t=%d fin=%d | V2 q%d "
         "wait=%d t=%d fin=%d\n",
         recs[0].q_first, recs[0].wait_first, recs[0].t_first, recs[0].t_fin,
         recs[1].q_first, recs[1].wait_first, recs[1].t_first, recs[1].t_fin);

  if (cpus != 1) {
    printf("  (not asserted with %d CPUs: the victims need not wait)\n", cpus);
    return;
  }
  int mono = 1, saw2 = 0, resetok = 1, prevq = 3, interval = T / 4;
  for (i = 0; i < ns; i++) {
    if (smp[i].q1 > prevq || smp[i].q1 < 1)
      mono = 0; // never demoted
    if (smp[i].q1 == 2)
      saw2 = 1;
    if (smp[i].q1 != prevq && smp[i].w1 > interval + 3)
      resetok = 0; // first sample after a promotion: waiting restarted
    prevq = smp[i].q1;
  }
  check(ns >= 8 && smp[0].q1 == 3 && smp[0].q2 == 3,
        "victims start in queue 3");
  check(mono, "queue numbers never increase (no demotion)");
  check(saw2, "queue 3 -> queue 2 after waiting T ticks");
  check(smp[ns - 1].q1 == 1 && smp[ns - 1].q2 == 1,
        "queue 2 -> queue 1 after another T ticks");
  check(resetok, "waiting time restarts from 0 after each promotion");
  check(recs[0].q_first == 1 && recs[1].q_first == 1 &&
          recs[0].wait_first == 0 && recs[1].wait_first == 0,
        "when they finally run they are in queue 1 with waiting time 0");
  int d = recs[0].t_fin - recs[1].t_fin;
  if (d < 0)
    d = -d;
  printf("  |V1 finish - V2 finish| = %d ticks (equal work, 40 ticks each)\n",
         d);
  check(d <= 3 * QUANTUM_RR,
        "round robin in queue 1: equal jobs finish almost together");
}

static const char *bname[3] = {"burst 2", "burst 8", "burst 20"};

// One Q2 experiment: three victims with burst times 2, 8, 20 and the
// given confidences, equal work, all promoted to queue 2 by the hog.
//
// The work of each victim is T/4 ticks, so that the whole experiment
// (the others' work plus the time before they were dispatched) is
// shorter than T: otherwise the victim that is starved on purpose would
// be aged into queue 1 and the experiment would measure aging instead of
// the queue-2 lottery.
//
// Returns the finishing order in order[] and the first-dispatch order in
// first[] (victim indexes 0, 1, 2 = burst 2, 8, 20). Checks that the
// kernel really holds the burst time and confidence that were set.
static void
q2_experiment(int *confs, int *order, int *first, int check_params)
{
  struct rec recs[3];
  struct sample smp[MAX_SAMPLES];
  int bursts[3] = {2, 8, 20};
  int start_order[3];
  int work_ticks = T / 4 < 10 ? 10 : T / 4;
  int i;

  printf("  burst/conf = 2/%d, 8/%d, 20/%d; equal work (%d ticks); hog %d ticks\n",
         confs[0], confs[1], confs[2], work_ticks, T + T / 4);
  scenario(T + T / 4, 3, work_ticks, bursts, confs, recs, start_order, smp);

  for (i = 0; i < 3; i++) {
    order[recs[i].rank] = i;
    first[i] = start_order[i];
  }
  for (i = 0; i < 3; i++)
    printf("  %s conf %d: kernel had burst %d conf %d; first ran in q%d; "
           "finished number %d\n",
           bname[i], confs[i], recs[i].burst_first, recs[i].conf_first,
           recs[i].q_first, recs[i].rank + 1);
  printf("  first dispatch order:");
  for (i = 0; i < 3; i++)
    printf(" %s", bname[first[i]]);
  printf("\n  finishing order:     ");
  for (i = 0; i < 3; i++)
    printf(" %s", bname[order[i]]);
  printf("\n");

  if (cpus != 1) {
    printf("  (not asserted with %d CPUs)\n", cpus);
    return;
  }
  if (check_params) {
    int ok = 1;
    for (i = 0; i < 3; i++)
      if (recs[i].burst_first != bursts[i] || recs[i].conf_first != confs[i])
        ok = 0;
    check(ok, "the kernel holds the burst times and confidences that were set");
    check(recs[0].q_first == 2 && recs[1].q_first == 2 && recs[2].q_first == 2,
          "all three were promoted to queue 2 when first dispatched");
  }
}

static void
test_q2(int conf_mode)
{
  int order[3], first[3];

  if (!conf_mode) {
    int confs[3] = {100, 100, 100};

    printf("test_sjf (T=%d): confidence 100 means pure shortest-job-first\n",
           T);
    q2_experiment(confs, order, first, 1);
    if (cpus == 1) {
      check(first[0] == 0 && first[1] == 1 && first[2] == 2,
            "dispatch order follows burst time: 2, 8, 20");
      check(order[0] == 0 && order[1] == 1 && order[2] == 2,
            "finishing order follows burst time: 2, 8, 20");
    }
    return;
  }

  int confs0[3] = {0, 100, 100};
  printf("test_conf (T=%d): confidence 0 on the shortest job\n", T);
  q2_experiment(confs0, order, first, 1);
  if (cpus == 1) {
    // The shortest job is passed over unless the draw is exactly 0
    // (1 in 100 per decision), so burst 8 starts first and burst 2
    // finishes last, with probability close to 1.
    check(first[0] == 1, "burst 8 is dispatched first, not the shortest job");
    check(order[0] == 1 && order[1] == 2 && order[2] == 0,
          "finishing order: 8, 20, then the shortest (2) last");
  }

  int confs50[3] = {50, 50, 50};
  printf("test_conf (T=%d): confidence 50 (information only: the result is "
         "random)\n",
         T);
  q2_experiment(confs50, order, first, 1);
  if (cpus == 1)
    printf("  With 50 each, burst 2 is chosen with probability 1/2, burst 8 "
           "with 1/4 and\n  burst 20 (the last candidate) with 1/4 at every "
           "decision.\n");
}

// ---- round robin in queue 1 --------------------------------------------------

#define TRACE_LEN 160

struct trace {
  int idx;
  int t0;                      // tick of the first run
  unsigned char seen[TRACE_LEN]; // seen[i] = 1: this process ran in tick t0+i
};

static void
rr_victim(int idx, int ticks_wanted, int fd, int start_fd)
{
  struct trace tr;
  char who = idx;
  int i, count = 0;

  memset(&tr, 0, sizeof(tr));
  write(start_fd, &who, 1);
  tr.idx = idx;
  tr.t0 = uptime();
  // Run until this process has been seen in ticks_wanted different ticks.
  while (count < ticks_wanted) {
    i = uptime() - tr.t0;
    if (i >= TRACE_LEN)
      break;
    if (!tr.seen[i]) {
      tr.seen[i] = 1;
      count++;
    }
    work(ipt / 50);
  }
  write(fd, &tr, sizeof(tr));
  exit(0);
}

static void
test_rr(void)
{
  struct trace tr[2];
  int ctl[2], trc[2], strt[2], smpp[2], i, g;
  int hog_ticks = T * 5 / 2;
  int ticks_wanted = 30;

  printf("test_rr (T=%d): two queue-1 processes; QUANTUM_RR = %d ticks\n", T,
         QUANTUM_RR);
  calibrate();
  pipe(ctl);
  pipe(trc);
  pipe(strt);
  pipe(smpp);
  if (fork() == 0)
    hog_main(hog_ticks, ctl[0], smpp[1], 2);
  for (i = 0; i < 2; i++) {
    vpid[i] = fork();
    if (vpid[i] == 0)
      rr_victim(i, ticks_wanted, trc[1], strt[1]);
  }
  write(ctl[1], vpid, sizeof(vpid));
  for (i = 0; i < 3; i++)
    wait(0);
  for (i = 0; i < 2; i++) {
    struct trace t;
    read(trc[0], &t, sizeof(t));
    tr[t.idx] = t;
  }

  // Timeline: one character per tick, 1 or 2 = which victim ran then.
  int tmin = tr[0].t0 < tr[1].t0 ? tr[0].t0 : tr[1].t0;
  int tmax = tmin;
  for (i = 0; i < 2; i++)
    for (g = 0; g < TRACE_LEN; g++)
      if (tr[i].seen[g] && tr[i].t0 + g > tmax)
        tmax = tr[i].t0 + g;
  int len = tmax - tmin + 1;
  char line[3 * TRACE_LEN + 1];
  for (g = 0; g < len; g++) {
    int a = tmin + g - tr[0].t0, b = tmin + g - tr[1].t0;
    int ra = a >= 0 && a < TRACE_LEN && tr[0].seen[a];
    int rb = b >= 0 && b < TRACE_LEN && tr[1].seen[b];
    line[g] = ra && rb ? '*' : ra ? '1' : rb ? '2' : '.';
  }
  line[len] = 0;
  printf("  ticks in which victim 1 / victim 2 ran (one character per tick):\n  %s\n",
         line);

  // Run lengths. The first run may be cut short, and the interleaving
  // ends when the first victim finishes: in that tick both victims are
  // seen ('*'), because one exits and the other is dispatched within the
  // same tick. So only the complete runs before the first '*' (or the end)
  // count, and the run that touches it is not counted.
  int end = len, runs = 0, bad = 0, start = 0;
  for (g = 0; g < len; g++)
    if (line[g] == '*') {
      end = g;
      break;
    }
  for (g = 1; g <= end; g++) {
    if (g == end || line[g] != line[start]) {
      int runlen = g - start;
      if (start > 0 && g < end && line[start] != '.') {
        runs++;
        printf("  run of victim %c: %d tick(s)\n", line[start], runlen);
        if (runlen < QUANTUM_RR - 1 || runlen > QUANTUM_RR + 1)
          bad++;
      }
      start = g;
    }
  }
  if (cpus != 1) {
    printf("  (not asserted with %d CPUs)\n", cpus);
  } else {
    check(runs >= 4, "the two victims alternate several times (round robin)");
    check(bad == 0, "every complete run lasts QUANTUM_RR (5) ticks, give or "
                    "take one");
  }
  for (i = 0; i < 2; i++) {
    close(ctl[i]);
    close(trc[i]);
    close(strt[i]);
    close(smpp[i]);
  }
}

int
main(int argc, char *argv[])
{
  char *mode = argc > 1 ? argv[1] : "quick";

  if (argc > 2 && atoi(argv[2]) > 0)
    T = atoi(argv[2]);
  if (argc > 3 && atoi(argv[3]) > 0)
    cpus = atoi(argv[3]);
  if ((strcmp(mode, "fcfs") == 0 || strcmp(mode, "basic") == 0) && argc > 2)
    cpus = atoi(argv[2]); // fcfs [cpus], basic [cpus]

  if (!is_mlfq())
    exit(0);

  if (strcmp(mode, "quick") == 0) {
    test_basic();
    test_fcfs();
    test_fcfs_reentry();
  } else if (strcmp(mode, "basic") == 0) {
    test_basic();
  } else if (strcmp(mode, "fcfs") == 0) {
    test_fcfs();
    test_fcfs_reentry();
  } else if (strcmp(mode, "aging") == 0) {
    test_aging();
  } else if (strcmp(mode, "rr") == 0) {
    test_rr();
  } else if (strcmp(mode, "sjf") == 0) {
    test_q2(0);
  } else if (strcmp(mode, "conf") == 0) {
    test_q2(1);
  } else {
    printf("usage: mlfqtest [basic|fcfs|aging|rr|sjf|conf] [T] [cpus]\n");
    exit(1);
  }

  if (failures == 0)
    printf("mlfqtest: ALL CHECKS PASSED\n");
  else
    printf("mlfqtest: %d CHECK(S) FAILED\n", failures);
  exit(failures != 0);
}

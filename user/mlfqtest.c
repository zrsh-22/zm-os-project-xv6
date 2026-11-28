// mlfqtest: tests and demonstrations for the MLFQ scheduler (Part 2).
//
//   mlfqtest                 same as "basic" followed by "fcfs"   (seconds)
//   mlfqtest basic           queue assignment, defaults, setsjf, waiting time
//   mlfqtest fcfs  [cpus]    Q3 runs in arrival order
//   mlfqtest aging [T] [cpus]  Q3 -> Q2 -> Q1 promotion after T ticks each,
//                              waiting time reset, RR in Q1
//   mlfqtest sjf   [T] [cpus]  Q2: lower burst time runs first (conf 80)
//   mlfqtest conf  [T] [cpus]  Q2: low confidence delays the shortest job
//
// T is the aging threshold the kernel was built with (default 800; use
// make ... AGING=100 for a quick run and pass 100 here). cpus is the
// CPUS value of the run (default 1). The scenarios that need processes
// to wait behind each other (fcfs, aging, sjf, conf) are only asserted
// when cpus == 1; with more CPUs they still run and print what happened.
//
// Why a "hog" process is used: new processes start in queue 3, which is
// first come first served and is not preempted by the clock. A process
// that runs for 2.5 * T ticks therefore keeps the other queue-3 processes
// waiting long enough to be aged. The hog also acts as the observer: it
// calls getprocs() while running (that never blocks) and prints the
// timeline only at the very end, because blocking (e.g. on the console)
// would let the next queue-3 process run.
//
// Timing-dependent checks use generous bounds; see the report.

#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define QUANTUM_RR      5   // kernel/sched.h
#define DEFAULT_AGING   800 // kernel/sched.h
#define MAX_SAMPLES     16

static int failures;
static int cpus = 1;
static int T = DEFAULT_AGING;
static uint64 ipt; // busy-loop iterations per clock tick (calibrate())

static struct pinfo tab[NPROC];

struct rec { // what a victim reports through a pipe
  int idx;
  int pid;
  int t_first, q_first, wait_first, burst_first;
  int t_fin;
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

// Busy-loop iterations per tick, measured over 3 ticks.
static void
calibrate(void)
{
  volatile uint64 x = 0;
  int t0 = uptime();
  while (uptime() == t0)
    ;
  int start = uptime();
  while (uptime() < start + 3)
    x++;
  ipt = x / 3;
  if (ipt < 1000)
    ipt = 1000;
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
victim_main(int idx, int work_ticks, int res_fd)
{
  struct rec r;
  int n = snapshot();
  struct pinfo *me = lookup(n, getpid());

  r.idx = idx;
  r.pid = getpid();
  r.t_first = uptime();
  r.q_first = me ? me->queue : -1;
  r.wait_first = me ? me->wait_time : -1;
  r.burst_first = me ? me->burst : -1;
  work(ipt * work_ticks);
  r.t_fin = uptime();
  write(res_fd, &r, sizeof(r));
  exit(0);
}

// Run one scenario; fills recs[idx] and the hog's samples.
static int
scenario(int hog_ticks, int nvict, int work_ticks, int *bursts, int *confs,
         struct rec *recs, struct sample *smp)
{
  int ctl[2], res[2], smpp[2], i, ns = 0;

  calibrate();
  pipe(ctl);
  pipe(res);
  pipe(smpp);
  if (fork() == 0)
    hog_main(hog_ticks, ctl[0], smpp[1], nvict);
  for (i = 0; i < nvict; i++) {
    vpid[i] = fork();
    if (vpid[i] == 0)
      victim_main(i, work_ticks, res[1]);
  }
  for (i = 0; i < nvict; i++)
    if (bursts)
      setsjf(vpid[i], bursts[i], confs[i]);
  write(ctl[1], vpid, sizeof(vpid)); // the hog starts when we block below
  for (i = 0; i < nvict + 1; i++)
    wait(0);
  read(smpp[0], &ns, sizeof(ns));
  read(smpp[0], smp, ns * sizeof(smp[0]));
  for (i = 0; i < nvict; i++) {
    struct rec r;
    read(res[0], &r, sizeof(r));
    recs[r.idx] = r;
  }
  for (i = 0; i < 2; i++) {
    close(ctl[i]);
    close(res[i]);
    close(smpp[i]);
  }
  return ns;
}

static void
test_aging(void)
{
  struct rec recs[3];
  struct sample smp[MAX_SAMPLES];
  int ns, i;

  printf("test_aging (T=%d, hog runs %d ticks: wall time about %d s)\n", T,
         T * 5 / 2, T * 5 / 2 / 10);
  ns = scenario(T * 5 / 2, 2, 40, 0, 0, recs, smp);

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

static void
test_q2(int conf_mode)
{
  struct rec recs[3];
  struct sample smp[MAX_SAMPLES];
  int bursts[3] = {2, 8, 20};
  int confs[3] = {80, 80, 80};
  int i, ns;

  if (conf_mode) {
    confs[0] = 0;
    confs[1] = 100;
    confs[2] = 100;
  }
  printf("test_%s (T=%d, hog runs %d ticks)\n", conf_mode ? "conf" : "sjf", T,
         T + T / 4);
  printf("  victims: burst/conf = 2/%d, 8/%d, 20/%d; equal work (60 ticks)\n",
         confs[0], confs[1], confs[2]);
  ns = scenario(T + T / 4, 3, 60, bursts, confs, recs, smp);
  (void)ns;

  int order[3] = {0, 1, 2};
  for (i = 0; i < 3; i++)
    for (int j = i + 1; j < 3; j++)
      if (recs[order[j]].t_fin < recs[order[i]].t_fin) {
        int x = order[i];
        order[i] = order[j];
        order[j] = x;
      }
  for (i = 0; i < 3; i++)
    printf("  %-9s conf %-3d: first ran in q%d at tick %d, finished at tick "
           "%d\n",
           bname[i], confs[i], recs[i].q_first, recs[i].t_first,
           recs[i].t_fin);
  printf("  finishing order:");
  for (i = 0; i < 3; i++)
    printf(" %s", bname[order[i]]);
  printf("\n");

  if (cpus != 1) {
    printf("  (not asserted with %d CPUs)\n", cpus);
    return;
  }
  check(recs[0].q_first == 2 && recs[1].q_first == 2 && recs[2].q_first == 2,
        "all three were promoted to queue 2 (and not further)");
  if (!conf_mode) {
    check(order[0] == 0 && order[1] == 1 && order[2] == 2,
          "confidence 80: shorter burst time finishes first (2, 8, 20)");
  } else {
    check(order[0] == 1 && order[1] == 2 && order[2] == 0,
          "confidence 0 on the shortest job lets burst 8, then 20 go first");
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
  if (strcmp(mode, "fcfs") == 0 && argc > 2)
    cpus = atoi(argv[2]); // fcfs [cpus]
  if (strcmp(mode, "basic") == 0 && argc > 2)
    cpus = atoi(argv[2]); // basic [cpus]

  if (!is_mlfq())
    exit(0);

  if (strcmp(mode, "quick") == 0) {
    test_basic();
    test_fcfs();
  } else if (strcmp(mode, "basic") == 0) {
    test_basic();
  } else if (strcmp(mode, "fcfs") == 0) {
    test_fcfs();
  } else if (strcmp(mode, "aging") == 0) {
    test_aging();
  } else if (strcmp(mode, "sjf") == 0) {
    test_q2(0);
  } else if (strcmp(mode, "conf") == 0) {
    test_q2(1);
  } else {
    printf("usage: mlfqtest [basic|fcfs|aging|sjf|conf] [T] [cpus]\n");
    exit(1);
  }

  if (failures == 0)
    printf("mlfqtest: ALL CHECKS PASSED\n");
  else
    printf("mlfqtest: %d CHECK(S) FAILED\n", failures);
  exit(failures != 0);
}

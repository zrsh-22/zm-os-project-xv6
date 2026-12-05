// cfstest: tests for the CFS scheduler (Part 3) and for setnice().
//
//   cfstest [ticks] [cpus]     weight test (default): CPU-bound children
//                              with different nice values; counters are
//                              compared with the weight ratios
//   cfstest api                setnice return values and getprocs
//   cfstest newcomer           a new process must not starve its parent
//   cfstest sleeper            a long sleeper must not monopolize the CPU
//
// ticks is how long the children run (default 300 = 30 s); cpus is the
// CPUS value of the run (default 1). The ratio, newcomer and sleeper
// checks are only asserted with cpus == 1, where the processes really
// compete; with more CPUs the numbers are printed only.
//
// Run it under  make qemu SCHEDULER=CFS  and again under SCHEDULER=RR:
// under RR all children get the same CPU time whatever their nice value,
// so the counters come out about equal (the program then says that the
// CFS check is expected to fail and checks "about equal" instead).
//
// Each child increments a counter until a common deadline measured with
// uptime(); the work is the counter, so approximate ratios are expected,
// not exact equality.

#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define NICE0_WEIGHT 1024 // kernel/sched.h

static int failures;
static int cpus = 1;

// Weights for nice -20..19 (kernel/cfs.c); only a few are needed here.
static int
weight_of(int nice)
{
  switch (nice) {
  case -5: return 3121;
  case 0:  return 1024;
  case 5:  return 335;
  case 10: return 110;
  }
  return 0;
}

static void
check(int ok, const char *msg)
{
  printf("  %s %s\n", ok ? "ok:  " : "FAIL:", msg);
  if (!ok)
    failures++;
}

struct result {
  int pid;
  int nice;
  uint64 counter;
};

// Increment a counter until uptime() reaches end. uptime() is a system
// call, so it is only read once per batch of increments.
static uint64
spin_until(int end)
{
  volatile uint64 c = 0;
  while (uptime() < end) {
    for (int i = 0; i < 20000; i++)
      c++;
  }
  return c;
}

static struct pinfo tab[NPROC];

static struct pinfo *
find(int n, int pid)
{
  for (int i = 0; i < n; i++)
    if (tab[i].pid == pid)
      return &tab[i];
  return 0;
}

// ---- weight test ----------------------------------------------------------

static void
test_weights(int duration)
{
  int nice1[] = {0, 5, 10, -5};            // one CPU: 4 children
  int nice2[] = {0, 0, 0, 5, 5, 5, 10, 10}; // several CPUs: more children
  int *nice = cpus == 1 ? nice1 : nice2;
  int nchild = cpus == 1 ? 4 : 8;
  int go[2], res[2], pids[8], i;
  struct result r[8];

  printf("test_weights: %d children, %d ticks, %d CPU(s)\n", nchild, duration,
         cpus);
  pipe(go);
  pipe(res);
  for (i = 0; i < nchild; i++) {
    pids[i] = fork();
    if (pids[i] == 0) {
      int end;
      struct result mine;
      close(go[1]);
      read(go[0], &end, sizeof(end)); // wait for the go signal
      mine.pid = getpid();
      mine.nice = nice[i];
      mine.counter = spin_until(end);
      write(res[1], &mine, sizeof(mine));
      exit(0);
    }
  }
  // Set every child's nice value before any of them computes.
  int ok = 1;
  for (i = 0; i < nchild; i++)
    if (setnice(pids[i], nice[i]) != 0)
      ok = 0;
  check(ok, "setnice succeeded for every child");
  int n = getprocs(tab, NPROC);
  ok = 1;
  for (i = 0; i < nchild; i++) {
    struct pinfo *p = find(n, pids[i]);
    if (!p || p->nice != nice[i])
      ok = 0;
  }
  check(ok, "getprocs reports the nice values that were set");

  int end = uptime() + duration;
  for (i = 0; i < nchild; i++)
    write(go[1], &end, sizeof(end));
  for (i = 0; i < nchild; i++)
    wait(0);
  for (i = 0; i < nchild; i++)
    read(res[0], &r[i], sizeof(r[i]));

  // Reference: the average counter of the nice 0 children.
  uint64 sum0 = 0;
  int n0 = 0;
  for (i = 0; i < nchild; i++)
    if (r[i].nice == 0) {
      sum0 += r[i].counter;
      n0++;
    }
  uint64 ref = sum0 / n0;

  // xv6's printf has no field widths, so each row is "name=value" pairs.
  printf("  ratio = counter / counter of nice 0; expected = weight / 1024\n");
  int cfs_ok = 1, equal_ok = 1;
  for (i = 0; i < nchild; i++) {
    // ratios in percent (xv6 has no floating point)
    uint64 pct = r[i].counter * 100 / ref;
    uint64 exp = weight_of(r[i].nice) * 100 / NICE0_WEIGHT;
    printf("  pid %d nice %d weight %d counter %ld ratio %ld.%d%d expected "
           "%ld.%d%d\n",
           r[i].pid, r[i].nice, weight_of(r[i].nice), r[i].counter, pct / 100,
           (int)(pct % 100 / 10), (int)(pct % 10), exp / 100,
           (int)(exp % 100 / 10), (int)(exp % 10));
    // CFS: within 40% of the weight ratio. RR: within 40% of 1.00.
    if (pct * 100 < exp * 60 || pct * 100 > exp * 140)
      cfs_ok = 0;
    if (pct < 60 || pct > 140)
      equal_ok = 0;
  }
  if (cpus == 1 && nchild == 4) {
    // The PDF example: nice 0 versus nice 5 should be about 3.06.
    uint64 c0 = 0, c5 = 0;
    for (i = 0; i < nchild; i++) {
      if (r[i].nice == 0)
        c0 = r[i].counter;
      if (r[i].nice == 5)
        c5 = r[i].counter;
    }
    uint64 q = c0 * 100 / c5;
    printf("  nice 0 / nice 5 = %ld.%d%d (weights: 3.06)\n", q / 100,
           (int)(q % 100 / 10), (int)(q % 10));
  }
  printf("  counters follow the weight ratios (CFS expectation): %s\n",
         cfs_ok ? "yes" : "no");
  printf("  counters are about equal (RR expectation): %s\n",
         equal_ok ? "yes" : "no");
  if (cpus == 1)
    check(cfs_ok || equal_ok,
          "result matches CFS (weights) or RR (equal) behaviour");
  if (cpus == 1 && !cfs_ok)
    printf("  (if this kernel is CFS, the weight check failed; if RR, this is "
           "expected)\n");
  close(go[0]);
  close(go[1]);
  close(res[0]);
  close(res[1]);
}

// ---- setnice / getprocs ---------------------------------------------------

static void
test_api(void)
{
  int me = getpid(), n;
  struct pinfo *p;

  printf("test_api\n");
  check(setnice(me, 0) == 0, "setnice(self, 0) returns 0");
  check(setnice(me, 5) == 0, "setnice(self, 5) returns 0");
  n = getprocs(tab, NPROC);
  p = find(n, me);
  check(p != 0 && p->nice == 5, "getprocs shows nice 5");
  check(setnice(me, -20) == 0, "setnice(self, -20) (minimum) returns 0");
  check(setnice(me, 19) == 0, "setnice(self, 19) (maximum) returns 0");
  check(setnice(me, -21) == -1, "nice -21 (below minimum) returns -1");
  check(setnice(me, 20) == -1, "nice 20 (above maximum) returns -1");
  check(setnice(me, 100000) == -1, "nice 100000 returns -1");
  n = getprocs(tab, NPROC);
  p = find(n, me);
  check(p != 0 && p->nice == 19, "failed calls leave nice unchanged (19)");
  check(setnice(0, 0) == -1, "pid 0 returns -1");
  check(setnice(-1, 0) == -1, "pid -1 returns -1");
  check(setnice(99999, 0) == -1, "unknown pid returns -1");
  setnice(me, 0);

  // a new process starts with nice 0, even if the parent has another one
  setnice(me, 7);
  int pid = fork();
  if (pid == 0) {
    pause(3);
    exit(0);
  }
  n = getprocs(tab, NPROC);
  p = find(n, pid);
  check(p != 0 && p->nice == 0, "a new process starts with nice 0");
  wait(0);
  setnice(me, 0);
}

// ---- fairness for new and waking processes ---------------------------------

static void
test_newcomer(void)
{
  int fds[2], r;
  uint64 parent_count = 0, child_count = 0;

  printf("test_newcomer: parent computes alone for 50 ticks, then forks a\n"
         "  child; both compute 100 ticks. The child must not take the CPU.\n");
  pipe(fds);
  spin_until(uptime() + 50); // parent's vruntime grows
  int end = uptime() + 100;
  int pid = fork();
  if (pid == 0) {
    uint64 c = spin_until(end);
    write(fds[1], &c, sizeof(c));
    exit(0);
  }
  parent_count = spin_until(end);
  wait(0);
  read(fds[0], &child_count, sizeof(child_count));
  r = (int)(parent_count * 100 / (child_count ? child_count : 1));
  printf("  parent %ld, child %ld, parent/child = %d%%\n", parent_count,
         child_count, r);
  if (cpus == 1)
    check(r >= 50 && r <= 200,
          "parent and child share the CPU about equally (not a monopoly)");
  close(fds[0]);
  close(fds[1]);
}

static void
test_sleeper(void)
{
  int wake[2], res[2];
  uint64 hog = 0, slept = 0;

  printf("test_sleeper: a child sleeps 100 ticks while the parent computes;\n"
         "  then both compute 100 ticks. The sleeper must not monopolize.\n");
  pipe(wake);
  pipe(res);
  int pid = fork();
  if (pid == 0) {
    int end;
    close(wake[1]);
    read(wake[0], &end, sizeof(end)); // sleeps until the parent writes
    uint64 c = spin_until(end);
    write(res[1], &c, sizeof(c));
    exit(0);
  }
  spin_until(uptime() + 100); // the parent computes, the child sleeps
  int end = uptime() + 100;
  write(wake[1], &end, sizeof(end));
  hog = spin_until(end);
  wait(0);
  read(res[0], &slept, sizeof(slept));
  int r = (int)(slept * 100 / (hog ? hog : 1));
  printf("  parent %ld, former sleeper %ld, sleeper/parent = %d%%\n", hog,
         slept, r);
  (void)pid;
  if (cpus == 1)
    check(r >= 50 && r <= 200,
          "the sleeper gets an equal share, not the whole CPU");
  close(wake[0]);
  close(wake[1]);
  close(res[0]);
  close(res[1]);
}

int
main(int argc, char *argv[])
{
  int duration = 300;

  if (argc > 1 && strcmp(argv[1], "api") == 0) {
    test_api();
  } else if (argc > 1 && strcmp(argv[1], "newcomer") == 0) {
    if (argc > 2)
      cpus = atoi(argv[2]);
    test_newcomer();
  } else if (argc > 1 && strcmp(argv[1], "sleeper") == 0) {
    if (argc > 2)
      cpus = atoi(argv[2]);
    test_sleeper();
  } else {
    if (argc > 1 && atoi(argv[1]) > 0)
      duration = atoi(argv[1]);
    if (argc > 2 && atoi(argv[2]) > 0)
      cpus = atoi(argv[2]);
    test_weights(duration);
  }

  if (failures == 0)
    printf("cfstest: ALL CHECKS PASSED\n");
  else
    printf("cfstest: %d CHECK(S) FAILED\n", failures);
  exit(failures != 0);
}

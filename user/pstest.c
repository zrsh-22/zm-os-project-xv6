// pstest: self-checking tests for the getprocs() system call.
// Run from the xv6 shell:  pstest
// Prints "ok"/"FAIL" per check and exits with status 1 on any failure.

#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

// enum procstate values, as exported in pinfo.state (kernel/proc.h)
#define P_SLEEPING 2
#define P_RUNNABLE 3
#define P_RUNNING  4
#define P_ZOMBIE   5

#define SPIN_TICKS 30 // how long the "busy" and "sleeping" children live

static int failures;

// Room for more records than the kernel could ever return.
static struct pinfo big[NPROC + 8];
static struct pinfo all[NPROC];

static void
check(int ok, const char *msg)
{
  if (ok) {
    printf("  ok:   %s\n", msg);
  } else {
    printf("  FAIL: %s\n", msg);
    failures++;
  }
}

static struct pinfo *
find(struct pinfo *a, int n, int pid)
{
  for (int i = 0; i < n; i++)
    if (a[i].pid == pid)
      return &a[i];
  return 0;
}

static void
spin(int ticks)
{
  int t0 = uptime();
  while (uptime() - t0 < ticks)
    ;
}

// Run the real ps program so its table appears in the test output.
// wait() returns for any child, and an exited (ZOMBIE) child of ours may
// already be waiting, so keep waiting until it is ps that was reaped;
// otherwise the ps output could appear after the line that follows.
static void
runps(void)
{
  int pid = fork();
  if (pid == 0) {
    char *argv[] = {"ps", 0};
    exec("ps", argv);
    printf("pstest: exec ps failed\n");
    exit(1);
  }
  int w;
  do {
    w = wait(0);
  } while (w != pid && w >= 0);
}

// Test 1: the basic shape of the data.
static void
test_basic(void)
{
  struct pinfo *me, *init;
  int n, me_pid = getpid();

  printf("test_basic\n");
  n = getprocs(big, NPROC);
  check(n >= 3, "at least init, sh and pstest are listed");

  init = find(big, n, 1);
  check(init != 0 && init->ppid == 0, "init has pid 1 and ppid 0");
  check(init != 0 && strcmp(init->name, "init") == 0, "init is named init");

  me = find(big, n, me_pid);
  check(me != 0, "calling process is listed");
  if (me) {
    check(strcmp(me->name, "pstest") == 0, "own name is pstest");
    check(me->state == P_RUNNING, "own state is RUNNING");
    check(me->ppid > 0, "own ppid is positive (the shell)");
    check(me->sz > 0 && me->sz % 4096 == 0, "own size is non-zero");
  }

  int bad = 0;
  for (int i = 0; i < n; i++) {
    if (big[i].pid <= 0 || big[i].state <= 0 || big[i].state > P_ZOMBIE ||
        big[i].name[0] == '\0' || big[i].name[15] != '\0')
      bad++;
    for (int j = 0; j < i; j++)
      if (big[i].pid == big[j].pid)
        bad++;
  }
  check(bad == 0, "no UNUSED records, valid fields, unique pids");
}

// Poll getprocs() until process pid reports the given state, for at most
// maxticks ticks. Returns the last record seen for pid (0 if pid is not
// listed); the caller checks its fields, so a state that is never reached
// is still reported as a failure.
//
// Why polling: a process that is blocked in pause() is woken by every
// clock tick (clockintr() calls wakeup(&ticks)) and is RUNNABLE for a
// moment before it goes back to sleep, so a snapshot taken right after a
// tick may legitimately see it RUNNABLE. A process blocked in read() on
// a pipe is woken only by a write or close, so it stays SLEEPING.
static struct pinfo *
wait_for_state(int pid, int state, int maxticks)
{
  struct pinfo *p = 0;

  for (int i = 0; i <= maxticks; i++) {
    int n = getprocs(big, NPROC);
    p = find(big, n, pid);
    if (p && p->state == state)
      return p;
    pause(1);
  }
  return p;
}

// Test 2: parent/child relationships and states.
static void
test_hierarchy(void)
{
  int fds[2], go[2], me = getpid();
  int c_sleep, c_gchild, c_busy, c_zombie, gpid = 0;
  struct pinfo *p;
  int n;
  char c;

  printf("test_hierarchy\n");
  pipe(fds); // child 1 tells us the grandchild's pid
  pipe(go);  // sleepers block reading it until we close the write end

  // child 1: blocks on go; has a blocked grandchild of its own
  c_gchild = fork();
  if (c_gchild == 0) {
    int g = fork();
    if (g == 0) {
      close(go[1]);
      read(go[0], &c, 1);
      exit(0);
    }
    close(go[1]);
    write(fds[1], &g, sizeof(g));
    read(go[0], &c, 1);
    wait(0);
    exit(0);
  }
  // child 2: blocks on go
  c_sleep = fork();
  if (c_sleep == 0) {
    close(go[1]);
    read(go[0], &c, 1);
    exit(0);
  }
  // child 3: computes (RUNNING or RUNNABLE) for a long time
  c_busy = fork();
  if (c_busy == 0) {
    spin(2 * SPIN_TICKS);
    exit(0);
  }
  // child 4: exits at once and stays a ZOMBIE until we wait for it
  c_zombie = fork();
  if (c_zombie == 0)
    exit(0);

  read(fds[0], &gpid, sizeof(gpid)); // blocks until the grandchild exists

  p = wait_for_state(c_gchild, P_SLEEPING, 20);
  check(p && p->ppid == me && p->state == P_SLEEPING,
        "child with grandchild: ppid is us, SLEEPING");
  p = wait_for_state(gpid, P_SLEEPING, 20);
  check(p && p->ppid == c_gchild && p->state == P_SLEEPING,
        "grandchild: ppid is its parent, SLEEPING");
  p = wait_for_state(c_sleep, P_SLEEPING, 20);
  check(p && p->ppid == me && p->state == P_SLEEPING,
        "sleeping child: ppid is us, SLEEPING");
  p = wait_for_state(c_zombie, P_ZOMBIE, 20);
  check(p && p->ppid == me && p->state == P_ZOMBIE,
        "exited child: ppid is us, ZOMBIE");

  n = getprocs(big, NPROC);
  p = find(big, n, c_busy);
  check(p && p->ppid == me &&
          (p->state == P_RUNNING || p->state == P_RUNNABLE),
        "busy child: ppid is us, RUNNING or RUNNABLE");

  printf("--- output of ps while the children exist:\n");
  runps();
  printf("---\n");

  close(go[1]); // release the blocked processes
  close(go[0]);
  for (int i = 0; i < 4; i++)
    wait(0);
  close(fds[0]);
  close(fds[1]);

  n = getprocs(big, NPROC);
  check(!find(big, n, c_gchild) && !find(big, n, c_sleep) &&
          !find(big, n, c_busy) && !find(big, n, c_zombie) &&
          !find(big, n, gpid),
        "reaped processes are no longer listed");
}

// Test 2b: an orphan is re-parented to init (ppid becomes 1).
static void
test_reparent(void)
{
  int fds[2], child, gpid = 0, n;
  struct pinfo *p;

  printf("test_reparent\n");
  pipe(fds);
  child = fork();
  if (child == 0) {
    int g = fork();
    if (g == 0) {
      pause(SPIN_TICKS);
      exit(0);
    }
    write(fds[1], &g, sizeof(g));
    exit(0); // orphan the grandchild
  }
  read(fds[0], &gpid, sizeof(gpid));
  wait(0); // reap the child (the parent of the orphan)
  n = getprocs(big, NPROC);
  p = find(big, n, gpid);
  check(p && p->ppid == 1, "orphaned grandchild now has ppid 1 (init)");
  // The orphan is init's child now; we cannot wait for it. Let it exit.
  pause(SPIN_TICKS + 5);
  close(fds[0]);
  close(fds[1]);
}

// Test 3: the max argument and bad buffers.
static void
test_max(void)
{
  int total, n;
  char *heap;
  struct pinfo *edge;

  printf("test_max\n");
  total = getprocs(big, NPROC);
  check(total >= 3, "reference count obtained");

  check(getprocs(big, 0) == 0, "max == 0 returns 0");
  check(getprocs(big, -1) == -1, "max == -1 returns -1");
  check(getprocs(big, -100000) == -1, "max very negative returns -1");

  memmove(all, big, sizeof(struct pinfo) * total);

  check(getprocs(big, 1) == 1, "max == 1 returns 1");
  check(big[0].pid == all[0].pid, "max == 1 returns the first record");
  check(getprocs(big, total - 1) == total - 1, "max < count returns max");
  check(getprocs(big, total) == total, "max == count returns count");

  memset(big, 0xAA, sizeof(big));
  n = getprocs(big, NPROC + 8);
  check(n == total, "max > NPROC returns only the real count");
  check(big[total].pid == (int)0xAAAAAAAA, "no write past the last record");
  n = getprocs(big, 100000);
  check(n == total, "huge max returns only the real count");

  // Bad user buffers: must fail cleanly with -1, never crash the kernel.
  check(getprocs(0, 5) == -1, "null buffer returns -1");
  check(getprocs((struct pinfo *)0x3fffffe000L, 5) == -1,
        "trampoline-page address returns -1");
  check(getprocs((struct pinfo *)0x80000000L, 5) == -1,
        "kernel address returns -1");
  check(getprocs((struct pinfo *)-1L, 5) == -1, "address -1 returns -1");
  check(getprocs((struct pinfo *)(uint64)test_basic, 5) == -1,
        "read-only text page returns -1");

  // A buffer whose first record fits in the last mapped page but whose
  // second record would run past the end of the process's memory.
  heap = sbrk(4096);
  edge = (struct pinfo *)(heap + 4096 - sizeof(struct pinfo));
  check(getprocs(edge, 1) == 1, "buffer exactly at end of memory, max 1 ok");
  check(getprocs(edge, 2) == -1, "buffer running past end of memory fails");

  check(getprocs(big, NPROC) == total, "still works after the failures");
}

int
main(int argc, char *argv[])
{
  test_basic();
  test_hierarchy();
  test_reparent();
  test_max();

  if (failures == 0)
    printf("pstest: ALL TESTS PASSED\n");
  else
    printf("pstest: %d CHECK(S) FAILED\n", failures);
  exit(failures != 0);
}

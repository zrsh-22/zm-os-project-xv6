// ps: list the processes known to the kernel, using the getprocs()
// system call. Prints one row per process.
//   Q     MLFQ queue (1 RR, 2 SJF, 3 FCFS), "-" if not running MLFQ
//   WAIT  ticks spent RUNNABLE without running (drives aging)
//   BURST, CONF  the Q2 (approximate SJF) parameters

#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

// Too big for the (one page) user stack once pinfo grows, so make it
// static. The kernel never returns more than NPROC records.
static struct pinfo procs[NPROC];

// Indexed by pinfo.state, i.e. by the kernel's enum procstate
// (kernel/proc.h). The kernel has a static assertion on that order.
static const char *state_names[] = {
  // clang-format off
  "UNUSED",
  "USED",
  "SLEEPING",
  "RUNNABLE",
  "RUNNING",
  "ZOMBIE",
  // clang-format on
};

static const char *
statename(int state)
{
  if (state < 0 || state >= sizeof(state_names) / sizeof(state_names[0]))
    return "???";
  return state_names[state];
}

// Print s left-aligned in a column of at least width characters, then
// a gap of two spaces. xv6's printf has no width specifiers.
static void
col(const char *s, int width)
{
  int len = strlen(s);

  printf("%s", s);
  for (; len < width + 2; len++)
    printf(" ");
}

static void
colnum(uint64 v, int width)
{
  char buf[24];
  int i = sizeof(buf) - 1;

  buf[i] = '\0';
  do {
    buf[--i] = '0' + v % 10;
    v /= 10;
  } while (v != 0);
  col(&buf[i], width);
}

static void
printheader(void)
{
  col("PID", 3);
  col("PPID", 4);
  col("STATE", 8);
  col("SIZE", 7);
  col("Q", 1);
  col("WAIT", 5);
  col("BURST", 5);
  col("CONF", 4);
  printf("NAME\n");
}

static void
printproc(struct pinfo *pi)
{
  colnum(pi->pid, 3);
  colnum(pi->ppid, 4);
  col(statename(pi->state), 8);
  colnum(pi->sz, 7);
  if (pi->queue > 0) // 0: the kernel is not running the MLFQ scheduler
    colnum(pi->queue, 1);
  else
    col("-", 1);
  colnum(pi->wait_time, 5);
  colnum(pi->burst, 5);
  colnum(pi->confidence, 4);
  printf("%s\n", pi->name);
}

int
main(int argc, char *argv[])
{
  int n, i;

  n = getprocs(procs, NPROC);
  if (n < 0) {
    fprintf(2, "ps: getprocs failed\n");
    exit(1);
  }

  printheader();
  for (i = 0; i < n; i++)
    printproc(&procs[i]);
  exit(0);
}

#ifndef PINFO_H
#define PINFO_H

// Process information returned to user space by getprocs().
//
// This header is shared by the kernel (kernel/proc.c, kernel/sysproc.c)
// and by user programs (included from user/user.h), so there is exactly
// one definition of the structure. Include kernel/types.h before it
// (for uint64), as every xv6 source file already does.
//
// Adding a field: append it at the END of the structure, fill it in
// kgetprocs() in kernel/proc.c, and print it in user/ps.c. Kernel and
// user programs are always rebuilt together, so no versioning is needed.
struct pinfo {
  int pid;       // process ID
  int ppid;      // parent's process ID (0 for init, which has no parent)
  int state;     // numeric value of enum procstate (kernel/proc.h)
  uint64 sz;     // size of process memory (bytes)
  char name[16]; // process name (same size as struct proc's name)

  // Scheduling information (Part 2, MLFQ).
  int queue;      // MLFQ queue 1 (RR), 2 (SJF) or 3 (FCFS); 0 if the
                  // kernel was not built with SCHEDULER=MLFQ
  int wait_time;  // ticks spent RUNNABLE without running (drives aging)
  int burst;      // Q2: estimated burst time (default SJF_DEFAULT_BURST)
  int confidence; // Q2: confidence 0..100 (default SJF_DEFAULT_CONF)

  // Scheduling information (Part 3, CFS).
  int nice;      // nice value, NICE_MIN..NICE_MAX (default 0)
  int vruntime;  // virtual runtime in weighted ticks (CFS_SCALE units cut off)
};

// NOTE: struct pinfo is now 64 bytes, so NPROC records exactly fill the
// one-page staging buffer of kgetprocs() (see the static assertion there).
// The next field needs chunked copying in kgetprocs().

// Scheduling constants shared by kernel and user programs.
#define SJF_DEFAULT_BURST 2  // burst time of a new process
#define SJF_DEFAULT_CONF  50 // confidence of a new process

#define NICE_MIN  (-20) // highest priority (largest weight)
#define NICE_MAX  19    // lowest priority (smallest weight)
#define CFS_SCALE 1000  // vruntime fixed point: 1000 units = 1 weighted tick

#endif

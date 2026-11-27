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
};

#endif

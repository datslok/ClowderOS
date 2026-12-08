// Linux's error numbers (x86-64), the ones the kernel returns so far: a function returns 0 or one of these negated,
// as Linux's system calls do (CLAUDE.md rule 6). Named and numbered as Linux's.
#pragma once

#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EIO 5
#define ENXIO 6
#define E2BIG 7
#define ENOEXEC 8
#define EBADF 9
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EEXIST 17
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define ENAMETOOLONG 36
#define ENOSYS 38
#define ENODATA 61
#define EILSEQ 84
#define EOPNOTSUPP 95

#ifndef INTEGER_ONLY_H
#define INTEGER_ONLY_H

#if !defined(__ICCARM__)
#error "This milestone requires the IAR Arm C compiler."
#endif

#if defined(__ARMVFP__)
#error "Milestone 1 requires FPU=None; extended exception frames are unsupported."
#endif

#endif

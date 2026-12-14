#ifndef FEFUNC_H
#define FEFUNC_H

/* FEFUNC ($FExx) dispatch; see fefunc.c. */
int fefunc_dispatch(int fn, unsigned long *regs, unsigned short *frame,
                    const void *args);

#endif

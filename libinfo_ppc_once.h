/*
 * Copyright (C) 2026 Lubos Dolezel
 *
 * Run-once code for the configuration without Blocks (the ppc slice): a state word that is 0 before, 1 while the
 * first caller runs the code and 2 afterwards. Used where the Block form is dispatch_once(&once, ^{ ... }).
 */
#ifndef LIBINFO_PPC_ONCE_H
#define LIBINFO_PPC_ONCE_H

#if !__BLOCKS__
typedef long dispatch_once_t;

static inline int libinfo_once_enter(volatile dispatch_once_t *once)
{
	if (*once == 2) return 0;
	if (__sync_bool_compare_and_swap(once, 0, 1)) return 1;
	while (*once != 2) {
	}
	return 0;
}

static inline void libinfo_once_leave(volatile dispatch_once_t *once)
{
	__sync_synchronize();
	*once = 2;
}
#endif

#endif

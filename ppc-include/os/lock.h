/*
 * Copyright (C) 2026 Lubos Dolezel
 *
 * os_unfair_lock for the ppc slice (a spin lock; Mac OS X 10.5 has OSSpinLock).
 */
#ifndef LIBINFO_PPC_OS_LOCK_H
#define LIBINFO_PPC_OS_LOCK_H

typedef struct { volatile int lock; } os_unfair_lock;
#define OS_UNFAIR_LOCK_INIT ((os_unfair_lock){ 0 })

static inline void os_unfair_lock_lock(os_unfair_lock *l)
{
	while (__sync_lock_test_and_set(&l->lock, 1)) {
	}
}

static inline void os_unfair_lock_unlock(os_unfair_lock *l)
{
	__sync_lock_release(&l->lock);
}

#endif

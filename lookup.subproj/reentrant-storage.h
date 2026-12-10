/* SPDX-License-Identifier: APSL-2.0
 * Checked caller-storage planning for the reentrant account copy routines.
 * These helpers inspect sizes only; they do not inspect account contents.
 */
#ifndef LIBINFO_REENTRANT_STORAGE_H
#define LIBINFO_REENTRANT_STORAGE_H

#include <stddef.h>
#include <stdint.h>

static inline int
si_storage_reserve(size_t *used, size_t capacity, size_t bytes)
{
	if (*used > capacity || bytes > capacity - *used) return -1;
	*used += bytes;
	return 0;
}

static inline int
si_storage_string(size_t *used, size_t capacity, size_t length)
{
	if (length == SIZE_MAX) return -1;
	return si_storage_reserve(used, capacity, length + 1);
}

static inline int
si_storage_vector(size_t members, size_t *bytes)
{
	/* Include the terminating null pointer without overflowing either step. */
	if (members >= SIZE_MAX / sizeof(char *)) return -1;
	*bytes = (members + 1) * sizeof(char *);
	return 0;
}

static inline size_t
si_storage_pointer_padding(const void *buffer)
{
	const size_t alignment = __alignof__(char *);
	return (alignment - (uintptr_t)buffer % alignment) % alignment;
}

#endif

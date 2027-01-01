/*
 * Copyright (C) 2027 Lubos Dolezel
 *
 * The part of the membership API that concerns records of the local directory node. They are read in the calling
 * process, like the lookups by name and number do.
 */
#ifndef DSLOCAL_MEMBERSHIP_H
#define DSLOCAL_MEMBERSHIP_H

#include <stdbool.h>
#include <stddef.h>

#pragma GCC visibility push(hidden)

/*
 * Does what mbr_identifier_translate() does if the identifier is one of a record of the node. Returns false if it
 * isn't, and otherwise stores the error in *error.
 */
bool dslocal_translate(int id_type, const void *identifier, size_t size, int target_type, void **result,
	int *rec_type, int *error);

/* The same for mbr_check_membership_ext(), if the group is a record of the node. */
bool dslocal_check_membership(int user_type, const void *user, size_t size, int group_type, const void *group,
	int *is_member, int *error);

#pragma GCC visibility pop

#endif

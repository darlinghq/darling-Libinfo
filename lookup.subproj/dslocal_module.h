/*
 * Copyright (C) 2027 Lubos Dolezel
 */
#ifndef DSLOCAL_MODULE_H
#define DSLOCAL_MODULE_H

#include <si_module.h>

#include "dslocal_store.h"

#pragma GCC visibility push(hidden)

/* Where the node and the flat files are. */
extern const dslocal_paths_t dslocal_module_paths;

si_mod_t *si_module_static_dslocal(void);

/*
 * Adds the groups of the local directory node that the user belongs to. *gids is the list so far, of *count groups;
 * the primary group (-1 if it isn't known) counts as one of them but isn't added.
 */
void dslocal_module_add_groups(const char *user, gid_t primary, gid_t **gids, int *count);

#pragma GCC visibility pop

#endif

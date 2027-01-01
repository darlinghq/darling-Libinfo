/*
 * Copyright (C) 2027 Lubos Dolezel
 *
 * The lookup module for the users and groups of the local directory node. It comes after the file module in the
 * search order, so an account of the flat files always wins.
 */
#include <si_module.h>
#include <ils.h>
#include <paths.h>
#include <pwd.h>
#include <grp.h>
#include <stdlib.h>
#include <string.h>

#include "dslocal_store.h"
#include "dslocal_module.h"

const dslocal_paths_t dslocal_module_paths = { DSLOCAL_NODE_PATH, _PATH_PASSWD, _PATH_GROUP };

static const char *
value_or(char **values, const char *fallback)
{
	return ((values != NULL) && (values[0] != NULL)) ? values[0] : fallback;
}

/* Turns a record into an item; the record is released. */
static si_item_t *
make_item(si_mod_t *si, dslocal_kind_t kind, dslocal_record_t *record)
{
	static char *nobody[] = { NULL };
	si_item_t *item;
	uint64_t a, b;

	if (record == NULL) return NULL;

	dslocal_stamp(&dslocal_module_paths, kind, record->names[0], &a, &b);

	/* The cache would hand out the item for its number too. */
	if (record->id_is_shadowed) a = 0;

	if (kind == DSLOCAL_USER)
	{
		item = (si_item_t *)LI_ils_create("L4488ss44LssssL", (unsigned long)si, CATEGORY_USER, 1, a, b,
			record->names[0], "*", record->user_id, record->group_id, 0UL, "", value_or(record->realname, ""),
			value_or(record->home, "/var/empty"), value_or(record->shell, "/usr/bin/false"), 0UL);
	}
	else
	{
		item = (si_item_t *)LI_ils_create("L4488ss4*", (unsigned long)si, CATEGORY_GROUP, 1, a, b,
			record->names[0], "*", record->group_id, (record->members != NULL) ? record->members : nobody);
	}

	dslocal_free(record);
	return item;
}

static si_list_t *
make_list(si_mod_t *si, dslocal_kind_t kind)
{
	dslocal_record_t *record = dslocal_find_all(&dslocal_module_paths, kind), *next;
	si_list_t *list = NULL;
	si_item_t *item;

	for (; record != NULL; record = next)
	{
		next = record->next;
		record->next = NULL;
		item = make_item(si, kind, record);
		if (item == NULL) continue;
		list = si_list_add(list, item);
		si_item_release(item);
	}

	return list;
}

static int
dslocal_is_valid(si_mod_t *si, si_item_t *item)
{
	const char *name;
	const void *entry;
	uint64_t a, b;

	if ((si == NULL) || (item == NULL) || (item->src != si) || (item->validation_a == 0)) return 0;

	entry = (const void *)((uintptr_t)item + sizeof(si_item_t));
	if (item->type == CATEGORY_USER)
	{
		name = ((const struct passwd *)entry)->pw_name;
		dslocal_stamp(&dslocal_module_paths, DSLOCAL_USER, name, &a, &b);
	}
	else if (item->type == CATEGORY_GROUP)
	{
		name = ((const struct group *)entry)->gr_name;
		dslocal_stamp(&dslocal_module_paths, DSLOCAL_GROUP, name, &a, &b);
	}
	else
	{
		return 0;
	}

	return (item->validation_a == a) && (item->validation_b == b);
}

static si_item_t *
dslocal_user_byname(si_mod_t *si, const char *name)
{
	return make_item(si, DSLOCAL_USER, dslocal_find_name(&dslocal_module_paths, DSLOCAL_USER, name));
}

static si_item_t *
dslocal_user_byuid(si_mod_t *si, uid_t uid)
{
	return make_item(si, DSLOCAL_USER, dslocal_find_id(&dslocal_module_paths, DSLOCAL_USER, (uint32_t)uid));
}

static si_item_t *
dslocal_user_byuuid(si_mod_t *si, uuid_t uuid)
{
	return make_item(si, DSLOCAL_USER, dslocal_find_uuid(&dslocal_module_paths, DSLOCAL_USER, uuid));
}

static si_list_t *
dslocal_user_all(si_mod_t *si)
{
	return make_list(si, DSLOCAL_USER);
}

static si_item_t *
dslocal_group_byname(si_mod_t *si, const char *name)
{
	return make_item(si, DSLOCAL_GROUP, dslocal_find_name(&dslocal_module_paths, DSLOCAL_GROUP, name));
}

static si_item_t *
dslocal_group_bygid(si_mod_t *si, gid_t gid)
{
	return make_item(si, DSLOCAL_GROUP, dslocal_find_id(&dslocal_module_paths, DSLOCAL_GROUP, (uint32_t)gid));
}

static si_item_t *
dslocal_group_byuuid(si_mod_t *si, uuid_t uuid)
{
	return make_item(si, DSLOCAL_GROUP, dslocal_find_uuid(&dslocal_module_paths, DSLOCAL_GROUP, uuid));
}

static si_list_t *
dslocal_group_all(si_mod_t *si)
{
	return make_list(si, DSLOCAL_GROUP);
}

void
dslocal_module_add_groups(const char *user, gid_t primary, gid_t **gids, int *count)
{
	size_t known = (size_t)*count, all;
	gid_t *list, *grown;

	list = malloc((known + 1) * sizeof(gid_t));
	if (list == NULL) return;
	if (known != 0) memcpy(list, *gids, known * sizeof(gid_t));
	if (primary != (gid_t)-1) list[known++] = primary;

	all = known;
	dslocal_add_groups(&dslocal_module_paths, user, &list, &all);
	if (all > known)
	{
		grown = realloc(*gids, ((size_t)*count + all - known) * sizeof(gid_t));
		if (grown != NULL)
		{
			memcpy(grown + *count, list + known, (all - known) * sizeof(gid_t));
			*gids = grown;
			*count += (int)(all - known);
		}
	}

	free(list);
}

si_mod_t *
si_module_static_dslocal(void)
{
	static char name[] = "dslocal";
	static const struct si_mod_vtable_s dslocal_vtable =
	{
		.sim_is_valid = &dslocal_is_valid,

		.sim_user_byname = &dslocal_user_byname,
		.sim_user_byuid = &dslocal_user_byuid,
		.sim_user_byuuid = &dslocal_user_byuuid,
		.sim_user_all = &dslocal_user_all,

		.sim_group_byname = &dslocal_group_byname,
		.sim_group_bygid = &dslocal_group_bygid,
		.sim_group_byuuid = &dslocal_group_byuuid,
		.sim_group_all = &dslocal_group_all,

		/* no group list: the file module adds the groups of the node to those of the flat file */
	};
	static si_mod_t si =
	{
		.name = name,
		.vers = 1,
		.refcount = 1,
		.flags = SI_MOD_FLAG_STATIC,
		.private = NULL,
		.vtable = &dslocal_vtable,
	};

	return &si;
}

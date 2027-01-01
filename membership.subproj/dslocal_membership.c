/*
 * Copyright (C) 2027 Lubos Dolezel
 */
#include <sys/types.h>
#include <errno.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <uuid/uuid.h>

#include "membership.h"
#include "membershipPriv.h"
#include "dslocal_membership.h"
#include "dslocal_module.h"
#include "dslocal_store.h"

int getgrouplist_2(const char *name, gid_t basegid, gid_t **groups);

/* The record that the identifier belongs to, or NULL. */
static dslocal_record_t *
find_record(int id_type, const void *identifier, size_t size, dslocal_kind_t *kind)
{
	const dslocal_paths_t *paths = &dslocal_module_paths;
	dslocal_record_t *record = NULL;
	char name[PATH_MAX];
	uint32_t number;

	switch (id_type)
	{
		case ID_TYPE_UID:
		case ID_TYPE_GID:
			if (size != sizeof(number)) return NULL;
			memcpy(&number, identifier, sizeof(number));
			*kind = (id_type == ID_TYPE_UID) ? DSLOCAL_USER : DSLOCAL_GROUP;
			return dslocal_find_id(paths, *kind, number);

		case ID_TYPE_UUID:
			if (size != sizeof(uuid_t)) return NULL;
			*kind = DSLOCAL_USER;
			record = dslocal_find_uuid(paths, *kind, identifier);
			if (record != NULL) return record;
			*kind = DSLOCAL_GROUP;
			return dslocal_find_uuid(paths, *kind, identifier);

		case ID_TYPE_USERNAME:
		case ID_TYPE_GROUPNAME:
		case ID_TYPE_NAME:
			if (size >= sizeof(name)) return NULL;
			memcpy(name, identifier, size);
			name[size] = '\0';
			if (id_type != ID_TYPE_GROUPNAME)
			{
				*kind = DSLOCAL_USER;
				record = dslocal_find_name(paths, *kind, name);
			}
			if ((record == NULL) && (id_type != ID_TYPE_USERNAME))
			{
				*kind = DSLOCAL_GROUP;
				record = dslocal_find_name(paths, *kind, name);
			}
			return record;
	}

	return NULL;
}

/* The identifier of the wanted type, allocated, or NULL if the record has none. */
static void *
copy_identifier(const dslocal_record_t *record, dslocal_kind_t kind, int type)
{
	int is_user = (kind == DSLOCAL_USER);
	uint32_t number = is_user ? record->user_id : record->group_id;
	uuid_t uuid;
	void *copy;

	switch (type)
	{
		case ID_TYPE_UID:
		case ID_TYPE_GID:
			if (is_user != (type == ID_TYPE_UID)) return NULL;
			/* FALLTHROUGH */
		case ID_TYPE_UID_OR_GID:
			copy = malloc(sizeof(number));
			if (copy != NULL) memcpy(copy, &number, sizeof(number));
			return copy;

		case ID_TYPE_USERNAME:
		case ID_TYPE_GROUPNAME:
			if (is_user != (type == ID_TYPE_USERNAME)) return NULL;
			/* FALLTHROUGH */
		case ID_TYPE_NAME:
			return strdup(record->names[0]);

		case ID_TYPE_UUID:
			if ((record->uuid == NULL) || (record->uuid[0] == NULL) || (uuid_parse(record->uuid[0], uuid) != 0)) return NULL;
			copy = malloc(sizeof(uuid));
			if (copy != NULL) memcpy(copy, uuid, sizeof(uuid));
			return copy;
	}

	return NULL;
}

bool
dslocal_translate(int id_type, const void *identifier, size_t size, int target_type, void **result, int *rec_type, int *error)
{
	dslocal_kind_t kind = DSLOCAL_USER;
	dslocal_record_t *record = find_record(id_type, identifier, size, &kind);
	void *copy;

	if (record == NULL) return false;

	copy = copy_identifier(record, kind, target_type);
	dslocal_free(record);
	if (copy == NULL) return false;

	*result = copy;
	if (rec_type != NULL) *rec_type = (kind == DSLOCAL_USER) ? MBR_REC_TYPE_USER : MBR_REC_TYPE_GROUP;
	*error = 0;
	return true;
}

/* The name and the primary group of any user, of the flat file or of the node. */
static char *
copy_user(int type, const void *identifier, size_t size, gid_t *primary)
{
	struct passwd *pw = NULL;
	char name[PATH_MAX];
	uid_t uid;
	int id_type;

	switch (type)
	{
		case ID_TYPE_UID:
			if (size != sizeof(uid)) return NULL;
			memcpy(&uid, identifier, sizeof(uid));
			pw = getpwuid(uid);
			break;

		case ID_TYPE_UUID:
			if (size != sizeof(uuid_t)) return NULL;
			if ((mbr_uuid_to_id(identifier, &uid, &id_type) == 0) && (id_type == ID_TYPE_UID)) pw = getpwuid(uid);
			break;

		case ID_TYPE_USERNAME:
			if (size >= sizeof(name)) return NULL;
			memcpy(name, identifier, size);
			name[size] = '\0';
			pw = getpwnam(name);
			break;
	}

	if (pw == NULL) return NULL;
	*primary = pw->pw_gid;
	return strdup(pw->pw_name);
}

bool
dslocal_check_membership(int user_type, const void *user, size_t size, int group_type, const void *group, int *is_member, int *error)
{
	dslocal_kind_t kind = DSLOCAL_GROUP;
	dslocal_record_t *record;
	size_t group_size;
	gid_t gid, primary = (gid_t)-1, *groups = NULL;
	char *name;
	int i, count;

	if ((user == NULL) || (group == NULL) || (is_member == NULL)) return false;
	if ((user_type != ID_TYPE_UID) && (user_type != ID_TYPE_UUID) && (user_type != ID_TYPE_USERNAME)) return false;

	switch (group_type)
	{
		case ID_TYPE_GID: group_size = sizeof(gid_t); break;
		case ID_TYPE_UUID: group_size = sizeof(uuid_t); break;
		case ID_TYPE_GROUPNAME: group_size = strlen(group); break;
		default: return false;
	}

	record = find_record(group_type, group, group_size, &kind);
	if (record == NULL) return false;
	gid = (gid_t)record->group_id;
	dslocal_free(record);
	if (kind != DSLOCAL_GROUP) return false;

	*is_member = 0;
	if ((user_type == ID_TYPE_USERNAME) && (size == (size_t)-1)) size = strlen(user);
	name = copy_user(user_type, user, size, &primary);
	if (name == NULL)
	{
		*error = ENOENT;
		return true;
	}

	count = getgrouplist_2(name, primary, &groups);
	for (i = 0; i < count; i++)
	{
		if (groups[i] == gid) *is_member = 1;
	}

	free(groups);
	free(name);
	*error = 0;
	return true;
}

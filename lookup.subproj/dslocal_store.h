/*
 * Copyright (C) 2027 Lubos Dolezel
 *
 * Reading of the user and group records of the local directory node.
 *
 * The node is a directory of XML property lists, users/<name>.plist and groups/<name>.plist. Each one is a
 * dictionary whose values are arrays of strings. The records are created through Open Directory; this is the reader
 * below it that every process has, so it uses nothing but the C library, keeps no state and needs no daemon.
 */
#ifndef DSLOCAL_STORE_H
#define DSLOCAL_STORE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#pragma GCC visibility push(hidden)

#define DSLOCAL_NODE_PATH "/var/db/dslocal/nodes/Default"

typedef enum
{
	DSLOCAL_USER,
	DSLOCAL_GROUP
} dslocal_kind_t;

typedef struct dslocal_record_s
{
	struct dslocal_record_s *next;

	/* Lists of values; NULL when the record lacks the attribute, otherwise terminated by NULL. */
	char **names;			/* the first one is the name of the record, the others are aliases */
	char **uid;
	char **gid;
	char **home;
	char **shell;
	char **realname;
	char **uuid;
	char **members;			/* names */
	char **member_uuids;
	char **nested_uuids;

	/* The values that a record must have to be an account: uid and gid of a user, gid of a group. */
	uint32_t user_id;
	uint32_t group_id;

	/* An account of the flat file has the same number: a lookup by number has to find that one. */
	int id_is_shadowed;
} dslocal_record_t;

typedef struct
{
	const char *node;		/* the directory of the node */
	const char *passwd;		/* the flat files, whose accounts take precedence */
	const char *group;
} dslocal_paths_t;

/*
 * Parses one property list. Returns NULL if it isn't a well-formed XML property list with a dictionary on top, or
 * lacks a value that makes it an account.
 */
dslocal_record_t *dslocal_parse(dslocal_kind_t kind, const char *data, size_t length);

/* Lookups; the result belongs to the caller. Names are compared without regard to case, as the node does. */
dslocal_record_t *dslocal_find_name(const dslocal_paths_t *paths, dslocal_kind_t kind, const char *name);
dslocal_record_t *dslocal_find_id(const dslocal_paths_t *paths, dslocal_kind_t kind, uint32_t id);
dslocal_record_t *dslocal_find_uuid(const dslocal_paths_t *paths, dslocal_kind_t kind, const uint8_t uuid[16]);
dslocal_record_t *dslocal_find_all(const dslocal_paths_t *paths, dslocal_kind_t kind);
void dslocal_free(dslocal_record_t *list);

/*
 * Adds to *gids the groups of the node that the user is a member of: by name, by UUID, or through a group that is
 * nested in them. *gids holds the *count groups already known, the primary group included.
 */
void dslocal_add_groups(const dslocal_paths_t *paths, const char *user, gid_t **gids, size_t *count);

/*
 * The state a cached record depends on: the directory and the flat file (a), and the record's own file (b). a is 0
 * when a change could still go unnoticed, which makes the record not worth caching.
 */
void dslocal_stamp(const dslocal_paths_t *paths, dslocal_kind_t kind, const char *name, uint64_t *a, uint64_t *b);

#pragma GCC visibility pop

#endif

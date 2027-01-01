/*
 * Copyright (C) 2027 Lubos Dolezel
 *
 * Host test for the reader of the local directory node: the property lists it takes and refuses, damaged input,
 * lookups by name, alias, number and UUID, precedence of the flat files, and group membership.
 */
#include "dslocal_store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(condition) do { if (!(condition)) { \
	fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)

#define HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" \
	"<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n" \
	"<plist version=\"1.0\">\n<dict>\n"
#define TAIL "</dict>\n</plist>\n"
#define ONE(key, value) "\t<key>" key "</key>\n\t<array>\n\t\t<string>" value "</string>\n\t</array>\n"
#define TWO(key, a, b) "\t<key>" key "</key>\n\t<array>\n\t\t<string>" a "</string>\n\t\t<string>" b "</string>\n\t</array>\n"

static const char service[] = HEAD
	TWO("name", "_service", "service") ONE("uid", "399") ONE("gid", "398") ONE("home", "/Library/Service")
	ONE("shell", "/bin/sh") ONE("realname", "R&amp;D &lt;\xc3\xa9&#233;&#x20AC;&gt;")
	ONE("generateduid", "11111111-2222-3333-4444-555555555555") ONE("passwd", "*")
	"\t<key>custom</key>\n\t<array>\n\t\t<data>AAEC</data>\n\t\t<dict><key>a</key><true/></dict>\n\t</array>\n"
	"\t<key>empty</key>\n\t<array/>\n" TAIL;

static dslocal_record_t *
parse(dslocal_kind_t kind, const char *text, size_t length)
{
	/* A copy without a terminator, so that a sanitizer sees each read behind the end. */
	char *copy = malloc(length ? length : 1);
	dslocal_record_t *record;

	memcpy(copy, text, length);
	record = dslocal_parse(kind, copy, length);
	free(copy);
	return record;
}

static int
accepted(dslocal_kind_t kind, const char *text)
{
	dslocal_record_t *record = parse(kind, text, strlen(text));
	int result = record != NULL;

	dslocal_free(record);
	return result;
}

static void
test_parser(void)
{
	dslocal_record_t *r = parse(DSLOCAL_USER, service, sizeof(service) - 1);
	char deep[4096] = HEAD ONE("name", "a") ONE("uid", "1") ONE("gid", "1") "<key>x</key>";
	int i;

	CHECK(r != NULL);
	if (r != NULL)
	{
		CHECK(strcmp(r->names[0], "_service") == 0 && strcmp(r->names[1], "service") == 0 && r->names[2] == NULL);
		CHECK(r->user_id == 399 && r->group_id == 398);
		CHECK(strcmp(r->home[0], "/Library/Service") == 0 && strcmp(r->shell[0], "/bin/sh") == 0);
		CHECK(strcmp(r->realname[0], "R&D <\xc3\xa9\xc3\xa9\xe2\x82\xac>") == 0);
		CHECK(r->members == NULL && r->member_uuids == NULL);
	}
	dslocal_free(r);

	/* numbers */
	r = parse(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "-2") TAIL, strlen(HEAD ONE("name", "g") ONE("gid", "-2") TAIL));
	CHECK(r != NULL && r->group_id == 4294967294u);
	dslocal_free(r);
	CHECK(accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "4294967295") TAIL));
	CHECK(accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") "<key>gid</key><integer>7</integer>" TAIL));
	CHECK(accepted(DSLOCAL_GROUP, HEAD "<key>name</key><string>g</string>" ONE("gid", "7") TAIL));
	CHECK(accepted(DSLOCAL_GROUP, HEAD "<!-- a --><key>name</key><string><![CDATA[a<b>&]]></string>" ONE("gid", "7") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "4294967296") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "99999999999999999999999999") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "-2147483649") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "12x") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "-") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "") TAIL));

	/* not an account */
	CHECK(!accepted(DSLOCAL_USER, HEAD ONE("name", "u") ONE("gid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_USER, HEAD ONE("name", "u") ONE("uid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("gid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD "<key>name</key><array/>" ONE("gid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD "<key>name</key><string/>" ONE("gid", "1") TAIL));

	/* not a property list */
	CHECK(!accepted(DSLOCAL_GROUP, ""));
	CHECK(!accepted(DSLOCAL_GROUP, "bplist00"));
	CHECK(!accepted(DSLOCAL_GROUP, "<plist><array/></plist>"));
	CHECK(!accepted(DSLOCAL_GROUP, "<plist><dict/></plist>"));
	CHECK(!accepted(DSLOCAL_GROUP, "<!DOCTYPE plist [<!ENTITY a \"b\">]>" HEAD ONE("name", "g") ONE("gid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g") ONE("gid", "1") TAIL "<plist/>"));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g&unknown;") ONE("gid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g&#0;") ONE("gid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g&#x110000;") ONE("gid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD ONE("name", "g&#xD800;") ONE("gid", "1") TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD "<string>name</string>" TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD "<key>name</key>" TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD "<key>name</key><array><string>a</array></string>" TAIL));
	CHECK(!accepted(DSLOCAL_GROUP, HEAD "<key>name</key><bogus>a</bogus>" TAIL));

	/* arrays in arrays: a few are fine, without end they would use up the stack */
	for (i = 0; i < 8; i++) strcat(deep, "<array>");
	for (i = 0; i < 8; i++) strcat(deep, "</array>");
	strcat(deep, TAIL);
	CHECK(accepted(DSLOCAL_USER, deep));
	{
		char *endless = malloc(7 * 100000 + 4096);
		strcpy(endless, HEAD "<key>x</key>");
		for (i = 0; i < 100000; i++) memcpy(endless + strlen(HEAD "<key>x</key>") + 7 * i, "<array>", 8);
		CHECK(!accepted(DSLOCAL_USER, endless));
		free(endless);
	}
}

/* Every truncation, and each byte replaced by some that matter to the parser: no crash, no read out of bounds. */
static void
test_damage(void)
{
	static const char marks[] = { '\0', '<', '>', '/', '&', ';', '"', '!', '-', '[', ']', '?', ' ', '#', 'x', '\xff' };
	size_t length = sizeof(service) - 1, i, j;
	char *copy = malloc(length);
	unsigned random = 12345;
	int round;

	for (i = 0; i < length - 1; i++)
	{
		dslocal_record_t *r = parse(DSLOCAL_USER, service, i);
		CHECK(r == NULL);
		dslocal_free(r);
	}

	for (i = 0; i < length; i++)
	{
		for (j = 0; j < sizeof(marks); j++)
		{
			memcpy(copy, service, length);
			copy[i] = marks[j];
			dslocal_free(parse(DSLOCAL_USER, copy, length));
		}
	}

	for (round = 0; round < 20000; round++)
	{
		size_t size = length;
		memcpy(copy, service, length);
		for (j = 0; j < 4; j++)
		{
			size_t from, to, span;
			random = random * 1103515245u + 12345u;
			from = (random >> 8) % length;
			random = random * 1103515245u + 12345u;
			to = (random >> 8) % length;
			random = random * 1103515245u + 12345u;
			span = (random >> 8) % 40;
			if (from + span > length) span = length - from;
			if (to + span > length) span = length - to;
			memmove(copy + to, copy + from, span);
		}
		if (round % 3 == 0) size = (random >> 8) % length;
		dslocal_free(parse(DSLOCAL_USER, copy, size));
	}
	free(copy);
}

static char root[1024];

static const char *
in_root(const char *name)
{
	static char path[2][2048];
	static int which;

	which ^= 1;
	snprintf(path[which], sizeof(path[which]), "%s/%s", root, name);
	return path[which];
}

static void
put(const char *name, const char *text)
{
	FILE *f = fopen(in_root(name), "w");

	CHECK(f != NULL);
	if (f == NULL) return;
	fputs(text, f);
	fclose(f);
}

static int
finds(const dslocal_paths_t *paths, dslocal_kind_t kind, const char *name, const char *expected)
{
	dslocal_record_t *r = dslocal_find_name(paths, kind, name);
	int ok = (expected == NULL) ? (r == NULL) : ((r != NULL) && (strcmp(r->names[0], expected) == 0));

	dslocal_free(r);
	return ok;
}

static int
in_groups(const dslocal_paths_t *paths, const char *user, gid_t base, const char *expected)
{
	gid_t *gids = malloc(sizeof(gid_t));
	size_t count = 1, i;
	char text[256] = "";

	gids[0] = base;
	dslocal_add_groups(paths, user, &gids, &count);
	for (i = 0; i < count; i++) sprintf(text + strlen(text), "%s%u", i ? " " : "", (unsigned)gids[i]);
	free(gids);
	if (strcmp(text, expected) != 0) fprintf(stderr, "groups of %s: %s\n", user, text);
	return strcmp(text, expected) == 0;
}

static void
test_node(void)
{
	static const uint8_t uuid[16] = { 0x11, 0x11, 0x11, 0x11, 0x22, 0x22, 0x33, 0x33, 0x44, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55 };
	char node[2048], passwd[2048], group[2048];
	dslocal_paths_t paths = { node, passwd, group };
	dslocal_record_t *r, *all;
	uint64_t a, b, a2, b2;
	char *big;

	snprintf(node, sizeof(node), "%s/node", root);
	snprintf(passwd, sizeof(passwd), "%s/passwd", root);
	snprintf(group, sizeof(group), "%s/group", root);

	/* no node and no flat files */
	CHECK(finds(&paths, DSLOCAL_USER, "_service", NULL));
	CHECK(dslocal_find_all(&paths, DSLOCAL_GROUP) == NULL);
	CHECK(in_groups(&paths, "alice", 20, "20"));

	CHECK(mkdir(node, 0755) == 0 && mkdir(in_root("node/users"), 0755) == 0 && mkdir(in_root("node/groups"), 0755) == 0);
	put("node/users/_service.plist", service);
	CHECK(finds(&paths, DSLOCAL_USER, "_service", "_service"));

	put("passwd", "# comment\nroot:*:0:0:System:/var/root:/bin/sh\nalice:*:501:20:Alice:/Users/alice:/bin/zsh\nshort\n:::\n");
	put("group", "wheel:*:0:root\nstaff:*:20:root,alice");
	put("outside.plist", service);
	put("node/users/hidden.plist", HEAD TWO("name", "alice", "wonderland") ONE("uid", "777") ONE("gid", "20") TAIL);
	put("node/users/double.plist", HEAD ONE("name", "double") ONE("uid", "501") ONE("gid", "20") TAIL);
	put("node/users/broken.plist", HEAD ONE("name", "broken"));
	put("node/users/empty.plist", "");
	put("node/users/notes.txt", service);
	put("node/users/._service.plist", service);
	CHECK(mkfifo(in_root("node/users/fifo.plist"), 0644) == 0);
	CHECK(mkdir(in_root("node/users/directory.plist"), 0755) == 0);
	put("node/users/secret.plist", HEAD ONE("name", "secret") ONE("uid", "778") ONE("gid", "20") TAIL);
	CHECK(chmod(in_root("node/users/secret.plist"), 0) == 0);
	big = malloc(1024 * 1024 + 2);
	memset(big, ' ', 1024 * 1024 + 1);
	big[1024 * 1024 + 1] = '\0';
	memcpy(big, service, sizeof(service) - 1);
	put("node/users/big.plist", big);
	free(big);

	CHECK(finds(&paths, DSLOCAL_USER, "_service", "_service"));
	CHECK(finds(&paths, DSLOCAL_USER, "service", "_service"));
	CHECK(finds(&paths, DSLOCAL_USER, "_SERVICE", "_service"));
	CHECK(finds(&paths, DSLOCAL_USER, "Service", "_service"));
	CHECK(finds(&paths, DSLOCAL_USER, "servic", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "../../outside", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "._service", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "broken", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "empty", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "fifo", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "directory", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "big", NULL));
	if (geteuid() != 0) CHECK(finds(&paths, DSLOCAL_USER, "secret", NULL));

	/* A record with the name of a flat account doesn't exist, under none of its names. */
	CHECK(finds(&paths, DSLOCAL_USER, "alice", NULL));
	CHECK(finds(&paths, DSLOCAL_USER, "wonderland", NULL));
	r = dslocal_find_id(&paths, DSLOCAL_USER, 777);
	CHECK(r == NULL);
	dslocal_free(r);

	/* One with the number of a flat account is there, but must not answer for the number. */
	r = dslocal_find_name(&paths, DSLOCAL_USER, "double");
	CHECK(r != NULL && r->id_is_shadowed);
	dslocal_free(r);

	r = dslocal_find_id(&paths, DSLOCAL_USER, 399);
	CHECK(r != NULL && strcmp(r->names[0], "_service") == 0 && !r->id_is_shadowed);
	dslocal_free(r);
	r = dslocal_find_uuid(&paths, DSLOCAL_USER, uuid);
	CHECK(r != NULL && r->user_id == 399);
	dslocal_free(r);

	CHECK(unlink(in_root("node/users/secret.plist")) == 0);
	all = dslocal_find_all(&paths, DSLOCAL_USER);
	CHECK(all != NULL && strcmp(all->names[0], "_service") == 0 && all->next != NULL
		&& strcmp(all->next->names[0], "double") == 0 && all->next->next == NULL);
	dslocal_free(all);

	/* membership: by name, by alias, by UUID, by the UUID made of the number, through nested groups, in a cycle */
	put("node/groups/_service.plist", HEAD TWO("name", "_service", "service") ONE("gid", "398") TWO("users", "service", "alice") TAIL);
	put("node/groups/uuid.plist", HEAD ONE("name", "uuid") ONE("gid", "600") ONE("groupmembers", "11111111-2222-3333-4444-555555555555")
		ONE("generateduid", "AAAAAAAA-0000-0000-0000-000000000001") ONE("nestedgroups", "aaaaaaaa-0000-0000-0000-000000000003") TAIL);
	put("node/groups/number.plist", HEAD ONE("name", "number") ONE("gid", "601") ONE("groupmembers", "FFFFEEEE-DDDD-CCCC-BBBB-AAAA000001F5") TAIL);
	put("node/groups/nest.plist", HEAD ONE("name", "nest") ONE("gid", "602") ONE("nestedgroups", "AAAAAAAA-0000-0000-0000-000000000001")
		ONE("generateduid", "AAAAAAAA-0000-0000-0000-000000000003") TAIL);
	put("node/groups/staffnest.plist", HEAD ONE("name", "staffnest") ONE("gid", "603") ONE("nestedgroups", "ABCDEFAB-CDEF-ABCD-EFAB-CDEF00000014") TAIL);
	CHECK(in_groups(&paths, "_service", 398, "398 600 602"));
	CHECK(in_groups(&paths, "service", 12, "12 398 600 602"));
	CHECK(in_groups(&paths, "alice", 20, "20 398 601 603"));
	CHECK(in_groups(&paths, "nobody-here", 99, "99"));
	put("node/groups/zall.plist", HEAD ONE("name", "zall") ONE("gid", "604") ONE("nestedgroups", "ABCDEFAB-CDEF-ABCD-EFAB-CDEF0000003D") TAIL);
	CHECK(in_groups(&paths, "nobody-here", 99, "99 604"));

	/* the stamp of a cached record: none while it is fresh, and another one after a change */
	dslocal_stamp(&paths, DSLOCAL_USER, "_service", &a, &b);
	CHECK(a == 0);
	sleep(3);
	dslocal_stamp(&paths, DSLOCAL_USER, "_service", &a, &b);
	dslocal_stamp(&paths, DSLOCAL_USER, "_service", &a2, &b2);
	CHECK(a != 0 && a == a2 && b == b2);
	dslocal_stamp(&paths, DSLOCAL_USER, "alias-only", &a2, &b2);
	CHECK(a2 == 0);
	put("node/users/_service.plist", service);
	sleep(3);
	dslocal_stamp(&paths, DSLOCAL_USER, "_service", &a2, &b2);
	CHECK(a2 == a && b2 != b);
	CHECK(unlink(in_root("node/users/big.plist")) == 0);
	sleep(3);
	dslocal_stamp(&paths, DSLOCAL_USER, "_service", &a2, &b2);
	CHECK(a2 != 0 && a2 != a);
}

int
main(int argc, char **argv)
{
	if (argc != 2) return 2;
	snprintf(root, sizeof(root), "%s", argv[1]);

	test_parser();
	test_damage();
	test_node();

	if (failures == 0) puts("dslocal-store: all checks passed");
	return failures != 0;
}

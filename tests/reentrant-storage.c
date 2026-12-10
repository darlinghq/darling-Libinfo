/* SPDX-License-Identifier: APSL-2.0
 * Test the actual copy routines on the host. The public Darwin passwd fields
 * absent from Linux headers are represented below; this is not an ABI test.
 */
#include <grp.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include "reentrant-storage.h"

struct passwd {
	char *pw_name, *pw_passwd;
	uid_t pw_uid;
	gid_t pw_gid;
	time_t pw_change;
	char *pw_class, *pw_gecos, *pw_dir, *pw_shell;
	time_t pw_expire;
};

#include "account-copy.inc"

static unsigned checks, failures;
#define CHECK(condition) check((condition), #condition, __LINE__)
static int check(int condition, const char *description, unsigned line)
{
	checks++;
	if (!condition) {
		failures++;
		fprintf(stderr, "line %u: %s\n", line, description);
	}
	return condition;
}

static int contained(const char *base, size_t capacity, const void *pointer, size_t length)
{
	uintptr_t low = (uintptr_t)base, address = (uintptr_t)pointer;
	return pointer != NULL && address >= low && address - low <= capacity &&
		length <= capacity - (address - low);
}

static int text_equal(const char *base, size_t capacity, const char *text, const char *expected)
{
	size_t length = strlen(expected) + 1;
	return contained(base, capacity, text, length) && memcmp(text, expected, length) == 0;
}

static int guards(const unsigned char *storage, size_t offset, size_t capacity, size_t total)
{
	for (size_t i = 0; i < total; i++)
		if ((i < offset || i >= offset + capacity) && storage[i] != 0xa5) return 0;
	return 1;
}

static void group_layout(void)
{
	union { char *alignment; unsigned char bytes[256]; } storage;
	char *members[] = { "one", "two", NULL }, *empty[] = { NULL };
	struct group in = { .gr_name = "team", .gr_passwd = "*", .gr_gid = 42, .gr_mem = members }, out;
	for (size_t shift = 0; shift < 2; shift++) {
		size_t offset = 2 * sizeof(char *) + shift, capacity = 128;
		char *base = (char *)storage.bytes + offset;
		memset(storage.bytes, 0xa5, sizeof(storage.bytes));
		if (!CHECK(copy_group_r(&in, &out, base, capacity) == 0)) continue;
		CHECK(guards(storage.bytes, offset, capacity, sizeof(storage.bytes)));
		CHECK(out.gr_gid == in.gr_gid);
		CHECK(text_equal(base, capacity, out.gr_name, in.gr_name));
		CHECK(text_equal(base, capacity, out.gr_passwd, in.gr_passwd));
		CHECK((uintptr_t)out.gr_mem % __alignof__(char *) == 0);
		if (!CHECK(contained(base, capacity, out.gr_mem, 3 * sizeof(char *)))) continue;
		for (size_t i = 0; i < 3; i++) {
			char *member;
			/* Inspect even an unaligned baseline vector without dereferencing it. */
			memcpy(&member, (char *)out.gr_mem + i * sizeof(member), sizeof(member));
			CHECK(i == 2 ? member == NULL : text_equal(base, capacity, member, members[i]));
		}
	}
	in.gr_mem = empty;
	if (CHECK(copy_group_r(&in, &out, (char *)storage.bytes, sizeof(storage.bytes)) == 0)) {
		char *member;
		if (CHECK(contained((char *)storage.bytes, sizeof(storage.bytes), out.gr_mem, sizeof(member)))) {
			memcpy(&member, out.gr_mem, sizeof(member));
			CHECK(member == NULL);
		}
	}
	in.gr_mem = NULL;
	CHECK(copy_group_r(&in, &out, (char *)storage.bytes, sizeof(storage.bytes)) == 0 && out.gr_mem == NULL);
}

static void group_capacity(void)
{
	union { char *alignment; unsigned char bytes[256]; } storage;
	char *members[] = { "one", "two", NULL };
	struct group in = { .gr_name = "team", .gr_passwd = "*", .gr_gid = 42, .gr_mem = members }, out;
	for (size_t shift = 0; shift < 2; shift++) {
		size_t offset = 2 * sizeof(char *) + shift;
		size_t padding = shift == 0 ? 0 : __alignof__(char *) - 1;
		size_t exact = padding + 3 * sizeof(char *) + 5 + 2 + 4 + 4;
		char *base = (char *)storage.bytes + offset;
		memset(storage.bytes, 0xa5, sizeof(storage.bytes));
		CHECK(copy_group_r(&in, &out, base, exact - 1) != 0);
		CHECK(guards(storage.bytes, 0, 0, sizeof(storage.bytes)));
		CHECK(copy_group_r(&in, &out, base, exact) == 0);
		CHECK(guards(storage.bytes, offset, exact, sizeof(storage.bytes)));
	}
}

static void user_capacity(void)
{
	unsigned char storage[256];
	struct passwd in = { .pw_name = "user", .pw_passwd = "*", .pw_uid = 41, .pw_gid = 42,
		.pw_change = 7, .pw_class = "", .pw_gecos = "Public name", .pw_dir = "/Users/user",
		.pw_shell = "/bin/sh", .pw_expire = 9 }, out;
	const char *strings[] = { in.pw_name, in.pw_passwd, in.pw_class, in.pw_gecos, in.pw_dir, in.pw_shell };
	size_t exact = 0, offset = 17;
	char *base = (char *)storage + offset;
	for (size_t i = 0; i < 6; i++) exact += strlen(strings[i]) + 1;
	memset(storage, 0xa5, sizeof(storage));
	CHECK(copy_user_r(&in, &out, base, exact - 1) != 0);
	CHECK(guards(storage, 0, 0, sizeof(storage)));
	if (!CHECK(copy_user_r(&in, &out, base, exact) == 0)) return;
	CHECK(guards(storage, offset, exact, sizeof(storage)));
	CHECK(out.pw_uid == in.pw_uid && out.pw_gid == in.pw_gid && out.pw_change == 7 && out.pw_expire == 9);
	const char *copied[] = { out.pw_name, out.pw_passwd, out.pw_class, out.pw_gecos, out.pw_dir, out.pw_shell };
	for (size_t i = 0; i < 6; i++) CHECK(text_equal(base, exact, copied[i], strings[i]));
	memset(&in, 0, sizeof(in));
	CHECK(copy_user_r(&in, &out, NULL, 0) == 0);
	CHECK(out.pw_name == NULL && out.pw_passwd == NULL && out.pw_class == NULL &&
		out.pw_gecos == NULL && out.pw_dir == NULL && out.pw_shell == NULL);
}

static void arithmetic(void)
{
	size_t used = SIZE_MAX - 1, bytes = 17;
	CHECK(si_storage_reserve(&used, SIZE_MAX, 1) == 0 && used == SIZE_MAX);
	CHECK(si_storage_reserve(&used, SIZE_MAX, 1) != 0 && used == SIZE_MAX);
	used = 0;
	CHECK(si_storage_string(&used, SIZE_MAX, SIZE_MAX) != 0 && used == 0);
	CHECK(si_storage_vector(SIZE_MAX / sizeof(char *), &bytes) != 0 && bytes == 17);
	CHECK(si_storage_vector(0, &bytes) == 0 && bytes == sizeof(char *));
	used = INT_MAX;
	CHECK(si_storage_reserve(&used, SIZE_MAX, 1) == 0 && used == (size_t)INT_MAX + 1);
	CHECK(_Generic(&copy_user_r, int (*)(struct passwd *, struct passwd *, char *, size_t): 1, default: 0));
	CHECK(_Generic(&copy_group_r, int (*)(struct group *, struct group *, char *, size_t): 1, default: 0));
}

int main(void)
{
	group_layout();
	group_capacity();
	user_capacity();
	arithmetic();
	printf("reentrant storage: %u checks, %u failures\n", checks, failures);
	return failures != 0;
}

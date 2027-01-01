/*
 * Copyright (C) 2027 Lubos Dolezel
 *
 * Reading of the user and group records of the local directory node; see dslocal_store.h.
 */
#include "dslocal_store.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* A record is a few hundred bytes. Whatever is larger than this isn't read into every process that asks for a user. */
#define MAX_RECORD_SIZE (1024 * 1024)
#define MAX_FLAT_FILE_SIZE (16 * 1024 * 1024)
#define MAX_DEPTH 32
#define MAX_PATH_LENGTH 1024

#ifdef __APPLE__
#define MTIME(sb) ((sb).st_mtimespec)
#else
#define MTIME(sb) ((sb).st_mtim)
#endif

/* ---- lists of strings ---- */

static void
free_strings(char **list)
{
	size_t i;

	if (list == NULL) return;
	for (i = 0; list[i] != NULL; i++) free(list[i]);
	free(list);
}

static char
fold(char c)
{
	return ((c >= 'A') && (c <= 'Z')) ? (char)(c - 'A' + 'a') : c;
}

/* ASCII only and independent of the locale, which the caller may have changed. */
static int
same_name(const char *a, const char *b)
{
	while ((*a != '\0') && (fold(*a) == fold(*b)))
	{
		a++;
		b++;
	}

	return fold(*a) == fold(*b);
}

static int
has_name(char **list, const char *name)
{
	size_t i;

	if (list == NULL) return 0;
	for (i = 0; list[i] != NULL; i++)
	{
		if (same_name(list[i], name)) return 1;
	}

	return 0;
}

/* A whole decimal number of 32 bits; ids such as -2 are written signed or unsigned. */
static int
parse_id(const char *s, uint32_t *id)
{
	uint64_t value = 0;
	int negative = 0;

	if (*s == '-')
	{
		negative = 1;
		s++;
	}

	if (*s == '\0') return 0;

	for (; *s != '\0'; s++)
	{
		if ((*s < '0') || (*s > '9')) return 0;
		value = value * 10 + (uint64_t)(*s - '0');
		if (value > UINT32_MAX) return 0;
	}

	if (negative)
	{
		if (value > (uint64_t)INT32_MAX + 1) return 0;
		*id = (uint32_t)0 - (uint32_t)value;
	}
	else
	{
		*id = (uint32_t)value;
	}

	return 1;
}

static int
hex_digit(char c)
{
	if ((c >= '0') && (c <= '9')) return c - '0';
	c = fold(c);
	if ((c >= 'a') && (c <= 'f')) return c - 'a' + 10;
	return -1;
}

static int
parse_uuid(const char *s, uint8_t uuid[16])
{
	int i, high, low;

	for (i = 0; i < 16; i++)
	{
		if (((i == 4) || (i == 6) || (i == 8) || (i == 10)) && (*s++ != '-')) return 0;
		high = hex_digit(s[0]);
		if (high < 0) return 0;
		low = hex_digit(s[1]);
		if (low < 0) return 0;
		uuid[i] = (uint8_t)((high << 4) | low);
		s += 2;
	}

	return *s == '\0';
}

static int
has_uuid(char **list, const uint8_t uuid[16])
{
	uint8_t other[16];
	size_t i;

	if (list == NULL) return 0;
	for (i = 0; list[i] != NULL; i++)
	{
		if (parse_uuid(list[i], other) && (memcmp(uuid, other, 16) == 0)) return 1;
	}

	return 0;
}

/* ---- XML property lists ---- */

typedef struct
{
	const char *at;
	const char *end;
} parser_t;

typedef enum
{
	TAG_OPEN,
	TAG_CLOSE,
	TAG_EMPTY
} tag_form_t;

typedef struct
{
	const char *name;
	size_t length;
	tag_form_t form;
} tag_t;

typedef struct
{
	char **items;
	size_t count;
} strings_t;

static int
is_space(char c)
{
	return (c == ' ') || (c == '\t') || (c == '\n') || (c == '\r');
}

static int
starts_with(const parser_t *p, const char *text)
{
	size_t length = strlen(text);

	return ((size_t)(p->end - p->at) >= length) && (memcmp(p->at, text, length) == 0);
}

/* Moves behind the next occurrence of text. */
static int
skip_past(parser_t *p, const char *text)
{
	for (; p->at < p->end; p->at++)
	{
		if (starts_with(p, text))
		{
			p->at += strlen(text);
			return 1;
		}
	}

	return 0;
}

/* Skips what may stand between elements: white space, comments, processing instructions, the document type. */
static int
skip_misc(parser_t *p)
{
	while (p->at < p->end)
	{
		if (is_space(*p->at))
		{
			p->at++;
		}
		else if (starts_with(p, "<!--"))
		{
			p->at += 4;
			if (!skip_past(p, "-->")) return 0;
		}
		else if (starts_with(p, "<?"))
		{
			if (!skip_past(p, "?>")) return 0;
		}
		else if (starts_with(p, "<!DOCTYPE"))
		{
			/* One with declarations of its own isn't a property list. */
			for (; (p->at < p->end) && (*p->at != '>'); p->at++)
			{
				if (*p->at == '[') return 0;
			}
			if (p->at == p->end) return 0;
			p->at++;
		}
		else
		{
			break;
		}
	}

	return 1;
}

static int
next_tag(parser_t *p, tag_t *tag)
{
	char quote = '\0';

	if (!skip_misc(p)) return 0;
	if ((p->at == p->end) || (*p->at != '<')) return 0;
	p->at++;

	tag->form = TAG_OPEN;
	if ((p->at < p->end) && (*p->at == '/'))
	{
		tag->form = TAG_CLOSE;
		p->at++;
	}

	tag->name = p->at;
	while ((p->at < p->end) && (*p->at != '>') && (*p->at != '/') && !is_space(*p->at)) p->at++;
	tag->length = (size_t)(p->at - tag->name);
	if (tag->length == 0) return 0;

	/* No element of a property list has an attribute that matters here. */
	for (; p->at < p->end; p->at++)
	{
		if (quote != '\0')
		{
			if (*p->at == quote) quote = '\0';
		}
		else if ((*p->at == '"') || (*p->at == '\''))
		{
			quote = *p->at;
		}
		else if (*p->at == '>')
		{
			if (p->at[-1] == '/')
			{
				if (tag->form == TAG_CLOSE) return 0;
				tag->form = TAG_EMPTY;
			}
			p->at++;
			return 1;
		}
	}

	return 0;
}

static int
tag_is(const tag_t *tag, const char *name)
{
	return (strlen(name) == tag->length) && (memcmp(tag->name, name, tag->length) == 0);
}

static int
closes(parser_t *p, const tag_t *opened)
{
	tag_t tag;

	return next_tag(p, &tag) && (tag.form == TAG_CLOSE) && (tag.length == opened->length)
		&& (memcmp(tag.name, opened->name, tag.length) == 0);
}

static size_t
put_utf8(char *out, uint32_t c)
{
	if (c < 0x80)
	{
		out[0] = (char)c;
		return 1;
	}
	if (c < 0x800)
	{
		out[0] = (char)(0xc0 | (c >> 6));
		out[1] = (char)(0x80 | (c & 0x3f));
		return 2;
	}
	if (c < 0x10000)
	{
		out[0] = (char)(0xe0 | (c >> 12));
		out[1] = (char)(0x80 | ((c >> 6) & 0x3f));
		out[2] = (char)(0x80 | (c & 0x3f));
		return 3;
	}
	out[0] = (char)(0xf0 | (c >> 18));
	out[1] = (char)(0x80 | ((c >> 12) & 0x3f));
	out[2] = (char)(0x80 | ((c >> 6) & 0x3f));
	out[3] = (char)(0x80 | (c & 0x3f));
	return 4;
}

/* Reads the reference at p->at, which is a '&'. */
static size_t
read_reference(parser_t *p, char *out)
{
	static const struct { const char *text; char c; } named[] =
	{
		{ "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' }
	};
	uint32_t c = 0;
	size_t i;
	int digit, hexadecimal;

	for (i = 0; i < sizeof(named) / sizeof(named[0]); i++)
	{
		if (starts_with(p, named[i].text))
		{
			p->at += strlen(named[i].text);
			out[0] = named[i].c;
			return 1;
		}
	}

	if (!starts_with(p, "&#")) return 0;
	p->at += 2;
	hexadecimal = (p->at < p->end) && (*p->at == 'x');
	if (hexadecimal) p->at++;

	for (i = 0; (p->at < p->end) && (*p->at != ';'); p->at++, i++)
	{
		digit = hex_digit(*p->at);
		if ((digit < 0) || (!hexadecimal && (digit > 9))) return 0;
		c = c * (hexadecimal ? 16 : 10) + (uint32_t)digit;
		if (c > 0x10ffff) return 0;
	}

	if ((p->at == p->end) || (i == 0) || (c == 0) || ((c >= 0xd800) && (c < 0xe000))) return 0;
	p->at++;
	return put_utf8(out, c);
}

typedef struct
{
	char *data;
	size_t length;
	size_t room;
} text_t;

static int
append(text_t *text, const char *data, size_t length)
{
	char *grown;
	size_t room;

	if (text->room - text->length < length)
	{
		room = text->room + length + 32 + text->room / 2;
		grown = realloc(text->data, room);
		if (grown == NULL) return 0;
		text->data = grown;
		text->room = room;
	}

	memcpy(text->data + text->length, data, length);
	text->length += length;
	return 1;
}

/* Reads the text up to and including the closing tag of the element. */
static char *
read_text(parser_t *p, const tag_t *element)
{
	text_t text = { NULL, 0, 0 };
	char character[4];
	const char *start;
	size_t length;

	while (p->at < p->end)
	{
		if (starts_with(p, "<![CDATA["))
		{
			p->at += 9;
			start = p->at;
			if (!skip_past(p, "]]>")) break;
			length = (size_t)(p->at - start) - 3;
			if ((memchr(start, '\0', length) != NULL) || !append(&text, start, length)) break;
		}
		else if (starts_with(p, "<!--"))
		{
			p->at += 4;
			if (!skip_past(p, "-->")) break;
		}
		else if (*p->at == '<')
		{
			if (!closes(p, element) || !append(&text, "", 1)) break;
			return text.data;
		}
		else if (*p->at == '&')
		{
			length = read_reference(p, character);
			if ((length == 0) || !append(&text, character, length)) break;
		}
		else
		{
			start = p->at;
			while ((p->at < p->end) && (*p->at != '<') && (*p->at != '&') && (*p->at != '\0')) p->at++;
			if ((p->at == start) || !append(&text, start, (size_t)(p->at - start))) break;
		}
	}

	free(text.data);
	return NULL;
}

static int
add_string(strings_t *list, char *text)
{
	char **items = realloc(list->items, (list->count + 2) * sizeof(char *));

	if (items == NULL) return 0;
	items[list->count++] = text;
	items[list->count] = NULL;
	list->items = items;
	return 1;
}

/*
 * Reads the value that starts with the tag. Its strings, and those of an array, go to the list unless that is NULL;
 * values of other types are only checked.
 */
static int
read_value(parser_t *p, const tag_t *tag, strings_t *list, int depth)
{
	tag_t inner;
	char *text;
	int is_dictionary = tag_is(tag, "dict");

	if (tag->form == TAG_CLOSE) return 0;

	if (is_dictionary || tag_is(tag, "array"))
	{
		if (depth >= MAX_DEPTH) return 0;
		if (tag->form == TAG_EMPTY) return 1;

		for (;;)
		{
			if (!next_tag(p, &inner)) return 0;
			if (inner.form == TAG_CLOSE) return tag_is(&inner, is_dictionary ? "dict" : "array");

			if (is_dictionary)
			{
				if (!tag_is(&inner, "key")) return 0;
				if (inner.form == TAG_OPEN)
				{
					text = read_text(p, &inner);
					if (text == NULL) return 0;
					free(text);
				}
				if (!next_tag(p, &inner)) return 0;
			}

			if (!read_value(p, &inner, (is_dictionary || (depth > 1)) ? NULL : list, depth + 1)) return 0;
		}
	}

	if (tag_is(tag, "true") || tag_is(tag, "false"))
	{
		return (tag->form == TAG_EMPTY) || closes(p, tag);
	}

	if (!tag_is(tag, "string") && !tag_is(tag, "integer") && !tag_is(tag, "real") && !tag_is(tag, "date")
		&& !tag_is(tag, "data")) return 0;

	if (tag->form == TAG_EMPTY) text = calloc(1, 1);
	else text = read_text(p, tag);
	if (text == NULL) return 0;

	/* A number is accepted for an id: some tools write it so. */
	if ((list == NULL) || !(tag_is(tag, "string") || tag_is(tag, "integer")))
	{
		free(text);
		return 1;
	}

	if (!add_string(list, text))
	{
		free(text);
		return 0;
	}

	return 1;
}

static char ***
field_for_key(dslocal_record_t *record, const char *key)
{
	if (strcmp(key, "name") == 0) return &record->names;
	if (strcmp(key, "uid") == 0) return &record->uid;
	if (strcmp(key, "gid") == 0) return &record->gid;
	if (strcmp(key, "home") == 0) return &record->home;
	if (strcmp(key, "shell") == 0) return &record->shell;
	if (strcmp(key, "realname") == 0) return &record->realname;
	if (strcmp(key, "generateduid") == 0) return &record->uuid;
	if (strcmp(key, "users") == 0) return &record->members;
	if (strcmp(key, "groupmembers") == 0) return &record->member_uuids;
	if (strcmp(key, "nestedgroups") == 0) return &record->nested_uuids;
	return NULL;
}

static int
read_record(parser_t *p, dslocal_record_t *record)
{
	strings_t list;
	tag_t tag;
	char ***field;
	char *key;
	int ok;

	if (starts_with(p, "\xef\xbb\xbf")) p->at += 3;
	if (!next_tag(p, &tag) || !tag_is(&tag, "plist") || (tag.form != TAG_OPEN)) return 0;
	if (!next_tag(p, &tag) || !tag_is(&tag, "dict") || (tag.form != TAG_OPEN)) return 0;

	for (;;)
	{
		if (!next_tag(p, &tag)) return 0;
		if (tag.form == TAG_CLOSE) break;
		if (!tag_is(&tag, "key") || (tag.form != TAG_OPEN)) return 0;
		key = read_text(p, &tag);
		if (key == NULL) return 0;
		field = field_for_key(record, key);
		free(key);

		list.items = NULL;
		list.count = 0;
		ok = next_tag(p, &tag) && read_value(p, &tag, (field != NULL) ? &list : NULL, 1);
		if (!ok)
		{
			free_strings(list.items);
			return 0;
		}

		if (field != NULL)
		{
			free_strings(*field);
			*field = list.items;
		}
	}

	if (!tag_is(&tag, "dict")) return 0;
	if (!next_tag(p, &tag) || !tag_is(&tag, "plist") || (tag.form != TAG_CLOSE)) return 0;
	return skip_misc(p) && (p->at == p->end);
}

void
dslocal_free(dslocal_record_t *list)
{
	dslocal_record_t *next;

	for (; list != NULL; list = next)
	{
		next = list->next;
		free_strings(list->names);
		free_strings(list->uid);
		free_strings(list->gid);
		free_strings(list->home);
		free_strings(list->shell);
		free_strings(list->realname);
		free_strings(list->uuid);
		free_strings(list->members);
		free_strings(list->member_uuids);
		free_strings(list->nested_uuids);
		free(list);
	}
}

dslocal_record_t *
dslocal_parse(dslocal_kind_t kind, const char *data, size_t length)
{
	dslocal_record_t *record;
	parser_t p;

	record = calloc(1, sizeof(*record));
	if (record == NULL) return NULL;

	p.at = data;
	p.end = data + length;
	if (!read_record(&p, record)
		|| (record->names == NULL) || (record->names[0][0] == '\0')
		|| (record->gid == NULL) || !parse_id(record->gid[0], &record->group_id)
		|| ((kind == DSLOCAL_USER) && ((record->uid == NULL) || !parse_id(record->uid[0], &record->user_id))))
	{
		dslocal_free(record);
		return NULL;
	}

	return record;
}

/* ---- files ---- */

/* Reads a regular file of at most limit bytes; whatever else has the name is treated as absent. */
static char *
read_file(const char *path, size_t limit, size_t *length)
{
	struct stat sb;
	char *data = NULL;
	size_t size, done = 0;
	ssize_t got = 0;
	int fd;

	/* Without O_NONBLOCK a FIFO in the directory would stop every lookup. */
	fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return NULL;

	if ((fstat(fd, &sb) == 0) && S_ISREG(sb.st_mode) && (sb.st_size >= 0) && ((uint64_t)sb.st_size <= limit))
	{
		size = (size_t)sb.st_size;
		data = malloc(size + 1);
		while ((data != NULL) && (done < size) && ((got = read(fd, data + done, size - done)) > 0)) done += (size_t)got;
	}

	close(fd);
	if (data == NULL) return NULL;

	if (got < 0)
	{
		free(data);
		return NULL;
	}

	data[done] = '\0';
	*length = done;
	return data;
}

static int
directory_path(const dslocal_paths_t *paths, dslocal_kind_t kind, char *path)
{
	int n = snprintf(path, MAX_PATH_LENGTH, "%s/%s", paths->node, (kind == DSLOCAL_USER) ? "users" : "groups");

	return (n > 0) && (n < MAX_PATH_LENGTH);
}

static int
record_path(const dslocal_paths_t *paths, dslocal_kind_t kind, const char *name, char *path)
{
	int n;

	/* The name comes from the caller: it must not lead out of the directory. */
	if ((name[0] == '\0') || (name[0] == '.') || (strchr(name, '/') != NULL)) return 0;
	n = snprintf(path, MAX_PATH_LENGTH, "%s/%s/%s.plist", paths->node, (kind == DSLOCAL_USER) ? "users" : "groups",
		name);
	return (n > 0) && (n < MAX_PATH_LENGTH);
}

static dslocal_record_t *
load_record(dslocal_kind_t kind, const char *path)
{
	dslocal_record_t *record;
	size_t length;
	char *data = read_file(path, MAX_RECORD_SIZE, &length);

	if (data == NULL) return NULL;
	record = dslocal_parse(kind, data, length);
	free(data);
	return record;
}

/*
 * Compares a record with the accounts of the flat file (its contents, or NULL). One of the same name hides the
 * record, one of the same number only takes the lookups by number.
 */
static int
is_hidden(dslocal_kind_t kind, const char *flat, dslocal_record_t *record)
{
	const char *line, *end, *name_end, *number;
	char digits[16];
	uint32_t id, own = (kind == DSLOCAL_USER) ? record->user_id : record->group_id;
	size_t length = strlen(record->names[0]), n;

	record->id_is_shadowed = 0;
	if (flat == NULL) return 0;

	for (line = flat; *line != '\0'; line = (*end == '\n') ? end + 1 : end)
	{
		end = line + strcspn(line, "\n");
		if (*line == '#') continue;

		name_end = memchr(line, ':', (size_t)(end - line));
		if (name_end == NULL) continue;
		if (((size_t)(name_end - line) == length) && (memcmp(line, record->names[0], length) == 0)) return 1;

		number = memchr(name_end + 1, ':', (size_t)(end - name_end - 1));
		if (number == NULL) continue;
		number++;
		for (n = 0; (n < sizeof(digits) - 1) && (number < end) && (*number != ':'); n++) digits[n] = *number++;
		digits[n] = '\0';
		if (parse_id(digits, &id) && (id == own)) record->id_is_shadowed = 1;
	}

	return 0;
}

typedef struct
{
	const char *name;		/* each of these restricts the result if it isn't NULL */
	const uint32_t *id;
	const uint8_t *uuid;
} criteria_t;

static int
matches(const dslocal_record_t *record, dslocal_kind_t kind, const criteria_t *wanted)
{
	if ((wanted->name != NULL) && !has_name(record->names, wanted->name)) return 0;
	if ((wanted->id != NULL)
		&& (*wanted->id != ((kind == DSLOCAL_USER) ? record->user_id : record->group_id))) return 0;
	if ((wanted->uuid != NULL) && !has_uuid(record->uuid, wanted->uuid)) return 0;
	return 1;
}

static char *
read_flat_file(const dslocal_paths_t *paths, dslocal_kind_t kind)
{
	size_t length;
	const char *path = (kind == DSLOCAL_USER) ? paths->passwd : paths->group;

	return (path == NULL) ? NULL : read_file(path, MAX_FLAT_FILE_SIZE, &length);
}

/* All matching records, sorted by name so that the result doesn't depend on the order of the directory. */
static dslocal_record_t *
scan(const dslocal_paths_t *paths, dslocal_kind_t kind, const criteria_t *wanted)
{
	char path[MAX_PATH_LENGTH];
	struct dirent *entry;
	dslocal_record_t *list = NULL, *record, **place;
	char *flat = NULL;
	int flat_was_read = 0;
	size_t length;
	DIR *directory;

	if (!directory_path(paths, kind, path)) return NULL;
	directory = opendir(path);
	if (directory == NULL) return NULL;

	while ((entry = readdir(directory)) != NULL)
	{
		char name[sizeof(entry->d_name)];

		length = strlen(entry->d_name);
		if ((length <= 6) || (strcmp(entry->d_name + length - 6, ".plist") != 0)) continue;
		memcpy(name, entry->d_name, length - 6);
		name[length - 6] = '\0';
		if (!record_path(paths, kind, name, path)) continue;

		record = load_record(kind, path);
		if (record == NULL) continue;

		if (!matches(record, kind, wanted))
		{
			dslocal_free(record);
			continue;
		}

		if (!flat_was_read)
		{
			flat = read_flat_file(paths, kind);
			flat_was_read = 1;
		}

		if (is_hidden(kind, flat, record))
		{
			dslocal_free(record);
			continue;
		}

		for (place = &list; (*place != NULL) && (strcmp((*place)->names[0], record->names[0]) < 0); place = &(*place)->next);
		record->next = *place;
		*place = record;
	}

	closedir(directory);
	free(flat);
	return list;
}

static dslocal_record_t *
first_of(dslocal_record_t *list)
{
	if (list != NULL)
	{
		dslocal_free(list->next);
		list->next = NULL;
	}

	return list;
}

dslocal_record_t *
dslocal_find_name(const dslocal_paths_t *paths, dslocal_kind_t kind, const char *name)
{
	char path[MAX_PATH_LENGTH];
	criteria_t wanted = { NULL, NULL, NULL };
	dslocal_record_t *record = NULL;
	char *flat;
	int hidden;

	if ((name == NULL) || (name[0] == '\0')) return NULL;

	/* The file is normally called like the record; aliases and other spellings need a look at all of them. */
	if (record_path(paths, kind, name, path)) record = load_record(kind, path);
	if ((record != NULL) && same_name(record->names[0], name))
	{
		flat = read_flat_file(paths, kind);
		hidden = is_hidden(kind, flat, record);
		free(flat);
		if (!hidden) return record;
	}
	dslocal_free(record);

	wanted.name = name;
	return first_of(scan(paths, kind, &wanted));
}

dslocal_record_t *
dslocal_find_id(const dslocal_paths_t *paths, dslocal_kind_t kind, uint32_t id)
{
	criteria_t wanted = { NULL, NULL, NULL };

	wanted.id = &id;
	return first_of(scan(paths, kind, &wanted));
}

dslocal_record_t *
dslocal_find_uuid(const dslocal_paths_t *paths, dslocal_kind_t kind, const uint8_t uuid[16])
{
	criteria_t wanted = { NULL, NULL, NULL };

	wanted.uuid = uuid;
	return first_of(scan(paths, kind, &wanted));
}

dslocal_record_t *
dslocal_find_all(const dslocal_paths_t *paths, dslocal_kind_t kind)
{
	criteria_t wanted = { NULL, NULL, NULL };

	return scan(paths, kind, &wanted);
}

/* ---- membership ---- */

/* The UUID that an account without one of its own is known by: a fixed prefix and the number. */
static void
number_uuid(dslocal_kind_t kind, uint32_t id, uint8_t uuid[16])
{
	static const uint8_t user[12] = { 0xff, 0xff, 0xee, 0xee, 0xdd, 0xdd, 0xcc, 0xcc, 0xbb, 0xbb, 0xaa, 0xaa };
	static const uint8_t group[12] = { 0xab, 0xcd, 0xef, 0xab, 0xcd, 0xef, 0xab, 0xcd, 0xef, 0xab, 0xcd, 0xef };

	memcpy(uuid, (kind == DSLOCAL_USER) ? user : group, 12);
	uuid[12] = (uint8_t)(id >> 24);
	uuid[13] = (uint8_t)(id >> 16);
	uuid[14] = (uint8_t)(id >> 8);
	uuid[15] = (uint8_t)id;
}

/* The number of an account of the flat file. */
static int
flat_id(const char *flat, const char *name, uint32_t *id)
{
	const char *line, *end, *number;
	char digits[16];
	size_t length = strlen(name), n;

	for (line = flat; *line != '\0'; line = (*end == '\n') ? end + 1 : end)
	{
		end = line + strcspn(line, "\n");
		if (((size_t)(end - line) <= length) || (line[length] != ':') || (memcmp(line, name, length) != 0)) continue;
		number = memchr(line + length + 1, ':', (size_t)(end - line) - length - 1);
		if (number == NULL) continue;
		number++;
		for (n = 0; (n < sizeof(digits) - 1) && (number < end) && (*number != ':'); n++) digits[n] = *number++;
		digits[n] = '\0';
		if (parse_id(digits, id)) return 1;
	}

	return 0;
}

static int
has_gid(const gid_t *gids, size_t count, gid_t gid)
{
	size_t i;

	for (i = 0; i < count; i++)
	{
		if (gids[i] == gid) return 1;
	}

	return 0;
}

static int
add_gid(gid_t **gids, size_t *count, gid_t gid)
{
	gid_t *grown;

	if (has_gid(*gids, *count, gid)) return 1;
	grown = realloc(*gids, (*count + 1) * sizeof(gid_t));
	if (grown == NULL) return 0;
	grown[(*count)++] = gid;
	*gids = grown;
	return 1;
}

static int
nests_known_group(const dslocal_record_t *group, const dslocal_record_t *groups, const gid_t *gids, size_t count)
{
	/* everyone and localaccounts: on macOS the system calculates their members, which are all accounts */
	static const gid_t of_all[] = { 12, 61 };
	const dslocal_record_t *other;
	uint8_t uuid[16];
	size_t i;

	if (group->nested_uuids == NULL) return 0;

	for (i = 0; i < sizeof(of_all) / sizeof(of_all[0]); i++)
	{
		number_uuid(DSLOCAL_GROUP, of_all[i], uuid);
		if (has_uuid(group->nested_uuids, uuid)) return 1;
	}

	for (i = 0; i < count; i++)
	{
		number_uuid(DSLOCAL_GROUP, gids[i], uuid);
		if (has_uuid(group->nested_uuids, uuid)) return 1;
	}

	for (other = groups; other != NULL; other = other->next)
	{
		if ((other != group) && (other->uuid != NULL) && parse_uuid(other->uuid[0], uuid)
			&& has_gid(gids, count, other->group_id) && has_uuid(group->nested_uuids, uuid)) return 1;
	}

	return 0;
}

void
dslocal_add_groups(const dslocal_paths_t *paths, const char *user, gid_t **gids, size_t *count)
{
	dslocal_record_t *groups, *group, *account;
	uint8_t by_number[16], own[16];
	int has_number = 0, has_own = 0, changed;
	uint32_t id;
	size_t i;
	char *flat;

	groups = dslocal_find_all(paths, DSLOCAL_GROUP);
	if (groups == NULL) return;

	account = NULL;
	flat = read_flat_file(paths, DSLOCAL_USER);
	if ((flat != NULL) && flat_id(flat, user, &id)) has_number = 1;
	free(flat);
	if (!has_number)
	{
		account = dslocal_find_name(paths, DSLOCAL_USER, user);
		if (account != NULL)
		{
			id = account->user_id;
			has_number = 1;
			has_own = (account->uuid != NULL) && parse_uuid(account->uuid[0], own);
		}
	}
	if (has_number) number_uuid(DSLOCAL_USER, id, by_number);

	for (group = groups; group != NULL; group = group->next)
	{
		int member = has_name(group->members, user)
			|| (has_number && has_uuid(group->member_uuids, by_number))
			|| (has_own && has_uuid(group->member_uuids, own));

		for (i = 0; !member && (account != NULL) && (account->names[i] != NULL); i++)
		{
			member = has_name(group->members, account->names[i]);
		}

		if (member && !add_gid(gids, count, group->group_id)) goto done;
	}

	/* Each round adds a group, so that this ends even if groups are nested in each other. */
	do
	{
		changed = 0;
		for (group = groups; group != NULL; group = group->next)
		{
			if (has_gid(*gids, *count, group->group_id)) continue;
			if (!nests_known_group(group, groups, *gids, *count)) continue;
			if (!add_gid(gids, count, group->group_id)) goto done;
			changed = 1;
		}
	} while (changed);

done:
	dslocal_free(account);
	dslocal_free(groups);
}

/* ---- validity of cached records ---- */

static uint64_t
file_stamp(const char *path, time_t now)
{
	struct stat sb;
	uint64_t stamp;

	if (stat(path, &sb) != 0) return 1;

	/* Another change within the same tick of the file system's clock would look the same. */
	if ((now - sb.st_mtime >= 0) && (now - sb.st_mtime < 2)) return 0;

	stamp = (uint64_t)MTIME(sb).tv_sec * 1000000000u + (uint64_t)MTIME(sb).tv_nsec;
	stamp = stamp * 31 + (uint64_t)sb.st_ino;
	stamp = stamp * 31 + (uint64_t)sb.st_size;
	return (stamp < 2) ? 2 : stamp;
}

void
dslocal_stamp(const dslocal_paths_t *paths, dslocal_kind_t kind, const char *name, uint64_t *a, uint64_t *b)
{
	char path[MAX_PATH_LENGTH];
	uint64_t directory, flat;
	time_t now = time(NULL);

	*a = 0;
	*b = 0;

	if (!directory_path(paths, kind, path)) return;
	directory = file_stamp(path, now);
	flat = file_stamp((kind == DSLOCAL_USER) ? paths->passwd : paths->group, now);
	if (!record_path(paths, kind, name, path)) return;
	*b = file_stamp(path, now);
	if ((directory == 0) || (flat == 0) || (*b < 2)) return;

	*a = directory * 31 + flat;
}

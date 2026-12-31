/*
 * Darling - DNS resolver module
 * Copyright (c) 2015 Lubos Dolezel, All rights reserved.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 3.0 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library.
 */

#if !__BLOCKS__
#include "../libinfo_ppc_once.h"
#endif
#include "../lookup.subproj/si_module.h"
#include <dispatch/dispatch.h>
#include <resolv.h>
#include <stdio.h>
#include <stdbool.h>
#include <time.h>
#include <string.h>

// One DNS query with resolver state of its own. res_query keeps a single state for the whole process, so
// lookups running at the same time on different threads (libcurl's threaded resolver starts several)
// overwrote each other's and nearly all of them failed.
static int
dr_query(const char *name, int class, int type, u_char *answer, int anslen)
{
	struct __res_state state;
	int l;

	memset(&state, 0, sizeof(state));
	if (res_ninit(&state) != 0)
		return -1;
	l = res_nquery(&state, name, class, type, answer, anslen);
	res_ndestroy(&state);
	return l;
}

static int
dr_is_valid(si_mod_t *si, si_item_t *item)
{
	return 0;
}

static void
dr_close(si_mod_t *si)
{
}

static si_item_t *
dr_hostbyname(si_mod_t *si, const char *name, int af, const char *interface, uint32_t *err)
{
	int type, l, i, j, elem_length;
	unsigned char buf[4096];
	ns_msg msg;
	ns_rr rr;
	char* addr_buf;
	void** addr_ptrs;
	uint64_t ttl_end;

	if (af == AF_INET)
	{
		elem_length = 4;
		type = ns_t_a;
	}
	else if (af == AF_INET6)
	{
		elem_length = 16;
		type = ns_t_aaaa;
	}
	else
		return NULL;

	l = dr_query(name, ns_c_in, type, buf, sizeof(buf));
	if (l < 0)
		return NULL;

	ns_initparse(buf, l, &msg);
	l = ns_msg_count(msg, ns_s_an);

	addr_buf = (char*) __builtin_alloca(l * elem_length);
	addr_ptrs = (void**) __builtin_alloca((l+1) * sizeof(void*));
	addr_ptrs[l] = NULL;

	for (i = 0, j = 0; i < l; i++)
	{
		const unsigned char* data;
		int type;

		ns_parserr(&msg, ns_s_an, i, &rr);
		data = ns_rr_rdata(rr);
		type = ns_rr_type(rr);

		if ((af == AF_INET && type == ns_t_a)
				|| (af == AF_INET6 && type == ns_t_aaaa))
		{
			memcpy(addr_buf + (j*elem_length), data, elem_length);
			addr_ptrs[j] = addr_buf + (j*elem_length);
			j++;
		}
	}
	addr_ptrs[j] = NULL;

	ttl_end = time(NULL) + rr.ttl;
	if (af == AF_INET)
	{
		return (si_item_t *)LI_ils_create("L4488s*44a", (unsigned long)si, CATEGORY_HOST_IPV4, 1, ttl_end,
				0LL, name, NULL, af, elem_length, addr_ptrs);
	}
	else if (af == AF_INET6)
	{
		return (si_item_t *)LI_ils_create("L4488s*44c", (unsigned long)si, CATEGORY_HOST_IPV6, 1, ttl_end,
				0LL, name, NULL, af, elem_length, addr_ptrs);
	}
	return NULL;
}

static si_item_t *
dr_hostbyaddr(si_mod_t *si, const void *addr, int af, const char *interface, uint32_t *err)
{
	char ptr[100];
	char name[NS_MAXDNAME];
	unsigned char buf[4096];
	const unsigned char *ip = addr;
	void *addresses[2] = { (void *)addr, NULL };
	ns_msg msg;
	ns_rr rr;
	int len, i, address_length, category;
	uint64_t ttl_end;

	if (af == AF_INET)
	{
		snprintf(ptr, sizeof(ptr), "%u.%u.%u.%u.in-addr.arpa", ip[3], ip[2], ip[1], ip[0]);
		address_length = sizeof(struct in_addr);
		category = CATEGORY_HOST_IPV4;
	}
	else if (af == AF_INET6)
	{
		struct in6_addr ip6;
		memcpy(&ip6, addr, sizeof(ip6));
		if (IN6_IS_ADDR_V4MAPPED(&ip6))
		{
			snprintf(ptr, sizeof(ptr), "%u.%u.%u.%u.in-addr.arpa", ip[15], ip[14], ip[13], ip[12]);
		}
		else
		{
			const char *hex = "0123456789abcdef";

			/* The reverse zone starts with the least significant nibble. */
			for (i = 0; i < 16; i++)
			{
				unsigned char byte = ip[15 - i];
				ptr[i * 4] = hex[byte & 0xf];
				ptr[i * 4 + 1] = '.';
				ptr[i * 4 + 2] = hex[byte >> 4];
				ptr[i * 4 + 3] = '.';
			}
			strcpy(&ptr[64], "ip6.arpa");
		}
		address_length = sizeof(struct in6_addr);
		category = CATEGORY_HOST_IPV6;
	}
	else return NULL;

	len = dr_query(ptr, ns_c_in, ns_t_ptr, buf, sizeof(buf));
	if ((len < 0) || (len > (int)sizeof(buf)) || (ns_initparse(buf, len, &msg) < 0)) return NULL;

	for (i = 0; i < ns_msg_count(msg, ns_s_an); i++)
	{
		if (ns_parserr(&msg, ns_s_an, i, &rr) < 0) return NULL;
		if ((ns_rr_type(rr) != ns_t_ptr) || (ns_rr_class(rr) != ns_c_in)) continue;
		int expanded = dn_expand(buf, ns_msg_end(msg), ns_rr_rdata(rr), name, sizeof(name));
		if ((expanded < 0) || (expanded != ns_rr_rdlen(rr)) || (name[0] == '\0')) return NULL;

		ttl_end = time(NULL) + ns_rr_ttl(rr);
		return (si_item_t *)LI_ils_create((af == AF_INET) ? "L4488s*44a" : "L4488s*44c",
				(unsigned long)si, category, 1, ttl_end, (uint64_t)0, name, NULL, af, address_length, addresses);
	}

	return NULL;
}

static si_list_t *
dr_addrinfo(si_mod_t *si, const void *node, const void *serv, uint32_t family, uint32_t socktype, uint32_t proto, uint32_t flags, const char *interface, uint32_t *err)
{
	bool resolveV4, resolveV6;
	int servPort = 0;
	
	if (err != NULL) *err = SI_STATUS_NO_ERROR;
	
	switch (family)
	{
		case AF_INET6:
			resolveV4 = (flags & AI_V4MAPPED) != 0;
			resolveV6 = true;
			break;
		case AF_INET:
			resolveV4 = true;
			resolveV6 = false;
			break;
		case AF_UNSPEC:
			resolveV4 = true;
			resolveV6 = true;
			break;
		default:
			return NULL;
	}
	
	if (flags & AI_NUMERICSERV)
		servPort = *(uint16_t *)serv;
	else
	{
		uint16_t shortServPort = 0;
		if (_gai_serv_to_port(serv, proto, &shortServPort) != 0)
		{
			if (err)
				*err = SI_STATUS_EAI_NONAME;
			return NULL;
		}
		servPort = shortServPort;
	}
	
	if (flags & AI_NUMERICHOST)
	{
		char* cname = NULL;
		struct in_addr addr4;
		struct in6_addr addr6;
		
		if (family == AF_INET) {
			memcpy(&addr4, node, sizeof(addr4));
		} else if (family == AF_INET6) {
			memcpy(&addr6, node, sizeof(addr6));
		}
		
		return si_addrinfo_list(si, flags, socktype, proto,
				(family == AF_INET) ? &addr4 : NULL,
				(family == AF_INET6) ? &addr6 : NULL,
				servPort, 0, cname, cname);
	}
	else
	{
		int i, l;
		ns_msg msg;
		ns_rr rr;
		unsigned char buf[4096];
		si_list_t *out = NULL;
		si_list_t *list;
		
		if (resolveV6)
		{
			l = dr_query((const char*) node, ns_c_in, ns_t_aaaa, buf, sizeof(buf));
			if (l < 0)
				goto after_v6;

			ns_initparse(buf, l, &msg);
			l = ns_msg_count(msg, ns_s_an);

			for (i = 0; i < l; i++)
			{
				const unsigned char* data;
				int type;

				ns_parserr(&msg, ns_s_an, i, &rr);
				data = ns_rr_rdata(rr);
				type = ns_rr_type(rr);

				if (type == ns_t_aaaa)
				{
					list = si_addrinfo_list(si, flags, socktype, proto, NULL,
							(struct in6_addr*) data, servPort, 0, NULL,
							(const char*) node);

					out = si_list_concat(out, list);
					si_list_release(list);
				}
			}
		}
		
		// If AI_V4MAPPED is used, return IPv4 mapped addresses only if there
		// are no IPv6 addresses or AI_ALL was also specified.
		if (resolveV4 && family == AF_INET6 && !(flags & AI_ALL))
		{
			if (out != NULL)
				resolveV4 = false;
		}
		
after_v6:
		if (resolveV4)
		{
			l = dr_query((const char*) node, ns_c_in, ns_t_a, buf, sizeof(buf));
			if (l < 0)
				goto after_v4;

			ns_initparse(buf, l, &msg);
			l = ns_msg_count(msg, ns_s_an);
			
			for (i = 0; i < l; i++)
			{
				const unsigned char* data;
				int type;

				ns_parserr(&msg, ns_s_an, i, &rr);
				data = ns_rr_rdata(rr);
				type = ns_rr_type(rr);

				if (type == ns_t_a)
				{
					if (family == AF_INET6)
					{
						// Convert to a mapped address
						struct in6_addr mapped;

						memcpy(&mapped.__u6_addr, "\0\0\0\0\0\0\0\0\0\0\xff\xff", 12);
						mapped.__u6_addr.__u6_addr32[3] = *(uint32_t*) data;

						list = si_addrinfo_list(si, flags, socktype, proto, NULL,
							(struct in6_addr*) &mapped, servPort, 0, NULL,
							(const char*) node);

						out = si_list_concat(out, list);
						si_list_release(list);
					}
					else
					{
						list = si_addrinfo_list(si, flags, socktype, proto,
								(struct in_addr*) data, NULL, servPort, 0,
								(const char*) node, NULL);

						out = si_list_concat(out, list);
						si_list_release(list);
					}
				}
			}
		}
		
after_v4:
		
		return out;
	}
}

static si_item_t *
dr_item_call(si_mod_t *si, int call, const char *name, const char *ignored, const char *interface, uint32_t class, uint32_t type, uint32_t *err)
{
	return NULL;
}

static si_list_t *
dr_srv_byname(si_mod_t* si, const char *qname, const char *interface, uint32_t *err)
{
	return NULL;
}

si_mod_t *si_module_static_darling(void)
{
	static const struct si_mod_vtable_s dr_vtable =
	{
		.sim_close = &dr_close,
		.sim_is_valid = &dr_is_valid,
		.sim_host_byname = &dr_hostbyname,
		.sim_host_byaddr = &dr_hostbyaddr,
		.sim_item_call = &dr_item_call,
		.sim_addrinfo = &dr_addrinfo,
		.sim_srv_byname = &dr_srv_byname,
	};

	static si_mod_t si =
	{
		.vers = 1,
		.refcount = 1,
		.flags = SI_MOD_FLAG_STATIC,

		.private = NULL,
		.vtable = &dr_vtable,
	};

	static dispatch_once_t once;

#if __BLOCKS__
	dispatch_once(&once, ^{
		si.name = strdup("darling-resolver");
	});
#else
	if (libinfo_once_enter(&once)) {
		si.name = strdup("darling-resolver");
		libinfo_once_leave(&once);
	}
#endif

	return (si_mod_t*)&si;

}


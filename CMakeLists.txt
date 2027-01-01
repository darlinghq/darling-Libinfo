project(libinfo)

cmake_minimum_required(VERSION 3.13)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
	add_test(NAME libinfo_reentrant_storage
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/reentrant-storage.py
			--cc "${HOST_CC}")
	set_tests_properties(libinfo_reentrant_storage PROPERTIES TIMEOUT 30)
	add_test(NAME libinfo_dslocal_store
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/dslocal-store.py
			--cc "${HOST_CC}")
	set_tests_properties(libinfo_dslocal_store PROPERTIES TIMEOUT 120)
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 4 OR CMAKE_INSTALL_LIBDIR STREQUAL "lib32")
	set(BITS 32)
	add_definitions(-DTARGET_CPU_X86=1)
else(CMAKE_SIZEOF_VOID_P EQUAL 4 OR CMAKE_INSTALL_LIBDIR STREQUAL "lib32")
	set(BITS 64)
	add_definitions(-DTARGET_CPU_X86_64=1)
endif(CMAKE_SIZEOF_VOID_P EQUAL 4 OR CMAKE_INSTALL_LIBDIR STREQUAL "lib32")

add_definitions(-DHAVE_STDINT_H=1)

add_definitions(-DDS_AVAILABLE)

add_definitions(-w -nostdinc)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -D__DARWIN_UNIX03 -fPIC -ggdb")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -nostdlib")

include_directories("${CMAKE_CURRENT_SOURCE_DIR}/Libinfo")

add_subdirectory(gen.subproj)
add_subdirectory(util.subproj)
add_subdirectory(dns.subproj)
add_subdirectory(nis.subproj)
add_subdirectory(rpc.subproj)
add_subdirectory(lookup.subproj)
add_subdirectory(membership.subproj)
add_subdirectory(darling-resolver)

make_fat(info-dns
	info-gen
	info-nis
	info-rpc
	info-lookup
	info-membership
	darling-resolver
)

set(DYLIB_INSTALL_NAME "/usr/lib/system/libsystem_info.dylib")
# The ppc slice (opt-in, see cmake/darling_ppc.cmake): the lookup of users, groups and addresses without the
# DirectoryService module (ds_module.c, needs opendirectoryd and Blocks) and the multi-user module (muser_module.c,
# a post-10.5 module for the Linux multi-user lookup), without mDNS lookups (DS_AVAILABLE is not defined), without
# configuration_profile.c (XPC); membership.c is built without DS_AVAILABLE, which gives the mbr_* functions of a
# system without a directory service (the local users and groups); os_log and os_unfair_lock are replaced by the headers of ppc-include
set(libinfo_ppc_dirs ${CMAKE_CURRENT_SOURCE_DIR}/lookup.subproj ${CMAKE_CURRENT_SOURCE_DIR}/gen.subproj
	${CMAKE_CURRENT_SOURCE_DIR}/membership.subproj ${CMAKE_CURRENT_SOURCE_DIR}/util.subproj)
set(libinfo_ppc_sources "")
foreach (f cache_module dslocal_module dslocal_store file_module getnameinfo_link ils kvbuf libinfo search_module si_compare si_data si_getaddrinfo si_module thread_data)
	list(APPEND libinfo_ppc_sources lookup.subproj/${f}.c)
endforeach ()
foreach (f ether_addr getifaddrs getifmaddrs if_indextoname if_nameindex if_nametoindex ip6opt map_v4v6 rthdr vars)
	list(APPEND libinfo_ppc_sources gen.subproj/${f}.c)
endforeach ()
list(APPEND libinfo_ppc_sources membership.subproj/membership.c membership.subproj/dslocal_membership.c util.subproj/hton.c dns.subproj/herror.c dns.subproj/res_comp.c dns.subproj/res_query.c darling-resolver/resolver.c)
add_circular(system_info FAT PPC PPC_STRICT
	PPC_SOURCES ${libinfo_ppc_sources}
	PPC_OPTIONS -DPRIVATE -UDS_AVAILABLE -I${CMAKE_CURRENT_SOURCE_DIR}/ppc-include -I${CMAKE_CURRENT_SOURCE_DIR} -I${CMAKE_CURRENT_SOURCE_DIR}/Libinfo -I${CMAKE_CURRENT_SOURCE_DIR}/lookup.subproj
		-I${CMAKE_CURRENT_SOURCE_DIR}/../libc/locale -I${CMAKE_CURRENT_SOURCE_DIR}/../libc/locale/FreeBSD
		-I${CMAKE_CURRENT_SOURCE_DIR}/../libc/pthreads -I${CMAKE_CURRENT_SOURCE_DIR}/../libc/stdtime/FreeBSD
	PPC_SIBLINGS system_c system_kernel system_malloc system_pthread platform system_dyld resolv-darwin
	OBJECTS
		$<TARGET_OBJECTS:info-util>
		$<TARGET_OBJECTS:info-dns>
		$<TARGET_OBJECTS:info-gen>
		$<TARGET_OBJECTS:info-nis>
		$<TARGET_OBJECTS:info-rpc>
		$<TARGET_OBJECTS:info-lookup>
		$<TARGET_OBJECTS:info-membership>
		$<TARGET_OBJECTS:darling-resolver>
	SIBLINGS
		system_c
		system_dyld
		system_blocks
		system_kernel
		system_malloc
		system_duct
		system_pthread
		libdispatch_shared
		system_notify
		system_asl
		platform
		xpc
		compiler_rt
		launch
		system_trace
		# the mDNS lookup module (lookup.subproj/mdns_module.c) calls DNSServiceQueryRecord
		system_dnssd

		# On macOS, this dependency is not included in `libsystem_info`. However,
		# due to a Darling specific change (see `darling-resolver/resolver.c`), we
		# will need to include `libresolv` as a circular dependency to this library.
		resolv-darwin
)

install(TARGETS system_info DESTINATION libexec/darling/usr/lib/system)
#install(FILES master.passwd DESTINATION libexec/darling/private/etc)


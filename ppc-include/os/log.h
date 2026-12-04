/*
 * Copyright (C) 2026 Lubos Dolezel
 *
 * The logging of Mac OS X 10.10 and later, for the ppc slice: Mac OS X 10.5 has no os_log, so the messages are not
 * written anywhere.
 */
#ifndef LIBINFO_PPC_OS_LOG_H
#define LIBINFO_PPC_OS_LOG_H

typedef void *os_log_t;
#define OS_LOG_DEFAULT ((os_log_t)0)
#define os_log_create(subsystem, category) ((os_log_t)0)
#define os_log_debug(log, ...) ((void)(log))
#define os_log_info(log, ...) ((void)(log))
#define os_log_error(log, ...) ((void)(log))
#define os_log_fault(log, ...) ((void)(log))

#endif

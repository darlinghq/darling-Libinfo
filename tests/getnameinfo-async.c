// Copyright (C) 2026 Lubos Dolezel
#include <arpa/inet.h>
#include <mach/mach.h>
#include <netdb_async.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define EXPECT(cond, msg) do { if (!(cond)) { fprintf(stderr, "FAIL: %s\n", msg); failures++; } } while (0)

struct callback_state {
	int calls;
	int status;
	char *name;
};

static void completed(int32_t status, char *name, char *service, void *context)
{
	struct callback_state *state = context;

	state->calls++;
	state->status = status;
	free(state->name);
	state->name = name;
	free(service);
}

static kern_return_t receive(mach_port_t port, mach_msg_empty_rcv_t *reply)
{
	memset(reply, 0, sizeof(*reply));
	return mach_msg(&reply->header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0,
			sizeof(*reply), port, 750, MACH_PORT_NULL);
}

static void check_reply(const struct sockaddr_in *address, int flags, const char *expected)
{
	mach_port_t port = MACH_PORT_NULL;
	mach_msg_empty_rcv_t reply;
	struct callback_state state = {0};
	int status = getnameinfo_async_start(&port, (const struct sockaddr *)address,
			sizeof(*address), flags, completed, &state);

	EXPECT(status == 0 && MACH_PORT_VALID(port), "start publishes a receive port");
	if (status != 0 || !MACH_PORT_VALID(port)) return;

	EXPECT(state.calls == 0, "start returns before calling back");
	if (receive(port, &reply) == MACH_MSG_SUCCESS)
	{
		EXPECT(reply.header.msgh_local_port == port, "completion targets the returned port");
		EXPECT(reply.header.msgh_size == sizeof(mach_msg_empty_send_t), "completion uses an empty Mach message");
		mach_msg_header_t wrong = reply.header;
		wrong.msgh_id++;
		getnameinfo_async_handle_reply(&wrong);
		EXPECT(state.calls == 0, "a different message ID leaves the request pending");
		getnameinfo_async_handle_reply(&reply);
		getnameinfo_async_handle_reply(&reply);
		EXPECT(state.calls == 1, "handling a reply twice calls back once");
		EXPECT(state.status == 0 && state.name && strcmp(state.name, expected) == 0, "reply carries the expected name");
	}
	else EXPECT(0, "name lookup posts a Mach reply");

	getnameinfo_async_cancel(port);
	free(state.name);
}

static void check_cancel(const struct sockaddr_in *address, int queued)
{
	mach_port_t port = MACH_PORT_NULL;
	mach_msg_empty_rcv_t reply;
	struct callback_state state = {0};
	int status = getnameinfo_async_start(&port, (const struct sockaddr *)address,
			sizeof(*address), NI_NUMERICHOST, completed, &state);

	EXPECT(status == 0 && MACH_PORT_VALID(port), "start lookup for cancellation");
	if (status != 0 || !MACH_PORT_VALID(port)) return;

	int received = queued && (receive(port, &reply) == MACH_MSG_SUCCESS);
	EXPECT(!queued || received, "receive a reply before cancelling it");
	getnameinfo_async_cancel(port);
	getnameinfo_async_cancel(port);
	if (received) getnameinfo_async_handle_reply(&reply);
	EXPECT(state.calls == 0, "cancellation suppresses the client callback and ignores a late reply");
	free(state.name);
}

int main(void)
{
	struct sockaddr_in address = {0};
	mach_port_t port = MACH_PORT_NULL;
	struct callback_state state = {0};

	address.sin_len = sizeof(address);
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

	check_reply(&address, NI_NUMERICHOST, "127.0.0.1");
	check_reply(&address, NI_NAMEREQD, "localhost");
	check_cancel(&address, 0);
	check_cancel(&address, 1);

	EXPECT(getnameinfo_async_start(&port, (const struct sockaddr *)&address,
		sizeof(address) - 1, 0, completed, &state) == EAI_FAIL,
		"reject a truncated sockaddr");
	EXPECT(port == MACH_PORT_NULL && state.calls == 0, "bad length publishes no port or callback");

	if (failures) return 1;
	printf("PASS\n");
	return 0;
}

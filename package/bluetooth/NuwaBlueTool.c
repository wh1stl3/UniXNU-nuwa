/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* XPC bootstrap adapter for WCN7850 Bluetooth on nuwa (iOS 16.7.16).
 * Ported from Kerfand-UniXNU-fuxi/drivers/QcaBluetooth/userland/BlueTool.c (BSD-2-Clause-Patent).
 * Built freestanding in WSL with clang -target arm64-apple-ios16.0 -fblocks. */
#include <stddef.h>
#include <stdint.h>

typedef void *dispatch_queue_t;
typedef void *xpc_object_t;
typedef void *xpc_connection_t;
typedef const void *xpc_type_t;
typedef void (^xpc_handler_t)(xpc_object_t object);

#define DISPATCH_QUEUE_SERIAL ((void *)0)
#define XPC_CONNECTION_MACH_SERVICE_LISTENER (1ULL << 0)
#define EPERM   1
#define EINVAL  22
#define ENOTSUP 45
#define ENETDOWN 50
#define EIO     5

extern int *__error(void);
#define errno (*__error())

extern int strcmp(const char *s1, const char *s2);
extern int sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);
extern dispatch_queue_t dispatch_queue_create(const char *label, void *attr);
extern void dispatch_main(void) __attribute__((noreturn));

extern xpc_connection_t qbt_xpc_listener(const char *, dispatch_queue_t, uint64_t)
    __asm__("_xpc_connection_create_mach_service");
extern void xpc_connection_set_target_queue(xpc_connection_t connection, dispatch_queue_t targetq);
extern void xpc_connection_set_event_handler(xpc_connection_t connection, xpc_handler_t handler);
extern void xpc_connection_resume(xpc_connection_t connection);
extern void xpc_connection_send_message(xpc_connection_t connection, xpc_object_t message);
extern xpc_connection_t xpc_dictionary_get_remote_connection(xpc_object_t xdict);
extern xpc_object_t xpc_dictionary_create_reply(xpc_object_t original);
extern const char *xpc_dictionary_get_string(xpc_object_t xdict, const char *key);
extern xpc_object_t xpc_dictionary_get_value(xpc_object_t xdict, const char *key);
extern void xpc_dictionary_set_int64(xpc_object_t xdict, const char *key, int64_t value);
extern void xpc_dictionary_set_string(xpc_object_t xdict, const char *key, const char *value);
extern xpc_type_t xpc_get_type(xpc_object_t object);
extern void xpc_release(xpc_object_t object);

extern const struct _xpc_type_s _xpc_type_connection;
extern const struct _xpc_type_s _xpc_type_dictionary;
#define XPC_TYPE_CONNECTION (&_xpc_type_connection)
#define XPC_TYPE_DICTIONARY (&_xpc_type_dictionary)

static int power_on(void) {
	int result = EIO;
	size_t length = sizeof(result);
	if (sysctlbyname("kern.qbt_power_on", &result, &length, NULL, 0)) {
		return errno == EPERM ? 0 : errno;
	}
	return length == sizeof(result) ? result : EIO;
}

static int state(void) {
	int result = EIO;
	size_t length = sizeof(result);
	if (sysctlbyname("kern.qbt_boot", &result, &length, NULL, 0)) {
		return errno;
	}
	return length == sizeof(result) ? result : EIO;
}

static void handle(xpc_object_t message) {
	if (xpc_get_type(message) != XPC_TYPE_DICTIONARY) return;
	xpc_object_t reply = xpc_dictionary_create_reply(message);
	if (!reply) return;
	const char *id = xpc_dictionary_get_string(message, "kMsgId");
	int error = ENOTSUP;
	if (id && !strcmp(id, "RunBuiltinScript")) {
		xpc_object_t args = xpc_dictionary_get_value(message, "kMsgArgs");
		const char *script = (args && xpc_get_type(args) == XPC_TYPE_DICTIONARY)
		                         ? xpc_dictionary_get_string(args, "script")
		                         : NULL;
		if (script && (!strcmp(script, "boot") || !strcmp(script, "init"))) {
			error = power_on();
		} else if (script && !strcmp(script, "deepsleep")) {
			error = state();
			if (error == ENETDOWN || error == EPERM) error = 0;
		} else {
			error = EINVAL;
		}
	}
	xpc_dictionary_set_int64(reply, "result", error ? 1 : 0);
	if (!error) {
		char firmware[64] = {0};
		size_t length = sizeof(firmware) - 1;
		(void)sysctlbyname("kern.qbt_firmware", firmware, &length, NULL, 0);
		xpc_dictionary_set_int64(reply, "manufacturer", 29);
		xpc_dictionary_set_string(reply, "firmware", firmware);
	}
	if (id && !strcmp(id, "RunCommand")) {
		xpc_dictionary_set_string(reply, "output", "Unsupported controller command");
	}
	xpc_connection_t remote = xpc_dictionary_get_remote_connection(message);
	if (remote) xpc_connection_send_message(remote, reply);
	xpc_release(reply);
}

int main(void) {
	dispatch_queue_t queue = dispatch_queue_create("org.unixnu.bluetooth.bootstrap", DISPATCH_QUEUE_SERIAL);
	xpc_connection_t listener = qbt_xpc_listener("com.apple.BlueTool", queue, XPC_CONNECTION_MACH_SERVICE_LISTENER);
	if (!listener) return 1;
	xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_target_queue(peer, queue);
		xpc_connection_set_event_handler(peer, ^(xpc_object_t event) { handle(event); });
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(listener);
	dispatch_main();
}

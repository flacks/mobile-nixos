// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static int loader_open(const char *path, int flags, ...);
static int loader_fstat(int fd, struct stat *st);

#define open loader_open
#define fstat loader_fstat
#define main sahara_loader_main
#include "../mhi-sahara-readonly.c"
#undef main
#undef open
#undef fstat

static int loader_channel = -1;
static bool loader_inherited;

/* A socket supplies the WWAN byte stream. Only that stream's inode receives
 * the character-device type from this explicit hardware peer. Manifest/image
 * metadata and all fd duplication/access/close operations remain real libc.
 */
static int loader_fstat(int fd, struct stat *st)
{
	struct stat channel;
	int result = fstat(fd, st);

	if (!result && loader_channel >= 0 && S_ISSOCK(st->st_mode) &&
	    fstat(loader_channel, &channel) == 0 && st->st_dev == channel.st_dev &&
	    st->st_ino == channel.st_ino)
		st->st_mode = (st->st_mode & ~S_IFMT) | S_IFCHR;
	return result;
}

/* Redirect only the device open; manifest and image reads use real files. */
static int loader_open(const char *path, int flags, ...)
{
	if (strcmp(path, "/test-sahara-channel") == 0) {
		assert(flags == (O_RDWR | O_CLOEXEC));
		assert(loader_channel >= 0);
		return loader_channel;
	}
	if (flags & O_CREAT) {
		va_list args;
		int mode;

		va_start(args, flags);
		mode = va_arg(args, int);
		va_end(args);
		return open(path, flags, mode);
	}
	return open(path, flags);
}

struct protocol_thread {
	int fd;
	const struct image_manifest *manifest;
	const char *directory;
	int result;
	int error;
};

static void *run_protocol(void *opaque)
{
	struct protocol_thread *thread = opaque;
	thread->result = sahara_protocol_run(thread->fd, thread->manifest,
		thread->directory, thread->directory, thread->directory);
	thread->error = errno;
	return NULL;
}

static void start_protocol(int sockets[2], pthread_t *id, struct protocol_thread *thread,
			   const struct image_manifest *manifest, const char *dir)
{
	assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) == 0);
	*thread = (struct protocol_thread){ sockets[1], manifest, dir, 99, 0 };
	assert(pthread_create(id, NULL, run_protocol, thread) == 0);
}

static void finish_protocol(int sockets[2], pthread_t id, struct protocol_thread *thread,
			    int expected)
{
	struct pollfd descriptor = { .fd = sockets[0], .events = POLLIN };

	assert(shutdown(sockets[0], SHUT_WR) == 0);
	assert(pthread_join(id, NULL) == 0);
	assert(thread->result == expected);
	if (expected < 0)
		assert(poll(&descriptor, 1, 0) == 0);
	assert(close(sockets[0]) == 0);
	assert(close(sockets[1]) == 0);
}

static void send_packet(int fd, const struct sahara_packet *packet, size_t length)
{
	assert(send(fd, packet, length, MSG_NOSIGNAL) == (ssize_t)length);
}

static void expect_response(int fd, uint32_t command, const void *bytes, size_t length)
{
	uint8_t buffer[64];
	ssize_t received = recv(fd, buffer, sizeof(buffer), 0);
	assert(received == (ssize_t)length);
	if (bytes)
		assert(memcmp(buffer, bytes, length) == 0);
	else
		assert(le32toh(((struct sahara_packet *)buffer)->cmd) == command);
}

static void expect_no_response(int fd)
{
	struct pollfd descriptor = { .fd = fd, .events = POLLIN };
	assert(poll(&descriptor, 1, 50) == 0);
}

static struct sahara_packet hello(void)
{
	struct sahara_packet packet = { 0 };
	packet.cmd = htole32(SAHARA_HELLO_CMD);
	packet.length = htole32(48);
	packet.hello.mode = htole32(SAHARA_MODE_IMAGE_TX_PENDING);
	return packet;
}

static struct sahara_packet read32(uint32_t image, uint32_t length)
{
	struct sahara_packet packet = { 0 };
	packet.cmd = htole32(SAHARA_READ_DATA_CMD);
	packet.length = htole32(20);
	packet.read.image = htole32(image);
	packet.read.length = htole32(length);
	return packet;
}

static struct sahara_packet read64(uint64_t image, uint64_t length)
{
	struct sahara_packet packet = { 0 };
	packet.cmd = htole32(SAHARA_READ_DATA64_CMD);
	packet.length = htole32(32);
	packet.read64.image = htole64(image);
	packet.read64.length = htole64(length);
	return packet;
}

static struct sahara_packet end_image(uint32_t image, uint32_t status)
{
	struct sahara_packet packet = { 0 };
	packet.cmd = htole32(SAHARA_END_OF_IMAGE_CMD);
	packet.length = htole32(16);
	packet.end.image = htole32(image);
	packet.end.status = htole32(status);
	return packet;
}

static struct sahara_packet done_resp(uint32_t status)
{
	struct sahara_packet packet = { 0 };
	packet.cmd = htole32(SAHARA_DONE_RESP_CMD);
	packet.length = htole32(12);
	packet.done.status = htole32(status);
	return packet;
}

static void complete_image(int fd, uint32_t image, const char *bytes, uint32_t mode)
{
	struct sahara_packet packet = hello();
	send_packet(fd, &packet, 48);
	expect_response(fd, SAHARA_HELLO_RESP_CMD, NULL, 48);
	packet = read32(image, 4);
	send_packet(fd, &packet, 20);
	expect_response(fd, 0, bytes, 4);
	packet = end_image(image, SAHARA_SUCCESS);
	send_packet(fd, &packet, 16);
	expect_response(fd, SAHARA_DONE_CMD, NULL, 8);
	packet = done_resp(mode);
	send_packet(fd, &packet, 12);
}

static void test_happy_paths(const char *dir, const struct image_manifest *manifest)
{
	struct protocol_thread thread;
	pthread_t id;
	int sockets[2];

	start_protocol(sockets, &id, &thread, manifest, dir);
	complete_image(sockets[0], 80, "ABCD", SAHARA_MODE_IMAGE_TX_COMPLETE);
	finish_protocol(sockets, id, &thread, 0);

	start_protocol(sockets, &id, &thread, manifest, dir);
	complete_image(sockets[0], 80, "ABCD", SAHARA_MODE_IMAGE_TX_PENDING);
	complete_image(sockets[0], 81, "WXYZ", SAHARA_MODE_IMAGE_TX_COMPLETE);
	finish_protocol(sockets, id, &thread, 0);
}

static void reject_initial(const char *dir, const struct image_manifest *manifest,
			   struct sahara_packet packet, size_t length)
{
	struct protocol_thread thread;
	pthread_t id;
	int sockets[2];
	start_protocol(sockets, &id, &thread, manifest, dir);
	send_packet(sockets[0], &packet, length);
	expect_no_response(sockets[0]);
	finish_protocol(sockets, id, &thread, -1);
	assert(thread.error == EPROTO);
}

static void reject_wait_done(const char *dir, const struct image_manifest *manifest,
			     struct sahara_packet invalid, size_t invalid_length)
{
	struct protocol_thread thread;
	struct sahara_packet packet = hello();
	pthread_t id;
	int sockets[2];

	start_protocol(sockets, &id, &thread, manifest, dir);
	send_packet(sockets[0], &packet, 48);
	expect_response(sockets[0], SAHARA_HELLO_RESP_CMD, NULL, 48);
	packet = read32(80, 1);
	send_packet(sockets[0], &packet, 20);
	expect_response(sockets[0], 0, "A", 1);
	packet = end_image(80, SAHARA_SUCCESS);
	send_packet(sockets[0], &packet, 16);
	expect_response(sockets[0], SAHARA_DONE_CMD, NULL, 8);
	send_packet(sockets[0], &invalid, invalid_length);
	expect_no_response(sockets[0]);
	finish_protocol(sockets, id, &thread, -1);
	assert(thread.error == EPROTO);
}

static void test_out_of_order(const char *dir, const struct image_manifest *manifest)
{
	struct protocol_thread thread;
	struct sahara_packet packet;
	pthread_t id;
	int sockets[2];

	reject_initial(dir, manifest, read32(80, 1), 20);
	reject_initial(dir, manifest, read64(80, 1), 32);
	reject_initial(dir, manifest, end_image(80, SAHARA_SUCCESS), 16);
	reject_initial(dir, manifest, done_resp(SAHARA_MODE_IMAGE_TX_COMPLETE), 12);
	reject_wait_done(dir, manifest, hello(), 48);
	reject_wait_done(dir, manifest, read32(80, 1), 20);
	reject_wait_done(dir, manifest, end_image(80, SAHARA_SUCCESS), 16);

	start_protocol(sockets, &id, &thread, manifest, dir);
	packet = hello();
	send_packet(sockets[0], &packet, 48);
	expect_response(sockets[0], SAHARA_HELLO_RESP_CMD, NULL, 48);
	send_packet(sockets[0], &packet, 48);
	expect_no_response(sockets[0]);
	finish_protocol(sockets, id, &thread, -1);
	assert(thread.error == EPROTO);

	start_protocol(sockets, &id, &thread, manifest, dir);
	packet = hello();
	send_packet(sockets[0], &packet, 48);
	expect_response(sockets[0], SAHARA_HELLO_RESP_CMD, NULL, 48);
	packet = done_resp(SAHARA_MODE_IMAGE_TX_COMPLETE);
	send_packet(sockets[0], &packet, 12);
	expect_no_response(sockets[0]);
	finish_protocol(sockets, id, &thread, -1);
	assert(thread.error == EPROTO);
}

static void reject_after_hello(const char *dir, const struct image_manifest *manifest,
			       struct sahara_packet packet, size_t length)
{
	struct protocol_thread thread;
	struct sahara_packet greeting = hello();
	pthread_t id;
	int sockets[2];
	start_protocol(sockets, &id, &thread, manifest, dir);
	send_packet(sockets[0], &greeting, 48);
	expect_response(sockets[0], SAHARA_HELLO_RESP_CMD, NULL, 48);
	send_packet(sockets[0], &packet, length);
	expect_no_response(sockets[0]);
	finish_protocol(sockets, id, &thread, -1);
	assert(thread.error == EPROTO);
}

static void test_invalid_reads(const char *dir, const struct image_manifest *manifest)
{
	struct protocol_thread thread;
	struct sahara_packet packet;
	pthread_t id;
	int sockets[2];

	reject_after_hello(dir, manifest, read32(80, 0), 20);
	reject_after_hello(dir, manifest, read64(80, 0), 32);

	start_protocol(sockets, &id, &thread, manifest, dir);
	packet = hello();
	send_packet(sockets[0], &packet, 48);
	expect_response(sockets[0], SAHARA_HELLO_RESP_CMD, NULL, 48);
	packet = read32(80, 1);
	send_packet(sockets[0], &packet, 20);
	expect_response(sockets[0], 0, "A", 1);
	packet = read32(81, 1);
	send_packet(sockets[0], &packet, 20);
	expect_no_response(sockets[0]);
	finish_protocol(sockets, id, &thread, -1);
	assert(thread.error == EPROTO);
}

static void invalid_eoi(const char *dir, const struct image_manifest *manifest,
			bool with_data, uint32_t image, uint32_t status)
{
	struct protocol_thread thread;
	struct sahara_packet packet = hello();
	pthread_t id;
	int sockets[2];
	start_protocol(sockets, &id, &thread, manifest, dir);
	send_packet(sockets[0], &packet, 48);
	expect_response(sockets[0], SAHARA_HELLO_RESP_CMD, NULL, 48);
	if (with_data) {
		packet = read32(80, 1);
		send_packet(sockets[0], &packet, 20);
		expect_response(sockets[0], 0, "A", 1);
	}
	packet = end_image(image, status);
	send_packet(sockets[0], &packet, 16);
	expect_no_response(sockets[0]);
	finish_protocol(sockets, id, &thread, -1);
	assert(thread.error == EPROTO);
}

static void test_invalid_eoi(const char *dir, const struct image_manifest *manifest)
{
	invalid_eoi(dir, manifest, false, 80, SAHARA_SUCCESS);
	invalid_eoi(dir, manifest, true, 81, SAHARA_SUCCESS);
	invalid_eoi(dir, manifest, true, 80, 1);
}

struct loader_thread {
	const char *directory;
	const char *manifest;
	int result;
};

static void *run_loader(void *opaque)
{
	struct loader_thread *thread = opaque;
	char *argv[] = { "sahara-test", "/test-sahara-channel",
		(char *)thread->directory, (char *)thread->manifest, NULL };

	if (loader_inherited) {
		char text[32];
		int n = snprintf(text, sizeof(text), "%d", loader_channel);
		char *inherited[] = { "sahara-test", "--transport-fd", text,
			(char *)thread->directory, (char *)thread->manifest, NULL };

		assert(n > 0 && (size_t)n < sizeof(text));
		thread->result = sahara_loader_main(5, inherited);
	} else {
		thread->result = sahara_loader_main(4, argv);
	}
	return NULL;
}

enum loader_test_phase {
	INITIAL_HELLO,
	BETWEEN_IMAGES,
	READ_REQUEST,
	DONE_REPLY,
};

static void expect_loader_outcome(const char *dir, const char *manifest_path,
				 enum loader_test_phase phase,
				 struct sahara_packet packet, size_t length,
				 int expected)
{
	struct loader_thread thread = { dir, manifest_path, -1 };
	struct sahara_packet setup;
	pthread_t id;
	char response;
	int sockets[2];

	assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) == 0);
	loader_channel = sockets[1];
	assert(pthread_create(&id, NULL, run_loader, &thread) == 0);
	if (phase == BETWEEN_IMAGES) {
		complete_image(sockets[0], 80, "ABCD", SAHARA_MODE_IMAGE_TX_PENDING);
		complete_image(sockets[0], 81, "WXYZ", SAHARA_MODE_IMAGE_TX_PENDING);
	} else if (phase == READ_REQUEST || phase == DONE_REPLY) {
		setup = hello();
		send_packet(sockets[0], &setup, 48);
		expect_response(sockets[0], SAHARA_HELLO_RESP_CMD, NULL, 48);
		if (phase == DONE_REPLY) {
			setup = read32(80, 1);
			send_packet(sockets[0], &setup, 20);
			expect_response(sockets[0], 0, "A", 1);
			setup = end_image(80, SAHARA_SUCCESS);
			send_packet(sockets[0], &setup, 16);
			expect_response(sockets[0], SAHARA_DONE_CMD, NULL, 8);
		}
	}
	send_packet(sockets[0], &packet, length);
	assert(pthread_join(id, NULL) == 0);
	if (thread.result != expected)
		fprintf(stderr, "loader phase=%d command=%#x: expected exit %d, got %d\n",
			phase, le32toh(packet.cmd), expected, thread.result);
	assert(thread.result == expected);
	/* Legacy owns its opened channel; inherited mode closes only its duplicate.
	 * The caller's fd remains live until this test closes it explicitly.
	 */
	if (loader_inherited) {
		assert(fcntl(sockets[1], F_GETFD) >= 0);
		assert(close(sockets[1]) == 0);
	} else {
		errno = 0;
		assert(fcntl(sockets[1], F_GETFD) == -1 && errno == EBADF);
	}
	assert(recv(sockets[0], &response, 1, 0) == 0);
	assert(close(sockets[0]) == 0);
	loader_channel = -1;
}

static void test_debug_exit(const char *dir, const char *manifest_path)
{
	static const uint32_t unsupported[] = {
		SAHARA_DUMP_DEBUG32_CMD, SAHARA_DUMP_READ32_CMD,
		SAHARA_DUMP_DEBUG64_CMD, SAHARA_DUMP_READ64_CMD,
		SAHARA_CMD_READY_CMD,
	};
	struct sahara_packet packet = hello();
	size_t i;

	packet.hello.mode = htole32(SAHARA_MODE_MEMORY_DEBUG);
	expect_loader_outcome(dir, manifest_path, INITIAL_HELLO, packet, 48, 75);
	expect_loader_outcome(dir, manifest_path, BETWEEN_IMAGES, packet, 48, 75);
	/* The same greeting is not a recovery outcome in other phases. */
	expect_loader_outcome(dir, manifest_path, READ_REQUEST, packet, 48, 1);
	expect_loader_outcome(dir, manifest_path, DONE_REPLY, packet, 48, 1);
	/* Truncated framing, mismatched lengths and short HELLO stay failures. */
	expect_loader_outcome(dir, manifest_path, INITIAL_HELLO, packet, 4, 1);
	expect_loader_outcome(dir, manifest_path, INITIAL_HELLO, packet, 24, 1);
	packet.length = htole32(24);
	expect_loader_outcome(dir, manifest_path, INITIAL_HELLO, packet, 24, 1);
	expect_loader_outcome(dir, manifest_path, BETWEEN_IMAGES, packet, 24, 1);
	packet.length = htole32(49);
	expect_loader_outcome(dir, manifest_path, INITIAL_HELLO, packet, 48, 1);
	packet.length = htole32(48);
	packet.hello.mode = htole32(99);
	expect_loader_outcome(dir, manifest_path, INITIAL_HELLO, packet, 48, 1);
	/* Unsupported debug commands can set EOPNOTSUPP, never exit 75. */
	for (i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++) {
		packet.cmd = htole32(unsupported[i]);
		packet.hello.mode = htole32(SAHARA_MODE_MEMORY_DEBUG);
		expect_loader_outcome(dir, manifest_path, INITIAL_HELLO, packet, 48, 1);
		expect_loader_outcome(dir, manifest_path, READ_REQUEST, packet, 48, 1);
	}
	packet = done_resp(SAHARA_MODE_MEMORY_DEBUG);
	expect_loader_outcome(dir, manifest_path, DONE_REPLY, packet, 12, 1);
}

static void write_exact(const char *path, const char *bytes, size_t length)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	assert(fd >= 0 && write(fd, bytes, length) == (ssize_t)length && close(fd) == 0);
}

int main(void)
{
	struct image_manifest manifest = { 0 };
	char template[] = "/tmp/sahara-protocol-test.XXXXXX";
	char manifest_path[512], image_path[512];
	char *dir = mkdtemp(template);
	assert(dir != NULL);
	snprintf(image_path, sizeof(image_path), "%s/image-a.bin", dir);
	write_exact(image_path, "ABCD", 4);
	snprintf(image_path, sizeof(image_path), "%s/image-b.bin", dir);
	write_exact(image_path, "WXYZ", 4);
	snprintf(manifest_path, sizeof(manifest_path), "%s/manifest", dir);
	write_exact(manifest_path, MANIFEST_HEADER
		"80\tfirmware\timage-a.bin\t4\n81\tfirmware\timage-b.bin\t4\n",
		sizeof(MANIFEST_HEADER
		"80\tfirmware\timage-a.bin\t4\n81\tfirmware\timage-b.bin\t4\n") - 1u);
	assert(manifest_load(manifest_path, &manifest) == 0);
	test_happy_paths(dir, &manifest);
	test_out_of_order(dir, &manifest);
	test_invalid_reads(dir, &manifest);
	test_invalid_eoi(dir, &manifest);
	for (int mode = 0; mode < 2; mode++) {
		loader_inherited = mode != 0;
		test_debug_exit(dir, manifest_path);
		expect_loader_outcome(dir, manifest_path, DONE_REPLY,
			done_resp(SAHARA_MODE_IMAGE_TX_COMPLETE), 12, 0);
	}
	loader_inherited = false;
	manifest_destroy(&manifest);
	return 0;
}

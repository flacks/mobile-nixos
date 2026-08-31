// SPDX-License-Identifier: GPL-2.0-only
#define _DEFAULT_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <sys/socket.h>
#include <unistd.h>

#define main mhi_sahara_loader_program_main
#include "../../modem/mhi-sahara-readonly.c"
#undef main

static void command_mode_hello_requests_image_transfer(void)
{
	struct sahara_packet request = { 0 };
	struct sahara_packet response = { 0 };
	int sockets[2];
	ssize_t received;

	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	request.hello.mode = htole32(3);
	assert(send_hello_response(sockets[0], &request) == 0);
	received = read(sockets[1], &response, sizeof(response));
	assert(received == 48);
	assert(le32toh(response.cmd) == SAHARA_HELLO_RESP_CMD);
	assert(le32toh(response.hello.mode) == SAHARA_MODE_IMAGE_TX_PENDING);
	close(sockets[0]);
	close(sockets[1]);
}

static void memory_debug_hello_is_refused_without_a_response(void)
{
	struct sahara_packet request = { 0 };
	uint8_t byte;
	int sockets[2];
	ssize_t received;

	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	request.hello.mode = htole32(2);
	errno = 0;
	assert(send_hello_response(sockets[0], &request) == -1);
	assert(errno == EOPNOTSUPP);
	received = recv(sockets[1], &byte, sizeof(byte), MSG_DONTWAIT);
	assert(received == -1);
	assert(errno == EAGAIN || errno == EWOULDBLOCK);
	close(sockets[0]);
	close(sockets[1]);
}

int main(void)
{
	command_mode_hello_requests_image_transfer();
	memory_debug_hello_is_refused_without_a_response();
	return 0;
}

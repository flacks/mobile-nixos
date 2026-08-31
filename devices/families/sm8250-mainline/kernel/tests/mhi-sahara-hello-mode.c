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

static void safe_hello_mode_requests_image_transfer(uint32_t requested_mode)
{
	struct sahara_packet request = { 0 };
	struct sahara_packet response = { 0 };
	int sockets[2];
	ssize_t received;

	assert(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sockets) == 0);
	request.hello.mode = htole32(requested_mode);
	assert(send_hello_response(sockets[0], &request) == 0);
	received = recv(sockets[1], &response, sizeof(response), 0);
	assert(received == 48);
	assert(le32toh(response.cmd) == SAHARA_HELLO_RESP_CMD);
	assert(le32toh(response.hello.mode) == SAHARA_MODE_IMAGE_TX_PENDING);
	close(sockets[0]);
	close(sockets[1]);
}

static void image_sources_are_mission_firmware_only(void)
{
	size_t i;

	assert(find_source(16) == NULL);
	assert(find_source(17) == NULL);
	assert(find_source(20) == NULL);
	for (i = 0; i < sizeof(image_sources) / sizeof(image_sources[0]); i++)
		assert(image_sources[i].relative_to_firmware_dir);
}

static void hello_mode_is_refused_without_a_response(uint32_t requested_mode,
						     int expected_errno)
{
	struct sahara_packet request = { 0 };
	uint8_t byte;
	int sockets[2];
	ssize_t received;

	assert(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sockets) == 0);
	request.hello.mode = htole32(requested_mode);
	errno = 0;
	assert(send_hello_response(sockets[0], &request) == -1);
	assert(errno == expected_errno);
	received = recv(sockets[1], &byte, sizeof(byte), MSG_DONTWAIT);
	assert(received == -1);
	assert(errno == EAGAIN || errno == EWOULDBLOCK);
	close(sockets[0]);
	close(sockets[1]);
}

static void unsupported_command_diagnostics_are_accurate(void)
{
	assert(strcmp(sahara_command_diagnostic(0x0b),
		      "SAHARA CMD_READY received while image transfer was requested") == 0);
	assert(strcmp(sahara_command_diagnostic(0x09),
		      "SAHARA memory-debug/read command received; refusing dump mode") == 0);
	assert(strcmp(sahara_command_diagnostic(0x0a),
		      "SAHARA memory-debug/read command received; refusing dump mode") == 0);
	assert(strcmp(sahara_command_diagnostic(0x10),
		      "SAHARA memory-debug/read command received; refusing dump mode") == 0);
	assert(strcmp(sahara_command_diagnostic(0x11),
		      "SAHARA memory-debug/read command received; refusing dump mode") == 0);
	assert(strcmp(sahara_command_diagnostic(UINT32_MAX),
		      "unsupported SAHARA command") == 0);
}

static void hello_packet_metadata_is_logged(void)
{
	struct sahara_packet packet = { 0 };
	char output[160] = { 0 };
	int stderr_copy;
	int pipes[2];
	ssize_t received;

	assert(pipe(pipes) == 0);
	stderr_copy = dup(STDERR_FILENO);
	assert(stderr_copy >= 0);
	assert(dup2(pipes[1], STDERR_FILENO) == STDERR_FILENO);
	close(pipes[1]);
	packet.hello.mode = htole32(SAHARA_MODE_COMMAND);
	log_packet_metadata(SAHARA_HELLO_CMD, 48, &packet);
	assert(fflush(stderr) == 0);
	assert(dup2(stderr_copy, STDERR_FILENO) == STDERR_FILENO);
	close(stderr_copy);
	received = read(pipes[0], output, sizeof(output) - 1);
	assert(received > 0);
	close(pipes[0]);
	assert(strcmp(output,
		      "SAHARA RX command=0x1 length=48\n"
		      "SAHARA HELLO mode=3 length=48\n") == 0);
}

static void read_packet_metadata_is_logged(void)
{
	struct sahara_packet packet = { 0 };
	char output[256] = { 0 };
	int stderr_copy;
	int pipes[2];
	ssize_t received;

	assert(pipe(pipes) == 0);
	stderr_copy = dup(STDERR_FILENO);
	assert(stderr_copy >= 0);
	assert(dup2(pipes[1], STDERR_FILENO) == STDERR_FILENO);
	close(pipes[1]);
	packet.read.image = htole32(42);
	packet.read.offset = htole32(4096);
	packet.read.length = htole32(8192);
	log_packet_metadata(SAHARA_READ_DATA_CMD, 20, &packet);
	memset(&packet, 0, sizeof(packet));
	packet.read64.image = htole64(37);
	packet.read64.offset = htole64(UINT64_C(4294967296));
	packet.read64.length = htole64(32768);
	log_packet_metadata(SAHARA_READ_DATA64_CMD, 32, &packet);
	assert(fflush(stderr) == 0);
	assert(dup2(stderr_copy, STDERR_FILENO) == STDERR_FILENO);
	close(stderr_copy);
	received = read(pipes[0], output, sizeof(output) - 1);
	assert(received > 0);
	close(pipes[0]);
	assert(strcmp(output,
		      "SAHARA RX command=0x3 length=20\n"
		      "SAHARA READ image=42 offset=4096 length=8192\n"
		      "SAHARA RX command=0x12 length=32\n"
		      "SAHARA READ64 image=37 offset=4294967296 length=32768\n") == 0);
}

int main(void)
{
	image_sources_are_mission_firmware_only();
	safe_hello_mode_requests_image_transfer(SAHARA_MODE_IMAGE_TX_PENDING);
	safe_hello_mode_requests_image_transfer(SAHARA_MODE_IMAGE_TX_COMPLETE);
	safe_hello_mode_requests_image_transfer(SAHARA_MODE_COMMAND);
	hello_mode_is_refused_without_a_response(SAHARA_MODE_MEMORY_DEBUG,
						 EOPNOTSUPP);
	hello_mode_is_refused_without_a_response(UINT32_MAX, EPROTO);
	unsupported_command_diagnostics_are_accurate();
	hello_packet_metadata_is_logged();
	read_packet_metadata_is_logged();
	return 0;
}

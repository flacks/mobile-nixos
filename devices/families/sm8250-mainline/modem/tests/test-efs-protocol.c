// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static atomic_bool fake_clock_enabled;
static atomic_uint fake_clock_reads;
static atomic_int_fast64_t fake_clock_milliseconds;

static int efs_test_clock_gettime(clockid_t clock_id, struct timespec *value)
{
	int64_t milliseconds;

	if (!atomic_load_explicit(&fake_clock_enabled, memory_order_relaxed))
		return (int)syscall(SYS_clock_gettime, clock_id, value);
	milliseconds = atomic_load_explicit(&fake_clock_milliseconds,
					    memory_order_relaxed);
	atomic_fetch_add(&fake_clock_reads, 1);
	value->tv_sec = (time_t)(milliseconds / 1000);
	value->tv_nsec = (long)(milliseconds % 1000) * 1000000L;
	return 0;
}

#define EFS_CLOCK_GETTIME efs_test_clock_gettime
#define main mhi_efs_sync_program_main
#include "../mhi-efs-sync.c"
#undef main
#undef EFS_CLOCK_GETTIME

#define MOCK_TABLE_ADDRESS32 UINT32_C(0x00010000)
#define MOCK_REGION_ADDRESS32 UINT32_C(0x01000000)
#define MOCK_REGION_ADDRESS32_SECOND UINT32_C(0x01400000)
#define MOCK_TABLE_ADDRESS64 UINT64_C(0x0000000100000000)
#define MOCK_REGION_ADDRESS64 UINT64_C(0x0000000101000000)
#define MOCK_DEADLINE_MS 30000
#define TEST_FAKE_CLOCK_START_MS INT64_C(1000)
#define TEST_PROTOCOL_TIMEOUT_MS INT64_C(180000)

#define TEST_SAHARA_HELLO_CMD UINT32_C(0x01)
#define TEST_SAHARA_HELLO_RESP_CMD UINT32_C(0x02)
#define TEST_SAHARA_RESET_CMD UINT32_C(0x07)
#define TEST_SAHARA_RESET_RESP_CMD UINT32_C(0x08)
#define TEST_SAHARA_MEMORY_DEBUG32_CMD UINT32_C(0x09)
#define TEST_SAHARA_MEMORY_READ32_CMD UINT32_C(0x0a)
#define TEST_SAHARA_MEMORY_DEBUG64_CMD UINT32_C(0x10)
#define TEST_SAHARA_MEMORY_READ64_CMD UINT32_C(0x11)
#define TEST_SAHARA_VERSION UINT32_C(2)
#define TEST_SAHARA_COMPATIBLE UINT32_C(1)
#define TEST_SAHARA_MODE_MEMORY_DEBUG UINT32_C(2)
#define TEST_HELLO_LENGTH 48u
#define TEST_MEMORY_DEBUG32_LENGTH 16u
#define TEST_MEMORY_READ32_LENGTH 16u
#define TEST_MEMORY_DEBUG64_LENGTH 24u
#define TEST_MEMORY_READ64_LENGTH 24u
#define TEST_RESET_LENGTH 8u
#define TEST_EFS_PARTITION_SIZE UINT64_C(2097152)
#define TEST_EFS_ENTRY32_SIZE 52u
#define TEST_EFS_ENTRY64_SIZE 64u
#define TEST_EFS_STRING_SIZE 20u
#define TEST_COMPARE_CHUNK 32768u

static const char *const test_target_names[] = {
	"m9kefs1", "m9kefs2", "m9kefs3",
};
static const char *const test_partnames[] = {
	"mdm1m9kefs1", "mdm1m9kefs2", "mdm1m9kefs3",
};
static const char *const test_parttypes[] = {
	"2290BE64-22C9-E33B-8F5D-0E81686A68CB",
	"346C26D1-22C9-E33B-8F5D-0E81686A68CB",
	"BF64FB9C-22C9-E33B-8F5D-0E81686A68CB",
};

static uint32_t test_load_le32(const unsigned char *data)
{
	return (uint32_t)data[0] | (uint32_t)data[1] << 8 |
	       (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

static uint64_t test_load_le64(const unsigned char *data)
{
	return (uint64_t)test_load_le32(data) |
	       (uint64_t)test_load_le32(data + 4u) << 32;
}

static void test_store_le32(unsigned char *data, uint32_t value)
{
	data[0] = (unsigned char)value;
	data[1] = (unsigned char)(value >> 8);
	data[2] = (unsigned char)(value >> 16);
	data[3] = (unsigned char)(value >> 24);
}

static void test_store_le64(unsigned char *data, uint64_t value)
{
	test_store_le32(data, (uint32_t)value);
	test_store_le32(data + 4u, (uint32_t)(value >> 32));
}

static bool run_observer;
static unsigned int run_service_count;

enum mock_plan {
	MOCK_SERVICE_LATE_HELLO,
	MOCK_OBSERVE_EIGHT_MISMATCHES,
	MOCK_THREE_SUCCESS,
	MOCK_MULTI_SUCCESS,
	MOCK_MULTI_LATE_MISMATCH,
	MOCK_64_SUCCESS,
	MOCK_ONE_CYCLE_HOLD_OPEN,
	MOCK_TWO_CYCLES_CLOSE,
	MOCK_DUPLICATE_CYCLES,
	MOCK_INVALID_HELLO,
	MOCK_MALFORMED_DESCRIPTOR,
	MOCK_UNKNOWN_TABLE,
	MOCK_MISMATCH,
	MOCK_MISMATCH_DRAIN_FAILURE,
	MOCK_MISMATCH_BAD_RESET,
	MOCK_BAD_RESET_RESPONSE,
};

struct mock_context {
	int fd;
	enum mock_plan plan;
};

static void write_all_plain(int fd, const void *buffer, size_t length)
{
	const unsigned char *cursor = buffer;

	while (length) {
		ssize_t written = write(fd, cursor, length);

		if (written < 0 && errno == EINTR)
			continue;
		assert(written > 0);
		cursor += (size_t)written;
		length -= (size_t)written;
	}
}

static void read_all_plain(int fd, void *buffer, size_t length)
{
	unsigned char *cursor = buffer;

	while (length) {
		ssize_t received = read(fd, cursor, length);

		if (received < 0 && errno == EINTR)
			continue;
		assert(received > 0);
		cursor += (size_t)received;
		length -= (size_t)received;
	}
}

static void pwrite_all_plain(int fd, const void *buffer, size_t length,
			     off_t offset)
{
	const unsigned char *cursor = buffer;

	while (length) {
		ssize_t written = pwrite(fd, cursor, length, offset);

		if (written < 0 && errno == EINTR)
			continue;
		assert(written > 0);
		cursor += (size_t)written;
		offset += written;
		length -= (size_t)written;
	}
}

static void make_entry32(unsigned char entry[TEST_EFS_ENTRY32_SIZE],
			 uint32_t address, unsigned int partition_index)
{
	assert(partition_index < EFS_PARTITION_COUNT);
	memset(entry, 0, TEST_EFS_ENTRY32_SIZE);
	/* Reproduce the save preference observed on a OnePlus 8 EFS endpoint. */
	test_store_le32(entry, 0u);
	test_store_le32(entry + 4u, address);
	test_store_le32(entry + 8u, (uint32_t)TEST_EFS_PARTITION_SIZE);
	memcpy(entry + 32u, test_target_names[partition_index],
	       strlen(test_target_names[partition_index]));
}

static void make_entry64(unsigned char entry[TEST_EFS_ENTRY64_SIZE],
			 uint64_t address, unsigned int partition_index)
{
	assert(partition_index < EFS_PARTITION_COUNT);
	memset(entry, 0, TEST_EFS_ENTRY64_SIZE);
	test_store_le64(entry, 0u);
	test_store_le64(entry + 8u, address);
	test_store_le64(entry + 16u, TEST_EFS_PARTITION_SIZE);
	memcpy(entry + 44u, test_target_names[partition_index],
	       strlen(test_target_names[partition_index]));
}

static void send_hello(int fd)
{
	unsigned char packet[TEST_HELLO_LENGTH] = { 0 };

	test_store_le32(packet, TEST_SAHARA_HELLO_CMD);
	test_store_le32(packet + 4u, TEST_HELLO_LENGTH);
	test_store_le32(packet + 8u, TEST_SAHARA_VERSION);
	test_store_le32(packet + 12u, TEST_SAHARA_COMPATIBLE);
	test_store_le32(packet + 16u, 56u);
	test_store_le32(packet + 20u, TEST_SAHARA_MODE_MEMORY_DEBUG);
	write_all_plain(fd, packet, sizeof(packet));
}

static void send_invalid_hello(int fd)
{
	unsigned char packet[TEST_HELLO_LENGTH] = { 0 };

	test_store_le32(packet, TEST_SAHARA_HELLO_CMD);
	test_store_le32(packet + 4u, TEST_HELLO_LENGTH);
	test_store_le32(packet + 8u, TEST_SAHARA_VERSION + 1u);
	test_store_le32(packet + 12u, TEST_SAHARA_COMPATIBLE);
	test_store_le32(packet + 16u, 56u);
	test_store_le32(packet + 20u, TEST_SAHARA_MODE_MEMORY_DEBUG);
	write_all_plain(fd, packet, sizeof(packet));
}

static void expect_hello_response(int fd)
{
	unsigned char expected[TEST_HELLO_LENGTH] = { 0 };
	unsigned char packet[TEST_HELLO_LENGTH];

	test_store_le32(expected, TEST_SAHARA_HELLO_RESP_CMD);
	test_store_le32(expected + 4u, TEST_HELLO_LENGTH);
	test_store_le32(expected + 8u, TEST_SAHARA_VERSION);
	test_store_le32(expected + 12u, TEST_SAHARA_COMPATIBLE);
	test_store_le32(expected + 16u, 0u);
	test_store_le32(expected + 20u, TEST_SAHARA_MODE_MEMORY_DEBUG);
	read_all_plain(fd, packet, sizeof(packet));
	assert(memcmp(packet, expected, sizeof(packet)) == 0);
}

static void send_descriptor32(int fd, uint32_t table_length)
{
	unsigned char packet[TEST_MEMORY_DEBUG32_LENGTH] = { 0 };

	test_store_le32(packet, TEST_SAHARA_MEMORY_DEBUG32_CMD);
	test_store_le32(packet + 4u, TEST_MEMORY_DEBUG32_LENGTH);
	test_store_le32(packet + 8u, MOCK_TABLE_ADDRESS32);
	test_store_le32(packet + 12u, table_length);
	write_all_plain(fd, packet, sizeof(packet));
}

static void send_descriptor64(int fd, uint64_t table_length)
{
	unsigned char packet[TEST_MEMORY_DEBUG64_LENGTH] = { 0 };

	test_store_le32(packet, TEST_SAHARA_MEMORY_DEBUG64_CMD);
	test_store_le32(packet + 4u, TEST_MEMORY_DEBUG64_LENGTH);
	test_store_le64(packet + 8u, MOCK_TABLE_ADDRESS64);
	test_store_le64(packet + 16u, table_length);
	write_all_plain(fd, packet, sizeof(packet));
}

static void expect_memory_read32(int fd, uint32_t address, uint32_t length)
{
	unsigned char packet[TEST_MEMORY_READ32_LENGTH];

	read_all_plain(fd, packet, sizeof(packet));
	assert(test_load_le32(packet) == TEST_SAHARA_MEMORY_READ32_CMD);
	assert(test_load_le32(packet + 4u) == TEST_MEMORY_READ32_LENGTH);
	assert(test_load_le32(packet + 8u) == address);
	assert(test_load_le32(packet + 12u) == length);
}

static void expect_memory_read64(int fd, uint64_t address, uint64_t length)
{
	unsigned char packet[TEST_MEMORY_READ64_LENGTH];

	read_all_plain(fd, packet, sizeof(packet));
	assert(test_load_le32(packet) == TEST_SAHARA_MEMORY_READ64_CMD);
	assert(test_load_le32(packet + 4u) == TEST_MEMORY_READ64_LENGTH);
	assert(test_load_le64(packet + 8u) == address);
	assert(test_load_le64(packet + 16u) == length);
}

static void expect_reset_and_respond_with(int fd, uint32_t command)
{
	unsigned char request[TEST_RESET_LENGTH];
	unsigned char response[TEST_RESET_LENGTH] = { 0 };

	read_all_plain(fd, request, sizeof(request));
	assert(test_load_le32(request) == TEST_SAHARA_RESET_CMD);
	assert(test_load_le32(request + 4u) == TEST_RESET_LENGTH);
	test_store_le32(response, command);
	test_store_le32(response + 4u, TEST_RESET_LENGTH);
	write_all_plain(fd, response, sizeof(response));
}

static void expect_reset_and_respond(int fd)
{
	expect_reset_and_respond_with(fd, TEST_SAHARA_RESET_RESP_CMD);
}

static void expect_no_bytes_until_eof(int fd)
{
	unsigned char byte;
	ssize_t received;

	do {
		received = read(fd, &byte, sizeof(byte));
	} while (received < 0 && errno == EINTR);
	assert(received == 0);
}

static void expect_bad_reset_response_without_retry(int fd)
{
	expect_reset_and_respond_with(fd, TEST_SAHARA_HELLO_RESP_CMD);
	assert(shutdown(fd, SHUT_WR) == 0);
	expect_no_bytes_until_eof(fd);
}

static void send_table_cycle_prefix(int fd, unsigned int partition_index,
				    bool unknown)
{
	unsigned char entry[TEST_EFS_ENTRY32_SIZE];

	send_hello(fd);
	expect_hello_response(fd);
	send_descriptor32(fd, TEST_EFS_ENTRY32_SIZE);
	expect_memory_read32(fd, MOCK_TABLE_ADDRESS32, TEST_EFS_ENTRY32_SIZE);
	make_entry32(entry, MOCK_REGION_ADDRESS32, partition_index);
	if (unknown) {
		memset(entry + 32u, 0, TEST_EFS_STRING_SIZE);
		memcpy(entry + 32u, "unknown", sizeof("unknown"));
	}
	write_all_plain(fd, entry, sizeof(entry));
}

static unsigned char partition_pattern(unsigned int partition_index)
{
	static const unsigned char patterns[] = { 0x31u, 0x6du, 0xb7u };

	assert(partition_index < EFS_PARTITION_COUNT);
	return patterns[partition_index];
}

static void serve_region32(int fd, uint32_t address,
			   unsigned int partition_index, bool mismatch)
{
	unsigned char payload[TEST_COMPARE_CHUNK];
	uint64_t offset;

	memset(payload, partition_pattern(partition_index), sizeof(payload));
	for (offset = 0; offset < TEST_EFS_PARTITION_SIZE;
	     offset += TEST_COMPARE_CHUNK) {
		expect_memory_read32(fd, address + (uint32_t)offset,
				     TEST_COMPARE_CHUNK);
		payload[0] = mismatch && offset == 0 ?
			     (unsigned char)(partition_pattern(partition_index) ^ 0xffu) :
			     partition_pattern(partition_index);
		write_all_plain(fd, payload, sizeof(payload));
	}
}

static void serve_cycle(int fd, unsigned int partition_index, bool mismatch,
			bool unknown, bool bad_reset)
{
	send_table_cycle_prefix(fd, partition_index, unknown);
	if (unknown) {
		expect_reset_and_respond(fd);
		return;
	}
	serve_region32(fd, MOCK_REGION_ADDRESS32, partition_index, mismatch);
	if (bad_reset)
		expect_bad_reset_response_without_retry(fd);
	else
		expect_reset_and_respond(fd);
}

static void serve_multi_entry_cycle(int fd, bool later_mismatch)
{
	unsigned char table[2u * TEST_EFS_ENTRY32_SIZE];

	send_hello(fd);
	expect_hello_response(fd);
	send_descriptor32(fd, sizeof(table));
	expect_memory_read32(fd, MOCK_TABLE_ADDRESS32, sizeof(table));
	make_entry32(table, MOCK_REGION_ADDRESS32, 0u);
	make_entry32(table + TEST_EFS_ENTRY32_SIZE,
		     MOCK_REGION_ADDRESS32_SECOND, 1u);
	write_all_plain(fd, table, sizeof(table));
	serve_region32(fd, MOCK_REGION_ADDRESS32, 0u, false);
	serve_region32(fd, MOCK_REGION_ADDRESS32_SECOND, 1u, later_mismatch);
	expect_reset_and_respond(fd);
}

static void serve_mismatch_then_close(int fd, unsigned int partition_index)
{
	unsigned char payload[TEST_COMPARE_CHUNK];

	send_table_cycle_prefix(fd, partition_index, false);
	memset(payload, partition_pattern(partition_index), sizeof(payload));
	expect_memory_read32(fd, MOCK_REGION_ADDRESS32, TEST_COMPARE_CHUNK);
	payload[0] ^= 0xffu;
	write_all_plain(fd, payload, sizeof(payload));
	expect_memory_read32(fd, MOCK_REGION_ADDRESS32 + TEST_COMPARE_CHUNK,
			     TEST_COMPARE_CHUNK);
	assert(shutdown(fd, SHUT_WR) == 0);
	expect_no_bytes_until_eof(fd);
}

static void serve_cycle64(int fd, unsigned int partition_index)
{
	unsigned char entry[TEST_EFS_ENTRY64_SIZE];
	unsigned char payload[TEST_COMPARE_CHUNK];
	uint64_t offset;

	send_hello(fd);
	expect_hello_response(fd);
	send_descriptor64(fd, TEST_EFS_ENTRY64_SIZE);
	expect_memory_read64(fd, MOCK_TABLE_ADDRESS64, TEST_EFS_ENTRY64_SIZE);
	make_entry64(entry, MOCK_REGION_ADDRESS64, partition_index);
	write_all_plain(fd, entry, sizeof(entry));
	memset(payload, partition_pattern(partition_index), sizeof(payload));
	for (offset = 0; offset < TEST_EFS_PARTITION_SIZE;
	     offset += TEST_COMPARE_CHUNK) {
		expect_memory_read64(fd, MOCK_REGION_ADDRESS64 + offset,
				     TEST_COMPARE_CHUNK);
		write_all_plain(fd, payload, sizeof(payload));
	}
	expect_reset_and_respond(fd);
}

static void *mock_target(void *opaque)
{
	struct mock_context *context = opaque;
	unsigned int i;

	switch (context->plan) {
	case MOCK_SERVICE_LATE_HELLO:
		while (atomic_load(&fake_clock_reads) == 0)
			sched_yield();
		atomic_store(&fake_clock_milliseconds, TEST_FAKE_CLOCK_START_MS + 900000);
		serve_cycle(context->fd, 0u, true, false, false);
		break;
	case MOCK_OBSERVE_EIGHT_MISMATCHES:
		for (unsigned int n = 0; n < 8; n++)
			serve_cycle(context->fd, n % 3, true, false, false);
		expect_no_bytes_until_eof(context->fd);
		break;
	case MOCK_THREE_SUCCESS:
		for (i = 0; i < EFS_PARTITION_COUNT; i++)
			serve_cycle(context->fd, i, false, false, false);
		break;
	case MOCK_MULTI_SUCCESS:
		serve_multi_entry_cycle(context->fd, false);
		break;
	case MOCK_MULTI_LATE_MISMATCH:
		serve_multi_entry_cycle(context->fd, true);
		break;
	case MOCK_64_SUCCESS:
		serve_cycle64(context->fd, 2u);
		break;
	case MOCK_ONE_CYCLE_HOLD_OPEN:
		serve_cycle(context->fd, 0u, false, false, false);
		expect_no_bytes_until_eof(context->fd);
		break;
	case MOCK_TWO_CYCLES_CLOSE:
		serve_cycle(context->fd, 0u, false, false, false);
		serve_cycle(context->fd, 1u, false, false, false);
		break;
	case MOCK_DUPLICATE_CYCLES:
		serve_cycle(context->fd, 0u, false, false, false);
		send_table_cycle_prefix(context->fd, 0u, false);
		expect_reset_and_respond(context->fd);
		break;
	case MOCK_INVALID_HELLO:
		send_invalid_hello(context->fd);
		expect_reset_and_respond(context->fd);
		break;
	case MOCK_MALFORMED_DESCRIPTOR:
		send_hello(context->fd);
		expect_hello_response(context->fd);
		send_descriptor32(context->fd, TEST_EFS_ENTRY32_SIZE + 1u);
		expect_reset_and_respond(context->fd);
		break;
	case MOCK_UNKNOWN_TABLE:
		serve_cycle(context->fd, 0u, false, true, false);
		break;
	case MOCK_MISMATCH:
		serve_cycle(context->fd, 0u, true, false, false);
		break;
	case MOCK_MISMATCH_DRAIN_FAILURE:
		serve_mismatch_then_close(context->fd, 0u);
		break;
	case MOCK_MISMATCH_BAD_RESET:
		serve_cycle(context->fd, 0u, true, false, true);
		break;
	case MOCK_BAD_RESET_RESPONSE:
		serve_cycle(context->fd, 0u, false, false, true);
		break;
	}
	assert(close(context->fd) == 0);
	return NULL;
}

static void open_synthetic_partitions(void)
{
	unsigned char payload[TEST_COMPARE_CHUNK];
	unsigned int i;
	uint64_t offset;

	for (i = 0; i < EFS_PARTITION_COUNT; i++) {
		partitions[i].fd = memfd_create("mhi-efs-test", MFD_CLOEXEC);
		assert(partitions[i].fd >= 0);
		assert(ftruncate(partitions[i].fd,
				 (off_t)TEST_EFS_PARTITION_SIZE) == 0);
		memset(payload, partition_pattern(i), sizeof(payload));
		for (offset = 0; offset < TEST_EFS_PARTITION_SIZE;
		     offset += sizeof(payload))
			pwrite_all_plain(partitions[i].fd, payload, sizeof(payload),
					 (off_t)offset);
	}
}

static void close_synthetic_partitions(void)
{
	unsigned int i;

	for (i = 0; i < EFS_PARTITION_COUNT; i++) {
		assert(close(partitions[i].fd) == 0);
		partitions[i].fd = -1;
	}
}

static void set_nonblocking(int fd)
{
	int flags = fcntl(fd, F_GETFL);

	assert(flags >= 0);
	assert(fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0);
}

static int run_mock(enum mock_plan plan, bool all_cycles,
		    bool internal_deadline, verify_cycle_fn cycle_fn,
		    int *saved_errno, struct verification_state *final_state)
{
	struct mock_context context;
	struct verification_state state = { { false, false, false }, 0 };
	unsigned char *target_buffer;
	unsigned char *local_buffer;
	pthread_t thread;
	int sockets[2];
	int64_t now;
	int result;

	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
	set_nonblocking(sockets[0]);
	open_synthetic_partitions();
	target_buffer = calloc(1u, TEST_COMPARE_CHUNK);
	local_buffer = calloc(1u, TEST_COMPARE_CHUNK);
	assert(target_buffer && local_buffer);
	context.fd = sockets[1];
	context.plan = plan;
	assert(pthread_create(&thread, NULL, mock_target, &context) == 0);
	errno = 0;
	if (run_service_count) {
		result = 0;
		for (unsigned int n = 0; n < run_service_count; n++) {
			bool mismatch = false;

			result = serve_readonly_cycle(sockets[0], target_buffer,
						local_buffer, &mismatch);
			if (result < 0)
				break;
			assert(mismatch);
		}
	} else if (run_observer) {
		now = monotonic_milliseconds();
		assert(now >= 0 && now <= INT64_MAX - MOCK_DEADLINE_MS);
		result = observe_cycles_until(sockets[0], target_buffer, local_buffer,
					      now + MOCK_DEADLINE_MS);
	} else if (internal_deadline && cycle_fn) {
		now = monotonic_milliseconds();
		assert(now >= 0 && now <= INT64_MAX - EFS_PROTOCOL_TIMEOUT_MS);
		result = verify_cycles_until_with(sockets[0], target_buffer,
						  local_buffer,
						  now + EFS_PROTOCOL_TIMEOUT_MS,
						  cycle_fn);
	} else if (internal_deadline) {
		result = verify_all_cycles(sockets[0], target_buffer, local_buffer);
	} else {
		now = monotonic_milliseconds();
		assert(now >= 0 && now <= INT64_MAX - MOCK_DEADLINE_MS);
		if (all_cycles && cycle_fn)
			result = verify_cycles_until_with(sockets[0], target_buffer,
							  local_buffer,
							  now + MOCK_DEADLINE_MS,
							  cycle_fn);
		else if (all_cycles)
			result = verify_cycles_until(sockets[0], target_buffer,
						     local_buffer,
						     now + MOCK_DEADLINE_MS);
		else {
			bool completed = true;

			result = verify_cycle_with_completion(sockets[0], target_buffer,
				local_buffer, &state, now + MOCK_DEADLINE_MS, &completed);
			assert(completed == (result == 0 || plan == MOCK_MISMATCH ||
					     plan == MOCK_MULTI_LATE_MISMATCH));
		}
	}
	*saved_errno = errno;
	if (final_state)
		*final_state = state;
	assert(close(sockets[0]) == 0);
	assert(pthread_join(thread, NULL) == 0);
	secure_clear(target_buffer, TEST_COMPARE_CHUNK);
	secure_clear(local_buffer, TEST_COMPARE_CHUNK);
	free(target_buffer);
	free(local_buffer);
	close_synthetic_partitions();
	return result;
}

static void test_protocol_constants_and_partition_mapping(void)
{
	unsigned int i;

	assert(SAHARA_HELLO_CMD == TEST_SAHARA_HELLO_CMD);
	assert(SAHARA_HELLO_RESP_CMD == TEST_SAHARA_HELLO_RESP_CMD);
	assert(SAHARA_RESET_CMD == TEST_SAHARA_RESET_CMD);
	assert(SAHARA_RESET_RESP_CMD == TEST_SAHARA_RESET_RESP_CMD);
	assert(SAHARA_MEMORY_DEBUG32_CMD == TEST_SAHARA_MEMORY_DEBUG32_CMD);
	assert(SAHARA_MEMORY_READ32_CMD == TEST_SAHARA_MEMORY_READ32_CMD);
	assert(SAHARA_MEMORY_DEBUG64_CMD == TEST_SAHARA_MEMORY_DEBUG64_CMD);
	assert(SAHARA_MEMORY_READ64_CMD == TEST_SAHARA_MEMORY_READ64_CMD);
	assert(SAHARA_VERSION == TEST_SAHARA_VERSION);
	assert(SAHARA_COMPATIBLE == TEST_SAHARA_COMPATIBLE);
	assert(SAHARA_MODE_MEMORY_DEBUG == TEST_SAHARA_MODE_MEMORY_DEBUG);
	assert(SAHARA_HELLO_LENGTH == TEST_HELLO_LENGTH);
	assert(SAHARA_MEMORY_DEBUG32_LEN == TEST_MEMORY_DEBUG32_LENGTH);
	assert(SAHARA_MEMORY_READ32_LEN == TEST_MEMORY_READ32_LENGTH);
	assert(SAHARA_MEMORY_DEBUG64_LEN == TEST_MEMORY_DEBUG64_LENGTH);
	assert(SAHARA_MEMORY_READ64_LEN == TEST_MEMORY_READ64_LENGTH);
	assert(SAHARA_RESET_LENGTH == TEST_RESET_LENGTH);
	assert(EFS_PARTITION_COUNT == 3u);
	assert(EFS_PARTITION_SIZE == TEST_EFS_PARTITION_SIZE);
	assert(EFS_ENTRY32_SIZE == TEST_EFS_ENTRY32_SIZE);
	assert(EFS_ENTRY64_SIZE == TEST_EFS_ENTRY64_SIZE);
	assert(EFS_STRING_SIZE == TEST_EFS_STRING_SIZE);
	assert(EFS_COMPARE_CHUNK == TEST_COMPARE_CHUNK);
	assert(EFS_PROTOCOL_TIMEOUT_MS == TEST_PROTOCOL_TIMEOUT_MS);
	assert(EFS_MAX_CYCLES == 3u);
	for (i = 0; i < EFS_PARTITION_COUNT; i++) {
		assert(strcmp(partitions[i].target_name, test_target_names[i]) == 0);
		assert(strcmp(partitions[i].partname, test_partnames[i]) == 0);
		assert(strcmp(partitions[i].parttype, test_parttypes[i]) == 0);
	}
}

static void test_valid_tables(void)
{
	unsigned char table32[2u * TEST_EFS_ENTRY32_SIZE];
	unsigned char table64[2u * TEST_EFS_ENTRY64_SIZE];
	struct efs_region regions[EFS_PARTITION_COUNT] = { 0 };
	size_t region_count = 0;

	make_entry32(table32, UINT32_C(0x100000), 0u);
	assert(parse_table(table32, TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) == 0);
	assert(region_count == 1u);
	assert(regions[0].address == UINT32_C(0x100000));
	assert(regions[0].length == TEST_EFS_PARTITION_SIZE);
	assert(regions[0].partition_index == 0u);

	/* The second interval starts exactly at the exclusive end of the first. */
	make_entry32(table32 + TEST_EFS_ENTRY32_SIZE, UINT32_C(0x300000), 1u);
	memset(regions, 0, sizeof(regions));
	region_count = 0;
	assert(parse_table(table32, sizeof(table32), false, regions,
			   &region_count) == 0);
	assert(region_count == 2u);
	assert(regions[0].partition_index == 0u);
	assert(regions[1].partition_index == 1u);

	memset(regions, 0, sizeof(regions));
	region_count = 0;
	make_entry64(table64, UINT64_C(0x100000000), 1u);
	assert(parse_table(table64, TEST_EFS_ENTRY64_SIZE, true, regions,
			   &region_count) == 0);
	assert(region_count == 1u);
	assert(regions[0].address == UINT64_C(0x100000000));
	assert(regions[0].partition_index == 1u);
	make_entry64(table64 + TEST_EFS_ENTRY64_SIZE,
		     UINT64_C(0x100200000), 2u);
	memset(regions, 0, sizeof(regions));
	region_count = 0;
	assert(parse_table(table64, sizeof(table64), true, regions,
			   &region_count) == 0);
	assert(region_count == 2u);
	assert(regions[0].partition_index == 1u);
	assert(regions[1].partition_index == 2u);
}

static void test_table_rejections(void)
{
	unsigned char table[4u * TEST_EFS_ENTRY64_SIZE] = { 0 };
	struct efs_region regions[EFS_PARTITION_COUNT] = { 0 };
	size_t region_count = 99u;

	errno = 0;
	assert(parse_table(table, 0, false, regions, &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);
	errno = 0;
	assert(parse_table(table, TEST_EFS_ENTRY32_SIZE - 1u, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);
	errno = 0;
	assert(parse_table(table, 4u * TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry32(table, UINT32_C(0x100000), 0u);
	memset(table + 32u, 0, TEST_EFS_STRING_SIZE);
	memcpy(table + 32u, "unknown", sizeof("unknown"));
	errno = 0;
	assert(parse_table(table, TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry32(table, UINT32_C(0x100000), 0u);
	make_entry32(table + TEST_EFS_ENTRY32_SIZE, UINT32_C(0x400000), 0u);
	errno = 0;
	assert(parse_table(table, 2u * TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	/* Partial intersection, first interval begins first. */
	make_entry32(table, UINT32_C(0x100000), 0u);
	make_entry32(table + TEST_EFS_ENTRY32_SIZE, UINT32_C(0x200000), 1u);
	errno = 0;
	assert(parse_table(table, 2u * TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	/* The same partial intersection in reverse descriptor order. */
	make_entry32(table, UINT32_C(0x200000), 0u);
	make_entry32(table + TEST_EFS_ENTRY32_SIZE, UINT32_C(0x100000), 1u);
	errno = 0;
	assert(parse_table(table, 2u * TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry64(table, UINT64_C(0x100000000), 0u);
	make_entry64(table + TEST_EFS_ENTRY64_SIZE,
		     UINT64_C(0x100100000), 1u);
	errno = 0;
	assert(parse_table(table, 2u * TEST_EFS_ENTRY64_SIZE, true, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry64(table, UINT64_C(0x100100000), 0u);
	make_entry64(table + TEST_EFS_ENTRY64_SIZE,
		     UINT64_C(0x100000000), 1u);
	errno = 0;
	assert(parse_table(table, 2u * TEST_EFS_ENTRY64_SIZE, true, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry32(table,
		     (uint32_t)(UINT32_MAX - TEST_EFS_PARTITION_SIZE + 1u), 0u);
	errno = 0;
	assert(parse_table(table, TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry64(table, UINT64_MAX - TEST_EFS_PARTITION_SIZE + 1u, 0u);
	errno = 0;
	assert(parse_table(table, TEST_EFS_ENTRY64_SIZE, true, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry32(table, 0u, 0u);
	errno = 0;
	assert(parse_table(table, TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry32(table, UINT32_C(0x100000), 0u);
	test_store_le32(table, 2u);
	errno = 0;
	assert(parse_table(table, TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry32(table, UINT32_C(0x100000), 0u);
	test_store_le32(table + 8u, (uint32_t)TEST_EFS_PARTITION_SIZE - 1u);
	errno = 0;
	assert(parse_table(table, TEST_EFS_ENTRY32_SIZE, false, regions,
			   &region_count) < 0);
	assert(errno == EPROTO && region_count == 0u);

	make_entry32(table, UINT32_C(0x100000), 0u);
	errno = 0;
	assert(parse_table(table, TEST_EFS_ENTRY32_SIZE, false, regions, NULL) < 0);
	assert(errno == EINVAL);
}

static void test_unique_accumulation(void)
{
	struct verification_state state = { { false, false, false }, 0 };
	struct efs_region region = {
		.address = UINT32_C(0x100000),
		.length = TEST_EFS_PARTITION_SIZE,
		.partition_index = 0u,
	};
	unsigned int i;

	for (i = 0; i < EFS_PARTITION_COUNT; i++) {
		region.partition_index = i;
		assert(validate_cycle_regions(&region, 1u, &state) == 0);
		commit_cycle_regions(&region, 1u, &state);
		assert(state.verified_count == i + 1u);
		assert(state.verified[i]);
		errno = 0;
		assert(validate_cycle_regions(&region, 1u, &state) < 0);
		assert(errno == EPROTO);
	}
	assert(state.verified_count == EFS_PARTITION_COUNT);

	{
		struct verification_state empty = { { false, false, false }, 0 };
		struct efs_region duplicate[2] = { region, region };

		duplicate[0].partition_index = 0u;
		duplicate[1].partition_index = 0u;
		errno = 0;
		assert(validate_cycle_regions(duplicate, 2u, &empty) < 0);
		assert(errno == EPROTO);
		assert(empty.verified_count == 0u);
	}
}

static unsigned int no_progress_calls;
static int64_t no_progress_deadlines[EFS_PARTITION_COUNT + 1u];

static int no_progress_cycle(int modem_fd, unsigned char *target_buffer,
			     unsigned char *local_buffer,
			     struct verification_state *state, int64_t deadline)
{
	(void)modem_fd;
	(void)target_buffer;
	(void)local_buffer;
	(void)state;
	assert(no_progress_calls < EFS_PARTITION_COUNT + 1u);
	no_progress_deadlines[no_progress_calls++] = deadline;
	return 0;
}

static void test_cycle_cap_and_deadline_forwarding(void)
{
	const int64_t deadline = INT64_C(123456789);
	unsigned int i;

	no_progress_calls = 0;
	memset(no_progress_deadlines, 0, sizeof(no_progress_deadlines));
	errno = 0;
	assert(verify_cycles_until_with(-1, NULL, NULL, deadline,
					no_progress_cycle) < 0);
	assert(errno == EPROTO);
	assert(no_progress_calls == EFS_MAX_CYCLES);
	for (i = 0; i < no_progress_calls; i++)
		assert(no_progress_deadlines[i] == deadline);
}

static unsigned int deadline_cycle_attempts;
static unsigned int deadline_cycles_completed;
static int64_t deadline_values[EFS_PARTITION_COUNT + 1u];

static int complete_one_then_expire(int modem_fd, unsigned char *target_buffer,
				    unsigned char *local_buffer,
				    struct verification_state *state,
				    int64_t deadline)
{
	int result;

	assert(deadline_cycle_attempts < EFS_PARTITION_COUNT + 1u);
	deadline_values[deadline_cycle_attempts++] = deadline;
	result = verify_cycle(modem_fd, target_buffer, local_buffer, state,
			      deadline);
	if (result < 0)
		return -1;
	deadline_cycles_completed++;
	if (deadline_cycles_completed == 1u) {
		assert(state->verified_count == 1u && state->verified[0]);
		atomic_store_explicit(&fake_clock_milliseconds, deadline,
				      memory_order_relaxed);
	}
	return 0;
}

static void test_global_deadline_is_not_refreshed(void)
{
	const int64_t expected_deadline =
		TEST_FAKE_CLOCK_START_MS + TEST_PROTOCOL_TIMEOUT_MS;
	struct timespec observed;
	int saved_errno;

	deadline_cycle_attempts = 0;
	deadline_cycles_completed = 0;
	memset(deadline_values, 0, sizeof(deadline_values));
	atomic_store_explicit(&fake_clock_milliseconds, TEST_FAKE_CLOCK_START_MS,
			      memory_order_relaxed);
	atomic_store_explicit(&fake_clock_enabled, true, memory_order_relaxed);
	assert(efs_test_clock_gettime(CLOCK_MONOTONIC, &observed) == 0);
	assert(observed.tv_sec == 1 && observed.tv_nsec == 0);
	assert(run_mock(MOCK_ONE_CYCLE_HOLD_OPEN, true, true,
			complete_one_then_expire, &saved_errno, NULL) < 0);
	atomic_store_explicit(&fake_clock_enabled, false, memory_order_relaxed);
	assert(saved_errno == ETIMEDOUT);
	assert(deadline_cycle_attempts == 2u);
	assert(deadline_cycles_completed == 1u);
	assert(deadline_values[0] == expected_deadline);
	assert(deadline_values[1] == expected_deadline);
}

static void test_bounded_cycle_protocol(void)
{
	struct verification_state state;
	int saved_errno;

	memset(&state, 0, sizeof(state));
	assert(run_mock(MOCK_MULTI_SUCCESS, false, false, NULL,
			&saved_errno, &state) == 0);
	assert(state.verified_count == 2u);
	assert(state.verified[0] && state.verified[1] && !state.verified[2]);

	memset(&state, 0xff, sizeof(state));
	assert(run_mock(MOCK_MULTI_LATE_MISMATCH, false, false, NULL,
			&saved_errno, &state) < 0);
	assert(saved_errno == EILSEQ);
	assert(state.verified_count == 0u);
	assert(!state.verified[0] && !state.verified[1] && !state.verified[2]);

	memset(&state, 0, sizeof(state));
	assert(run_mock(MOCK_64_SUCCESS, false, false, NULL,
			&saved_errno, &state) == 0);
	assert(state.verified_count == 1u);
	assert(!state.verified[0] && !state.verified[1] && state.verified[2]);
	assert(run_mock(MOCK_THREE_SUCCESS, true, false, NULL,
			&saved_errno, NULL) == 0);
	assert(run_mock(MOCK_TWO_CYCLES_CLOSE, true, false, NULL,
			&saved_errno, NULL) < 0);
	assert(run_mock(MOCK_DUPLICATE_CYCLES, true, false, NULL,
			&saved_errno, NULL) < 0);
	assert(saved_errno == EPROTO);
}

static void test_protocol_cleanup(void)
{
	struct verification_state state;
	int saved_errno;

	assert(run_mock(MOCK_INVALID_HELLO, false, false, NULL,
			&saved_errno, NULL) < 0);
	assert(saved_errno == EPROTO);
	assert(run_mock(MOCK_MALFORMED_DESCRIPTOR, false, false, NULL,
			&saved_errno, NULL) < 0);
	assert(saved_errno == EPROTO);
	assert(run_mock(MOCK_UNKNOWN_TABLE, false, false, NULL,
			&saved_errno, NULL) < 0);
	assert(saved_errno == EPROTO);
	memset(&state, 0xff, sizeof(state));
	assert(run_mock(MOCK_MISMATCH, false, false, NULL,
			&saved_errno, &state) < 0);
	assert(saved_errno == EILSEQ);
	assert(state.verified_count == 0u);
	assert(!state.verified[0] && !state.verified[1] && !state.verified[2]);
	memset(&state, 0xff, sizeof(state));
	assert(run_mock(MOCK_MISMATCH_DRAIN_FAILURE, false, false, NULL,
			&saved_errno, &state) < 0);
	assert(saved_errno == EILSEQ);
	assert(state.verified_count == 0u);
	assert(!state.verified[0] && !state.verified[1] && !state.verified[2]);
	memset(&state, 0xff, sizeof(state));
	assert(run_mock(MOCK_MISMATCH_BAD_RESET, false, false, NULL,
			&saved_errno, &state) < 0);
	assert(saved_errno == EILSEQ);
	assert(state.verified_count == 0u);
	assert(!state.verified[0] && !state.verified[1] && !state.verified[2]);
	memset(&state, 0xff, sizeof(state));
	assert(run_mock(MOCK_BAD_RESET_RESPONSE, false, false, NULL,
			&saved_errno, &state) < 0);
	assert(saved_errno == EPROTO);
	assert(state.verified_count == 0u);
	assert(!state.verified[0] && !state.verified[1] && !state.verified[2]);
}

static void test_expired_deadline(void)
{
	struct verification_state state = { { false, false, false }, 0 };
	unsigned char target_buffer[TEST_COMPARE_CHUNK] = { 0 };
	unsigned char local_buffer[TEST_COMPARE_CHUNK] = { 0 };
	int sockets[2];
	int64_t now;

	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
	set_nonblocking(sockets[0]);
	now = monotonic_milliseconds();
	assert(now >= 0);
	errno = 0;
	assert(verify_cycle(sockets[0], target_buffer, local_buffer, &state,
			    now) < 0);
	assert(errno == ETIMEDOUT);
	assert(close(sockets[0]) == 0);
	assert(close(sockets[1]) == 0);
}

static void test_save_preferences(void)
{
	unsigned char table[TEST_EFS_ENTRY64_SIZE];
	struct efs_region regions[EFS_PARTITION_COUNT];
	size_t count;
	unsigned int pref;

	for (pref = 0; pref <= 2; pref++) {
		make_entry32(table, UINT32_C(0x100000), 0u);
		test_store_le32(table, pref);
		int result = parse_table(table, TEST_EFS_ENTRY32_SIZE,
					 false, regions, &count);
		assert(pref <= 1 ? result == 0 && count == 1 : result < 0 && count == 0);
		make_entry64(table, UINT64_C(0x100000000), 0u);
		test_store_le64(table, pref);
		result = parse_table(table, TEST_EFS_ENTRY64_SIZE,
				     true, regions, &count);
		assert(pref <= 1 ? result == 0 && count == 1 : result < 0 && count == 0);
	}
}

static void test_observation_continuation(void)
{
	int saved_errno;
	struct verification_state state;

	run_observer = true;
	assert(run_mock(MOCK_OBSERVE_EIGHT_MISMATCHES, false, false,
			NULL, &saved_errno, &state) == 0);
	assert(state.verified_count == 0);
	const enum mock_plan failures[] = {
		MOCK_MISMATCH_BAD_RESET, MOCK_MISMATCH_DRAIN_FAILURE,
		MOCK_INVALID_HELLO, MOCK_MALFORMED_DESCRIPTOR,
	};
	for (unsigned int i = 0; i < sizeof(failures) / sizeof(failures[0]); i++)
		assert(run_mock(failures[i], false, false, NULL,
				&saved_errno, NULL) < 0);
	run_observer = false;
}

static void test_readonly_service(void)
{
	int saved_errno;

	run_service_count = 8;
	assert(run_mock(MOCK_OBSERVE_EIGHT_MISMATCHES, false, false,
			NULL, &saved_errno, NULL) == 0);
	run_service_count = 1;
	assert(run_mock(MOCK_MISMATCH_BAD_RESET, false, false,
			NULL, &saved_errno, NULL) < 0);
	assert(run_mock(MOCK_MISMATCH_DRAIN_FAILURE, false, false,
			NULL, &saved_errno, NULL) < 0);
	atomic_store(&fake_clock_milliseconds, TEST_FAKE_CLOCK_START_MS);
	atomic_store(&fake_clock_reads, 0);
	atomic_store(&fake_clock_enabled, true);
	assert(run_mock(MOCK_SERVICE_LATE_HELLO, false, false,
			NULL, &saved_errno, NULL) == 0);
	atomic_store(&fake_clock_enabled, false);
	run_service_count = 0;
}

int main(void)
{
	assert(signal(SIGPIPE, SIG_IGN) != SIG_ERR);
	test_protocol_constants_and_partition_mapping();
	assert(EFS_MAX_CYCLES == EFS_PARTITION_COUNT);
	test_save_preferences();
	test_valid_tables();
	test_table_rejections();
	test_unique_accumulation();
	test_cycle_cap_and_deadline_forwarding();
	test_global_deadline_is_not_refreshed();
	test_bounded_cycle_protocol();
	test_protocol_cleanup();
	test_observation_continuation();
	test_readonly_service();
	test_expired_deadline();
	return 0;
}

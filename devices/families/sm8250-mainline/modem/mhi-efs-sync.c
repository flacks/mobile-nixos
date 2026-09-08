// SPDX-License-Identifier: GPL-2.0-only
/*
 * Fail-closed, verify-only SDX55 EFS synchronization client.
 *
 * The target's bounded EFS cycles are compared directly with the fixed local
 * block partitions.  Target bytes are never persisted, printed, hashed, or
 * written to any block device.
 */

#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/fs.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#ifndef EFS_CLOCK_GETTIME
#define EFS_CLOCK_GETTIME clock_gettime
#endif

#define SAHARA_HELLO_CMD          0x01u
#define SAHARA_HELLO_RESP_CMD     0x02u
#define SAHARA_RESET_CMD          0x07u
#define SAHARA_RESET_RESP_CMD     0x08u
#define SAHARA_MEMORY_DEBUG32_CMD 0x09u
#define SAHARA_MEMORY_READ32_CMD  0x0au
#define SAHARA_MEMORY_DEBUG64_CMD 0x10u
#define SAHARA_MEMORY_READ64_CMD  0x11u

#define SAHARA_VERSION            2u
#define SAHARA_COMPATIBLE         1u
#define SAHARA_SUCCESS            0u
#define SAHARA_MODE_IMAGE_PENDING 0u
#define SAHARA_MODE_MEMORY_DEBUG  2u

#define SAHARA_HEADER_LENGTH      8u
#define SAHARA_HELLO_LENGTH       48u
#define SAHARA_MEMORY_DEBUG32_LEN 16u
#define SAHARA_MEMORY_READ32_LEN  16u
#define SAHARA_MEMORY_DEBUG64_LEN 24u
#define SAHARA_MEMORY_READ64_LEN  24u
#define SAHARA_RESET_LENGTH       8u
#define SAHARA_MAX_CONTROL_PACKET 48u

#define EFS_PARTITION_COUNT       3u
#define EFS_PARTITION_SIZE        UINT64_C(2097152)
#define EFS_TOTAL_SIZE            (EFS_PARTITION_COUNT * EFS_PARTITION_SIZE)
#define EFS_ENTRY32_SIZE          52u
#define EFS_ENTRY64_SIZE          64u
#define EFS_STRING_SIZE           20u
#define EFS_COMPARE_CHUNK         32768u
#define EFS_PROTOCOL_TIMEOUT_MS   180000
#define EFS_MAX_CYCLES            EFS_PARTITION_COUNT
#define UEVENT_MAX_BYTES          4096u
#define BLOCK_DIRECTORY           "/dev/disk/by-partlabel"
#define SYS_DEV_BLOCK_DIRECTORY   "/sys/dev/block"
#define UDEV_DATA_DIRECTORY       "/run/udev/data"
#define EFS_DEVICE_PATH           "/dev/embedded-sdx55-efs"
#define READY_MARKER_PATH         "/run/embedded-sdx55/efs-verified"

struct efs_partition {
	const char *target_name;
	const char *partname;
	const char *parttype;
	int fd;
	dev_t device;
};

static struct efs_partition partitions[EFS_PARTITION_COUNT] = {
	{ "m9kefs1", "mdm1m9kefs1", "2290BE64-22C9-E33B-8F5D-0E81686A68CB", -1, 0 },
	{ "m9kefs2", "mdm1m9kefs2", "346C26D1-22C9-E33B-8F5D-0E81686A68CB", -1, 0 },
	{ "m9kefs3", "mdm1m9kefs3", "BF64FB9C-22C9-E33B-8F5D-0E81686A68CB", -1, 0 },
};

struct efs_region {
	uint64_t address;
	uint64_t length;
	unsigned int partition_index;
};

struct verification_state {
	bool verified[EFS_PARTITION_COUNT];
	unsigned int verified_count;
};

struct marker_target {
	int directory_fd;
	char basename[NAME_MAX + 1u];
};

static void secure_clear(void *buffer, size_t length)
{
	volatile unsigned char *cursor = buffer;

	while (length--)
		*cursor++ = 0;
}

static uint32_t load_le32(const unsigned char *data)
{
	uint32_t value;

	memcpy(&value, data, sizeof(value));
	return le32toh(value);
}

static uint64_t load_le64(const unsigned char *data)
{
	uint64_t value;

	memcpy(&value, data, sizeof(value));
	return le64toh(value);
}

static void store_le32(unsigned char *data, uint32_t value)
{
	value = htole32(value);
	memcpy(data, &value, sizeof(value));
}

static void store_le64(unsigned char *data, uint64_t value)
{
	value = htole64(value);
	memcpy(data, &value, sizeof(value));
}

static int64_t monotonic_milliseconds(void)
{
	struct timespec now;

	if (EFS_CLOCK_GETTIME(CLOCK_MONOTONIC, &now) < 0)
		return -1;
	return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int wait_ready(int fd, short events, int64_t deadline)
{
	struct pollfd descriptor = {
		.fd = fd,
		.events = events,
	};

	for (;;) {
		int64_t now = monotonic_milliseconds();
		int timeout;
		int result;

		if (now < 0)
			return -1;
		if (now >= deadline) {
			errno = ETIMEDOUT;
			return -1;
		}
		timeout = deadline - now > INT_MAX ? INT_MAX : (int)(deadline - now);
		result = poll(&descriptor, 1, timeout);
		if (result < 0 && errno == EINTR)
			continue;
		if (result < 0)
			return -1;
		/* poll() may cover only INT_MAX ms of a longer deadline. */
		if (result == 0)
			continue;
		if (descriptor.revents & events)
			return 0;
		if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) {
			errno = EIO;
			return -1;
		}
	}
}

static int read_exact(int fd, void *buffer, size_t length, int64_t deadline)
{
	unsigned char *cursor = buffer;

	while (length) {
		ssize_t received;

		if (wait_ready(fd, POLLIN, deadline) < 0)
			return -1;
		received = read(fd, cursor, length);
		if (received < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (received < 0)
			return -1;
		if (received == 0) {
			errno = EPIPE;
			return -1;
		}
		cursor += (size_t)received;
		length -= (size_t)received;
	}
	return 0;
}

static int write_exact(int fd, const void *buffer, size_t length, int64_t deadline)
{
	const unsigned char *cursor = buffer;

	while (length) {
		ssize_t written;

		if (wait_ready(fd, POLLOUT, deadline) < 0)
			return -1;
		written = write(fd, cursor, length);
		if (written < 0 && (errno == EINTR || errno == EAGAIN))
			continue;
		if (written < 0)
			return -1;
		if (written == 0) {
			errno = EIO;
			return -1;
		}
		cursor += (size_t)written;
		length -= (size_t)written;
	}
	return 0;
}

static int receive_packet(int fd, unsigned char *packet, size_t capacity,
			  int64_t deadline)
{
	uint32_t length;

	secure_clear(packet, capacity);
	if (read_exact(fd, packet, SAHARA_HEADER_LENGTH, deadline) < 0)
		return -1;
	length = load_le32(packet + 4u);
	if (length < SAHARA_HEADER_LENGTH || length > capacity) {
		errno = EPROTO;
		return -1;
	}
	if (read_exact(fd, packet + SAHARA_HEADER_LENGTH,
		       length - SAHARA_HEADER_LENGTH, deadline) < 0)
		return -1;
	return (int)length;
}

static int send_hello_response(int fd, int64_t deadline)
{
	unsigned char response[SAHARA_HELLO_LENGTH] = { 0 };
	int result;

	store_le32(response, SAHARA_HELLO_RESP_CMD);
	store_le32(response + 4u, SAHARA_HELLO_LENGTH);
	store_le32(response + 8u, SAHARA_VERSION);
	store_le32(response + 12u, SAHARA_COMPATIBLE);
	store_le32(response + 16u, SAHARA_SUCCESS);
	store_le32(response + 20u, SAHARA_MODE_MEMORY_DEBUG);
	result = write_exact(fd, response, sizeof(response), deadline);
	secure_clear(response, sizeof(response));
	return result;
}

static int send_memory_read(int fd, bool is_64bit, uint64_t address,
			    uint64_t length, int64_t deadline)
{
	unsigned char request[SAHARA_MEMORY_READ64_LEN] = { 0 };
	size_t request_length;
	int result;

	if (!length || length > EFS_COMPARE_CHUNK ||
	    address > UINT64_MAX - length ||
	    (!is_64bit &&
	     (address > UINT32_MAX || length > UINT32_MAX ||
	      address > UINT32_MAX - length))) {
		errno = EOVERFLOW;
		return -1;
	}
	if (is_64bit) {
		request_length = SAHARA_MEMORY_READ64_LEN;
		store_le32(request, SAHARA_MEMORY_READ64_CMD);
		store_le32(request + 4u, SAHARA_MEMORY_READ64_LEN);
		store_le64(request + 8u, address);
		store_le64(request + 16u, length);
	} else {
		request_length = SAHARA_MEMORY_READ32_LEN;
		store_le32(request, SAHARA_MEMORY_READ32_CMD);
		store_le32(request + 4u, SAHARA_MEMORY_READ32_LEN);
		store_le32(request + 8u, (uint32_t)address);
		store_le32(request + 12u, (uint32_t)length);
	}
	result = write_exact(fd, request, request_length, deadline);
	secure_clear(request, sizeof(request));
	return result;
}

static int send_reset(int fd, int64_t deadline)
{
	unsigned char request[SAHARA_RESET_LENGTH] = { 0 };
	int result;

	store_le32(request, SAHARA_RESET_CMD);
	store_le32(request + 4u, SAHARA_RESET_LENGTH);
	result = write_exact(fd, request, sizeof(request), deadline);
	secure_clear(request, sizeof(request));
	return result;
}

static int uevent_partname_matches(dev_t device, const char *expected_name)
{
	char path[PATH_MAX];
	char content[UEVENT_MAX_BYTES + 1u];
	char wanted[64];
	char *line;
	bool found = false;
	ssize_t received;
	int fd;
	int length;

	length = snprintf(path, sizeof(path), "%s/%u:%u/uevent",
			  SYS_DEV_BLOCK_DIRECTORY, major(device), minor(device));
	if (length < 0 || (size_t)length >= sizeof(path)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	length = snprintf(wanted, sizeof(wanted), "PARTNAME=%s", expected_name);
	if (length < 0 || (size_t)length >= sizeof(wanted)) {
		errno = EINVAL;
		return -1;
	}
	fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -1;
	do {
		received = read(fd, content, UEVENT_MAX_BYTES);
	} while (received < 0 && errno == EINTR);
	if (received < 0) {
		int saved_errno = errno;
		(void)close(fd);
		errno = saved_errno;
		return -1;
	}
	if (received == UEVENT_MAX_BYTES) {
		char extra;
		ssize_t more;
		do {
			more = read(fd, &extra, 1u);
		} while (more < 0 && errno == EINTR);
		if (more != 0) {
			int saved_errno = more < 0 ? errno : E2BIG;
			(void)close(fd);
			errno = saved_errno;
			return -1;
		}
	}
	if (close(fd) < 0)
		return -1;
	content[received] = '\0';
	for (line = content; line && *line;) {
		char *next = strchr(line, '\n');
		if (next)
			*next++ = '\0';
		if (strncmp(line, "PARTNAME=", 9u) == 0) {
			if (found || strcmp(line, wanted) != 0) {
				errno = ENODEV;
				return -1;
			}
			found = true;
		}
		line = next;
	}
	secure_clear(content, sizeof(content));
	if (!found) {
		errno = ENODEV;
		return -1;
	}
	return 0;
}

static int udev_parttype_matches(dev_t device, const char *expected_type)
{
	char path[PATH_MAX];
	char content[UEVENT_MAX_BYTES + 1u];
	char wanted[64];
	char *line;
	bool found = false;
	ssize_t received;
	int fd;
	int length;

	length = snprintf(path, sizeof(path), "%s/b%u:%u", UDEV_DATA_DIRECTORY,
			  major(device), minor(device));
	if (length < 0 || (size_t)length >= sizeof(path)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	length = snprintf(wanted, sizeof(wanted), "E:ID_PART_ENTRY_TYPE=%s",
			  expected_type);
	if (length < 0 || (size_t)length >= sizeof(wanted)) {
		errno = EINVAL;
		return -1;
	}
	fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -1;
	do {
		received = read(fd, content, UEVENT_MAX_BYTES);
	} while (received < 0 && errno == EINTR);
	if (received < 0) {
		int saved_errno = errno;
		(void)close(fd);
		errno = saved_errno;
		return -1;
	}
	if (received == UEVENT_MAX_BYTES) {
		char extra;
		ssize_t more;
		do {
			more = read(fd, &extra, 1u);
		} while (more < 0 && errno == EINTR);
		if (more != 0) {
			int saved_errno = more < 0 ? errno : E2BIG;
			(void)close(fd);
			errno = saved_errno;
			return -1;
		}
	}
	if (close(fd) < 0)
		return -1;
	content[received] = '\0';
	for (line = content; line && *line;) {
		char *next = strchr(line, '\n');
		if (next)
			*next++ = '\0';
		if (strncmp(line, "E:ID_PART_ENTRY_TYPE=", 21u) == 0) {
			if (found || strcasecmp(line, wanted) != 0) {
				errno = ENODEV;
				return -1;
			}
			found = true;
		}
		line = next;
	}
	secure_clear(content, sizeof(content));
	if (!found) {
		errno = ENODEV;
		return -1;
	}
	return 0;
}

static int open_partitions(void)
{
	int directory_fd;
	unsigned int i;

	directory_fd = open(BLOCK_DIRECTORY, O_RDONLY | O_CLOEXEC | O_DIRECTORY |
			    O_NOFOLLOW);
	if (directory_fd < 0)
		return -1;
	for (i = 0; i < EFS_PARTITION_COUNT; i++) {
		struct stat status;
		uint64_t size;
		unsigned int j;
		int fd = openat(directory_fd, partitions[i].partname,
				O_RDONLY | O_CLOEXEC | O_NONBLOCK);

		if (fd < 0)
			goto fail;
		if (fstat(fd, &status) < 0) {
			(void)close(fd);
			goto fail;
		}
		if (!S_ISBLK(status.st_mode)) {
			(void)close(fd);
			errno = ENOTBLK;
			goto fail;
		}
		if (ioctl(fd, BLKGETSIZE64, &size) < 0) {
			(void)close(fd);
			goto fail;
		}
		if (size != EFS_PARTITION_SIZE) {
			(void)close(fd);
			errno = ERANGE;
			goto fail;
		}
		if (uevent_partname_matches(status.st_rdev, partitions[i].partname) < 0 ||
		    udev_parttype_matches(status.st_rdev, partitions[i].parttype) < 0) {
			(void)close(fd);
			goto fail;
		}
		for (j = 0; j < i; j++) {
			if (partitions[j].device == status.st_rdev) {
				(void)close(fd);
				errno = EEXIST;
				goto fail;
			}
		}
		partitions[i].fd = fd;
		partitions[i].device = status.st_rdev;
	}
	return close(directory_fd);

fail:
	{
		int saved_errno = errno;
		(void)close(directory_fd);
		while (i > 0) {
			i--;
			(void)close(partitions[i].fd);
			partitions[i].fd = -1;
		}
		errno = saved_errno;
		return -1;
	}
}

static void close_partitions(void)
{
	unsigned int i;

	for (i = 0; i < EFS_PARTITION_COUNT; i++) {
		if (partitions[i].fd >= 0)
			(void)close(partitions[i].fd);
		partitions[i].fd = -1;
		partitions[i].device = 0;
	}
}

static bool fixed_field_equals(const unsigned char *field, const char *expected)
{
	size_t length = strlen(expected);
	size_t i;

	if (length >= EFS_STRING_SIZE ||
	    memcmp(field, expected, length) != 0 || field[length] != '\0')
		return false;
	for (i = length + 1u; i < EFS_STRING_SIZE; i++) {
		if (field[i] != '\0')
			return false;
	}
	return true;
}

static int parse_table(const unsigned char *table, size_t table_length,
		       bool is_64bit, struct efs_region *regions,
		       size_t *region_count)
{
	const size_t entry_size = is_64bit ? EFS_ENTRY64_SIZE : EFS_ENTRY32_SIZE;
	const size_t filename_offset = is_64bit ? 44u : 32u;
	bool seen[EFS_PARTITION_COUNT] = { false, false, false };
	uint64_t total = 0;
	size_t count;
	size_t i;

	if (!region_count) {
		errno = EINVAL;
		return -1;
	}
	*region_count = 0;
	if (table_length == 0 || table_length % entry_size != 0) {
		fprintf(stderr,
			"EFS table metadata invalid length=%zu entry-size=%zu\n",
			table_length, entry_size);
		errno = EPROTO;
		return -1;
	}
	count = table_length / entry_size;
	if (count > EFS_PARTITION_COUNT) {
		fprintf(stderr,
			"EFS table metadata excessive entries=%zu maximum=%u\n",
			count, EFS_PARTITION_COUNT);
		errno = EPROTO;
		return -1;
	}
	for (i = 0; i < count; i++) {
		const unsigned char *entry = table + i * entry_size;
		uint64_t save_pref = is_64bit ? load_le64(entry) : load_le32(entry);
		uint64_t address = is_64bit ? load_le64(entry + 8u) : load_le32(entry + 4u);
		uint64_t length = is_64bit ? load_le64(entry + 16u) : load_le32(entry + 8u);
		unsigned int partition_index;
		bool matched = false;

		for (partition_index = 0; partition_index < EFS_PARTITION_COUNT;
		     partition_index++) {
			if (fixed_field_equals(entry + filename_offset,
					       partitions[partition_index].target_name)) {
				matched = true;
				break;
			}
		}
		/* Chimera emits 0; retain compatibility with previously accepted 1.
		 * Neither value relaxes the exact EFS identity/range checks below.
		 */
		if (!matched || seen[partition_index] || save_pref > 1u ||
		    address == 0 || length != EFS_PARTITION_SIZE ||
		    address > UINT64_MAX - length ||
		    (!is_64bit && address > UINT32_MAX - length) ||
		    total > EFS_TOTAL_SIZE - length) {
			fprintf(stderr,
				"EFS table entry=%zu allowed-name=%u duplicate=%u save-pref=%" PRIu64 " nonzero-address=%u length=%" PRIu64 " range-valid=%u\n",
				i + 1u, (unsigned int)matched,
				(unsigned int)(matched && seen[partition_index]),
				save_pref, (unsigned int)(address != 0), length,
				(unsigned int)(address <= UINT64_MAX - length &&
				(is_64bit || address <= UINT32_MAX - length) &&
				total <= EFS_TOTAL_SIZE - length));
			errno = EPROTO;
			return -1;
		}
		seen[partition_index] = true;
		regions[i].address = address;
		regions[i].length = length;
		regions[i].partition_index = partition_index;
		total += length;
	}
	for (i = 0; i < count; i++) {
		size_t j;
		uint64_t end = regions[i].address + regions[i].length;
		for (j = i + 1u; j < count; j++) {
			uint64_t other_end = regions[j].address + regions[j].length;
			if (regions[i].address < other_end && regions[j].address < end) {
				errno = EPROTO;
				return -1;
			}
		}
	}
	*region_count = count;
	return 0;
}

static int pread_exact(int fd, void *buffer, size_t length, uint64_t offset)
{
	unsigned char *cursor = buffer;

	while (length) {
		ssize_t received = pread(fd, cursor, length, (off_t)offset);
		if (received < 0 && errno == EINTR)
			continue;
		if (received < 0)
			return -1;
		if (received == 0) {
			errno = EIO;
			return -1;
		}
		cursor += (size_t)received;
		offset += (size_t)received;
		length -= (size_t)received;
	}
	return 0;
}

static int compare_region(int modem_fd, const struct efs_region *region,
			  bool is_64bit, unsigned char *target_buffer,
			  unsigned char *local_buffer, int64_t deadline,
			  bool *reset_safe, bool *mismatch)
{
	uint64_t offset = 0;
	unsigned int differing_chunks = 0;

	while (offset < region->length) {
		size_t chunk = region->length - offset > EFS_COMPARE_CHUNK ?
			       EFS_COMPARE_CHUNK : (size_t)(region->length - offset);

		*reset_safe = false;
		if (send_memory_read(modem_fd, is_64bit, region->address + offset,
				     chunk, deadline) < 0 ||
		    read_exact(modem_fd, target_buffer, chunk, deadline) < 0)
			return -1;
		*reset_safe = true;
		if (pread_exact(partitions[region->partition_index].fd, local_buffer,
				chunk, offset) < 0)
			return -1;
		/* Keep draining the fixed region so RESET starts on a packet boundary. */
		if (memcmp(target_buffer, local_buffer, chunk) != 0) {
			*mismatch = true;
			differing_chunks++;
		}
		secure_clear(target_buffer, chunk);
		secure_clear(local_buffer, chunk);
		offset += chunk;
	}
	fprintf(stderr, "EFS comparison metadata partition-index=%u compared-bytes=%" PRIu64 " differing-chunks=%u chunk-size=%u\n",
		region->partition_index, offset, differing_chunks, EFS_COMPARE_CHUNK);
	return 0;
}

static int validate_cycle_regions(const struct efs_region *regions,
				  size_t region_count,
				  const struct verification_state *state)
{
	bool cycle_seen[EFS_PARTITION_COUNT] = { false, false, false };
	size_t i;

	if (!region_count || region_count > EFS_PARTITION_COUNT) {
		errno = EPROTO;
		return -1;
	}
	for (i = 0; i < region_count; i++) {
		unsigned int index = regions[i].partition_index;

		if (index >= EFS_PARTITION_COUNT || state->verified[index] ||
		    cycle_seen[index]) {
			fprintf(stderr,
				"EFS cycle metadata duplicate-or-invalid identity entry=%zu\n",
				i + 1u);
			errno = EPROTO;
			return -1;
		}
		cycle_seen[index] = true;
	}
	return 0;
}

static void commit_cycle_regions(const struct efs_region *regions,
				 size_t region_count,
				 struct verification_state *state)
{
	size_t i;

	for (i = 0; i < region_count; i++) {
		unsigned int index = regions[i].partition_index;

		state->verified[index] = true;
		state->verified_count++;
	}
}

static int reset_session(int modem_fd, int64_t deadline)
{
	unsigned char packet[SAHARA_MAX_CONTROL_PACKET];
	int packet_length;
	int result = -1;

	if (send_reset(modem_fd, deadline) < 0)
		goto out;
	packet_length = receive_packet(modem_fd, packet, sizeof(packet), deadline);
	if (packet_length < 0)
		goto out;
	if (packet_length != (int)SAHARA_RESET_LENGTH ||
	    load_le32(packet) != SAHARA_RESET_RESP_CMD) {
		errno = EPROTO;
		goto out;
	}
	result = 0;

out:
	secure_clear(packet, sizeof(packet));
	return result;
}

static int verify_cycle_with_completion(int modem_fd, unsigned char *target_buffer,
			unsigned char *local_buffer,
			struct verification_state *state, int64_t deadline,
			bool *completed)
{
	unsigned char packet[SAHARA_MAX_CONTROL_PACKET];
	unsigned char table[EFS_PARTITION_COUNT * EFS_ENTRY64_SIZE];
	struct efs_region regions[EFS_PARTITION_COUNT];
	uint64_t table_address;
	uint64_t table_length;
	size_t entry_size;
	size_t region_count = 0;
	bool is_64bit;
	bool mismatch = false;
	bool reset_safe = false;
	bool reset_attempted = false;
	bool protocol_started = false;
	size_t i;
	int packet_length;
	int result = -1;
	int failure_errno = 0;
	const char *stage = "receive-hello";

	if (completed)
		*completed = false;

	packet_length = receive_packet(modem_fd, packet, sizeof(packet), deadline);
	if (packet_length < 0)
		goto out;
	protocol_started = true;
	reset_safe = true;
	if (packet_length >= 24)
		fprintf(stderr,
			"EFS HELLO metadata command=%u length=%d version=%u compatible=%u max-command=%u mode=%u\n",
			load_le32(packet), packet_length, load_le32(packet + 8u),
			load_le32(packet + 12u), load_le32(packet + 16u),
			load_le32(packet + 20u));
	else
		fprintf(stderr, "EFS HELLO metadata command=%u length=%d\n",
			load_le32(packet), packet_length);
	stage = "validate-hello";
	if (packet_length != (int)SAHARA_HELLO_LENGTH ||
	    load_le32(packet) != SAHARA_HELLO_CMD ||
	    load_le32(packet + 8u) != SAHARA_VERSION ||
	    load_le32(packet + 12u) == 0 || load_le32(packet + 12u) > SAHARA_VERSION ||
	    load_le32(packet + 16u) < SAHARA_HELLO_LENGTH ||
	    (load_le32(packet + 20u) != SAHARA_MODE_IMAGE_PENDING &&
	     load_le32(packet + 20u) != SAHARA_MODE_MEMORY_DEBUG)) {
		errno = EPROTO;
		goto out;
	}
	stage = "send-hello-response";
	reset_safe = false;
	if (send_hello_response(modem_fd, deadline) < 0)
		goto out;
	reset_safe = true;

	stage = "receive-memory-descriptor";
	reset_safe = false;
	packet_length = receive_packet(modem_fd, packet, sizeof(packet), deadline);
	if (packet_length < 0)
		goto out;
	reset_safe = true;
	fprintf(stderr, "EFS memory descriptor metadata command=%u length=%d\n",
		load_le32(packet), packet_length);
	stage = "validate-memory-descriptor";
	if (load_le32(packet) == SAHARA_MEMORY_DEBUG32_CMD &&
	    packet_length == (int)SAHARA_MEMORY_DEBUG32_LEN) {
		is_64bit = false;
		table_address = load_le32(packet + 8u);
		table_length = load_le32(packet + 12u);
	} else if (load_le32(packet) == SAHARA_MEMORY_DEBUG64_CMD &&
		   packet_length == (int)SAHARA_MEMORY_DEBUG64_LEN) {
		is_64bit = true;
		table_address = load_le64(packet + 8u);
		table_length = load_le64(packet + 16u);
	} else {
		errno = EPROTO;
		goto out;
	}
	fprintf(stderr, "EFS memory descriptor bits=%u table-length=%" PRIu64 "\n",
		is_64bit ? 64u : 32u, table_length);
	entry_size = is_64bit ? EFS_ENTRY64_SIZE : EFS_ENTRY32_SIZE;
	if (table_address == 0 || table_length == 0 ||
	    table_length % entry_size != 0 || table_length > sizeof(table) ||
	    table_address > UINT64_MAX - table_length ||
	    (!is_64bit && table_address > UINT32_MAX - table_length)) {
		errno = EPROTO;
		goto out;
	}
	stage = "read-memory-table";
	reset_safe = false;
	if (send_memory_read(modem_fd, is_64bit, table_address, table_length,
			     deadline) < 0)
		goto out;
	if (read_exact(modem_fd, table, (size_t)table_length, deadline) < 0)
		goto out;
	reset_safe = true;
	stage = "validate-memory-table";
	if (parse_table(table, (size_t)table_length, is_64bit, regions,
			&region_count) < 0)
		goto out;
	stage = "validate-cycle-identities";
	if (validate_cycle_regions(regions, region_count, state) < 0)
		goto out;

	for (i = 0; i < region_count; i++) {
		stage = "compare-region";
		if (compare_region(modem_fd, &regions[i], is_64bit, target_buffer,
				   local_buffer, deadline, &reset_safe, &mismatch) < 0) {
			if (mismatch) {
				int drain_errno = errno ? errno : EIO;

				fprintf(stderr,
					"EFS verify-only mismatch drain failed errno=%d\n",
					drain_errno);
				errno = EILSEQ;
			}
			goto out;
		}
	}
	if (mismatch) {
		int reset_errno;

		stage = "comparison-result";
		reset_attempted = true;
		reset_safe = false;
		if (reset_session(modem_fd, deadline) < 0) {
			reset_errno = errno ? errno : EIO;
			fprintf(stderr,
				"EFS verify-only mismatch cleanup reset failed errno=%d\n",
				reset_errno);
		} else {
			if (completed)
				*completed = true;
			fprintf(stderr,
				"EFS verify-only mismatch cleanup reset complete\n");
		}
		fprintf(stderr, "EFS comparison mismatch present\n");
		errno = EILSEQ;
		goto out;
	}
	stage = "reset-session";
	reset_attempted = true;
	reset_safe = false;
	if (reset_session(modem_fd, deadline) < 0)
		goto out;
	if (completed)
		*completed = true;
	commit_cycle_regions(regions, region_count, state);
	result = 0;

out:
	if (result < 0) {
		failure_errno = errno ? errno : EIO;
		fprintf(stderr, "EFS verify-only failure stage=%s errno=%d\n",
			stage, failure_errno);
		if (reset_safe && !reset_attempted) {
			if (reset_session(modem_fd, deadline) == 0)
				fprintf(stderr,
					"EFS verify-only cleanup reset complete\n");
			else
				fprintf(stderr,
					"EFS verify-only cleanup reset failed errno=%d\n",
					errno ? errno : EIO);
		} else if (protocol_started && !reset_attempted) {
			fprintf(stderr,
				"EFS verify-only cleanup reset skipped: protocol stream not synchronized\n");
		}
	}
	secure_clear(packet, sizeof(packet));
	secure_clear(table, sizeof(table));
	secure_clear(regions, sizeof(regions));
	if (result < 0)
		errno = failure_errno;
	return result;
}

static int verify_cycle(int modem_fd, unsigned char *target_buffer,
			unsigned char *local_buffer,
			struct verification_state *state, int64_t deadline)
{
	return verify_cycle_with_completion(modem_fd, target_buffer, local_buffer,
					    state, deadline, NULL);
}

typedef int (*verify_cycle_fn)(int modem_fd, unsigned char *target_buffer,
			       unsigned char *local_buffer,
			       struct verification_state *state,
			       int64_t deadline);

static int verify_cycles_until_with(int modem_fd, unsigned char *target_buffer,
				    unsigned char *local_buffer,
				    int64_t deadline,
				    verify_cycle_fn verify_one)
{
	struct verification_state state = { { false, false, false }, 0 };
	unsigned int cycle;
	int result = -1;
	int saved_errno = 0;

	if (!verify_one) {
		errno = EINVAL;
		return -1;
	}
	for (cycle = 0; cycle < EFS_MAX_CYCLES &&
			state.verified_count < EFS_PARTITION_COUNT; cycle++) {
		if (verify_one(modem_fd, target_buffer, local_buffer, &state,
			       deadline) < 0) {
			saved_errno = errno ? errno : EIO;
			goto out;
		}
		fprintf(stderr,
			"EFS verify-only cycle=%u complete verified=%u required=%u\n",
			cycle + 1u, state.verified_count, EFS_PARTITION_COUNT);
	}
	if (state.verified_count != EFS_PARTITION_COUNT) {
		saved_errno = EPROTO;
		goto out;
	}
	result = 0;

out:
	secure_clear(&state, sizeof(state));
	if (result < 0)
		errno = saved_errno ? saved_errno : EIO;
	return result;
}

static int verify_cycles_until(int modem_fd, unsigned char *target_buffer,
			       unsigned char *local_buffer, int64_t deadline)
{
	return verify_cycles_until_with(modem_fd, target_buffer, local_buffer,
					deadline, verify_cycle);
}

static int verify_all_cycles(int modem_fd, unsigned char *target_buffer,
			     unsigned char *local_buffer)
{
	int64_t now = monotonic_milliseconds();

	if (now < 0)
		return -1;
	if (now > INT64_MAX - EFS_PROTOCOL_TIMEOUT_MS) {
		errno = EOVERFLOW;
		return -1;
	}
	return verify_cycles_until(modem_fd, target_buffer, local_buffer,
				   now + EFS_PROTOCOL_TIMEOUT_MS);
}

/* Diagnostic only: complete bounded exchanges without claiming persistence. */
static int observe_cycles_until(int modem_fd, unsigned char *target_buffer,
				unsigned char *local_buffer, int64_t deadline)
{
	unsigned int cycle;

	for (cycle = 0; cycle < 8; cycle++) {
		struct verification_state state = { { false, false, false }, 0 };
		bool completed = false;
		int result, saved_errno;

		result = verify_cycle_with_completion(modem_fd, target_buffer,
					local_buffer, &state, deadline, &completed);
		saved_errno = errno;
		secure_clear(&state, sizeof(state));
		if (result < 0 && !(saved_errno == EILSEQ && completed)) {
			errno = saved_errno;
			return -1;
		}
		fprintf(stderr,
			"EFS observation cycle=%u complete mismatch=%d persisted=0 readiness=0\n",
			cycle + 1u, result < 0);
	}
	return 0;
}

/* Idle is normal between sync requests; only an active exchange has a deadline. */
static int serve_readonly_cycle(int modem_fd, unsigned char *target_buffer,
			       unsigned char *local_buffer, bool *mismatch)
{
	struct verification_state state = { { false, false, false }, 0 };
	bool completed = false;
	int64_t now;
	int result, saved_errno;

	*mismatch = false;
	if (wait_ready(modem_fd, POLLIN, INT64_MAX) < 0)
		return -1;
	now = monotonic_milliseconds();
	if (now < 0)
		return -1;
	if (now > INT64_MAX - EFS_PROTOCOL_TIMEOUT_MS) {
		errno = EOVERFLOW;
		return -1;
	}
	result = verify_cycle_with_completion(modem_fd, target_buffer, local_buffer,
					    &state, now + EFS_PROTOCOL_TIMEOUT_MS,
					    &completed);
	saved_errno = errno;
	secure_clear(&state, sizeof(state));
	if (result < 0 && !(saved_errno == EILSEQ && completed)) {
		errno = saved_errno;
		return -1;
	}
	*mismatch = result < 0;
	return 0;
}

static int serve_readonly(int modem_fd, unsigned char *target_buffer,
			  unsigned char *local_buffer)
{
	uint64_t cycles = 0;
	bool mismatch;

	for (;;) {
		if (serve_readonly_cycle(modem_fd, target_buffer, local_buffer,
					&mismatch) < 0)
			return -1;
		if (cycles < UINT64_MAX)
			cycles++;
		fprintf(stderr,
			"EFS read-only service cycle=%" PRIu64 " complete mismatch=%d persisted=0 readiness=0\n",
			cycles, mismatch);
	}
}

static bool valid_component(const char *component)
{
	size_t length = strlen(component);

	return length > 0 && length <= NAME_MAX && strcmp(component, ".") != 0 &&
	       strcmp(component, "..") != 0 && strchr(component, '/') == NULL;
}

static int prepare_marker_target(const char *path, struct marker_target *target)
{
	char relative[PATH_MAX];
	struct stat status;
	char *basename;
	char *cursor;
	int current_fd;

	if (strncmp(path, "/run/", 5u) != 0 || strlen(path + 5u) >= sizeof(relative)) {
		errno = EINVAL;
		return -1;
	}
	memcpy(relative, path + 5u, strlen(path + 5u) + 1u);
	if (relative[0] == '/') {
		errno = EINVAL;
		return -1;
	}
	basename = strrchr(relative, '/');
	if (basename) {
		*basename++ = '\0';
	} else {
		basename = relative;
	}
	if (!valid_component(basename)) {
		errno = EINVAL;
		return -1;
	}
	current_fd = open("/run", O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
	if (current_fd < 0)
		return -1;
	if (basename != relative) {
		cursor = relative;
		while (*cursor) {
			char *slash = strchr(cursor, '/');
			int next_fd;
			if (slash)
				*slash = '\0';
			if (!valid_component(cursor)) {
				(void)close(current_fd);
				errno = EINVAL;
				return -1;
			}
			next_fd = openat(current_fd, cursor,
					 O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
			if (next_fd < 0) {
				int saved_errno = errno;
				(void)close(current_fd);
				errno = saved_errno;
				return -1;
			}
			(void)close(current_fd);
			current_fd = next_fd;
			if (!slash)
				break;
			cursor = slash + 1u;
			if (!*cursor) {
				(void)close(current_fd);
				errno = EINVAL;
				return -1;
			}
		}
	}
	if (fstatat(current_fd, basename, &status, AT_SYMLINK_NOFOLLOW) == 0) {
		(void)close(current_fd);
		errno = EEXIST;
		return -1;
	}
	if (errno != ENOENT) {
		int saved_errno = errno;
		(void)close(current_fd);
		errno = saved_errno;
		return -1;
	}
	target->directory_fd = current_fd;
	memcpy(target->basename, basename, strlen(basename) + 1u);
	secure_clear(relative, sizeof(relative));
	return 0;
}

static int create_marker(const struct marker_target *target)
{
	static const char content[] = "verified\n";
	char temporary[NAME_MAX + 1u];
	size_t remaining = sizeof(content) - 1u;
	const char *cursor = content;
	int fd = -1;
	int length;
	int saved_errno;

	length = snprintf(temporary, sizeof(temporary), ".%s.tmp", target->basename);
	if (length < 0 || (size_t)length >= sizeof(temporary)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	fd = openat(target->directory_fd, temporary,
		    O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return -1;
	while (remaining) {
		ssize_t written = write(fd, cursor, remaining);
		if (written < 0 && errno == EINTR)
			continue;
		if (written <= 0) {
			if (written == 0)
				errno = EIO;
			goto fail;
		}
		cursor += (size_t)written;
		remaining -= (size_t)written;
	}
	if (fsync(fd) < 0)
		goto fail;
	if (close(fd) < 0) {
		fd = -1;
		goto fail;
	}
	fd = -1;

	/* Publish only complete content, without replacing a concurrent marker. */
	if (linkat(target->directory_fd, temporary, target->directory_fd,
		   target->basename, 0) < 0)
		goto fail;
	(void)unlinkat(target->directory_fd, temporary, 0);
	secure_clear(temporary, sizeof(temporary));
	return 0;

fail:
	saved_errno = errno ? errno : EIO;
	if (fd >= 0)
		(void)close(fd);
	(void)unlinkat(target->directory_fd, temporary, 0);
	secure_clear(temporary, sizeof(temporary));
	errno = saved_errno;
	return -1;
}

int main(int argc, char **argv)
{
	struct marker_target marker = { .directory_fd = -1, .basename = { 0 } };
	unsigned char *target_buffer = NULL;
	unsigned char *local_buffer = NULL;
	struct stat status;
	int modem_fd = -1;
	int result = 1;
	bool observe = argc == 2 && strcmp(argv[1], "--observe-cycles") == 0;
	bool serve = argc == 2 && strcmp(argv[1], "--serve-readonly") == 0;

	if (argc != 1 && !observe && !serve) {
		fprintf(stderr, "usage: mhi-efs-verify [--observe-cycles|--serve-readonly]\n");
		return 2;
	}
	if (!observe && !serve && prepare_marker_target(READY_MARKER_PATH, &marker) < 0) {
		perror("prepare readiness marker");
		goto out;
	}
	if (open_partitions() < 0) {
		perror("validate fixed EFS partitions");
		goto out;
	}
	target_buffer = calloc(1u, EFS_COMPARE_CHUNK);
	local_buffer = calloc(1u, EFS_COMPARE_CHUNK);
	if (!target_buffer || !local_buffer) {
		perror("allocate comparison buffers");
		goto out;
	}
	modem_fd = open(EFS_DEVICE_PATH, O_RDWR | O_CLOEXEC | O_NONBLOCK);
	if (modem_fd < 0 || fstat(modem_fd, &status) < 0) {
		perror("open EFS character device");
		goto out;
	}
	if (!S_ISCHR(status.st_mode)) {
		errno = ENOTTY;
		perror("open EFS character device");
		goto out;
	}

	if (serve) {
		fprintf(stderr, "EFS read-only service ready; idle waits do not expire; no readiness marker\n");
		(void)serve_readonly(modem_fd, target_buffer, local_buffer);
		perror("EFS read-only service protocol");
		goto out;
	}
	if (observe) {
		int64_t now = monotonic_milliseconds();

		if (now < 0 || now > INT64_MAX - 660000)
			goto out;
		fprintf(stderr, "EFS observation bounded to 8 cycles / 660 seconds; no readiness marker\n");
		if (observe_cycles_until(modem_fd, target_buffer, local_buffer,
					 now + 660000) < 0) {
			perror("EFS observation protocol");
			goto out;
		}
		result = 0;
		goto out;
	}

	if (verify_all_cycles(modem_fd, target_buffer, local_buffer) < 0) {
		if (errno != EILSEQ)
			perror("EFS verify-only protocol");
		goto out;
	}
	if (create_marker(&marker) < 0) {
		perror("create readiness marker");
		goto out;
	}
	fprintf(stderr, "EFS verify-only required cycles complete\n");
	result = 0;

out:
	if (target_buffer) {
		secure_clear(target_buffer, EFS_COMPARE_CHUNK);
		free(target_buffer);
	}
	if (local_buffer) {
		secure_clear(local_buffer, EFS_COMPARE_CHUNK);
		free(local_buffer);
	}
	if (modem_fd >= 0)
		(void)close(modem_fd);
	close_partitions();
	if (marker.directory_fd >= 0)
		(void)close(marker.directory_fd);
	secure_clear(&marker, sizeof(marker));
	return result;
}

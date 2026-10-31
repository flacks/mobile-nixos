// SPDX-License-Identifier: GPL-2.0-only
/*
 * Generic manifest-driven, read-only Sahara image server.
 *
 * Image identifiers and source names are supplied only by a canonical
 * manifest. Firmware is restricted to immutable regular files beneath one
 * configured directory. Partition sources are restricted to exact block
 * devices reached through /dev/disk/by-partlabel and bound back to their
 * kernel PARTNAME. No persistence, memory-debug, command, or reset path is
 * implemented. A correctly framed memory-debug HELLO while awaiting HELLO
 * exits with status 75 after closing the channel, without any response.
 */

#include <ctype.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/fs.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define SAHARA_HELLO_CMD              0x01u
#define SAHARA_HELLO_RESP_CMD         0x02u
#define SAHARA_READ_DATA_CMD          0x03u
#define SAHARA_END_OF_IMAGE_CMD       0x04u
#define SAHARA_DONE_CMD               0x05u
#define SAHARA_DONE_RESP_CMD          0x06u
#define SAHARA_DUMP_DEBUG32_CMD       0x09u
#define SAHARA_DUMP_READ32_CMD        0x0au
#define SAHARA_CMD_READY_CMD          0x0bu
#define SAHARA_DUMP_DEBUG64_CMD       0x10u
#define SAHARA_DUMP_READ64_CMD        0x11u
#define SAHARA_READ_DATA64_CMD        0x12u
#define SAHARA_VERSION                2u
#define SAHARA_SUCCESS                0u
#define SAHARA_MODE_IMAGE_TX_PENDING  0u
#define SAHARA_MODE_IMAGE_TX_COMPLETE 1u
#define SAHARA_MODE_MEMORY_DEBUG      2u
#define SAHARA_MODE_COMMAND           3u
#define SAHARA_EXIT_MEMORY_DEBUG      75
#define MHI_WWAN_MAX_MTU              0x8000u
#define SAHARA_MAX_PACKET             (256u * 1024u)
#define MANIFEST_HEADER               "sahara-image-manifest-v1\n"
#define MANIFEST_MAX_BYTES            (64u * 1024u)
#define MANIFEST_MAX_ENTRIES          128u
#define SOURCE_NAME_MAX               255u
#define UEVENT_MAX_BYTES              4096u
#define BLOCK_SOURCE_DIRECTORY        "/dev/disk/by-partlabel"
#define SYS_DEV_BLOCK_DIRECTORY       "/sys/dev/block"

struct sahara_packet {
	uint32_t cmd;
	uint32_t length;
	union {
		struct {
			uint32_t version;
			uint32_t compatible;
			uint32_t max_len;
			uint32_t mode;
			uint32_t reserved[6];
		} hello;
		struct {
			uint32_t image;
			uint32_t offset;
			uint32_t length;
		} read;
		struct {
			uint64_t image;
			uint64_t offset;
			uint64_t length;
		} read64;
		struct {
			uint32_t image;
			uint32_t status;
		} end;
		struct {
			uint32_t status;
		} done;
	};
} __attribute__((packed));

enum image_source_kind {
	IMAGE_SOURCE_FIRMWARE,
	IMAGE_SOURCE_BLOCK,
};

struct image_source {
	uint32_t id;
	enum image_source_kind kind;
	char name[SOURCE_NAME_MAX + 1u];
	uint64_t expected_size;
};

struct image_manifest {
	struct image_source entries[MANIFEST_MAX_ENTRIES];
	size_t count;
};

struct source_validation_ops {
	int (*stat_fd)(int fd, struct stat *st, void *opaque);
	int (*block_size)(int fd, uint64_t *size, void *opaque);
	int (*partname_matches)(dev_t device, const char *sys_dev_block_dir,
				const char *expected, void *opaque);
	void *opaque;
};

static void manifest_destroy(struct image_manifest *manifest)
{
	if (manifest)
		memset(manifest, 0, sizeof(*manifest));
}

static int parse_canonical_u64(const char *text, uint64_t maximum, uint64_t *value)
{
	char rendered[32];
	char *end;
	unsigned long long parsed;
	int length;

	if (!text[0] || (text[0] == '0' && text[1])) {
		errno = EINVAL;
		return -1;
	}
	for (end = (char *)text; *end; end++) {
		if (!isdigit((unsigned char)*end)) {
			errno = EINVAL;
			return -1;
		}
	}
	errno = 0;
	parsed = strtoull(text, &end, 10);
	if (errno || *end || parsed > maximum) {
		errno = EINVAL;
		return -1;
	}
	length = snprintf(rendered, sizeof(rendered), "%llu", parsed);
	if (length < 0 || (size_t)length >= sizeof(rendered) ||
	    strcmp(rendered, text) != 0) {
		errno = EINVAL;
		return -1;
	}
	*value = (uint64_t)parsed;
	return 0;
}

static bool source_name_is_canonical(const char *name)
{
	const unsigned char *cursor = (const unsigned char *)name;
	size_t length = strlen(name);

	if (!length || length > SOURCE_NAME_MAX || strcmp(name, ".") == 0 ||
	    strcmp(name, "..") == 0)
		return false;
	for (; *cursor; cursor++) {
		if (!isalnum(*cursor) && *cursor != '.' && *cursor != '_' &&
		    *cursor != '+' && *cursor != '-')
			return false;
	}
	return true;
}

static int parse_manifest_entry(char *line, struct image_source *source)
{
	char *fields[4];
	char *cursor = line;
	uint64_t id;
	uint64_t size;
	size_t i;

	for (i = 0; i < 3; i++) {
		fields[i] = cursor;
		cursor = strchr(cursor, '\t');
		if (!cursor) {
			errno = EINVAL;
			return -1;
		}
		*cursor++ = '\0';
	}
	fields[3] = cursor;
	if (strchr(fields[3], '\t') || !source_name_is_canonical(fields[2]) ||
	    parse_canonical_u64(fields[0], UINT32_MAX, &id) < 0 ||
	    parse_canonical_u64(fields[3], INT64_MAX, &size) < 0 || size == 0) {
		errno = EINVAL;
		return -1;
	}
	if (strcmp(fields[1], "firmware") == 0)
		source->kind = IMAGE_SOURCE_FIRMWARE;
	else if (strcmp(fields[1], "block") == 0)
		source->kind = IMAGE_SOURCE_BLOCK;
	else {
		errno = EINVAL;
		return -1;
	}
	source->id = (uint32_t)id;
	source->expected_size = size;
	memcpy(source->name, fields[2], strlen(fields[2]) + 1u);
	return 0;
}

static int manifest_load(const char *path, struct image_manifest *manifest)
{
	char line[512];
	struct stat st;
	FILE *stream = NULL;
	int fd = -1;
	int saved_errno;

	if (!path || !manifest) {
		errno = EINVAL;
		return -1;
	}
	manifest_destroy(manifest);
	fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -1;
	if (fstat(fd, &st) < 0)
		goto fail;
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 ||
	    (uint64_t)st.st_size > MANIFEST_MAX_BYTES) {
		errno = st.st_size > (off_t)MANIFEST_MAX_BYTES ? E2BIG : EINVAL;
		goto fail;
	}
	stream = fdopen(fd, "r");
	if (!stream)
		goto fail;
	fd = -1;
	if (!fgets(line, sizeof(line), stream) || strcmp(line, MANIFEST_HEADER) != 0) {
		errno = EINVAL;
		goto fail;
	}
	while (fgets(line, sizeof(line), stream)) {
		size_t length = strlen(line);
		struct image_source *source;

		if (!length || line[length - 1u] != '\n' ||
		    (length == sizeof(line) - 1u && line[length - 1u] != '\n')) {
			errno = EINVAL;
			goto fail;
		}
		line[--length] = '\0';
		if (manifest->count == MANIFEST_MAX_ENTRIES) {
			errno = E2BIG;
			goto fail;
		}
		source = &manifest->entries[manifest->count];
		if (parse_manifest_entry(line, source) < 0)
			goto fail;
		if (manifest->count &&
		    source->id <= manifest->entries[manifest->count - 1u].id) {
			errno = EINVAL;
			goto fail;
		}
		manifest->count++;
	}
	if (ferror(stream) || !manifest->count) {
		errno = EINVAL;
		goto fail;
	}
	if (fclose(stream) < 0) {
		manifest_destroy(manifest);
		return -1;
	}
	return 0;

fail:
	saved_errno = errno;
	if (stream)
		(void)fclose(stream);
	else if (fd >= 0)
		(void)close(fd);
	manifest_destroy(manifest);
	errno = saved_errno;
	return -1;
}

static const struct image_source *manifest_find(const struct image_manifest *manifest,
						uint32_t id)
{
	size_t low = 0;
	size_t high = manifest->count;

	while (low < high) {
		size_t middle = low + (high - low) / 2u;
		uint32_t candidate = manifest->entries[middle].id;

		if (candidate == id)
			return &manifest->entries[middle];
		if (candidate < id)
			low = middle + 1u;
		else
			high = middle;
	}
	return NULL;
}

static int write_all(int fd, const void *buffer, size_t length)
{
	const uint8_t *cursor = buffer;

	while (length) {
		ssize_t written = write(fd, cursor, length);

		if (written < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (written == 0) {
			errno = EIO;
			return -1;
		}
		cursor += (size_t)written;
		length -= (size_t)written;
	}
	return 0;
}

static int uevent_partname_matches(const char *path, const char *expected)
{
	char content[UEVENT_MAX_BYTES + 1u];
	char wanted[SOURCE_NAME_MAX + 11u];
	char *line;
	char *next;
	ssize_t received;
	int fd;
	int length;
	bool matched = false;

	length = snprintf(wanted, sizeof(wanted), "PARTNAME=%s", expected);
	if (length < 0 || (size_t)length >= sizeof(wanted)) {
		errno = EINVAL;
		return -1;
	}
	fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -1;
	received = read(fd, content, UEVENT_MAX_BYTES);
	if (received < 0) {
		int saved_errno = errno;

		(void)close(fd);
		errno = saved_errno;
		return -1;
	}
	if (received == UEVENT_MAX_BYTES) {
		char extra;
		ssize_t more = read(fd, &extra, 1);

		if (more != 0) {
			(void)close(fd);
			errno = more < 0 ? errno : E2BIG;
			return -1;
		}
	}
	if (close(fd) < 0)
		return -1;
	content[received] = '\0';
	line = content;
	while (line && *line) {
		next = strchr(line, '\n');
		if (next)
			*next++ = '\0';
		if (strncmp(line, "PARTNAME=", 9) == 0) {
			if (matched || strcmp(line, wanted) != 0) {
				errno = ENODEV;
				return -1;
			}
			matched = true;
		}
		line = next;
	}
	if (!matched) {
		errno = ENODEV;
		return -1;
	}
	return 0;
}

static int block_device_partname_matches(dev_t device, const char *sys_dev_block_dir,
					 const char *expected)
{
	char uevent_path[512];
	int length;

	length = snprintf(uevent_path, sizeof(uevent_path), "%s/%u:%u/uevent",
			  sys_dev_block_dir, major(device), minor(device));
	if (length < 0 || (size_t)length >= sizeof(uevent_path)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return uevent_partname_matches(uevent_path, expected);
}

static int real_stat_fd(int fd, struct stat *st, void *opaque)
{
	(void)opaque;
	return fstat(fd, st);
}

static int real_block_size(int fd, uint64_t *size, void *opaque)
{
	(void)opaque;
	return ioctl(fd, BLKGETSIZE64, size);
}

static int real_partname_matches(dev_t device, const char *sys_dev_block_dir,
				 const char *expected, void *opaque)
{
	(void)opaque;
	return block_device_partname_matches(device, sys_dev_block_dir, expected);
}

static const struct source_validation_ops real_source_validation_ops = {
	.stat_fd = real_stat_fd,
	.block_size = real_block_size,
	.partname_matches = real_partname_matches,
	.opaque = NULL,
};

static int open_source_with_ops(const struct image_source *source,
				const char *firmware_dir, const char *block_dir,
				const char *sys_dev_block_dir,
				const struct source_validation_ops *ops)
{
	struct stat st;
	uint64_t actual_size;
	int directory_fd;
	int fd;
	int saved_errno;

	directory_fd = open(source->kind == IMAGE_SOURCE_FIRMWARE ? firmware_dir : block_dir,
			    O_RDONLY | O_CLOEXEC | O_DIRECTORY);
	if (directory_fd < 0)
		return -1;
	fd = openat(directory_fd, source->name,
		    O_RDONLY | O_CLOEXEC |
		    (source->kind == IMAGE_SOURCE_FIRMWARE ? O_NOFOLLOW : 0));
	saved_errno = errno;
	(void)close(directory_fd);
	if (fd < 0) {
		errno = saved_errno;
		return -1;
	}
	if (ops->stat_fd(fd, &st, ops->opaque) < 0)
		goto fail;
	if (source->kind == IMAGE_SOURCE_FIRMWARE) {
		if (!S_ISREG(st.st_mode)) {
			errno = EINVAL;
			goto fail;
		}
		if (st.st_size < 0 || (uint64_t)st.st_size != source->expected_size) {
			errno = ERANGE;
			goto fail;
		}
		return fd;
	}
	if (!S_ISBLK(st.st_mode)) {
		errno = ENOTBLK;
		goto fail;
	}
	if (ops->block_size(fd, &actual_size, ops->opaque) < 0)
		goto fail;
	if (actual_size != source->expected_size) {
		errno = ERANGE;
		goto fail;
	}
	if (ops->partname_matches(st.st_rdev, sys_dev_block_dir, source->name,
				  ops->opaque) < 0)
		goto fail;
	return fd;

fail:
	saved_errno = errno;
	(void)close(fd);
	errno = saved_errno;
	return -1;
}

static int open_source(const struct image_source *source, const char *firmware_dir,
		       const char *block_dir, const char *sys_dev_block_dir)
{
	return open_source_with_ops(source, firmware_dir, block_dir,
				    sys_dev_block_dir, &real_source_validation_ops);
}

static int serve_range(int modem_fd, const struct image_manifest *manifest,
		       const char *firmware_dir, const char *block_dir,
		       const char *sys_dev_block_dir, uint64_t image,
		       uint64_t offset, uint64_t length)
{
	const struct image_source *source;
	uint8_t buffer[MHI_WWAN_MAX_MTU];
	int fd;
	int saved_errno;

	if (image > UINT32_MAX || offset > UINT64_MAX - length ||
	    offset + length > INT64_MAX) {
		errno = EOVERFLOW;
		return -1;
	}
	source = manifest_find(manifest, (uint32_t)image);
	if (!source) {
		errno = ENOENT;
		return -1;
	}
	if (offset + length > source->expected_size) {
		errno = ERANGE;
		return -1;
	}
	fd = open_source(source, firmware_dir, block_dir, sys_dev_block_dir);
	if (fd < 0)
		return -1;
	while (length) {
		size_t chunk = length > sizeof(buffer) ? sizeof(buffer) : (size_t)length;
		ssize_t got = pread(fd, buffer, chunk, (off_t)offset);

		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0 || (size_t)got != chunk) {
			if (got >= 0)
				errno = EIO;
			goto fail;
		}
		if (write_all(modem_fd, buffer, chunk) < 0)
			goto fail;
		offset += chunk;
		length -= chunk;
	}
	return close(fd);

fail:
	saved_errno = errno;
	(void)close(fd);
	errno = saved_errno;
	return -1;
}

static int send_hello_response(int modem_fd, const struct sahara_packet *request)
{
	struct sahara_packet response = { 0 };
	uint32_t requested_mode = le32toh(request->hello.mode);

	if (requested_mode != SAHARA_MODE_IMAGE_TX_PENDING &&
	    requested_mode != SAHARA_MODE_IMAGE_TX_COMPLETE &&
	    requested_mode != SAHARA_MODE_COMMAND) {
		errno = requested_mode == SAHARA_MODE_MEMORY_DEBUG ? EOPNOTSUPP : EPROTO;
		return -1;
	}
	response.cmd = htole32(SAHARA_HELLO_RESP_CMD);
	response.length = htole32(48);
	response.hello.version = htole32(SAHARA_VERSION);
	response.hello.compatible = htole32(1);
	response.hello.mode = htole32(
		requested_mode == SAHARA_MODE_IMAGE_TX_COMPLETE ?
		SAHARA_MODE_IMAGE_TX_COMPLETE : SAHARA_MODE_IMAGE_TX_PENDING);
	return write_all(modem_fd, &response, 48);
}


static int send_simple(int modem_fd, uint32_t command)
{
	struct sahara_packet response = { 0 };

	response.cmd = htole32(command);
	response.length = htole32(8);
	return write_all(modem_fd, &response, 8);
}

static const char *sahara_command_diagnostic(uint32_t command)
{
	switch (command) {
	case SAHARA_CMD_READY_CMD:
		return "SAHARA command mode is unsupported";
	case SAHARA_DUMP_DEBUG32_CMD:
	case SAHARA_DUMP_READ32_CMD:
	case SAHARA_DUMP_DEBUG64_CMD:
	case SAHARA_DUMP_READ64_CMD:
		return "SAHARA memory-debug mode is unsupported";
	default:
		return "unsupported SAHARA command";
	}
}

static void log_packet_metadata(uint32_t command, uint32_t packet_length,
				const struct sahara_packet *packet)
{
	fprintf(stderr, "SAHARA RX command=%#x length=%u\n", command, packet_length);
	if (command == SAHARA_HELLO_CMD && packet_length == 48)
		fprintf(stderr, "SAHARA HELLO mode=%u length=%u\n",
			le32toh(packet->hello.mode), packet_length);
	else if (command == SAHARA_READ_DATA_CMD && packet_length == 20)
		fprintf(stderr, "SAHARA READ image=%u offset=%u length=%u\n",
			le32toh(packet->read.image), le32toh(packet->read.offset),
			le32toh(packet->read.length));
	else if (command == SAHARA_READ_DATA64_CMD && packet_length == 32)
		fprintf(stderr, "SAHARA READ64 image=%" PRIu64 " offset=%" PRIu64
			" length=%" PRIu64 "\n",
			le64toh(packet->read64.image), le64toh(packet->read64.offset),
			le64toh(packet->read64.length));
}

enum sahara_phase {
	WAIT_HELLO,
	WAIT_COMMAND,
	WAIT_DONE_RESP,
	COMPLETE,
};

enum sahara_result {
	SAHARA_RESULT_COMPLETE,
	SAHARA_RESULT_MEMORY_DEBUG,
};

static int protocol_error(void)
{
	errno = EPROTO;
	return -1;
}

static int sahara_protocol_run(int modem_fd, const struct image_manifest *manifest,
			       const char *firmware_dir, const char *block_dir,
			       const char *sys_dev_block_dir)
{
	uint8_t buffer[SAHARA_MAX_PACKET];
	enum sahara_phase phase = WAIT_HELLO;
	uint64_t active_image = 0;
	bool image_active = false;
	bool bytes_served = false;

	while (phase != COMPLETE) {
		struct sahara_packet *packet = (struct sahara_packet *)buffer;
		uint64_t image;
		uint64_t offset;
		uint64_t length;
		uint32_t command;
		uint32_t packet_length;
		ssize_t received = read(modem_fd, buffer, sizeof(buffer));

		if (received < 0 && errno == EINTR)
			continue;
		if (received <= 0) {
			if (received == 0)
				errno = EPROTO;
			return -1;
		}
		if (received < 8)
			return protocol_error();
		command = le32toh(packet->cmd);
		packet_length = le32toh(packet->length);
		if (packet_length < 8 || packet_length != (uint32_t)received)
			return protocol_error();
		log_packet_metadata(command, packet_length, packet);

		if (phase == WAIT_HELLO) {
			if (command != SAHARA_HELLO_CMD || packet_length != 48)
				return protocol_error();
			if (le32toh(packet->hello.mode) == SAHARA_MODE_MEMORY_DEBUG)
				return SAHARA_RESULT_MEMORY_DEBUG;
			if (send_hello_response(modem_fd, packet) < 0)
				return -1;
			phase = WAIT_COMMAND;
			continue;
		}
		if (phase == WAIT_DONE_RESP) {
			uint32_t status;

			if (command != SAHARA_DONE_RESP_CMD || packet_length != 12)
				return protocol_error();
			status = le32toh(packet->done.status);
			if (status == SAHARA_MODE_IMAGE_TX_COMPLETE) {
				phase = COMPLETE;
				continue;
			}
			if (status != SAHARA_MODE_IMAGE_TX_PENDING)
				return protocol_error();
			image_active = false;
			bytes_served = false;
			active_image = 0;
			phase = WAIT_HELLO;
			continue;
		}

		if (command == SAHARA_READ_DATA_CMD) {
			if (packet_length != 20)
				return protocol_error();
			image = le32toh(packet->read.image);
			offset = le32toh(packet->read.offset);
			length = le32toh(packet->read.length);
		} else if (command == SAHARA_READ_DATA64_CMD) {
			if (packet_length != 32)
				return protocol_error();
			image = le64toh(packet->read64.image);
			offset = le64toh(packet->read64.offset);
			length = le64toh(packet->read64.length);
		} else if (command == SAHARA_END_OF_IMAGE_CMD) {
			if (packet_length != 16 ||
			    le32toh(packet->end.status) != SAHARA_SUCCESS ||
			    !image_active || !bytes_served ||
			    le32toh(packet->end.image) != active_image)
				return protocol_error();
			if (send_simple(modem_fd, SAHARA_DONE_CMD) < 0)
				return -1;
			phase = WAIT_DONE_RESP;
			continue;
		} else {
			if (command == SAHARA_CMD_READY_CMD ||
			    command == SAHARA_DUMP_DEBUG32_CMD ||
			    command == SAHARA_DUMP_READ32_CMD ||
			    command == SAHARA_DUMP_DEBUG64_CMD ||
			    command == SAHARA_DUMP_READ64_CMD) {
				fprintf(stderr, "%s: command=%#x length=%u\n",
					sahara_command_diagnostic(command), command,
					packet_length);
				errno = EOPNOTSUPP;
				return -1;
			}
			return protocol_error();
		}

		if (length == 0)
			return protocol_error();
		if (image_active && image != active_image)
			return protocol_error();
		if (serve_range(modem_fd, manifest, firmware_dir, block_dir,
				sys_dev_block_dir, image, offset, length) < 0)
			return -1;
		if (!image_active) {
			active_image = image;
			image_active = true;
		}
		bytes_served = true;
	}
	return SAHARA_RESULT_COMPLETE;
}

/* Duplicate the coordinator's already validated channel, rather than reopening
 * a name (including /proc/self/fd) whose character minor can be recycled. The
 * caller retains its fd; this process owns only the close-on-exec duplicate.
 */
static int inherited_transport_open(const char *text)
{
	uint64_t number;
	struct stat st;
	int fd, flags, error;

	if (!text || parse_canonical_u64(text, INT_MAX, &number) < 0) {
		errno = EINVAL;
		return -1;
	}
	fd = fcntl((int)number, F_DUPFD_CLOEXEC, 3);
	if (fd < 0)
		return -1;
	flags = fcntl(fd, F_GETFL);
	if (flags < 0 || fstat(fd, &st) < 0)
		goto fail;
	if (!S_ISCHR(st.st_mode) || (flags & O_ACCMODE) != O_RDWR ||
	    (flags & O_NONBLOCK)) {
		errno = EINVAL;
		goto fail;
	}
	return fd;
fail:
	error = errno;
	(void)close(fd);
	errno = error;
	return -1;
}

int main(int argc, char **argv)
{
	struct image_manifest manifest = { 0 };
	bool inherited = argc > 1 && strcmp(argv[1], "--transport-fd") == 0;
	const char *firmware_dir, *manifest_path;
	int modem_fd;
	int result;

	if ((inherited && argc != 5) || (!inherited && argc != 4)) {
		fprintf(stderr,
			"usage: %s <mhi-sahara-chardev> <firmware-directory> <manifest>\n"
			"       %s --transport-fd <fd> <firmware-directory> <manifest>\n",
			argv[0], argv[0]);
		return 2;
	}
	firmware_dir = argv[inherited ? 3 : 2];
	manifest_path = argv[inherited ? 4 : 3];
	if (manifest_load(manifest_path, &manifest) < 0) {
		perror("load Sahara image manifest");
		return 1;
	}
	modem_fd = inherited ? inherited_transport_open(argv[2]) :
		open(argv[1], O_RDWR | O_CLOEXEC);
	if (modem_fd < 0) {
		perror("open MHI Sahara channel");
		manifest_destroy(&manifest);
		return 1;
	}
	result = sahara_protocol_run(modem_fd, &manifest, firmware_dir,
				     BLOCK_SOURCE_DIRECTORY,
				     SYS_DEV_BLOCK_DIRECTORY);
	if (result < 0)
		perror("SAHARA transfer");
	else if (result == SAHARA_RESULT_MEMORY_DEBUG)
		fprintf(stderr, "SAHARA target requested memory-debug mode\n");
	else
		fprintf(stderr, "SAHARA image transfer complete\n");
	(void)close(modem_fd);
	manifest_destroy(&manifest);
	if (result == SAHARA_RESULT_MEMORY_DEBUG)
		return SAHARA_EXIT_MEMORY_DEBUG;
	return result < 0 ? 1 : 0;
}

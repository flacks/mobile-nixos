// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal read-only Qualcomm SAHARA image server for the embedded SDX55M.
 *
 * This process writes protocol responses and requested Mission-firmware bytes
 * only to the MHI character device. Sources are opened O_RDONLY beneath the
 * approved firmware directory; EFS/NV, memory-debug, and writeback paths are
 * deliberately unsupported.
 */

#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/fs.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define SAHARA_HELLO_CMD          0x01u
#define SAHARA_HELLO_RESP_CMD     0x02u
#define SAHARA_READ_DATA_CMD      0x03u
#define SAHARA_END_OF_IMAGE_CMD   0x04u
#define SAHARA_DONE_CMD           0x05u
#define SAHARA_DONE_RESP_CMD      0x06u
#define SAHARA_RESET_CMD          0x07u
#define SAHARA_RESET_RESP_CMD     0x08u
#define SAHARA_DUMP_DEBUG32_CMD   0x09u
#define SAHARA_DUMP_READ32_CMD    0x0au
#define SAHARA_CMD_READY_CMD      0x0bu
#define SAHARA_DUMP_DEBUG64_CMD   0x10u
#define SAHARA_DUMP_READ64_CMD    0x11u
#define SAHARA_READ_DATA64_CMD    0x12u
#define SAHARA_VERSION            2u
#define SAHARA_SUCCESS            0u
#define SAHARA_MODE_IMAGE_TX_PENDING 0u
#define SAHARA_MODE_IMAGE_TX_COMPLETE 1u
#define SAHARA_MODE_MEMORY_DEBUG  2u
#define SAHARA_MODE_COMMAND       3u
#define MHI_WWAN_MAX_MTU 0x8000u
#define SAHARA_MAX_PACKET         (256u * 1024u)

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

struct image_source {
	uint32_t id;
	const char *path;
	bool relative_to_firmware_dir;
};

/* Mission-firmware IDs observed from the stock SDX55M host-loader sequence.
 * Stock EFS/NV IDs are intentionally absent from this table.
 */
static const struct image_source image_sources[] = {
	{ 6,  "apps.mbn", true },
	{ 8,  "qdsp6sw.mbn", true },
	{ 9,  "mdmddr.mbn", true },
	{ 23, "aop.mbn", true },
	{ 25, "tz.mbn", true },
	{ 29, "acdb.mbn", true },
	{ 33, "hyp.mbn", true },
	{ 34, "mdmddr.mbn", true },
	{ 36, "multi_image_qti.mbn", true },
	{ 37, "multi_image.mbn", true },
	{ 38, "xbl_cfg.elf", true },
	{ 40, "apdp.mbn", true },
	{ 41, "devcfg.mbn", true },
	{ 42, "sec.elf", true },
};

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

static const struct image_source *find_source(uint32_t id)
{
	size_t i;

	for (i = 0; i < sizeof(image_sources) / sizeof(image_sources[0]); i++)
		if (image_sources[i].id == id)
			return &image_sources[i];
	return NULL;
}

static int source_path(char *buffer, size_t size, const char *firmware_dir,
		       const struct image_source *source)
{
	int length;

	if (source->relative_to_firmware_dir)
		length = snprintf(buffer, size, "%s/%s", firmware_dir, source->path);
	else
		length = snprintf(buffer, size, "%s", source->path);

	if (length < 0 || (size_t)length >= size) {
		errno = ENAMETOOLONG;
		return -1;
	}
	return 0;
}

static int source_size(int fd, uint64_t *size)
{
	struct stat st;

	if (fstat(fd, &st) < 0)
		return -1;
	if (S_ISBLK(st.st_mode))
		return ioctl(fd, BLKGETSIZE64, size);
	if (st.st_size < 0) {
		errno = EINVAL;
		return -1;
	}
	*size = (uint64_t)st.st_size;
	return 0;
}

static int serve_range(int modem_fd, const char *firmware_dir, uint64_t image,
		       uint64_t offset, uint64_t length)
{
	const struct image_source *source;
	uint8_t buffer[MHI_WWAN_MAX_MTU];
	char path[512];
	uint64_t size;
	int fd;

	if (image > UINT32_MAX || length > SIZE_MAX || offset > UINT64_MAX - length) {
		errno = EOVERFLOW;
		return -1;
	}
	source = find_source((uint32_t)image);
	if (!source) {
		errno = ENOENT;
		return -1;
	}
	if (source_path(path, sizeof(path), firmware_dir, source) < 0)
		return -1;

	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (source_size(fd, &size) < 0 || offset + length > size) {
		if (!errno)
			errno = ERANGE;
		close(fd);
		return -1;
	}

	while (length) {
		size_t chunk = length > sizeof(buffer) ? sizeof(buffer) : (size_t)length;
		ssize_t got = pread(fd, buffer, chunk, (off_t)offset);

		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0 || (size_t)got != chunk) {
			if (got == 0)
				errno = EIO;
			close(fd);
			return -1;
		}
		if (write_all(modem_fd, buffer, chunk) < 0) {
			close(fd);
			return -1;
		}
		offset += chunk;
		length -= chunk;
	}
	close(fd);
	return 0;
}

static int send_hello_response(int modem_fd, const struct sahara_packet *request)
{
	struct sahara_packet response = { 0 };
	uint32_t requested_mode = le32toh(request->hello.mode);

	switch (requested_mode) {
	case SAHARA_MODE_IMAGE_TX_PENDING:
	case SAHARA_MODE_IMAGE_TX_COMPLETE:
	case SAHARA_MODE_COMMAND:
		break;
	case SAHARA_MODE_MEMORY_DEBUG:
		errno = EOPNOTSUPP;
		return -1;
	default:
		errno = EPROTO;
		return -1;
	}

	response.cmd = htole32(SAHARA_HELLO_RESP_CMD);
	response.length = htole32(48);
	response.hello.version = htole32(SAHARA_VERSION);
	response.hello.compatible = htole32(1);
	response.hello.max_len = 0;
	response.hello.mode = htole32(SAHARA_MODE_IMAGE_TX_PENDING);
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
		return "SAHARA CMD_READY received while image transfer was requested";
	case SAHARA_DUMP_DEBUG32_CMD:
	case SAHARA_DUMP_READ32_CMD:
	case SAHARA_DUMP_DEBUG64_CMD:
	case SAHARA_DUMP_READ64_CMD:
		return "SAHARA memory-debug/read command received; refusing dump mode";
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

int main(int argc, char **argv)
{
	uint8_t buffer[SAHARA_MAX_PACKET];
	const char *firmware_dir;
	bool transfer_complete = false;
	int modem_fd;

	if (argc != 3) {
		fprintf(stderr, "usage: %s <mhi-sahara-chardev> <firmware-directory>\n",
			argv[0]);
		return 2;
	}
	firmware_dir = argv[2];
	modem_fd = open(argv[1], O_RDWR | O_CLOEXEC);
	if (modem_fd < 0) {
		perror("open MHI SAHARA channel");
		return 1;
	}

	for (;;) {
		struct sahara_packet *packet = (struct sahara_packet *)buffer;
		uint32_t command;
		uint32_t packet_length;
		ssize_t received = read(modem_fd, buffer, sizeof(buffer));
		int result = 0;

		if (received < 0 && errno == EINTR)
			continue;
		if (received <= 0) {
			if (transfer_complete)
				break;
			if (received < 0)
				perror("read MHI SAHARA channel");
			else
				fprintf(stderr, "MHI SAHARA channel closed before transfer completion\n");
			close(modem_fd);
			return 1;
		}
		if (received < 8) {
			fprintf(stderr, "short SAHARA packet: %zd\n", received);
			close(modem_fd);
			return 1;
		}
		command = le32toh(packet->cmd);
		packet_length = le32toh(packet->length);
		if (packet_length < 8 || packet_length != (uint32_t)received) {
			fprintf(stderr, "invalid SAHARA packet length: %u/%zd\n",
				packet_length, received);
			close(modem_fd);
			return 1;
		}
		log_packet_metadata(command, packet_length, packet);

		switch (command) {
		case SAHARA_HELLO_CMD:
			if (packet_length != 48) {
				errno = EPROTO;
				result = -1;
				break;
			}
			result = send_hello_response(modem_fd, packet);
			break;
		case SAHARA_READ_DATA_CMD:
			if (packet_length != 20) {
				errno = EPROTO;
				result = -1;
				break;
			}
			result = serve_range(modem_fd, firmware_dir,
				le32toh(packet->read.image),
				le32toh(packet->read.offset),
				le32toh(packet->read.length));
			break;
		case SAHARA_READ_DATA64_CMD:
			if (packet_length != 32) {
				errno = EPROTO;
				result = -1;
				break;
			}
			result = serve_range(modem_fd, firmware_dir,
				le64toh(packet->read64.image),
				le64toh(packet->read64.offset),
				le64toh(packet->read64.length));
			break;
		case SAHARA_END_OF_IMAGE_CMD:
			if (packet_length != 16 ||
			    le32toh(packet->end.status) != SAHARA_SUCCESS) {
				errno = EPROTO;
				result = -1;
				break;
			}
			result = send_simple(modem_fd, SAHARA_DONE_CMD);
			break;
		case SAHARA_DONE_RESP_CMD: {
			uint32_t mode;

			if (packet_length != 12) {
				errno = EPROTO;
				result = -1;
				break;
			}
			mode = le32toh(packet->done.status);
			if (mode == SAHARA_MODE_IMAGE_TX_COMPLETE)
				transfer_complete = true;
			else if (mode != SAHARA_MODE_IMAGE_TX_PENDING) {
				errno = EPROTO;
				result = -1;
			}
			break;
		}
		case SAHARA_RESET_RESP_CMD:
			errno = ECONNRESET;
			result = -1;
			break;
		case SAHARA_CMD_READY_CMD:
			fprintf(stderr, "%s: command=%#x length=%u\n",
				sahara_command_diagnostic(command), command, packet_length);
			errno = EPROTO;
			result = -1;
			break;
		case SAHARA_DUMP_DEBUG32_CMD:
		case SAHARA_DUMP_READ32_CMD:
		case SAHARA_DUMP_DEBUG64_CMD:
		case SAHARA_DUMP_READ64_CMD:
			fprintf(stderr, "%s: command=%#x length=%u\n",
				sahara_command_diagnostic(command), command, packet_length);
			errno = EOPNOTSUPP;
			result = -1;
			break;
		default:
			fprintf(stderr, "%s: command=%#x length=%u\n",
				sahara_command_diagnostic(command), command, packet_length);
			errno = EPROTO;
			result = -1;
			break;
		}
		if (result < 0) {
			perror("SAHARA transfer");
			close(modem_fd);
			return 1;
		}
		if (transfer_complete)
			break;
	}

	fprintf(stderr, "SAHARA image transfer complete\n");
	close(modem_fd);
	return 0;
}

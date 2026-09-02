// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define SAHARA_LOADER_TEST
#define main sahara_loader_main
#include "../mhi-sahara-readonly.c"
#undef main

static void write_exact_file(const char *path, const void *data, size_t size)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);

	assert(fd >= 0);
	assert(write(fd, data, size) == (ssize_t)size);
	assert(close(fd) == 0);
}

static void join_path(char *out, size_t size, const char *dir, const char *name)
{
	int length = snprintf(out, size, "%s/%s", dir, name);

	assert(length > 0 && (size_t)length < size);
}

static int parse_text(const char *dir, const char *text, struct image_manifest *manifest)
{
	char path[512];

	join_path(path, sizeof(path), dir, "manifest");
	write_exact_file(path, text, strlen(text));
	return manifest_load(path, manifest);
}

static void expect_manifest_error(const char *dir, const char *text)
{
	struct image_manifest manifest = { 0 };

	errno = 0;
	assert(parse_text(dir, text, &manifest) == -1);
	assert(errno == EINVAL || errno == E2BIG);
	manifest_destroy(&manifest);
}

static void manifest_accepts_canonical_sorted_entries(const char *dir)
{
	const struct image_source *source;
	struct image_manifest manifest = { 0 };

	assert(parse_text(dir,
		"sahara-image-manifest-v1\n"
		"3\tfirmware\tboot.bin\t4\n"
		"19\tblock\tpersist_a\t4096\n",
		&manifest) == 0);
	assert(manifest.count == 2);
	source = manifest_find(&manifest, 3);
	assert(source != NULL);
	assert(source->kind == IMAGE_SOURCE_FIRMWARE);
	assert(strcmp(source->name, "boot.bin") == 0);
	assert(source->expected_size == 4);
	source = manifest_find(&manifest, 19);
	assert(source != NULL);
	assert(source->kind == IMAGE_SOURCE_BLOCK);
	assert(strcmp(source->name, "persist_a") == 0);
	assert(source->expected_size == 4096);
	manifest_destroy(&manifest);
}

static void manifest_rejects_noncanonical_input(const char *dir)
{
	expect_manifest_error(dir,
		"sahara-image-manifest-v1\n1\tfirmware\t../boot.bin\t4\n");
	expect_manifest_error(dir,
		"sahara-image-manifest-v1\n1\tfirmware\tsub/boot.bin\t4\n");
	expect_manifest_error(dir,
		"sahara-image-manifest-v1\n1\tfirmware\tboot\001.bin\t4\n");
	expect_manifest_error(dir,
		"sahara-image-manifest-v1\n1\tfirmware\tboot.bin\t4\n1\tblock\tpersist_a\t4\n");
	expect_manifest_error(dir,
		"sahara-image-manifest-v1\n2\tfirmware\tb.bin\t4\n1\tfirmware\ta.bin\t4\n");
	expect_manifest_error(dir,
		"sahara-image-manifest-v1\n01\tfirmware\tboot.bin\t4\n");
	expect_manifest_error(dir,
		"sahara-image-manifest-v1\r\n1\tfirmware\tboot.bin\t4\n");
	expect_manifest_error(dir,
		"sahara-image-manifest-v1\n1 firmware boot.bin 4\n");
}

static void firmware_happy_path_and_unknown_id(const char *dir)
{
	static const char payload[] = "ABCD";
	struct image_manifest manifest = { 0 };
	char path[512];
	char received[sizeof(payload) - 1] = { 0 };
	int output[2];

	join_path(path, sizeof(path), dir, "boot.bin");
	write_exact_file(path, payload, sizeof(payload) - 1);
	assert(parse_text(dir,
		"sahara-image-manifest-v1\n7\tfirmware\tboot.bin\t4\n",
		&manifest) == 0);
	assert(pipe(output) == 0);
	assert(serve_range(output[1], &manifest, dir, dir, dir, 7, 0, 4) == 0);
	assert(close(output[1]) == 0);
	assert(read(output[0], received, sizeof(received)) == (ssize_t)sizeof(received));
	assert(memcmp(received, payload, sizeof(received)) == 0);
	assert(close(output[0]) == 0);
	errno = 0;
	assert(serve_range(STDOUT_FILENO, &manifest, dir, dir, dir, 8, 0, 1) == -1);
	assert(errno == ENOENT);
	manifest_destroy(&manifest);
}

static void source_type_and_size_are_enforced(const char *dir)
{
	struct image_manifest manifest = { 0 };
	char path[512];

	join_path(path, sizeof(path), dir, "wrong.bin");
	assert(mkdir(path, 0700) == 0);
	assert(parse_text(dir,
		"sahara-image-manifest-v1\n4\tfirmware\twrong.bin\t1\n",
		&manifest) == 0);
	errno = 0;
	assert(serve_range(STDOUT_FILENO, &manifest, dir, dir, dir, 4, 0, 1) == -1);
	assert(errno == EINVAL);
	manifest_destroy(&manifest);

	join_path(path, sizeof(path), dir, "short.bin");
	write_exact_file(path, "x", 1);
	assert(parse_text(dir,
		"sahara-image-manifest-v1\n5\tfirmware\tshort.bin\t2\n",
		&manifest) == 0);
	errno = 0;
	assert(serve_range(STDOUT_FILENO, &manifest, dir, dir, dir, 5, 0, 1) == -1);
	assert(errno == ERANGE);
	manifest_destroy(&manifest);

	join_path(path, sizeof(path), dir, "partition_a");
	write_exact_file(path, "xx", 2);
	assert(parse_text(dir,
		"sahara-image-manifest-v1\n6\tblock\tpartition_a\t2\n",
		&manifest) == 0);
	errno = 0;
	assert(serve_range(STDOUT_FILENO, &manifest, dir, dir, dir, 6, 0, 1) == -1);
	assert(errno == ENOTBLK);
	manifest_destroy(&manifest);
}

static void ranges_are_bounded(const char *dir)
{
	struct image_manifest manifest = { 0 };
	char path[512];

	join_path(path, sizeof(path), dir, "range.bin");
	write_exact_file(path, "xxxx", 4);
	assert(parse_text(dir,
		"sahara-image-manifest-v1\n11\tfirmware\trange.bin\t4\n",
		&manifest) == 0);
	errno = 0;
	assert(serve_range(STDOUT_FILENO, &manifest, dir, dir, dir, 11,
			   UINT64_MAX, 2) == -1);
	assert(errno == EOVERFLOW);
	errno = 0;
	assert(serve_range(STDOUT_FILENO, &manifest, dir, dir, dir, 11, 3, 2) == -1);
	assert(errno == ERANGE);
	manifest_destroy(&manifest);
}

static void uevent_binding_is_exact(const char *dir)
{
	char device_dir[512];
	char path[512];

	join_path(device_dir, sizeof(device_dir), dir, "7:13");
	assert(mkdir(device_dir, 0700) == 0);
	join_path(path, sizeof(path), device_dir, "uevent");
	write_exact_file(path, "MAJOR=7\nMINOR=13\nPARTNAME=partition_a\n",
			 sizeof("MAJOR=7\nMINOR=13\nPARTNAME=partition_a\n") - 1u);
	assert(block_device_partname_matches(makedev(7, 13), dir, "partition_a") == 0);
	errno = 0;
	assert(block_device_partname_matches(makedev(7, 14), dir, "partition_a") == -1);
	assert(errno == ENOENT);
	errno = 0;
	assert(block_device_partname_matches(makedev(7, 13), dir, "partition") == -1);
	assert(errno == ENODEV);
	write_exact_file(path, "MAJOR=7\nMINOR=13\nPARTNAME=partition_a_extra\n",
			 sizeof("MAJOR=7\nMINOR=13\nPARTNAME=partition_a_extra\n") - 1u);
	errno = 0;
	assert(block_device_partname_matches(makedev(7, 13), dir, "partition_a") == -1);
	assert(errno == ENODEV);
}

int main(void)
{
	char template[] = "/tmp/sahara-manifest-test.XXXXXX";
	char *dir = mkdtemp(template);

	assert(dir != NULL);
	manifest_accepts_canonical_sorted_entries(dir);
	manifest_rejects_noncanonical_input(dir);
	firmware_happy_path_and_unknown_id(dir);
	source_type_and_size_are_enforced(dir);
	ranges_are_bounded(dir);
	uevent_binding_is_exact(dir);
	return 0;
}

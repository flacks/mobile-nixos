// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define main sahara_loader_main
#include "../mhi-sahara-readonly.c"
#undef main

static void write_file_exact(const char *path, const void *data, size_t size)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	assert(fd >= 0);
	assert(write(fd, data, size) == (ssize_t)size);
	assert(close(fd) == 0);
}

static void path_join(char *out, size_t size, const char *dir, const char *name)
{
	int length = snprintf(out, size, "%s/%s", dir, name);
	assert(length > 0 && (size_t)length < size);
}

static size_t fd_count(void)
{
	struct dirent *entry;
	size_t count = 0;
	DIR *directory = opendir("/proc/self/fd");
	assert(directory != NULL);
	while ((entry = readdir(directory)) != NULL)
		if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
			count++;
	assert(closedir(directory) == 0);
	return count;
}

static void test_symlink_rejection(const char *dir)
{
	struct image_manifest manifest = { 0 };
	char target[512], link_path[512], manifest_path[512];

	path_join(target, sizeof(target), dir, "manifest-target");
	write_file_exact(target, MANIFEST_HEADER "1\tfirmware\tpayload.bin\t4\n",
			 sizeof(MANIFEST_HEADER "1\tfirmware\tpayload.bin\t4\n") - 1u);
	path_join(link_path, sizeof(link_path), dir, "manifest-link");
	assert(symlink(target, link_path) == 0);
	errno = 0;
	assert(manifest_load(link_path, &manifest) == -1);
	assert(errno == ELOOP);

	path_join(target, sizeof(target), dir, "payload-target");
	write_file_exact(target, "DATA", 4);
	path_join(link_path, sizeof(link_path), dir, "payload-link");
	assert(symlink(target, link_path) == 0);
	path_join(manifest_path, sizeof(manifest_path), dir, "manifest");
	write_file_exact(manifest_path, MANIFEST_HEADER "2\tfirmware\tpayload-link\t4\n",
			 sizeof(MANIFEST_HEADER "2\tfirmware\tpayload-link\t4\n") - 1u);
	assert(manifest_load(manifest_path, &manifest) == 0);
	errno = 0;
	assert(open_source(&manifest.entries[0], dir, dir, dir) == -1);
	assert(errno == ELOOP);
	manifest_destroy(&manifest);
}

static void test_exact_manifest_limits(const char *dir)
{
	struct image_manifest manifest = { 0 };
	char path[512];
	char *bytes = malloc(MANIFEST_MAX_BYTES + 1u);
	char *entries = malloc(MANIFEST_MAX_BYTES);
	size_t used, i;

	assert(bytes && entries);
	memset(bytes, 'x', MANIFEST_MAX_BYTES + 1u);
	path_join(path, sizeof(path), dir, "limit-manifest");
	write_file_exact(path, bytes, MANIFEST_MAX_BYTES);
	errno = 0;
	assert(manifest_load(path, &manifest) == -1);
	assert(errno == EINVAL);
	write_file_exact(path, bytes, MANIFEST_MAX_BYTES + 1u);
	errno = 0;
	assert(manifest_load(path, &manifest) == -1);
	assert(errno == E2BIG);

	used = (size_t)snprintf(entries, MANIFEST_MAX_BYTES, "%s", MANIFEST_HEADER);
	for (i = 0; i < MANIFEST_MAX_ENTRIES; i++)
		used += (size_t)snprintf(entries + used, MANIFEST_MAX_BYTES - used,
					 "%zu\tfirmware\tf%zu.bin\t1\n", i + 1u, i + 1u);
	write_file_exact(path, entries, used);
	assert(manifest_load(path, &manifest) == 0);
	assert(manifest.count == MANIFEST_MAX_ENTRIES);
	manifest_destroy(&manifest);
	used += (size_t)snprintf(entries + used, MANIFEST_MAX_BYTES - used,
				 "%u\tfirmware\tover.bin\t1\n", MANIFEST_MAX_ENTRIES + 1u);
	write_file_exact(path, entries, used);
	errno = 0;
	assert(manifest_load(path, &manifest) == -1);
	assert(errno == E2BIG);
	free(entries);
	free(bytes);
}

static void test_failure_cleanup(const char *dir)
{
	struct image_manifest manifest = { 0 };
	char source_path[512], manifest_path[512];
	size_t baseline, i;

	path_join(source_path, sizeof(source_path), dir, "short-source");
	write_file_exact(source_path, "x", 1);
	path_join(manifest_path, sizeof(manifest_path), dir, "manifest");
	write_file_exact(manifest_path, MANIFEST_HEADER "50\tfirmware\tshort-source\t2\n",
			 sizeof(MANIFEST_HEADER "50\tfirmware\tshort-source\t2\n") - 1u);
	assert(manifest_load(manifest_path, &manifest) == 0);
	baseline = fd_count();
	for (i = 0; i < 64; i++) {
		errno = 0;
		assert(open_source(&manifest.entries[0], dir, dir, dir) == -1);
		assert(errno == ERANGE);
	}
	assert(fd_count() == baseline);
	for (i = 0; i < 64; i++) {
		errno = 0;
		assert(manifest_load(source_path, &manifest) == -1);
	}
	assert(fd_count() == baseline);
	manifest_destroy(&manifest);
}

struct fake_context { uint64_t size; dev_t device; const char *partname; };

static int fake_stat(int fd, struct stat *st, void *opaque)
{
	struct fake_context *context = opaque;
	(void)fd;
	memset(st, 0, sizeof(*st));
	st->st_mode = S_IFBLK | 0400;
	st->st_rdev = context->device;
	return 0;
}

static int fake_size(int fd, uint64_t *size, void *opaque)
{
	(void)fd;
	*size = ((struct fake_context *)opaque)->size;
	return 0;
}

static int fake_partname(dev_t device, const char *sys_dir, const char *expected,
			 void *opaque)
{
	struct fake_context *context = opaque;
	(void)sys_dir;
	if (device == context->device && strcmp(expected, context->partname) == 0)
		return 0;
	errno = ENODEV;
	return -1;
}

static void test_successful_block_validation(const char *dir)
{
	struct image_source source = { .id = 70, .kind = IMAGE_SOURCE_BLOCK,
		.name = "partition_b", .expected_size = 8192 };
	struct fake_context context = { 8192, makedev(8, 9), "partition_b" };
	const struct source_validation_ops ops = {
		.stat_fd = fake_stat, .block_size = fake_size,
		.partname_matches = fake_partname, .opaque = &context,
	};
	char path[512];
	int fd;

	path_join(path, sizeof(path), dir, source.name);
	write_file_exact(path, "placeholder", sizeof("placeholder") - 1u);
	fd = open_source_with_ops(&source, dir, dir, dir, &ops);
	assert(fd >= 0);
	assert(close(fd) == 0);
}

int main(void)
{
	char template[] = "/tmp/sahara-security-test.XXXXXX";
	char *dir = mkdtemp(template);
	assert(dir != NULL);
	test_symlink_rejection(dir);
	test_exact_manifest_limits(dir);
	test_failure_cleanup(dir);
	test_successful_block_validation(dir);
	return 0;
}

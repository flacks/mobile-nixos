// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Jean Lucas <jean@4ray.co>
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#define main sahara_loader_main
#include "../mhi-sahara-readonly.c"
#undef main

static void fd_text(char *out, size_t bytes, int fd)
{
	int n = snprintf(out, bytes, "%d", fd);
	assert(n > 0 && (size_t)n < bytes);
}

static size_t fd_count(void)
{
	DIR *directory = opendir("/proc/self/fd");
	struct dirent *entry;
	size_t count = 0;

	assert(directory);
	while ((entry = readdir(directory)))
		if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
			count++;
	assert(closedir(directory) == 0);
	return count;
}

static void rejects_text(void)
{
	const char *bad[] = { "", "-1", "+3", "03", "3\n", " 3", "3x",
		"2147483648", "18446744073709551616" };

	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		errno = 0;
		assert(inherited_transport_open(bad[i]) == -1);
		assert(errno == EINVAL);
	}
}

static void duplicates_same_open_channel(void)
{
	int caller = open("/dev/null", O_RDWR | O_CLOEXEC);
	char text[32];
	struct stat original, copied;
	int owned;

	assert(caller >= 0);
	fd_text(text, sizeof(text), caller);
	owned = inherited_transport_open(text);
	assert(owned >= 3 && owned != caller);
	assert(fcntl(owned, F_GETFD) & FD_CLOEXEC);
	assert(fstat(caller, &original) == 0 && fstat(owned, &copied) == 0);
	assert(original.st_dev == copied.st_dev && original.st_ino == copied.st_ino);
	/* Shared file-status flags prove duplication of the open description,
	 * rather than reopening /proc/self/fd and resolving a character minor.
	 */
	int flags = fcntl(caller, F_GETFL);
	assert(flags >= 0 && fcntl(caller, F_SETFL, flags | O_NONBLOCK) == 0);
	assert(fcntl(owned, F_GETFL) & O_NONBLOCK);
	assert(fcntl(caller, F_SETFL, flags) == 0);
	assert(close(owned) == 0 && fcntl(caller, F_GETFD) >= 0);
	assert(close(caller) == 0);
}

static void rejects_fd(int fd)
{
	char text[32];
	size_t before = fd_count();
	fd_text(text, sizeof(text), fd);
	errno = 0;
	assert(inherited_transport_open(text) == -1 && errno == EINVAL);
	assert(fd_count() == before);
	assert(fcntl(fd, F_GETFD) >= 0);
	assert(close(fd) == 0);
}

static void rejects_wrong_channels(void)
{
	rejects_fd(open("/dev/null", O_RDONLY | O_CLOEXEC));
	rejects_fd(open("/dev/null", O_WRONLY | O_CLOEXEC));
	rejects_fd(open("/dev/null", O_RDWR | O_NONBLOCK | O_CLOEXEC));
	char name[] = "/tmp/sahara-transport-fd.XXXXXX";
	int regular = mkstemp(name);
	assert(regular >= 0 && unlink(name) == 0);
	rejects_fd(regular);
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	rejects_fd(pair[0]);
	assert(close(pair[1]) == 0);
}

static void accepts_zero_and_refuses_closed(void)
{
	int saved = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
	int channel = open("/dev/null", O_RDWR | O_CLOEXEC);
	assert(saved >= 0 && channel >= 0 && dup2(channel, STDIN_FILENO) == 0);
	int owned = inherited_transport_open("0");
	assert(owned >= 3 && close(owned) == 0);
	assert(dup2(saved, STDIN_FILENO) == STDIN_FILENO);
	assert(close(saved) == 0 && close(channel) == 0);
	char text[32];
	fd_text(text, sizeof(text), channel);
	errno = 0;
	assert(inherited_transport_open(text) == -1 && errno == EBADF);
}

int main(void)
{
	rejects_text();
	duplicates_same_open_channel();
	rejects_wrong_channels();
	accepts_zero_and_refuses_closed();
	puts("PASS: inherited Sahara channel identity, access and ownership");
	return 0;
}

// Copyright (C) 2026 open-playdate-sdk contributors
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

/*
 * Portable stand-in for the Playdate SDK pdutil.
 * Serial bytes and CLI text match the SDK 3.1.2 binary:
 *   datadisk     writes "\ndatadisk\n"
 *   recoverydisk writes "\nbootdisk\n"
 *   run <path>   writes "\nrun ", the path, then "\n"
 *   install      is recognized and fails with no message
 */

static int open_device(const char *path)
{
	struct termios tty;
	int fd;

	if (access(path, F_OK) == -1) {
		fprintf(stderr, "Device %s does not exist (Playdate not connected?)\n", path);
		return -1;
	}

	fd = open(path, O_RDWR | O_NOCTTY | O_SYNC);
	if (fd < 0) {
		fprintf(stderr, "Couldn't open %s (sudo required?)\n", path);
		return -1;
	}

	memset(&tty, 0, sizeof tty);
	if (tcgetattr(fd, &tty) < 0) {
		fprintf(stderr, "Error %d from tcgetattr\n", errno);
		close(fd);
		return -1;
	}

	/* Same flag edits as the SDK binary. Baud is applied afterwards so the
	 * assignment of c_cflag does not leave the port at speed 0 on musl. */
	tty.c_cflag = CLOCAL | CREAD;
	tty.c_cflag &= ~CSIZE;
	tty.c_cflag |= CS8;
	tty.c_cflag &= ~(tcflag_t)PARENB;
	tty.c_cflag &= ~(tcflag_t)CSTOPB;
#ifdef CRTSCTS
	tty.c_cflag &= ~(tcflag_t)CRTSCTS;
#endif
	tty.c_iflag &= 0xfffffa14;
	tty.c_lflag &= 0xffff7fb4;
	tty.c_oflag &= ~(tcflag_t)OPOST;
	tty.c_cc[VMIN] = 1;
	tty.c_cc[VTIME] = 1;

	if (cfsetospeed(&tty, B115200) != 0 || cfsetispeed(&tty, B115200) != 0) {
		fprintf(stderr, "Error %d from tcsetattr\n", errno);
		close(fd);
		return -1;
	}

	if (tcsetattr(fd, TCSANOW, &tty) != 0) {
		fprintf(stderr, "Error %d from tcsetattr\n", errno);
		close(fd);
		return -1;
	}

	return fd;
}

static int write_line(int fd, const char *text)
{
	size_t len = strlen(text);
	ssize_t wrote = write(fd, text, len);

	if ((size_t)wrote == len)
		return 0;
	fwrite("Write failed\n", 1, 13, stderr);
	return -1;
}

static void close_device(int fd)
{
	tcdrain(fd);
	close(fd);
}

static int mount_data_disk(const char *path)
{
	int fd = open_device(path);
	int rc;

	if (fd < 0)
		return -1;
	rc = write_line(fd, "\ndatadisk\n");
	close_device(fd);
	return rc;
}

static int mount_recovery_disk(const char *path)
{
	int fd = open_device(path);
	int rc;

	if (fd < 0)
		return -1;
	rc = write_line(fd, "\nbootdisk\n");
	close_device(fd);
	return rc;
}

static int run_pdx(const char *path, const char *game)
{
	int fd = open_device(path);
	int rc;

	if (fd < 0)
		return -1;
	write_line(fd, "\nrun ");
	write_line(fd, game);
	rc = write_line(fd, "\n");
	close_device(fd);
	return rc;
}

static void usage(void)
{
	puts("Usage: pdutil <device> <action> [options]");
	puts("  device: ");
	puts("    path to Playdate serial port, ie; /dev/ttyACM0");
	puts("  actions:");
	puts("    datadisk           - Mount Playdate data partition");
	puts("    recoverydisk       - Mount Playdate recovery partition");
	puts("    run <path>         - Run .pdx from device's data partition");
}

int main(int argc, char **argv)
{
	int rc;

	if (argc < 3) {
		usage();
		return 0;
	}

	if (strcmp(argv[2], "datadisk") == 0) {
		rc = mount_data_disk(argv[1]);
	} else if (strcmp(argv[2], "install") == 0) {
		rc = -1;
	} else if (strcmp(argv[2], "recoverydisk") == 0) {
		rc = mount_recovery_disk(argv[1]);
	} else if (strcmp(argv[2], "run") == 0) {
		if (argc < 4) {
			puts("Please provide the path to an application on device, such as Games/MyGame.pdx");
			rc = -1;
		} else {
			rc = run_pdx(argv[1], argv[3]);
		}
	} else {
		printf("Unknown action: \"%s\"\n", argv[2]);
		rc = -1;
	}

	return rc != 0;
}

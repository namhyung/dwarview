/*
 * Simple demangler interface using the external `c++filt` program.
 */
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <stdbool.h>
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>

struct demangler {
	int	in;
	FILE	*out_fp;
	pid_t	pid;
	bool	ok;
};

static struct demangler d = {
	.in = -1,
	.out_fp = NULL,
	.pid = -1,
	.ok = false,
};

static void disable_demangler(void)
{
	if (d.in >= 0) {
		close(d.in);
		d.in = -1;
	}
	if (d.out_fp != NULL) {
		fclose(d.out_fp);
		d.out_fp = NULL;
	}
	if (d.pid > 0) {
		waitpid(d.pid, NULL, 0);
		d.pid = -1;
	}

	d.ok = false;
}

/* popen() doesn't provide bidirectional streams, do it manually */
void setup_demangler(void)
{
	int p1[2], p2[2];
	pid_t pid;

	d.ok = false;
	signal(SIGPIPE, SIG_IGN);

	if (pipe(p1) < 0)
		return;

	if (pipe(p2) < 0) {
		close(p1[0]);
		close(p1[1]);
		return;
	}

	pid = fork();
	switch (pid) {
	case -1:  /* error */
		close(p1[0]);
		close(p1[1]);
		close(p2[0]);
		close(p2[1]);
		return;

	case 0:  /* child */
		dup2(p1[0], STDIN_FILENO);
		dup2(p2[1], STDOUT_FILENO);

		close(p1[0]);
		close(p1[1]);
		close(p2[0]);
		close(p2[1]);

		execlp("c++filt", "c++filt", (char *)NULL);
		_exit(127);

	default:  /* parent */
		close(p1[0]);
		close(p2[1]);

		d.out_fp = fdopen(p2[0], "r");
		if (d.out_fp == NULL) {
			close(p1[1]);
			close(p2[0]);
			waitpid(pid, NULL, 0);
			return;
		}

		d.in  = p1[1];
		d.pid = pid;
		d.ok  = true;
		break;
	}
}

void finish_demangler(void)
{
	disable_demangler();
}

bool demangler_enabled(void)
{
	return d.ok;
}

static int write_all(int fd, const char *buf, size_t len)
{
	size_t off = 0;

	while (off < len) {
		ssize_t ret = write(fd, buf + off, len - off);

		if (ret < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (ret == 0)
			return -1;

		off += (size_t)ret;
	}

	return 0;
}

int demangle(const char *input, char *output, int outlen)
{
	size_t len;
	char flush = '\n';

	if (!output || outlen <= 0)
		return -1;

	if (!input) {
		output[0] = '\0';
		return 0;
	}

	if (!d.ok || strchr(input, '\n') != NULL) {
		snprintf(output, (size_t)outlen, "%s", input);
		return 0;
	}

	len = strlen(input);
	if (write_all(d.in, input, len) < 0 || write_all(d.in, &flush, 1) < 0) {
		disable_demangler();
		snprintf(output, (size_t)outlen, "%s", input);
		return 0;
	}

	if (fgets(output, outlen, d.out_fp) == NULL) {
		disable_demangler();
		snprintf(output, (size_t)outlen, "%s", input);
		return 0;
	}

	len = strlen(output);
	if (len > 0 && output[len - 1] == '\n') {
		output[len - 1] = '\0';
		len--;
	} else {
		/* Drain any remainder of an overlong demangled line to keep the pipe in sync. */
		int ch;
		while ((ch = fgetc(d.out_fp)) != '\n' && ch != EOF)
			;
		if (ch == EOF)
			disable_demangler();
	}

	return (int)len;
}

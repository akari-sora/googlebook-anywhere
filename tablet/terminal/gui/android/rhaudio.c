// SPDX-License-Identifier: Apache-2.0
/*
 * rhaudio: sound output of the Terminal's Debian on rehost (host side).
 *
 * In the VM, crosvm_vu_snd (`crosvm device snd --config backend=aaudio`)
 * plays the guest's virtio-snd stream with AAudio inside the Terminal app.
 * Here Debian's PulseAudio plays into a null sink whose monitor is served as
 * raw PCM (s16le, 48 kHz, stereo) by module-simple-protocol-unix on a socket
 * in the Debian tree (terminal/gui/debian/rh-audio.pa). This helper runs in
 * the rehost app on the host, next to the launcher that starts the instance,
 * reads that socket and plays it with AAudio (low-latency, shared). After
 * 2 s of digital silence the stream is paused; the next sound resumes it.
 *
 *   rhaudio SOCKET [--once]     (SOCKET: host path; reconnects every second)
 * Logs a line every 10 s while playing: frames, xruns, buffer, latency.
 */
#define _GNU_SOURCE
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define RATE 48000
#define CH 2
#define FRAME_BYTES (CH * 2)

static void logf_(const char *fmt, ...)
{
	char line[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	__android_log_write(ANDROID_LOG_INFO, "rhaudio", line);
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	fprintf(stderr, "%ld.%03ld rhaudio: %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000, line);
}

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Paths in the app's files dir exceed sun_path: connect relative to the socket's directory. */
static int connect_path(const char *path)
{
	char dir[4096], base[256];
	snprintf(dir, sizeof dir, "%s", path);
	snprintf(base, sizeof base, "%s", basename(dir));
	snprintf(dir, sizeof dir, "%s", path);
	char *d = dirname(dir);
	int cwd = open(".", O_RDONLY | O_CLOEXEC);
	if (chdir(d)) {
		if (cwd >= 0) close(cwd);
		return -1;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", base);
	int r = fd >= 0 ? connect(fd, (struct sockaddr *)&a, sizeof a) : -1;
	int e = errno;
	if (cwd >= 0) {
		(void)!fchdir(cwd);
		close(cwd);
	}
	if (r) {
		if (fd >= 0) close(fd);
		errno = e;
		return -1;
	}
	return fd;
}

static AAudioStream *open_stream(void)
{
	AAudioStreamBuilder *b;
	if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return NULL;
	AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
	AAudioStreamBuilder_setSampleRate(b, RATE);
	AAudioStreamBuilder_setChannelCount(b, CH);
	AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
	AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
	AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
	AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
	AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
	AAudioStream *s = NULL;
	aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
	AAudioStreamBuilder_delete(b);
	if (r != AAUDIO_OK) {
		logf_("AAudio open: %s", AAudio_convertResultToText(r));
		return NULL;
	}
	int32_t burst = AAudioStream_getFramesPerBurst(s);
	AAudioStream_setBufferSizeInFrames(s, burst * 2);
	logf_("AAudio stream: %d Hz, %d ch, burst %d frames, buffer %d/%d frames, perf mode %d, sharing %d",
	      AAudioStream_getSampleRate(s), AAudioStream_getChannelCount(s), burst,
	      AAudioStream_getBufferSizeInFrames(s), AAudioStream_getBufferCapacityInFrames(s),
	      AAudioStream_getPerformanceMode(s), AAudioStream_getSharingMode(s));
	return s;
}

static bool silent(const int16_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] > 1 || p[i] < -1) return false;
	return true;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: rhaudio SOCKET [--once]\n");
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	bool once = argc > 2 && !strcmp(argv[2], "--once");
	int16_t buf[1024 * CH];
	for (;;) {
		int fd = connect_path(argv[1]);
		if (fd < 0) {
			if (once) {
				logf_("%s: %s", argv[1], strerror(errno));
				return 1;
			}
			sleep(1);
			continue;
		}
		logf_("connected to %s", argv[1]);
		AAudioStream *s = NULL;
		bool playing = false;
		double last_sound = 0, t_stat = now_s();
		int64_t frames = 0;
		size_t part = 0;   /* bytes of an incomplete frame kept at buf's start */
		for (;;) {
			ssize_t n = read(fd, (char *)buf + part, sizeof buf - part);
			if (n <= 0) break;
			size_t have = part + (size_t)n, nfr = have / FRAME_BYTES;
			part = have % FRAME_BYTES;
			if (!nfr) continue;
			double t = now_s();
			if (!silent(buf, nfr * CH)) last_sound = t;
			bool want = t - last_sound < 2.0;
			if (want && !s) s = open_stream();
			if (s && want != playing) {
				aaudio_result_t r = want ? AAudioStream_requestStart(s) : AAudioStream_requestPause(s);
				if (r != AAUDIO_OK) logf_("AAudio %s: %s", want ? "start" : "pause", AAudio_convertResultToText(r));
				playing = want;
				if (!want) logf_("silence: paused");
			}
			if (s && playing) {
				/* Blocking write paces us at the device rate; the socket buffer absorbs the rest. */
				aaudio_result_t w = AAudioStream_write(s, buf, (int32_t)nfr, 200 * 1000000LL);
				if (w < 0) {
					logf_("AAudio write: %s", AAudio_convertResultToText(w));
					AAudioStream_close(s);
					s = NULL;
					playing = false;
				} else {
					frames += w;
				}
			}
			if (part) memmove(buf, (char *)buf + nfr * FRAME_BYTES, part);
			if (s && playing && t - t_stat >= 10) {
				int64_t pos = 0, ns = 0;
				double lat = -1;
				if (AAudioStream_getTimestamp(s, CLOCK_MONOTONIC, &pos, &ns) == AAUDIO_OK) {
					int64_t written = AAudioStream_getFramesWritten(s);
					struct timespec ts;
					clock_gettime(CLOCK_MONOTONIC, &ts);
					int64_t nowns = ts.tv_sec * 1000000000LL + ts.tv_nsec;
					/* frames still queued ahead of the presented one, plus the time since */
					lat = ((double)(written - pos) / RATE * 1e3) - (nowns - ns) / 1e6;
				}
				logf_("playing: %lld frames in %.0f s, xruns %d, buffer %d frames, output latency %.1f ms",
				      (long long)frames, t - t_stat, AAudioStream_getXRunCount(s),
				      AAudioStream_getBufferSizeInFrames(s), lat);
				frames = 0;
				t_stat = t;
			}
		}
		logf_("stream from %s ended", argv[1]);
		if (s) AAudioStream_close(s);
		close(fd);
		if (once) return 0;
		sleep(1);
	}
}

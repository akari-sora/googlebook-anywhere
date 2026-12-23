// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
/*
 * gbos-postfs: at post-fs-data, before any HAL starts: what the virtual vendor (LineageOS's virt vendor, not part of the
 * official image) must give this image. The copy is made in memory and bound over the vendor's file; no image is written.
 *
 * The vendor's audio strategies name two vibration usages; this framework's AudioAttributes refuses them (Invalid usage 1005)
 * and system_server ends in AudioService's constructor. The copy has no line that names one.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#define FROM "/apex/com.android.hardware.audio/etc/audio_policy_engine_product_strategies.xml"
#define DIR "/run/gbos-fix"
#define TO DIR "/strategies.xml"
#define LABEL "u:object_r:vendor_configs_file:s0"

static int say(const char *what, int err)
{
	FILE *f = fopen("/dev/kmsg", "w");

	if (f) {
		fprintf(f, "gbos-postfs: %s%s%s\n", what, err ? ": " : "", err ? strerror(err) : "");
		fclose(f);
	}
	return err ? 1 : 0;
}

int main(void)
{
	char l[4096];
	FILE *in = fopen(FROM, "r"), *out;

	if (!in)
		return errno == ENOENT ? 0 : say(FROM, errno);
	mkdir(DIR, 0755);
	if (!(out = fopen(TO, "w")))
		return say(TO, errno);
	while (fgets(l, sizeof(l), in))
		if (!strstr(l, "_VIBRATION\""))
			fputs(l, out);
	if (ferror(in) || fclose(out))
		return say(TO, errno ? errno : EIO);
	if (chmod(TO, 0644) || setxattr(TO, "security.selinux", LABEL, sizeof(LABEL), 0) || mount(TO, FROM, NULL, MS_BIND, NULL))
		return say("bind", errno);
	return say("audio strategies without vibration usages", 0);
}

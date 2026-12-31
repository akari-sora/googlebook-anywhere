#pragma once
/* Rehost hardware keyboard (googlebook-rehost, rehost-term): the guest's /dev/input/event9 is a stream socket to the
 * host app's key server, so the guest EventHub sees one external (USB) alphabetic keyboard. ENOSYS = an ordinary fd/path. */
long tawcroot_rhkbd_open(int dirfd, const char *path, int flags);
long tawcroot_rhkbd_ioctl(int fd, unsigned int command, long argument);

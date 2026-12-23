// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// Stands in for QEMU's library in window-test.py: the same three functions, the same two sockets, and a guest that only answers.
// It writes what it was told to guest.log, in order. FAKE_GUEST: locks (default), no-pin, silent (never says that it locked).
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static FILE *said; static int doors[3]; static const char *names[] = {"control.sock", "serial.sock", "spice.sock"};
static struct { int fd, door; char text[512]; size_t used; } client[16];
static void answer(int fd, const char *text) { if (write(fd, text, strlen(text)) < 0) perror("answer"); }

void qemu_init(int argc, char **argv, char **envp) {
 (void)argv; (void)envp; said = fopen("guest.log", "w"); setvbuf(said, NULL, _IOLBF, 0); fprintf(said, "start %d\n", argc > 1);
 for (int i = 0; i < 3; i++) {
  struct sockaddr_un a = {.sun_family = AF_UNIX}; strcpy(a.sun_path, names[i]); doors[i] = socket(AF_UNIX, SOCK_STREAM, 0);
  if (bind(doors[i], (struct sockaddr *)&a, sizeof a) || listen(doors[i], 4)) { perror(names[i]); exit(9); }
 }
}
static int heard(int fd, int door, char *line) {   // 1: Android is off
 if (door == 0) {
  char *what = strstr(line, "\"execute\":\""); if (what) { what += 11; what[strcspn(what, "\"")] = 0; if (strcmp(what, "qmp_capabilities")) fprintf(said, "%s\n", what); }
  answer(fd, "{\"return\": {}}\n"); return 0;
 }
 const char *kind = getenv("FAKE_GUEST") ?: "locks"; line[strcspn(line, "\r")] = 0;
 fprintf(said, "%s\n", strncmp(line, "VM_TIME ", 8) ? line : "VM_TIME");
 if (!strcmp(line, "VM_LOCK") && !strcmp(kind, "locks")) { usleep(200000); fprintf(said, "locked\n"); answer(fd, "VM_CONTROL locked\n"); }
 if (!strcmp(line, "VM_LOCK") && !strcmp(kind, "no-pin")) answer(fd, "VM_CONTROL lock-none\n");
 return !strcmp(line, "VM_POWEROFF");
}
void qemu_main_loop(void) {
 for (;;) {
  struct pollfd p[19]; int n = 0; for (int i = 0; i < 3; i++) p[n++] = (struct pollfd){doors[i], POLLIN, 0};
  for (int i = 0; i < 16; i++) p[n++] = (struct pollfd){client[i].fd ? client[i].fd : -1, POLLIN, 0};
  if (poll(p, n, -1) < 0) continue;
  for (int i = 0; i < 3; i++) if (p[i].revents) {
   int fd = accept(doors[i], NULL, NULL), k = 0; while (k < 15 && client[k].fd) k++;
   client[k].fd = fd; client[k].door = i; client[k].used = 0; if (i == 0) answer(fd, "{\"QMP\": {}}\n");
  }
  for (int i = 0; i < 16; i++) if (client[i].fd && p[3 + i].revents) {
   ssize_t got = read(client[i].fd, client[i].text + client[i].used, sizeof client[i].text - 1 - client[i].used);
   if (got <= 0) { close(client[i].fd); client[i].fd = 0; continue; }
   client[i].text[client[i].used += got] = 0;
   for (char *end; (end = strchr(client[i].text, '\n'));) {
    *end = 0; if (heard(client[i].fd, client[i].door, client[i].text)) return;
    client[i].used = strlen(end + 1); memmove(client[i].text, end + 1, client[i].used + 1);
   }
  }
 }
}
void qemu_cleanup(void) { fprintf(said, "clean end\n"); fclose(said); }

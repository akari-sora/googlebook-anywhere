// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Skylar Taylor-Barrick (gbos-vm)
// SPDX-FileCopyrightText: 2026 ImL1s (changes)
#include <Hypervisor/Hypervisor.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <objc/runtime.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

// Give a parked VM's memory back to macOS. Off unless gbos-run sets VM_PARK_SOCK (GB_HVF_PARK_DISK=1).
// Some time after a QMP `stop` (VM_PARK_AFTER seconds, 120), copy the guest's RAM to a file while the guest stands still,
// then map that file privately at the same address: macOS drops the old pages, and the guest reads them back as it
// touches them. Later parks write only the pages changed since. The file has no name (unlinked as soon as it is open).
//
// It holds the guest's memory, keys included, so it may only lie on an encrypted disk. gbos-run provides the folder
// `vault` and says in `vault.ready` why it is safe: "filevault" (the whole disk is encrypted) or "volume" (an encrypted
// disk image is mounted there). For "volume" the folder must really be another file system than ours: an empty mount
// point would be the plain disk. No folder, no word, or the wrong disk: the memory stays memory.
// The file `parked` says that the RAM is on disk now.
//
// The swap changes what lies behind the addresses. Whoever holds the old pages themselves would go on reading those: a Metal
// buffer made over guest memory without a copy does. So the first such buffer ends all this for the rest of the VM's life.
//
// Swapping is safe only if the guest and QEMU's devices have not run since the copy began. QEMU's global lock keeps
// them still during the swap, and QEMU's virtual clock tells: it stands still exactly while the VM is stopped.
enum { PAGE = 16384, CHUNK = 4 << 20, WRITERS = 4 };
static const hv_ipa_t RAM_IPA = 0x40000000;                       // the `virt` machine's RAM
static int64_t (*virtual_clock)(void); static bool (*running)(void);
static void (*lock)(const char *, int); static void (*unlock)(void);
static char *ram; static size_t ram_size; static int file = -1; static int patience = 120000; static bool mapped; static int64_t stopped_at;

extern id MTLCreateSystemDefaultDevice(void);
// Metal's one call that makes such a buffer; MoltenVK, KosmicKrisp and virglrenderer all know it. `ram` is known a moment after
// the start, so the first ones are remembered until then.
static id (*plain_no_copy)(id, SEL, char *, unsigned long, unsigned long, id); static atomic_long over_guest, no_copies;
static struct { char *at; size_t size; } early[256]; static pthread_mutex_t early_lock = PTHREAD_MUTEX_INITIALIZER; static int earlies;
static void look_at(char *at, size_t size) { if (at < ram + ram_size && at + size > ram && !atomic_fetch_add(&over_guest, 1)) fprintf(stderr, "PARK off: the GPU reads the guest's memory without a copy (%zu bytes at +0x%zx)\n", size, (size_t)(at - ram)); }
static id no_copy(id self, SEL how, char *at, unsigned long size, unsigned long options, id done) {
 atomic_fetch_add(&no_copies, 1); pthread_mutex_lock(&early_lock);
 if (ram) look_at(at, size); else if (earlies < 256) { early[earlies].at = at; early[earlies++].size = size; } else atomic_fetch_add(&over_guest, 1);
 pthread_mutex_unlock(&early_lock); return plain_no_copy(self, how, at, size, options, done);
}
static bool watch_metal(void) {
 id device = MTLCreateSystemDefaultDevice(); Method m = device ? class_getInstanceMethod(object_getClass(device), sel_registerName("newBufferWithBytesNoCopy:length:options:deallocator:")) : NULL;
 if (m) plain_no_copy = (void *)method_setImplementation(m, (IMP)no_copy);
 return m;
}

static double seconds(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }

// QEMU does not export these two; its symbol table still names them.
static void *hidden(void *known, const char *name) {
 Dl_info image; if (!dladdr(known, &image)) return NULL;
 const struct mach_header_64 *h = image.dli_fbase; const struct load_command *c = (void *)(h + 1);
 const struct symtab_command *table = NULL; const struct segment_command_64 *text = NULL, *edit = NULL;
 for (uint32_t i = 0; i < h->ncmds; i++, c = (void *)((char *)c + c->cmdsize)) {
  if (c->cmd == LC_SYMTAB) table = (void *)c;
  if (c->cmd != LC_SEGMENT_64) continue;
  const struct segment_command_64 *s = (void *)c;
  if (!strcmp(s->segname, SEG_TEXT)) text = s; else if (!strcmp(s->segname, SEG_LINKEDIT)) edit = s;
 }
 if (!table || !text || !edit) return NULL;
 char *slide = (char *)h - text->vmaddr, *data = slide + edit->vmaddr - edit->fileoff; void *found = NULL;
 const struct nlist_64 *s = (void *)(data + table->symoff); const char *names = data + table->stroff;
 for (uint32_t i = 0; i < table->nsyms; i++) if (!(s[i].n_type & N_STAB) && (s[i].n_type & N_TYPE) == N_SECT && !strcmp(names + s[i].n_un.n_strx, name)) {
  if (found) return NULL;                                        // two of that name: do not guess
  found = slide + s[i].n_value;
 }
 return found;
}

static bool still(void) { return !running() && virtual_clock() == stopped_at && !over_guest; }

struct part { size_t from, to, wrote; int error; };
static void *copy(void *arg) {
 struct part *p = arg; char flags[CHUNK / PAGE];
 for (size_t at = p->from; at < p->to; at += CHUNK) {
  if (!still()) { p->error = ECANCELED; return NULL; }
  if (mincore(ram + at, CHUNK, flags)) { p->error = errno; return NULL; }
  for (int i = 0, n; i < CHUNK / PAGE; i += n) {
   // First time: every page that holds something. Later: only pages the guest wrote, which are no longer the file's
   // (a page that macOS has packed or swapped out counts as written: the file's own pages are dropped, not swapped).
   for (n = 0; i + n < CHUNK / PAGE; n++) {
    int f = flags[i + n]; char *page = ram + at + (size_t)(i + n) * PAGE;
    if (mapped ? !(f & (MINCORE_ANONYMOUS | MINCORE_COPIED | MINCORE_PAGED_OUT)) : !(f & (MINCORE_INCORE | MINCORE_PAGED_OUT)) || (!page[0] && !memcmp(page, page + 1, PAGE - 1))) break;
   }
   if (!n) { n = 1; continue; }
   size_t offset = at + (size_t)i * PAGE, size = (size_t)n * PAGE;
   if (pwrite(file, ram + offset, size, offset) != (ssize_t)size) { p->error = errno ? errno : EIO; return NULL; }
   p->wrote += size;
  }
 }
 return NULL;
}

static void park(void) {
 double begin = seconds(); size_t wrote = 0; int error = 0;
 stopped_at = virtual_clock(); if (!still()) return;
 // Empty pages are not written the first time, so the file must have holes there. After a try that broke off (the app was
 // opened, the disk was full) it still holds what those pages had in them then.
 if (!mapped && (ftruncate(file, 0) || ftruncate(file, ram_size))) { perror("PARK given up"); return; }
 struct part part[WRITERS]; pthread_t thread[WRITERS]; size_t share = ram_size / WRITERS;
 for (int i = 0; i < WRITERS; i++) { part[i] = (struct part){i * share, (i + 1) * share, 0, 0}; pthread_create(&thread[i], NULL, copy, &part[i]); }
 for (int i = 0; i < WRITERS; i++) { pthread_join(thread[i], NULL); wrote += part[i].wrote; if (part[i].error) error = part[i].error; }
 if (!error && fsync(file)) error = errno;                       // a full disk may only show here; the RAM is still there
 double copied = seconds();
 if (error) { fprintf(stderr, "PARK given up after %zu MiB: %s\n", wrote >> 20, error == ECANCELED ? "the VM runs again" : strerror(error)); return; }
 char *check = NULL;
 if (getenv("VM_PARK_VERIFY")) check = mmap(NULL, ram_size, PROT_READ, MAP_PRIVATE | MAP_FILE, file, 0);
 lock(__FILE__, __LINE__);
 double locked = seconds();
 if (!still()) { unlock(); fprintf(stderr, "PARK given up: the VM runs again\n"); return; }
 if (check) {
  size_t differ = 0; for (size_t at = 0; at < ram_size; at += PAGE) differ += memcmp(ram + at, check + at, PAGE) != 0;
  fprintf(stderr, "PARK verify: %zu of %zu pages differ\n", differ, ram_size / PAGE); munmap(check, ram_size);
  if (differ) { unlock(); return; }
  locked = seconds();
 }
 // From here on a failure would leave the guest without memory, so it ends QEMU instead of running on.
 if (hv_vm_unmap(RAM_IPA, ram_size)) { unlock(); fprintf(stderr, "PARK hv_vm_unmap failed, memory kept\n"); return; }
 if (mmap(ram, ram_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FILE | MAP_FIXED, file, 0) != ram ||
     hv_vm_map(ram, RAM_IPA, ram_size, HV_MEMORY_READ | HV_MEMORY_WRITE | HV_MEMORY_EXEC)) { perror("PARK swap"); abort(); }
 mapped = true; unlock(); close(open("parked", O_CREAT | O_WRONLY | O_CLOEXEC, 0600));
 fprintf(stderr, "PARK wrote %zu MiB in %.3f s, swapped in %.3f s; %ld buffers without a copy so far, none over the guest's memory\n", wrote >> 20, copied - begin, seconds() - locked, no_copies);
}

static bool quiet(int fd, int wait) { struct pollfd p = {fd, POLLIN, 0}; return poll(&p, 1, wait) == 0; }   // no event: still stopped

// The nameless file on an encrypted disk; false while there is no such place.
static bool open_file(void) {
 if (file >= 0) return true;
 char why[16] = "", name[] = "vault/ram.XXXXXX"; struct stat here, there; int f = open("vault.ready", O_RDONLY | O_CLOEXEC);
 if (f < 0) return false;
 struct statfs disk; if (statfs(".", &disk) || (uint64_t)disk.f_bavail * disk.f_bsize < ram_size + (10ull << 30)) { close(f); return false; }   // the Mac needs room too
 ssize_t n = read(f, why, sizeof why - 1); close(f); (void)n;
 bool volume = !strcmp(why, "volume");
 if ((!volume && strcmp(why, "filevault")) || stat(".", &here) || lstat("vault", &there) || !S_ISDIR(there.st_mode) || (volume && here.st_dev == there.st_dev)) return false;
 if ((f = mkstemp(name)) < 0) return false;
 // The open file is what counts: the volume could have gone between the look and the open.
 if (unlink(name) || fstat(f, &there) || (volume && here.st_dev == there.st_dev) || ftruncate(f, ram_size)) { close(f); return false; }
 fcntl(f, F_SETFD, FD_CLOEXEC); fcntl(f, F_NOCACHE, 1); file = f; return true;
}

static void *watch(void *arg) {
 struct sockaddr_un a = {.sun_family = AF_UNIX}; char line[8192]; size_t used = 0; int fd = -1; bool stop = false; (void)arg;
 strlcpy(a.sun_path, getenv("VM_PARK_SOCK"), sizeof a.sun_path);
 for (int i = 0; i < 200 && fd < 0; i++) {
  fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); fd = -1; usleep(50000); }
 }
 if (fd < 0) { perror("PARK off"); return NULL; }
 dprintf(fd, "{\"execute\":\"qmp_capabilities\"}\n{\"execute\":\"human-monitor-command\",\"arguments\":{\"command-line\":\"gpa2hva 0x%llx\"}}\n", RAM_IPA);
 for (ssize_t n; (n = read(fd, line + used, sizeof line - 1 - used)) > 0;) {
  used += n; line[used] = 0; char *start = line, *end, *at;
  for (; (end = strchr(start, '\n')); start = end + 1) {
   *end = 0;
   if ((at = strstr(start, "(mach-virt.ram) is ")) && !ram) {
    pthread_mutex_lock(&early_lock); ram = (char *)strtoull(at + 19, NULL, 0); for (int i = 0; i < earlies; i++) look_at(early[i].at, early[i].size); pthread_mutex_unlock(&early_lock);
   }
   if (strstr(start, "\"event\": \"STOP\"")) stop = true; else if (strstr(start, "\"event\": \"RESUME\"")) { stop = false; unlink("parked"); }
  }
  used = strlen(start); memmove(line, start, used + 1); if (used == sizeof line - 1) used = 0;
  // Other events (a viewer leaving) only start the wait again. The encrypted volume may take a moment longer than that.
  if (!stop || !ram || !quiet(fd, patience)) continue;
  bool still_quiet = true; for (int i = 0; i < 120 && !open_file() && (still_quiet = quiet(fd, 500)); i++);
  if (file >= 0 && still_quiet) park(); else if (still_quiet) fprintf(stderr, "PARK: no encrypted place with room, the memory stays memory\n");
  if (still_quiet) stop = false;
 }
 return NULL;
}

int main(int argc,char **argv,char **envp){
 void *lib=dlopen(getenv("VM_QEMU_LIBRARY"),RTLD_LOCAL|RTLD_LAZY);
 if(!lib){fprintf(stderr,"%s\n",dlerror());return 1;}
 void (*init)(int,char**,char**)=dlsym(lib,"qemu_init");
 void (*loop)(void)=dlsym(lib,"qemu_main_loop");
 void (*cleanup)(void)=dlsym(lib,"qemu_cleanup");
 if(!init||!loop||!cleanup)return 2;
 if(getenv("VM_PARK_SOCK")&&getenv("VM_RAM_MIB")){
  pthread_t thread;if(getenv("VM_PARK_AFTER"))patience=(int)(1000*atof(getenv("VM_PARK_AFTER")));ram_size=strtoull(getenv("VM_RAM_MIB"),NULL,10)<<20;
  virtual_clock=hidden(init,"_cpu_get_clock");running=hidden(init,"_runstate_is_running");lock=dlsym(lib,"bql_lock_impl");unlock=dlsym(lib,"bql_unlock");
  if(virtual_clock&&running&&lock&&unlock&&ram_size%((size_t)WRITERS*CHUNK)==0&&watch_metal())pthread_create(&thread,NULL,watch,NULL);
  else fprintf(stderr,"PARK off: this QEMU build or this macOS does not name what it needs\n");
 }
 init(argc,argv,envp);loop();cleanup();return 0;
}

// orbiter-os /init: mount the drive, enter its folder, run
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#ifndef NOLIBC
#include <grp.h>
#endif
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <linux/loop.h>

#ifdef NOLIBC
// a 6.x nolibc names its raw calls my_syscallN
#if !defined(__nolibc_syscall0) && defined(my_syscall0)
#define __nolibc_syscall0 my_syscall0
#define __nolibc_syscall2 my_syscall2
#define __nolibc_syscall3 my_syscall3
#define __nolibc_syscall4 my_syscall4
#endif
// the kernel's nolibc (arm64 sticks) lacks these few
static void pause(void) { for (;;) sleep(3600); }

static void sync(void) { __nolibc_syscall0(__NR_sync); }

static struct dirent* readdir(DIR* d) {
    static struct dirent e;
    struct dirent* r;
    return readdir_r(d, &e, &r) || !r ? NULL : r;
}

static ssize_t pread(int fd, void* b, size_t n, off_t at) {
    return lseek(fd, at, SEEK_SET) < 0 ? -1 : read(fd, b, n);
}

static int execv(const char* f, char* const argv[]) {
    return execve(f, argv, environ);
}

static char* strtok(char* s, const char* sep) {
    static char* at;
    if (s) at = s;
    while (at && *at && strchr(sep, *at)) at++;
    if (!at || !*at) return NULL;
    char* w = at;
    while (*at && !strchr(sep, *at)) at++;
    if (*at) *at++ = 0;
    return w;
}

// the folder's real path, through /proc
static char* realpath(const char* p, char* out) {
    int fd = open(p, O_PATH);
    if (fd < 0) return NULL;
    char link[64];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    long n = __nolibc_syscall4(__NR_readlinkat, AT_FDCWD, link, out, 4095);
    close(fd);
    if (n <= 0) return NULL;
    out[n] = 0;
    return out;
}
#endif

extern char** environ;
static char cmdline[4096];
// the kernel's console on the framebuffer, bound or let go
static void fbcon_bind(int on) {
    for (int i = 0; i < 4; i++) {
        char p[64], name[64] = { 0 };
        snprintf(p, sizeof p, "/sys/class/vtconsole/vtcon%d/name", i);
        int f = open(p, O_RDONLY);
        if (f < 0) continue;
        read(f, name, sizeof name - 1);
        close(f);
        if (!strstr(name, "frame buffer")) continue;
        snprintf(p, sizeof p, "/sys/class/vtconsole/vtcon%d/bind", i);
        f = open(p, O_WRONLY);
        if (f < 0) continue;
        write(f, on ? "1" : "0", 1);
        close(f);
    }
}

// the installed user (install.agi): the shell and every app are theirs
static uid_t g_uid;
static char g_user[64];
static char g_hash[512];
static int drop_root(void);

// a name=value word into environ (nolibc has no setenv)
static void env_add(char* kv) {
    static char* env[64];
    int n = 0;
    for (; environ && environ[n] && n < 62; n++) env[n] = environ[n];
    env[n++] = kv;
    env[n] = NULL;
    environ = env;
}

// pid 1 never returns; the screen shows nothing but this
static void die(const char* why, const char* what) {
    int con = open("/dev/console", O_WRONLY);
    if (con >= 0) dup2(con, 2);
    fprintf(stderr, "orbiter-os init: %s %s\n", why, what ? what : "");
    for (;;) pause();
}

// a key=value word's value on the kernel command line
static const char* arg(const char* key, char* out, size_t cap) {
    size_t n = strlen(key);
    const char* p = cmdline;
    while (*p) {
        while (*p == ' ' || *p == '\n') p++;
        const char* e = p;
        while (*e && *e != ' ' && *e != '\n') e++;
        if ((size_t)(e - p) > n && !strncmp(p, key, n) && p[n] == '=') {
            size_t m = (size_t)(e - p) - n - 1;
            if (m >= cap) m = cap - 1;
            memcpy(out, p + n + 1, m);
            out[m] = 0;
            return out;
        }
        p = e;
    }
    return NULL;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 5069068c-dbe7-... to its 16 bytes
static int parse_uuid(const char* s, unsigned char u[16]) {
    int k = 0;
    for (; *s && k < 32; s++) {
        if (*s == '-') continue;
        int v = hexval(*s);
        if (v < 0) return 0;
        if (k & 1) u[k / 2] |= (unsigned char)v;
        else       u[k / 2]  = (unsigned char)(v << 4);
        k++;
    }
    return k == 32;
}

// the block device whose ext4 superblock has this uuid
static int find_uuid(const unsigned char want[16], char* dev, size_t cap) {
    DIR* d = opendir("/sys/class/block");
    if (!d) return 0;
    struct dirent* e;
    int found = 0;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(dev, cap, "/dev/%s", e->d_name);
        int fd = open(dev, O_RDONLY);
        if (fd < 0) continue;
        // superblock at 1024: magic at +56, uuid at +104
        unsigned char sb[1024];
        found = pread(fd, sb, sizeof sb, 1024) == (ssize_t)sizeof sb &&
                sb[56] == 0x53 && sb[57] == 0xEF && !memcmp(sb + 104, want, 16);
        close(fd);
    }
    closedir(d);
    return found;
}

// the swap partition whose header has this uuid: page one ends
// in SWAPSPACE2, the uuid at 1036
static int find_swap(const unsigned char want[16], char* dev, size_t cap) {
    DIR* d = opendir("/sys/class/block");
    if (!d) return 0;
    struct dirent* e;
    int found = 0;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(dev, cap, "/dev/%s", e->d_name);
        int fd = open(dev, O_RDONLY);
        if (fd < 0) continue;
        unsigned char pg[4096];
        found = pread(fd, pg, sizeof pg, 0) == (ssize_t)sizeof pg &&
                !memcmp(pg + 4086, "SWAPSPACE2", 10) &&
                !memcmp(pg + 1036, want, 16);
        close(fd);
    }
    closedir(d);
    return found;
}

// orbiter.swap=UUID=<uuid>: a swap partition; else a file in
// the root, as /swapfile
static void swap_on(void) {
    char sw[256], dev[128];
    if (!arg("orbiter.swap", sw, sizeof sw)) return;
    const char* at = sw;
    if (!strncmp(sw, "UUID=", 5)) {
        unsigned char u[16];
        if (!parse_uuid(sw + 5, u) || !find_swap(u, dev, sizeof dev)) {
            printf("init: no swap with %s\n", sw);
            return;
        }
        at = dev;
    }
#ifdef NOLIBC
    long r = __nolibc_syscall2(__NR_swapon, at, 0);
#else
    long r = syscall(SYS_swapon, at, 0);
#endif
    printf("init: swap %s: %s\n", at, r ? "failed" : "on");
}

// the kernel log and pid 1's output, on the drive
static void save_logs(void) {
    int out = open("/boot/boot.log", O_WRONLY | O_CREAT | O_TRUNC | O_SYNC, 0644);
    // an unattended install has no screen: its words go to the
    // console too (the serial line), the log beside
    int pf[2];
    if (out >= 0 && strstr(cmdline, "--answers,") && pipe(pf) == 0) {
        if (fork() == 0) {
            close(pf[1]);
            int con = open("/dev/console", O_WRONLY | O_NOCTTY);
            char b[4096];
            ssize_t n;
            while ((n = read(pf[0], b, sizeof b)) > 0) {
                if (write(out, b, (size_t)n) < 0) {}
                if (con >= 0 && write(con, b, (size_t)n) < 0) {}
            }
            _exit(0);
        }
        close(pf[0]);
        close(out);
        out = pf[1];
    }
    if (out >= 0) { dup2(out, 1); dup2(out, 2); close(out); }
    if (fork() != 0) return;
    // the child: every kernel line, synced, until power off
    int km = open("/dev/kmsg", O_RDONLY);
    int kf = open("/boot/kmsg.log", O_WRONLY | O_CREAT | O_TRUNC | O_SYNC, 0644);
    if (km < 0 || kf < 0) _exit(1);
    char line[8192];
    for (;;) {
        ssize_t n = read(km, line, sizeof line);
        if (n > 0) { if (write(kf, line, (size_t)n) < 0) _exit(1); }
        else if (n < 0) usleep(1000);
    }
}

#ifndef MODPROBE
#define MODPROBE "/usr/sbin/modprobe"
#endif

// a program, waited for
static void run(char* const argv[]) {
    pid_t p = fork();
    if (p == 0) { execv(argv[0], argv); _exit(127); }
    if (p > 0) waitpid(p, NULL, 0);
}

#ifndef PHONE_ROOT
#define PHONE_ROOT "/lib/phones"
#endif

// a phone's own drivers, never another phone's: its folder under
// PHONE_ROOT (own module index and blocklist), found by the
// product orbiter.phone names in the folder's products file
static char phone_base[256];
static char phone_conf[300];

// a whole small file, 0 ended; its length, or -1
static int read_all(const char* p, char* buf, int cap) {
    int fd = open(p, O_RDONLY);
    if (fd < 0) return -1;
    int n = 0;
    for (;;) {
        ssize_t k = read(fd, buf + n, (size_t)(cap - 1 - n));
        if (k <= 0) break;
        n += (int)k;
        if (n >= cap - 1) break;
    }
    close(fd);
    buf[n] = 0;
    return n;
}

// is w one of the list's words (spaces or lines between)
static int has_word(const char* list, const char* w) {
    size_t n = strlen(w);
    const char* p = list;
    while (*p) {
        while (*p == ' ' || *p == '\n') p++;
        const char* e = p;
        while (*e && *e != ' ' && *e != '\n') e++;
        if ((size_t)(e - p) == n && !strncmp(p, w, n)) return 1;
        p = e;
    }
    return 0;
}

static void phone_find(void) {
    char want[64], prods[256];
    if (!arg("orbiter.phone", want, sizeof want)) return;
    DIR* d = opendir(PHONE_ROOT);
    struct dirent* e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char pp[300];
        snprintf(pp, sizeof pp, "%s/%s/products", PHONE_ROOT, e->d_name);
        if (read_all(pp, prods, sizeof prods) <= 0) continue;
        if (!has_word(prods, want)) continue;
        snprintf(phone_base, sizeof phone_base, "%s/%s", PHONE_ROOT, e->d_name);
        snprintf(phone_conf, sizeof phone_conf, "%s/modprobe.d", phone_base);
        break;
    }
    if (d) closedir(d);
    if (phone_base[0])
        fprintf(stderr, "orbiter-os init: %s drivers from %s\n", want, phone_base);
    else
        fprintf(stderr, "orbiter-os init: no phone folder for %s\n", want);
}

// a module file into the kernel (the ramdisk has no modprobe)
static long load_module(int fd) {
#ifdef NOLIBC
    return __nolibc_syscall3(__NR_finit_module, fd, "", 0);
#else
    return syscall(SYS_finit_module, fd, "", 0);
#endif
}

// an NTFS volume serial as blkid prints it: 16 hex digits
static int parse_serial(const char* s, unsigned long long* v) {
    *v = 0;
    int k = 0;
    for (; *s; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0'
              : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10
              : *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : -1;
        if (d < 0) return 0;
        *v = (*v << 4) | (unsigned)d;
        k++;
    }
    return k == 16;
}

// the block device whose NTFS boot sector has this serial (at 0x48)
static int find_ntfs(unsigned long long want, char* dev, size_t cap) {
    DIR* d = opendir("/sys/class/block");
    if (!d) return 0;
    struct dirent* e;
    int found = 0;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(dev, cap, "/dev/%s", e->d_name);
        int fd = open(dev, O_RDONLY);
        if (fd < 0) continue;
        unsigned char bs[512];
        if (pread(fd, bs, sizeof bs, 0) == (ssize_t)sizeof bs &&
            !memcmp(bs + 3, "NTFS    ", 8)) {
            unsigned long long v = 0;
            for (int i = 7; i >= 0; i--) v = (v << 8) | bs[0x48 + i];
            found = v == want;
        }
        close(fd);
    }
    closedir(d);
    return found;
}

// a file as a block device: the first free loop device, its name
static int loop_attach(const char* file, char* dev, size_t cap) {
    int ctl = open("/dev/loop-control", O_RDWR);
    if (ctl < 0) return 0;
    int n = ioctl(ctl, LOOP_CTL_GET_FREE, 0);
    close(ctl);
    if (n < 0) return 0;
    snprintf(dev, cap, "/dev/loop%d", n);
    int lf = open(dev, O_RDWR), ff = open(file, O_RDWR);
    struct loop_config lc;
    memset(&lc, 0, sizeof lc);
    lc.fd = ff;
    int ok = lf >= 0 && ff >= 0 && ioctl(lf, LOOP_CONFIGURE, &lc) == 0;
    if (ff >= 0) close(ff);
    if (lf >= 0) close(lf);
    return ok;
}

// a word into a file (configfs, sysfs)
static int put_text(const char* p, const char* s) {
    int fd = open(p, O_WRONLY);
    if (fd < 0) return -1;
    int ok = write(fd, s, strlen(s)) == (ssize_t)strlen(s);
    close(fd);
    return ok ? 0 : -1;
}

// the boot ramdisk's modules (storage, USB ...), in its list's order,
// before the partition is looked for
static void phone_ramdisk(void) {
    static char names[65536];
    if (read_all("/lib/early/modules.load", names, sizeof names) <= 0)
        return;
    int n = 0, bad = 0;
    char* p = names;
    while (*p) {
        char* e = p;
        while (*e && *e != '\n') e++;
        int last = !*e;
        *e = 0;
        if (*p) {
            char ko[300];
            snprintf(ko, sizeof ko, "/lib/early/%s.ko", p);
            int fd = open(ko, O_RDONLY);
            long r = fd >= 0 ? load_module(fd) : -1;
            if (fd >= 0) close(fd);
            // already in (EEXIST) is fine
            if (r < 0 && errno != EEXIST) {
                fprintf(stderr, "orbiter-os init: %s did not load (%d)\n", p, errno);
                bad++;
            }
            n++;
        }
        if (last) break;
        p = e + 1;
    }
    fprintf(stderr, "orbiter-os init: %d boot modules, %d failed\n", n, bad);
}

// a board with no screen: the kernel's log, from the start, into
// kmsg.txt on the card's boot partition, flushed every line
static void boot_log(void) {
    if (fork() != 0) return;
    static const char* parts[] = { "/dev/mmcblk0p1", "/dev/mmcblk1p1",
                                   "/dev/sda1" };
    mkdir("/bootlog", 0755);
    int ok = 0;
    for (int t = 0; t < 100 && !ok; t++) {
        for (int i = 0; i < 3 && !ok; i++)
            ok = mount(parts[i], "/bootlog", "vfat", 0, NULL) == 0;
        if (!ok) usleep(100000);
    }
    if (!ok) _exit(1);
    int out = open("/bootlog/kmsg.txt", O_WRONLY | O_CREAT | O_TRUNC,
                   0644);
    int in = open("/dev/kmsg", O_RDONLY);
    if (out < 0 || in < 0) _exit(1);
    char line[8192];
    for (;;) {
        ssize_t n = read(in, line, sizeof line - 1);
        if (n <= 0) continue;
        // a record: its text after the header's ';'
        line[n] = 0;
        char* t = strchr(line, ';');
        t = t ? t + 1 : line;
        write(out, t, strlen(t));
        fsync(out);
    }
}

// a USB serial port on the phone (the PC's ttyACM): the kernel's
// log copied to it, init's own lines in that log
static void phone_gadget(const char* product) {
    static const char g[] = "/sys/kernel/config/usb_gadget/orbiter";
    char p[200], udc[64] = "";
    mount("configfs", "/sys/kernel/config", "configfs", 0, NULL);
    mkdir(g, 0755);
    snprintf(p, sizeof p, "%s/idVendor", g);
    put_text(p, "0x1d6b");
    snprintf(p, sizeof p, "%s/idProduct", g);
    put_text(p, "0x0104");
    snprintf(p, sizeof p, "%s/strings/0x409", g);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/strings/0x409/manufacturer", g);
    put_text(p, "orbiter-os");
    snprintf(p, sizeof p, "%s/strings/0x409/product", g);
    put_text(p, product);
    snprintf(p, sizeof p, "%s/functions/acm.gs0", g);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/configs/c.1", g);
    mkdir(p, 0755);
    char to[200];
    snprintf(to, sizeof to, "%s/configs/c.1/acm.gs0", g);
    snprintf(p, sizeof p, "%s/functions/acm.gs0", g);
    symlink(p, to);
    // a second port: a shell (the PC's next ttyACM)
    snprintf(p, sizeof p, "%s/functions/acm.gs1", g);
    mkdir(p, 0755);
    snprintf(to, sizeof to, "%s/configs/c.1/acm.gs1", g);
    symlink(p, to);
    // the phone's USB controller, once its module has made it
    for (int i = 0; i < 50 && !udc[0]; i++) {
        DIR* d = opendir("/sys/class/udc");
        struct dirent* e;
        while (d && (e = readdir(d)))
            if (e->d_name[0] != '.') {
                snprintf(udc, sizeof udc, "%s", e->d_name);
                break;
            }
        if (d) closedir(d);
        if (!udc[0]) usleep(100000);
    }
    snprintf(p, sizeof p, "%s/UDC", g);
    if (!udc[0] || put_text(p, udc)) {
        fprintf(stderr, "orbiter-os init: no USB gadget (%s)\n", udc);
        return;
    }
    // init's lines into the kernel's log
    int km = open("/dev/kmsg", O_WRONLY);
    if (km >= 0) { dup2(km, 1); dup2(km, 2); close(km); }
    fprintf(stderr, "orbiter-os init: USB serial on %s\n", udc);
    if (fork() != 0) return;
    // the child: the whole log, from the start, to the port
    int tty = -1;
    for (int i = 0; i < 50 && tty < 0; i++) {
        tty = open("/dev/ttyGS0", O_WRONLY | O_NOCTTY);
        if (tty < 0) usleep(100000);
    }
    int in = open("/dev/kmsg", O_RDONLY);
    if (tty < 0 || in < 0) _exit(1);
    char line[8192];
    for (;;) {
        ssize_t n = read(in, line, sizeof line - 1);
        if (n > 0) {
            // a record: its text after the header's ';'
            line[n] = 0;
            char* t = strchr(line, ';');
            t = t ? t + 1 : line;
            write(tty, t, strlen(t));
            write(tty, "\r", 1);
        } else if (n < 0) usleep(1000);
    }
}

// modprobe's words to stay in the phone's folder, from argv[k]
static int phone_args(char** argv, int k) {
    if (!phone_base[0]) return k;
    argv[k++] = "-d";
    argv[k++] = phone_base;
    argv[k++] = "-C";
    argv[k++] = phone_conf;
    return k;
}

// the phone's modules.load, one at a time in its order (the
// chip's before the phone's: some depend on that order)
static void phone_early(void) {
    static char names[65536];
    char lp[300];
    if (!phone_base[0]) return;
    snprintf(lp, sizeof lp, "%s/modules.load", phone_base);
    if (read_all(lp, names, sizeof names) <= 0) return;
    int n = 0;
    char* p = names;
    while (*p) {
        char* e = p;
        while (*e && *e != '\n') e++;
        int last = !*e;
        *e = 0;
        if (*p) {
            char* argv[10];
            int k = 0;
            argv[k++] = MODPROBE;
            argv[k++] = "-q";
            k = phone_args(argv, k);
            argv[k++] = p;
            argv[k] = NULL;
            run(argv);
            n++;
        }
        if (last) break;
        p = e + 1;
    }
    fprintf(stderr, "orbiter-os init: %d phone modules in order\n", n);
}

// every device's driver: modprobe takes each id in /sys
static void load_hardware(void) {
    static char ids[512][256];
    char* argv[524] = { MODPROBE, "-q", "-b" };
    int at = phone_args(argv, 3);
    argv[at++] = "-a";
    int n = 0;
    DIR* buses = opendir("/sys/bus");
    struct dirent* b;
    while (buses && (b = readdir(buses))) {
        if (b->d_name[0] == '.') continue;
        char dp[300];
        snprintf(dp, sizeof dp, "/sys/bus/%s/devices", b->d_name);
        DIR* devs = opendir(dp);
        struct dirent* d;
        while (devs && (d = readdir(devs)) && n < 512) {
            if (d->d_name[0] == '.') continue;
            char mp[600];
            snprintf(mp, sizeof mp, "%s/%s/modalias", dp, d->d_name);
            int fd = open(mp, O_RDONLY);
            if (fd < 0) continue;
            ssize_t k = read(fd, ids[n], sizeof ids[n] - 1);
            close(fd);
            if (k <= 1) continue;
            ids[n][k - 1] = 0;
            argv[at + n] = ids[n];
            n++;
        }
        if (devs) closedir(devs);
    }
    if (buses) closedir(buses);
    argv[at + n] = NULL;
    fprintf(stderr, "orbiter-os init: %d device ids to modprobe\n", n);
    if (n) run(argv);
}

#ifndef NOLIBC
#include <sys/socket.h>
#include <linux/netlink.h>
#include <linux/if.h>

// the kernel's device announcements (udev's own feed), opened
// before the first scan so a device added between is kept
static int uevents(void) {
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    struct sockaddr_nl nl = { .nl_family = AF_NETLINK, .nl_groups = 1 };
    // the first pass loads hundreds of drivers: keep every event
    int room = 16 << 20;
    if (fd >= 0) setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &room, sizeof room);
    if (fd >= 0 && bind(fd, (struct sockaddr*)&nl, sizeof nl)) { close(fd); fd = -1; }
    return fd;
}

// a device that comes later (usb keyboards and mice finish after
// the scan): its driver by its id, for as long as the system runs
static void hotplug(int fd) {
    if (fd < 0 || fork() != 0) return;
    char msg[8192];
    for (;;) {
        ssize_t n = recv(fd, msg, sizeof msg - 1, 0);
        if (n <= 0) continue;
        msg[n] = 0;
        if (strncmp(msg, "add@", 4)) continue;
        for (char* f = msg; f < msg + n; f += strlen(f) + 1)
            if (!strncmp(f, "MODALIAS=", 9)) {
                char* argv[10] = { MODPROBE, "-q", "-b" };
                int k = phone_args(argv, 3);
                argv[k++] = f + 9;
                argv[k] = NULL;
                run(argv);
            } else if (!strncmp(f, "DEVNAME=", 8) && g_uid
                       && (!strncmp(f + 8, "input/", 6)
                           || !strncmp(f + 8, "dri/", 4)
                           || !strncmp(f + 8, "snd/", 4)
                           || !strncmp(f + 8, "video", 5))) {
                char at[300];
                snprintf(at, sizeof at, "/dev/%s", f + 8);
                chown(at, g_uid, g_uid);
            }
    }
}
#else
static int  uevents(void) { return -1; }
static void hotplug(int fd) {}
#endif

// a program left running: the system bus, iwd, the modem's
static void spawn(char* const argv[], char* const envp[]) {
    pid_t p = fork();
    if (p == 0) { setsid(); execve(argv[0], argv, envp); _exit(127); }
}

// a machine id for the bus, made once
static void machine_id(void) {
    if (access("/etc/machine-id", F_OK) == 0) return;
    unsigned char r[16];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0 || read(fd, r, sizeof r) != sizeof r) { if (fd >= 0) close(fd); return; }
    close(fd);
    char hex[34];
    for (int i = 0; i < 16; i++) snprintf(hex + i * 2, 3, "%02x", r[i]);
    hex[32] = '\n';
    int out = open("/etc/machine-id", O_WRONLY | O_CREAT | O_TRUNC, 0444);
    if (out >= 0) { write(out, hex, 33); close(out); }
}

// a program left running, its output into a log file
static void spawn_log(char* const argv[], char* const envp[],
                      const char* logf) {
    pid_t p = fork();
    if (p != 0) return;
    setsid();
    int log = open(logf, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (log >= 0) { dup2(log, 1); dup2(log, 2); close(log); }
    execve(argv[0], argv, envp);
    _exit(127);
}

static int named_account(const char* path, const char* name) {
    FILE* f = fopen(path, "r");
    char line[256];
    size_t n = strlen(name);
    int found = 0;
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, name, n) && line[n] == ':') {
            found = 1;
            break;
        }
    if (f) fclose(f);
    return found;
}

static void polkit_account(void) {
    if (access("/usr/lib/polkit-1/polkitd", X_OK)) return;
    char* group[] = { "/usr/sbin/groupadd", "--system",
                      "polkitd", NULL };
    char* user[] = { "/usr/sbin/useradd", "--system", "--gid",
                     "polkitd", "--home-dir", "/nonexistent",
                     "--shell", "/usr/sbin/nologin", "--comment",
                     "User for polkitd", "polkitd", NULL };
    char* owner[] = { "/usr/bin/chown", "polkitd:polkitd",
                      "/var/lib/polkit-1", NULL };
    if (!named_account("/etc/group", "polkitd")) run(group);
    if (!named_account("/etc/passwd", "polkitd")) run(user);
    run(owner);
}

// the system bus, once, for iwd and ModemManager
static void bus_start(void) {
    static const char sock[] = "/run/dbus/system_bus_socket";
    if (access(sock, F_OK) == 0) return;
    polkit_account();
    machine_id();
    mkdir("/run/dbus", 0755);
    char* env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
    char* bus[] = { "/usr/bin/dbus-daemon",
                    "--config-file=/etc/dbus-1/orbiter.conf",
                    "--nofork", "--nopidfile", NULL };
    spawn(bus, env);
    for (int i = 0; i < 200 && access(sock, F_OK); i++) usleep(10000);
    // orbiter's libdbus and its services take the bus by name
    static char at[] = "DBUS_SYSTEM_BUS_ADDRESS=unix:path=/run/dbus/system_bus_socket";
    env_add(at);
}

// /dev/disk/by-partlabel/<name>: rmtfs finds the modem's
// partitions so (no udev here)
static void part_labels(void) {
    DIR* d = opendir("/sys/class/block");
    struct dirent* e;
    mkdir("/dev/disk", 0755);
    mkdir("/dev/disk/by-partlabel", 0755);
    while (d && (e = readdir(d))) {
        char f[300], buf[1024], name[128] = "", link[300], node[160];
        if (e->d_name[0] == '.') continue;
        snprintf(f, sizeof f, "/sys/class/block/%s/uevent", e->d_name);
        int fd = open(f, O_RDONLY);
        if (fd < 0) continue;
        int n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n <= 0) continue;
        buf[n] = 0;
        char* p = strstr(buf, "PARTNAME=");
        if (!p) continue;
        p += 9;
        int k = 0;
        while (p[k] && p[k] != '\n' && k < (int)sizeof name - 1)
            { name[k] = p[k]; k++; }
        name[k] = 0;
        snprintf(link, sizeof link, "/dev/disk/by-partlabel/%s", name);
        snprintf(node, sizeof node, "/dev/%s", e->d_name);
        symlink(node, link);
    }
    if (d) closedir(d);
}

// a phone's backlight at 15% of its range: full is far too
// bright to look at
static void phone_dim(void) {
    char ph[64];
    if (!arg("orbiter.phone", ph, sizeof ph)) return;
    DIR* d = opendir("/sys/class/backlight");
    struct dirent* e;
    while (d && (e = readdir(d))) {
        char f[300], v[32];
        if (e->d_name[0] == '.') continue;
        snprintf(f, sizeof f, "/sys/class/backlight/%s/max_brightness",
                 e->d_name);
        int fd = open(f, O_RDONLY);
        if (fd < 0) continue;
        int n = read(fd, v, sizeof v - 1);
        close(fd);
        if (n <= 0) continue;
        v[n] = 0;
        long most = strtol(v, NULL, 10);
        snprintf(f, sizeof f, "/sys/class/backlight/%s/brightness",
                 e->d_name);
        snprintf(v, sizeof v, "%ld\n", most * 15 / 100 > 0 ? most * 15 / 100 : 1);
        fd = open(f, O_WRONLY);
        if (fd >= 0) { write(fd, v, strlen(v)); close(fd); }
    }
    if (d) closedir(d);
}

// verify a partition copy before using it
static int copy_check(const char* src, const char* dst) {
    static char a[65536], b[65536];
    int in = open(src, O_RDONLY), out = open(dst, O_RDWR);
    long total = 0, n;
    int ok = in >= 0 && out >= 0;
    while (ok && (n = read(in, a, sizeof a)) > 0) {
        ok = write(out, a, n) == n;
        total += n;
    }
    ok = ok && fsync(out) == 0;
    if (ok) { lseek(in, 0, SEEK_SET); lseek(out, 0, SEEK_SET); }
    while (ok && (n = read(in, a, sizeof a)) > 0) {
        long got = 0, m;
        while (got < n && (m = read(out, b + got, n - got)) > 0) got += m;
        ok = got == n && memcmp(a, b, n) == 0;
    }
    if (in >= 0) close(in);
    if (out >= 0) close(out);
    fprintf(stderr, "orbiter-os init: %s: %ld bytes %s\n", dst, total,
            ok ? "written and read back the same" : "NOT written right");
    return ok;
}

// RAM boot writes both slots without fastboot
static void write_boot(void) {
    char src[256];
    if (!arg("orbiter.writeboot", src, sizeof src)) return;
    part_labels();
    int ok = copy_check(src, "/dev/disk/by-partlabel/boot_a");
    ok = copy_check(src, "/dev/disk/by-partlabel/boot_b") && ok;
    sync();
    if (!ok) {
        fprintf(stderr, "orbiter-os init: boot not written; going on\n");
        return;
    }
    fprintf(stderr, "orbiter-os init: boot written; restarting\n");
    sleep(2);
    reboot(0x01234567);
}

// MMS: mmsd-tng lives on a session bus; its store and outbox in
// /var/lib/mmsd, which the phone app's view shares
static void mms_start(void) {
    static const char sock[] = "/run/dbus/session_bus_socket";
    if (access("/usr/bin/mmsdtng", X_OK)) return;
    char* env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
    if (access(sock, F_OK)
        && access("/etc/dbus-1/orbiter-session.conf", F_OK) == 0) {
        char* bus[] = { "/usr/bin/dbus-daemon",
                        "--config-file=/etc/dbus-1/orbiter-session.conf",
                        "--nofork", "--nopidfile", NULL };
        spawn(bus, env);
        for (int i = 0; i < 200 && access(sock, F_OK); i++) usleep(10000);
    }
    mkdir("/var/lib/mmsd", 0755);
    mkdir("/var/lib/mmsd/outbox", 0777);
    char* menv[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin",
                     "HOME=/var/lib/mmsd",
                     "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/dbus/session_bus_socket",
                     NULL };
    char* mms[] = { "/usr/bin/mmsdtng", "-d", NULL };
    spawn_log(mms, menv, "/var/log/mmsd.log");
}

// a phone's boot picture: bootcube, beside orbiter's binary, from
// the moment the root is there until orbiter takes the screen
// (devices stops it then, by /run/bootcube.pid)
static void boot_cube(const char* init) {
    char cube[600];
    size_t n = strlen(init);
    while (n > 0 && init[n - 1] != '/') n--;
    if (n == 0 || n + 9 > sizeof cube) return;
    memcpy(cube, init, n);
    strcpy(cube + n, "bootcube");
    if (access(cube, X_OK)) return;
    pid_t p = fork();
    if (p == 0) {
        // the cube alone runs in place: orbiter stays supervised
        static char iso[] = "SILVER_ISOLATE=0";
        env_add(iso);
        setsid();
        if (drop_root()) _exit(126);
        int log = open("/var/log/bootcube.log", O_WRONLY | O_CREAT | O_TRUNC,
                       0644);
        if (log >= 0) { dup2(log, 1); dup2(log, 2); close(log); }
        char* argv[] = { cube, NULL };
        execve(cube, argv, environ);
        _exit(127);
    }
    if (p < 0) return;
    char num[32];
    int k = snprintf(num, sizeof num, "%d\n", (int)p);
    int fd = open("/run/bootcube.pid", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { write(fd, num, k); close(fd); }
    // the shell (the user) removes it when it takes the screen
    chown("/run/bootcube.pid", g_uid, g_uid);
}

// start the modem stack in dependency order
static void modem_start(void) {
    char ph[64];
    if (!arg("orbiter.phone", ph, sizeof ph)) return;
    if (access("/usr/sbin/ModemManager", X_OK)) return;
    part_labels();
    bus_start();
    char* env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
    // the Alpine musl programs want their own libs; a glibc
    // program given this path loads musl's libc and dies
    char* menv[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin",
                     "LD_LIBRARY_PATH=/opt/imsd/lib", NULL };
    // Ubuntu rmtfs lacks FP6 modem_study
    char* fs[] = { "/opt/imsd/bin/rmtfs", "-r", "-P", "-s", NULL };
    char* tf[] = { "/opt/imsd/bin/tqftpserv", NULL };
    char** fenv = menv;
    if (access(fs[0], X_OK)) { fs[0] = (char*)"/usr/bin/rmtfs"; fenv = env; }
    char** tenv = menv;
    if (access(tf[0], X_OK)) { tf[0] = (char*)"/usr/bin/tqftpserv"; tenv = env; }
    char* mm[] = { "/usr/sbin/ModemManager", "--debug", NULL };
    spawn_log(fs, fenv, "/var/log/rmtfs.log");
    spawn_log(tf, tenv, "/var/log/tqftpserv.log");
    // udev marks the modem's network port
    char* udevd[] = { "/usr/lib/systemd/systemd-udevd", "--daemon", NULL };
    char* trig[] = { "/usr/bin/udevadm", "trigger", "--action=add", NULL };
    char* settle[] = { "/usr/bin/udevadm", "settle", "-t", "20", NULL };
    if (access(udevd[0], X_OK) == 0) {
        spawn(udevd, env);
        run(trig);
        run(settle);
    }
    char* prep[] = { "/usr/sbin/orbiter-modem-prepare", NULL };
    char* enable[] = { "/usr/sbin/orbiter-modem-prepare",
                       "--enable", NULL };
    if (access(prep[0], X_OK) == 0) run(prep);
    spawn_log(mm, env, "/var/log/ModemManager.log");
    mms_start();
    if (access(enable[0], X_OK) == 0)
        spawn_log(enable, env, "/var/log/modem-enable.log");
    // VoLTE: Catcrafts imsd, when the root carries it
    char* ims[] = { "/opt/imsd/bin/imsd-run", NULL };
    if (access(ims[0], X_OK) == 0)
        spawn_log(ims, env, "/var/log/imsd-run.log");
    fprintf(stderr, "orbiter-os init: started the modem's programs\n");
}

// Bluetooth: BlueZ on the system bus (orbiter's menu drives it)
static void bt_start(void) {
    char* bd[] = { "/usr/libexec/bluetooth/bluetoothd", "-n", NULL };
    if (access(bd[0], X_OK)) return;
    bus_start();
    char* env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
    mkdir("/var/lib/bluetooth", 0700);
    spawn_log(bd, env, "/var/log/bluetoothd.log");
    fprintf(stderr, "orbiter-os init: started bluetoothd\n");
}

#ifndef NOLIBC
static void append_line(const char* path, const char* line) {
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (fd < 0) return;
    write(fd, line, strlen(line));
    close(fd);
}

// a wired address: dhcpcd on the en* / eth* adapters (its config
// leaves Wi-Fi to iwd); its privilege drop needs an account
static void dhcp_start(void) {
    if (access("/usr/sbin/dhcpcd", X_OK)) return;
    if (!named_account("/etc/group", "dhcpcd"))
        append_line("/etc/group", "dhcpcd:x:998:\n");
    if (!named_account("/etc/passwd", "dhcpcd"))
        append_line("/etc/passwd", "dhcpcd:x:998:998:dhcpcd privsep:"
            "/var/lib/dhcpcd:/usr/sbin/nologin\n");
    mkdir("/var/lib", 0755);
    mkdir("/var/lib/dhcpcd", 0755);
    mkdir("/run/dhcpcd", 0755);
    char* env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
    char* d[] = { "/usr/sbin/dhcpcd", "--nobackground", "--quiet", NULL };
    spawn(d, env);
    fprintf(stderr, "orbiter-os init: started dhcpcd\n");
}

// ssh: how the desktop reaches this machine. Keys only, never a
// password; its host keys made once; the fleet's key trusted when
// the install put it there
static void sshd_start(void) {
    if (access("/usr/sbin/sshd", X_OK)) return;
    if (!named_account("/etc/passwd", "sshd"))
        append_line("/etc/passwd", "sshd:x:997:65534:sshd privsep:"
            "/run/sshd:/usr/sbin/nologin\n");
    mkdir("/etc/ssh", 0755);
    mkdir("/run/sshd", 0755);
    char* keys[] = { "/usr/bin/ssh-keygen", "-A", NULL };
    run(keys);
    // sshd takes root's keys only from a folder root owns (the card
    // is made by the PC's user, so its files are that user's)
    chown("/root", 0, 0);
    chown("/root/.ssh", 0, 0);
    chown("/root/.ssh/authorized_keys", 0, 0);
    if (access("/etc/ssh/sshd_config", F_OK)) {
        append_line("/etc/ssh/sshd_config",
            "PasswordAuthentication no\n"
            "KbdInteractiveAuthentication no\n"
            "PermitRootLogin prohibit-password\n"
            "PubkeyAuthentication yes\n"
            "AuthorizedKeysFile .ssh/authorized_keys\n"
            "Subsystem sftp internal-sftp\n");
        if (access("/etc/ssh/fleet_ca.pub", F_OK) == 0)
            append_line("/etc/ssh/sshd_config",
                "TrustedUserCAKeys /etc/ssh/fleet_ca.pub\n");
    }
    char* env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
    char* d[] = { "/usr/sbin/sshd", "-D", "-e", NULL };
    spawn(d, env);
    fprintf(stderr, "orbiter-os init: started sshd\n");
}

// Wi-Fi: the system bus, then iwd on it (orbiter drives it);
// install is the folder orbiter.init's binary is under
// the loopback interface, else nothing binds 127.0.0.1
static void if_up(const char* name) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return;
    struct ifreq r = { 0 };
    snprintf(r.ifr_name, sizeof r.ifr_name, "%s", name);
    if (ioctl(s, SIOCGIFFLAGS, &r) == 0) {
        r.ifr_flags |= IFF_UP | IFF_RUNNING;
        ioctl(s, SIOCSIFFLAGS, &r);
    }
    close(s);
}

static void lo_up(void) { if_up("lo"); }

// wired up: link-local IPv6 reaches ssh with no DHCP
static void wired_up(void) {
    DIR* d = opendir("/sys/class/net");
    struct dirent* e;
    while (d && (e = readdir(d))) {
        const char* n = e->d_name;
        if (!strncmp(n, "eth", 3) || !strncmp(n, "en", 2)) if_up(n);
    }
    if (d) closedir(d);
}

static void net_start(const char* init) {
    lo_up();
    wired_up();
    const char* b = strstr(init, "/build/");
    char iwd[600], lib[600], state[640];
    if (!b) return;
    snprintf(iwd, sizeof iwd, "%.*s/libexec/iwd", (int)(b - init), init);
    if (access(iwd, X_OK)) return;
    // iwd's crypto comes through the kernel's socket interface
    char* crypto[] = { MODPROBE, "-q", "-a", "algif_hash", "algif_skcipher",
                       "cmac", "md4", "pkcs8_key_parser", NULL };
    run(crypto);
    bus_start();
    // remembered networks: <install>/var/lib/iwd
    snprintf(lib, sizeof lib, "%.*s/var", (int)(b - init), init);
    mkdir(lib, 0755);
    snprintf(state, sizeof state, "%s/lib", lib);
    mkdir(state, 0755);
    snprintf(state, sizeof state, "%s/lib/iwd", lib);
    mkdir(state, 0700);
    // iwd reads them there, not where it was built (another
    // machine's folder: a device's iwd was built on the PC)
    static char sd[680];
    snprintf(sd, sizeof sd, "STATE_DIRECTORY=%s", state);
    char* env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin",
                    "DBUS_SYSTEM_BUS_ADDRESS=unix:path=/run/dbus/system_bus_socket",
                    sd, NULL };
    char* w[] = { iwd, NULL };
    spawn(w, env);
    fprintf(stderr, "orbiter-os init: started the system bus and iwd\n");
    dhcp_start();
    sshd_start();
}

// the session bus: apps' tray icons register with orbiter on it
static void session_start(void) {
    static const char sock[] = "/run/dbus/session_bus_socket";
    if (access("/usr/bin/dbus-daemon", X_OK)) return;
    // the phone's MMS start may have made it already
    if (access(sock, F_OK) == 0) {
        setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/run/dbus/session_bus_socket", 1);
        return;
    }
    machine_id();
    mkdir("/run/dbus", 0755);
    char* env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL };
    char* bus[] = { "/usr/bin/dbus-daemon",
                    "--config-file=/etc/dbus-1/orbiter-session.conf",
                    "--nofork", "--nopidfile", NULL };
    spawn(bus, env);
    for (int i = 0; i < 200 && access(sock, F_OK); i++) usleep(10000);
    setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/run/dbus/session_bus_socket", 1);
    fprintf(stderr, "orbiter-os init: started the session bus\n");
}
#else
static void net_start(const char* init) {}
static void session_start(void) {}
#endif

// bash on the phone's second USB port, to look in and set it up;
// started again whenever it ends
static void phone_shell(void) {
    if (access("/dev/ttyGS1", F_OK)) return;
    if (fork() != 0) return;
    for (;;) {
        pid_t s = fork();
        if (s == 0) {
            setsid();
            int t = open("/dev/ttyGS1", O_RDWR);
            if (t < 0) _exit(1);
            ioctl(t, TIOCSCTTY, 0);
            dup2(t, 0);
            dup2(t, 1);
            dup2(t, 2);
            if (t > 2) close(t);
            char* sh[] = { "/bin/bash", "-l", NULL };
            execve(sh[0], sh, environ);
            _exit(127);
        }
        if (s > 0) waitpid(s, NULL, 0);
        sleep(1);
    }
}

// orbiter starts in silver's folder: orbiter.init up to /install/
static void work_folder(const char* init) {
    static const char key[] = "/install/";
    char dir[600];
    for (int i = 0; init[i] && i < (int)sizeof dir - 1; i++) {
        int k = 0;
        while (key[k] && init[i + k] == key[k]) k++;
        if (key[k]) continue;
        for (int j = 0; j < i; j++) dir[j] = init[j];
        dir[i > 0 ? i : 1] = 0;
        if (i == 0) dir[0] = '/';
        if (chdir(dir)) fprintf(stderr, "orbiter-os init: cannot enter %s\n", dir);
        return;
    }
}

// a kernel built away from Linux (a Mac has no depmod) ships
// no module map: it is made once, here, before any modprobe
static void module_map(void) {
    char rel[128] = {0};
    int f = open("/proc/sys/kernel/osrelease", O_RDONLY);
    if (f < 0) return;
    int n = read(f, rel, sizeof rel - 1);
    close(f);
    while (n > 0 && (rel[n - 1] == '\n' || rel[n - 1] == ' '))
        rel[--n] = 0;
    if (n <= 0) return;
    char dep[256];
    snprintf(dep, sizeof dep, "/lib/modules/%s/modules.dep", rel);
    if (access(dep, R_OK) == 0) return;
    fprintf(stderr, "orbiter-os init: making the module map\n");
    char* dm[] = { "/usr/sbin/depmod", "-a", rel, NULL };
    run(dm);
}

// orbiter.modules=a,b:k=v: modprobe a, then b with k=v
static void load_modules(void) {
    char list[1024];
    if (!arg("orbiter.modules", list, sizeof list)) return;
    for (char* name = strtok(list, ","); name; name = strtok(NULL, ",")) {
        char* params = strchr(name, ':');
        if (params) *params++ = 0;
        char* argv[10] = { MODPROBE };
        int k = phone_args(argv, 1);
        argv[k++] = name;
        argv[k++] = params;
        argv[k] = NULL;
        run(argv);
    }
    // nvidia has no udev here: its nodes, major 195
    if (access("/proc/driver/nvidia", F_OK) == 0) {
        mknod("/dev/nvidiactl", S_IFCHR | 0666, makedev(195, 255));
        mknod("/dev/nvidia-modeset", S_IFCHR | 0666, makedev(195, 254));
        DIR* g = opendir("/proc/driver/nvidia/gpus");
        struct dirent* e;
        int n = 0;
        while (g && (e = readdir(g)))
            if (e->d_name[0] != '.') {
                char node[32];
                snprintf(node, sizeof node, "/dev/nvidia%d", n);
                mknod(node, S_IFCHR | 0666, makedev(195, n++));
            }
        if (g) closedir(g);
        // TEMP trace: can each nvidia node be opened
        const char* nodes[] = { "/dev/nvidiactl", "/dev/nvidia0", "/dev/nvidia-modeset" };
        for (int i = 0; i < 3; i++) {
            int t = open(nodes[i], O_RDWR);
            fprintf(stderr, "init: open %s -> %s\n", nodes[i], t >= 0 ? "ok" : strerror(errno));
            if (t >= 0) close(t);
        }
        fprintf(stderr, "init: nvidia gpus %d\n", n);
    }
}

#ifndef NOLIBC
// name=value into environ, in place of the key when it is there
static void env_set(char* kv) {
    size_t n = strcspn(kv, "=");
    for (int i = 0; environ && environ[i]; i++)
        if (!strncmp(environ[i], kv, n) && environ[i][n] == '=') {
            environ[i] = kv;
            return;
        }
    env_add(kv);
}

// a 'key: value' line of an agi text, its quotes off
static int agi_value(const char* text, const char* key, char* out,
                     size_t cap) {
    size_t n = strlen(key);
    const char* p = text;
    while (p && *p) {
        if (!strncmp(p, key, n) && p[n] == ':') {
            p += n + 1;
            while (*p == ' ') p++;
            char q = (*p == '\'' || *p == '"') ? *p++ : 0;
            size_t m = 0;
            while (p[m] && p[m] != '\n'
                   && (q ? p[m] != q : p[m] != ' '))
                m++;
            if (m >= cap) m = cap - 1;
            memcpy(out, p, m);
            out[m] = 0;
            return 1;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
    return 0;
}

// the installer's settings: the user's name and password hash
static void user_read(void) {
    char text[4096];
    int fd = open("/var/lib/orbiter/install.agi", O_RDONLY);
    if (fd < 0) return;
    ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0) return;
    text[n] = 0;
    if (!agi_value(text, "user", g_user, sizeof g_user)) return;
    agi_value(text, "password", g_hash, sizeof g_hash);
    g_uid = 1000;
}

// the account: passwd, group, shadow, a home, a runtime folder
static void user_make(void) {
    if (!g_uid) return;
    char line[800];
    if (!named_account("/etc/passwd", g_user)) {
        snprintf(line, sizeof line,
                 "%s:x:%u:%u:%s:/home/%s:/bin/bash\n",
                 g_user, g_uid, g_uid, g_user, g_user);
        append_line("/etc/passwd", line);
    }
    if (!named_account("/etc/group", g_user)) {
        snprintf(line, sizeof line, "%s:x:%u:\n", g_user, g_uid);
        append_line("/etc/group", line);
    }
    if (!named_account("/etc/shadow", g_user)) {
        int fd = open("/etc/shadow", O_WRONLY | O_CREAT | O_APPEND,
                      0640);
        if (fd >= 0) {
            long day = (long)(time(NULL) / 86400);
            // no password: '*', since sshd takes '!' as locked
            snprintf(line, sizeof line, "%s:%s:%ld:0:99999:7:::\n",
                     g_user, g_hash[0] ? g_hash : "*", day);
            write(fd, line, strlen(line));
            close(fd);
        }
    }
    static char home[80], user[80], logname[80], rt[80];
    snprintf(home, sizeof home, "HOME=/home/%s", g_user);
    mkdir("/home", 0755);
    mkdir(home + 5, 0700);
    chown(home + 5, g_uid, g_uid);
    snprintf(rt, sizeof rt, "XDG_RUNTIME_DIR=/run/user/%u", g_uid);
    mkdir("/run/user", 0755);
    mkdir(rt + 16, 0700);
    chown(rt + 16, g_uid, g_uid);
    snprintf(user, sizeof user, "USER=%s", g_user);
    snprintf(logname, sizeof logname, "LOGNAME=%s", g_user);
    env_set(home);
    env_set(user);
    env_set(logname);
    env_set(rt);
    fprintf(stderr, "orbiter-os init: the user is %s (%u)\n", g_user,
            g_uid);
}

// a folder's nodes handed to the user (devtmpfs makes them root's)
static void chown_tree(const char* dir) {
    chown(dir, g_uid, g_uid);
    DIR* d = opendir(dir);
    struct dirent* e;
    char at[300];
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(at, sizeof at, "%s/%s", dir, e->d_name);
        chown(at, g_uid, g_uid);
    }
    if (d) closedir(d);
}

// what the shell opens: the screen, input, sound, the gpu, power
static void user_devices(void) {
    if (!g_uid) return;
    chown_tree("/dev/dri");
    chown_tree("/dev/input");
    chown_tree("/dev/snd");
    DIR* d = opendir("/dev");
    struct dirent* e;
    char at[300];
    while (d && (e = readdir(d))) {
        // cameras (hyperspace reads them as the user) too
        if (strncmp(e->d_name, "nvidia", 6)
            && strncmp(e->d_name, "video", 5)
            && strncmp(e->d_name, "fb", 2) && strcmp(e->d_name, "kfd")
            && strcmp(e->d_name, "uinput"))
            continue;
        snprintf(at, sizeof at, "/dev/%s", e->d_name);
        chown(at, g_uid, g_uid);
    }
    if (d) closedir(d);
    chown("/sys/power/state", g_uid, g_uid);
    chown("/sys/power/wakeup_count", g_uid, g_uid);
    d = opendir("/sys/class/backlight");
    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(at, sizeof at, "/sys/class/backlight/%s/brightness",
                 e->d_name);
        chown(at, g_uid, g_uid);
    }
    if (d) closedir(d);
}

// the process becomes the user (nothing after it is root's)
static int drop_root(void) {
    if (!g_uid) return 0;
    setgroups(0, NULL);
    return setgid(g_uid) || setuid(g_uid);
}

static volatile sig_atomic_t g_asked;
static void on_power(int sig) { g_asked = sig; }

// orbiter as the user; pid 1 stays: it reaps, SIGINT restarts the
// machine and SIGUSR2 powers it off (busybox init's signals)
static void run_shell(const char* init, char* const argv[]) {
    if (!g_uid) {
        execve(init, argv, environ);
        die("cannot run", init);
    }
    struct sigaction sa = { .sa_handler = on_power };
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);
    for (;;) {
        pid_t p = fork();
        if (p == 0) {
            if (drop_root()) _exit(126);
            execve(init, argv, environ);
            _exit(127);
        }
        int st = 0;
        pid_t w = 0;
        while (!g_asked && w != p) {
            w = waitpid(-1, &st, 0);
            if (w < 0 && errno == ECHILD) break;
        }
        if (g_asked) {
            sync();
            reboot(g_asked == SIGINT ? RB_AUTOBOOT : RB_POWER_OFF);
        }
        fprintf(stderr, "orbiter-os init: %s ended (%d); again in 2 s\n",
            init, st);
        sleep(2);
    }
}

// no shell (orbiter.shell=none, an embedded board): pid 1 reaps
// what the services leave and keeps the power signals
static void run_none(void) {
    struct sigaction sa = { .sa_handler = on_power };
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);
    for (;;) {
        if (g_asked) {
            sync();
            reboot(g_asked == SIGINT ? RB_AUTOBOOT : RB_POWER_OFF);
        }
        if (waitpid(-1, NULL, 0) < 0 && errno == ECHILD) pause();
    }
}
#else
static void run_none(void) { for (;;) pause(); }
static void user_read(void) {}
static void user_make(void) {}
static void user_devices(void) {}
static int drop_root(void) { return 0; }
static void run_shell(const char* init, char* const argv[]) {
    execve(init, argv, environ);
    die("cannot run", init);
}
#endif

// the services left enabled, started by the service command as
// the user (it keeps and runs them; the shell only reads them)
static void services_start(const char* init) {
    char sv[600];
    const char* b = strstr(init, "/build/");
    if (!b || (size_t)(b - init) + 13 > sizeof sv) return;
    memcpy(sv, init, (size_t)(b - init));
    strcpy(sv + (b - init), "/bin/service");
    if (access(sv, X_OK)) return;
    pid_t p = fork();
    if (p == 0) {
        setsid();
        if (drop_root()) _exit(126);
        char* argv[] = { sv, (char*)"--start-enabled", NULL };
        execve(sv, argv, environ);
        _exit(127);
    }
}

int main(void) {
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    // nothing on the screen: die() alone opens the console
    int nul = open("/dev/null", O_RDWR);
    if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }

    int cf = open("/proc/cmdline", O_RDONLY);
    if (cf >= 0) {
        ssize_t n = read(cf, cmdline, sizeof cmdline - 1);
        cmdline[n > 0 ? n : 0] = 0;
        close(cf);
    }
    // no screen: the log goes to the card, init's lines in it
    char phone[64];
    if (arg("orbiter.gadget", phone, sizeof phone)) {
        boot_log();
        int km = open("/dev/kmsg", O_WRONLY);
        if (km >= 0) { dup2(km, 1); dup2(km, 2); close(km); }
    }
    // a phone: its boot modules, then the USB log port
    if (arg("orbiter.phone", phone, sizeof phone)) {
        static char mobile[96];
        snprintf(mobile, sizeof mobile, "SILVER_MOBILE=%s", phone);
        env_add(mobile);
        phone_ramdisk();
        phone_gadget(phone);
    }
    // a board with a USB device port (a Pi 5): the same two ports
    else if (arg("orbiter.gadget", phone, sizeof phone))
        phone_gadget(phone);
    char uuid_s[64], dir[256], init[512], image[512];
    // in a Windows partition: the system is an ext4 image in it
    int in_ntfs = arg("orbiter.image", image, sizeof image) != NULL;
    if (!in_ntfs && !arg("orbiter.uuid", uuid_s, sizeof uuid_s))
        die("no orbiter.uuid", NULL);
    if (!arg("orbiter.root", dir, sizeof dir))
        strcpy(dir, in_ntfs ? "/" : "/orbiter-os");
    if (!arg("orbiter.init", init, sizeof init)) die("no orbiter.init", NULL);

    // the nvme drive appears a moment after boot: 10 s
    char dev[128];
    int found = 0;
    mkdir("/mnt", 0755);
    if (in_ntfs) {
        char ser_s[64];
        unsigned long long ser;
        if (!arg("orbiter.ntfs", ser_s, sizeof ser_s) || !parse_serial(ser_s, &ser))
            die("no orbiter.ntfs serial", NULL);
        for (int i = 0; i < 100 && !found; i++) {
            found = find_ntfs(ser, dev, sizeof dev);
            if (!found) usleep(100000);
        }
        if (!found) die("no NTFS partition with serial", ser_s);
        int kf = open("/lib/ntfs3.ko", O_RDONLY);
        if (kf >= 0) { load_module(kf); close(kf); }
        mkdir("/host", 0755);
        if (mount(dev, "/host", "ntfs3", 0, NULL))
            die("cannot mount (Windows left it in use? shut it down fully)", dev);
        char file[1024], loop[64];
        snprintf(file, sizeof file, "/host%s", image);
        if (!loop_attach(file, loop, sizeof loop)) die("cannot attach", file);
        if (mount(loop, "/mnt", "ext4", 0, NULL)) die("cannot mount", file);
    } else {
        unsigned char uuid[16];
        if (!parse_uuid(uuid_s, uuid)) die("bad uuid", uuid_s);
        for (int i = 0; i < 100 && !found; i++) {
            found = find_uuid(uuid, dev, sizeof dev);
            if (!found) usleep(100000);
        }
        if (!found) die("no partition with uuid", uuid_s);
        if (mount(dev, "/mnt", "ext4", 0, NULL)) die("cannot mount", dev);
    }
    // the relative /orbiter-os link resolves inside /mnt
    char full[1024], real[4096];
    snprintf(full, sizeof full, "/mnt%s", dir);
    if (!realpath(full, real)) die("no folder", full);

    mkdir("/newroot", 0755);
    if (mount(real, "/newroot", NULL, MS_BIND, NULL)) die("cannot bind", real);
    mount("/dev", "/newroot/dev", NULL, MS_MOVE, NULL);
    mount("/proc", "/newroot/proc", NULL, MS_MOVE, NULL);
    mount("/sys", "/newroot/sys", NULL, MS_MOVE, NULL);
    // the Windows partition stays reachable, under the image's /host
    if (in_ntfs) {
        mkdir("/newroot/host", 0755);
        mount("/host", "/newroot/host", NULL, MS_MOVE, NULL);
    }
    // scratch stays in memory, not in the project tree
    mount("tmpfs", "/newroot/tmp", "tmpfs", 0, NULL);
    mount("tmpfs", "/newroot/run", "tmpfs", 0, NULL);
    mkdir("/newroot/run/lock", 01777);

    // the switch_root move: rootfs cannot be pivoted
    if (chdir("/newroot")) die("cannot enter", real);
    if (mount(".", "/", NULL, MS_MOVE, NULL)) die("cannot move root", real);
    if (chroot(".") || chdir("/")) die("cannot chroot", real);
    save_logs();
    // wayland's keymaps and buffers are files in /dev/shm
    mkdir("/dev/shm", 01777);
    mount("tmpfs", "/dev/shm", "tmpfs", 0, "mode=1777");
    // consoles are ptys; the framebuffer console leaves the screen
    // (both were orbiter's as pid 1; it runs as the user now)
    mkdir("/dev/pts", 0755);
    mount("devpts", "/dev/pts", "devpts", 0, "mode=620,ptmxmode=666");
    // udev's links, which programs name (httpd logs to /dev/stderr)
    symlink("/proc/self/fd", "/dev/fd");
    symlink("/proc/self/fd/0", "/dev/stdin");
    symlink("/proc/self/fd/1", "/dev/stdout");
    symlink("/proc/self/fd/2", "/dev/stderr");
#ifndef NOLIBC
    // the computer's name, as the install wrote it
    char nm[65] = { 0 };
    int hf = open("/etc/hostname", O_RDONLY);
    if (hf >= 0) {
        ssize_t k = read(hf, nm, sizeof nm - 1);
        close(hf);
        while (k > 0 && (nm[k - 1] == '\n' || nm[k - 1] == ' ')) k--;
        if (k > 0) sethostname(nm, k);
    }
#endif
    fbcon_bind(0);
    // after the switch: firmware loads from the folder
    // the kernel's own driver requests: our modprobe's place
    int kp = open("/proc/sys/kernel/modprobe", O_WRONLY);
    if (kp >= 0) { write(kp, MODPROBE, strlen(MODPROBE)); close(kp); }
    // ping as the user: any group may open an echo socket
    int pg = open("/proc/sys/net/ipv4/ping_group_range", O_WRONLY);
    if (pg >= 0) { write(pg, "0 2147483647", 12); close(pg); }
    user_read();
    phone_find();
    phone_early();
    module_map();
    // the gpu driver before everything else: the boot picture
    // shows while the hardware passes run
    load_modules();
    user_make();
    user_devices();
    boot_cube(init);
    hotplug(uevents());
    load_hardware();
    // devices made by the first pass's drivers (usb hid devices)
    load_hardware();
    // evdev matches no device id, so the passes never load it, and
    // without it no input device has an event node to read
    char* ev[] = { MODPROBE, "-q", "evdev", NULL };
    run(ev);
    // a phone's root grows to its whole partition (the install writes
    // it just big enough); nothing to do once it fills it. never a
    // PC's: there the root is a folder in someone's partition
    char ph[64];
    if (!in_ntfs && arg("orbiter.phone", ph, sizeof ph) && dev[0]
        && access("/usr/sbin/resize2fs", X_OK) == 0) {
        char* rs[] = { "/usr/sbin/resize2fs", dev, NULL };
        run(rs);
    }
    write_boot();
    phone_dim();
    swap_on();
    // the input and sound nodes the passes made
    user_devices();
    net_start(init);
    modem_start();
    bt_start();
    session_start();
    phone_shell();
    services_start(init);

    // orbiter.args=--install,true: init's arguments, by comma
    char args[1024];
    char* argv[34] = { init };
    int argc = 1;
    if (arg("orbiter.args", args, sizeof args))
        for (char* w = strtok(args, ","); w && argc < 33; w = strtok(NULL, ","))
            argv[argc++] = w;
    argv[argc] = NULL;
    work_folder(init);
    char shell[16];
    if (arg("orbiter.shell", shell, sizeof shell)
        && strcmp(shell, "none") == 0) run_none();
    run_shell(init, argv);
    return 1;
}

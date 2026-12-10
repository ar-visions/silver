// service: silver's services, run and kept by this alone; orbiter
// only reads their state (the files under state_dir / run_dir)
//   service --status-all
//   service <name> start | stop | restart | status
//   service --start-enabled     (what boot and login run)
// a service is a module whose export says daemon: ['<line>'] (a
// program) or serves: ['<args>'] (its app, with no window).
//   service <name> enable | disable  (the switch alone)
//   service <name> run | end         (now alone, the switch kept)
// start and stop are kept: an enabled service starts at boot. A
// provider (its export says provides:) runs only while an app
// senses it: never at boot, and it ends itself with no one left
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

static char install[PATH_MAX];
// the last record line_of read gives to apps that sense it
static int line_sensed;

// silver's install: beside this program, else SILVER_INSTALL, else
// where orbiter-os keeps it
static int find_install(void) {
    char self[PATH_MAX], probe[PATH_MAX + 16];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = 0;
        char* s = strrchr(self, '/');
        if (s) *s = 0;
        s = strrchr(self, '/');
        if (s) *s = 0;
        snprintf(probe, sizeof(probe), "%s/export", self);
        if (access(probe, R_OK) == 0) {
            snprintf(install, sizeof(install), "%s", self);
            return 1;
        }
    }
    const char* e = getenv("SILVER_INSTALL");
    const char* tries[] = { e, "/src/silver/install", NULL };
    for (int i = 0; i < 2; i++) {
        if (!tries[i] || !*tries[i]) continue;
        snprintf(probe, sizeof(probe), "%s/export", tries[i]);
        if (access(probe, R_OK) == 0) {
            snprintf(install, sizeof(install), "%s", tries[i]);
            return 1;
        }
    }
    return 0;
}

static void mkdirs(const char* p) {
    char b[PATH_MAX];
    snprintf(b, sizeof(b), "%s", p);
    for (char* s = b + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(b, 0755); *s = '/'; }
    mkdir(b, 0755);
}

// which are enabled: kept across boots
static void state_dir(char* out, size_t n) {
    const char* x = getenv("XDG_STATE_HOME");
    const char* h = getenv("HOME");
    if (x && *x) snprintf(out, n, "%s/services", x);
    else snprintf(out, n, "%s/.local/state/services", (h && *h) ? h : "/tmp");
    mkdirs(out);
}

// their pids: this boot's
static void run_dir(char* out, size_t n) {
    // over ssh it may be unset: the session's folder all the same
    const char* r = getenv("XDG_RUNTIME_DIR");
    char ur[64];
    snprintf(ur, sizeof(ur), "/run/user/%d", (int)getuid());
    if (r && *r) snprintf(out, n, "%s/services", r);
    else if (access(ur, W_OK) == 0) snprintf(out, n, "%s/services", ur);
    else snprintf(out, n, "/tmp/services-%d", (int)getuid());
    mkdirs(out);
}

// the value inside ['...'] after a key at a line's start
static int agi_word(const char* txt, const char* key, char* out, size_t n) {
    size_t kl = strlen(key);
    for (const char* l = txt; l && *l; ) {
        if (strncmp(l, key, kl) == 0) {
            const char* q = strchr(l + kl, '\'');
            const char* eol = strchr(l, '\n');
            if (q && (!eol || q < eol)) {
                const char* e = strchr(q + 1, '\'');
                if (e && (!eol || e < eol)) {
                    size_t m = (size_t)(e - q - 1);
                    if (m >= n) m = n - 1;
                    memcpy(out, q + 1, m);
                    out[m] = 0;
                    return 1;
                }
            }
        }
        l = strchr(l, '\n');
        if (l) l++;
    }
    return 0;
}

static char* load(const char* p) {
    FILE* f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    size_t r = fread(b, 1, (size_t)n, f);
    b[r] = 0;
    fclose(f);
    return b;
}

// a service's command line, by its name; 0 when it is none
static int line_of(const char* name, char* out, size_t n) {
    char dir[PATH_MAX + 8];
    snprintf(dir, sizeof(dir), "%s/export", install);
    DIR* d = opendir(dir);
    if (!d) return 0;
    struct dirent* e;
    int found = 0;
    while (!found && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".agi")) continue;
        // silver-module.agi (another owner's keeps its whole stem)
        const char* stem = strncmp(e->d_name, "silver-", 7) ? e->d_name
                         : e->d_name + 7;
        size_t sl = strlen(stem) - 4;
        if (sl != strlen(name) || strncmp(stem, name, sl)) continue;
        char p[PATH_MAX * 2];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        char* t = load(p);
        if (!t) continue;
        char w[1024];
        line_sensed = agi_word(t, "provides:", w, sizeof(w));
        if (agi_word(t, "daemon:", w, sizeof(w))) {
            snprintf(out, n, "%s", w);
            found = 1;
        } else if (agi_word(t, "serves:", w, sizeof(w))) {
            snprintf(out, n, "%s/build/%s --trinity.text_mode true %s",
                     install, name, w);
            found = 1;
        }
        free(t);
    }
    closedir(d);
    return found;
}

// every service's name, in the export folder's order
static int names(char out[][128], int cap) {
    char dir[PATH_MAX + 8];
    snprintf(dir, sizeof(dir), "%s/export", install);
    DIR* d = opendir(dir);
    if (!d) return 0;
    struct dirent* e;
    int k = 0;
    while (k < cap && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".agi")) continue;
        const char* stem = strncmp(e->d_name, "silver-", 7) ? e->d_name
                         : e->d_name + 7;
        size_t sl = strlen(stem) - 4;
        if (sl >= 128) continue;
        char nm[128], ln[2048];
        memcpy(nm, stem, sl);
        nm[sl] = 0;
        if (!line_of(nm, ln, sizeof(ln))) continue;
        snprintf(out[k++], 128, "%s", nm);
    }
    closedir(d);
    return k;
}

static void pid_path(const char* name, char* out, size_t n) {
    char r[PATH_MAX];
    run_dir(r, sizeof(r));
    snprintf(out, n, "%s/%s.pid", r, name);
}

// its pid while it runs, else 0
static pid_t running(const char* name) {
    char p[PATH_MAX + 160];
    pid_path(name, p, sizeof(p));
    FILE* f = fopen(p, "r");
    if (!f) return 0;
    long v = 0;
    if (fscanf(f, "%ld", &v) != 1) v = 0;
    fclose(f);
    if (v <= 0) return 0;
    if (kill((pid_t)v, 0) != 0 && errno == ESRCH) return 0;
    // a zombie or a reused pid of another program is not it
    char st[64], b[256];
    snprintf(st, sizeof(st), "/proc/%ld/stat", v);
    FILE* s = fopen(st, "r");
    if (!s) return 0;
    char* got = fgets(b, sizeof(b), s);
    fclose(s);
    char* rp = got ? strrchr(b, ')') : NULL;
    if (!rp || rp[2] == 'Z') return 0;
    return (pid_t)v;
}

static int enabled(const char* name) {
    char d[PATH_MAX], p[PATH_MAX + 16];
    state_dir(d, sizeof(d));
    snprintf(p, sizeof(p), "%s/enabled", d);
    char* t = load(p);
    if (!t) return 0;
    int on = 0;
    for (char* l = strtok(t, "\n"); l && !on; l = strtok(NULL, "\n"))
        if (!strcmp(l, name)) on = 1;
    free(t);
    return on;
}

// the enabled list with name in or out
static void enable(const char* name, int on) {
    char d[PATH_MAX], p[PATH_MAX + 16], q[PATH_MAX + 32];
    state_dir(d, sizeof(d));
    snprintf(p, sizeof(p), "%s/enabled", d);
    snprintf(q, sizeof(q), "%s/enabled.new", d);
    char* t = load(p);
    FILE* f = fopen(q, "w");
    if (!f) { free(t); return; }
    if (t)
        for (char* l = strtok(t, "\n"); l; l = strtok(NULL, "\n"))
            if (*l && strcmp(l, name)) fprintf(f, "%s\n", l);
    if (on) fprintf(f, "%s\n", name);
    fclose(f);
    free(t);
    rename(q, p);
}

static int start(const char* name) {
    char ln[2048];
    if (!line_of(name, ln, sizeof(ln))) {
        fprintf(stderr, "%s: unrecognized service\n", name);
        return 4;
    }
    if (running(name)) return 0;
    int sensed = line_sensed;
    char lg[PATH_MAX + 160], tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s/tmp", install);
    mkdirs(tmp);
    snprintf(lg, sizeof(lg), "%s/%s.log", tmp, name);
    pid_t c = fork();
    if (c < 0) return 1;
    if (c == 0) {
        // its own session: no terminal, and stop takes its group
        setsid();
        int fd = open(lg, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) dup2(nul, 0);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); }
        const char* h = getenv("HOME");
        if (h && chdir(h) != 0) {}
        char path[8192];
        const char* op = getenv("PATH");
        snprintf(path, sizeof(path), "%s/bin:%s", install,
                 op ? op : "/usr/bin:/bin");
        setenv("PATH", path, 1);
        setenv("SILVER_NO_RELOAD", "1", 1);
        // its socket where the session's apps look for it
        const char* xr = getenv("XDG_RUNTIME_DIR");
        char ur[64];
        snprintf(ur, sizeof(ur), "/run/user/%d", (int)getuid());
        if ((!xr || !*xr) && access(ur, W_OK) == 0)
            setenv("XDG_RUNTIME_DIR", ur, 1);
        // a provider: it ends itself once no app senses it
        if (sensed) setenv("SILVER_SENSED", "1", 1);
        char cmd[2200];
        snprintf(cmd, sizeof(cmd), "exec %s", ln);
        execl("/bin/sh", "sh", "-c", cmd, (char*)NULL);
        _exit(127);
    }
    char p[PATH_MAX + 160];
    pid_path(name, p, sizeof(p));
    FILE* f = fopen(p, "w");
    if (f) { fprintf(f, "%d\n", (int)c); fclose(f); }
    // one that ends at once failed: its log says why
    struct timespec ts = { 0, 300000000 };
    nanosleep(&ts, NULL);
    if (waitpid(c, NULL, WNOHANG) == c || !running(name)) {
        fprintf(stderr, "%s: ended at its start, see %s\n", name, lg);
        unlink(p);
        return 1;
    }
    return 0;
}

static int stop(const char* name) {
    pid_t pid = running(name);
    char p[PATH_MAX + 160];
    pid_path(name, p, sizeof(p));
    if (!pid) { unlink(p); return 0; }
    kill(-pid, SIGTERM);
    for (int i = 0; i < 50 && running(name); i++) {
        struct timespec ts = { 0, 100000000 };
        nanosleep(&ts, NULL);
    }
    if (running(name)) kill(-pid, SIGKILL);
    unlink(p);
    return 0;
}

static int usage(void) {
    fprintf(stderr, "usage: service --status-all\n"
                    "       service <name> start|stop|restart|status\n"
                    "       service <name> enable|disable|run|end\n"
                    "       service --start-enabled\n");
    return 1;
}

int main(int argc, char** argv) {
    if (!find_install()) {
        fprintf(stderr, "service: no silver install found\n");
        return 1;
    }
    static char all[256][128];
    if (argc == 2 && !strcmp(argv[1], "--status-all")) {
        int k = names(all, 256);
        for (int i = 0; i < k; i++)
            printf(" [ %c ]  %s%s\n", running(all[i]) ? '+' : '-', all[i],
                   enabled(all[i]) ? "  (enabled)" : "");
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--start-enabled")) {
        int k = names(all, 256), bad = 0;
        char ln[2048];
        for (int i = 0; i < k; i++) {
            // a provider waits for an app that senses it
            if (!enabled(all[i]) || !line_of(all[i], ln, sizeof(ln))
                || line_sensed) continue;
            if (start(all[i]) != 0) bad = 1;
        }
        return bad;
    }
    if (argc != 3) return usage();
    const char* nm = argv[1];
    const char* vb = argv[2];
    char ln[2048];
    if (!line_of(nm, ln, sizeof(ln))) {
        fprintf(stderr, "%s: unrecognized service\n", nm);
        return 4;
    }
    // a provider switched on runs once an app senses it
    if (!strcmp(vb, "start")) {
        enable(nm, 1);
        return line_sensed ? 0 : start(nm);
    }
    if (!strcmp(vb, "stop")) {
        enable(nm, 0);
        return stop(nm);
    }
    if (!strcmp(vb, "enable") || !strcmp(vb, "disable")) {
        enable(nm, vb[0] == 'e');
        return 0;
    }
    if (!strcmp(vb, "run")) return start(nm);
    if (!strcmp(vb, "end")) return stop(nm);
    if (!strcmp(vb, "restart")) {
        stop(nm);
        return start(nm);
    }
    if (!strcmp(vb, "status")) {
        pid_t pid = running(nm);
        if (pid) printf("%s is running (pid %d)", nm, (int)pid);
        else printf("%s is not running", nm);
        printf(", %s\n", enabled(nm) ? "enabled" : "disabled");
        return pid ? 0 : 3;
    }
    return usage();
}

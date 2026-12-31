#include <stdarg.h>
#include <import>
#include <limits.h>
#include <posix.h>      // on windows this is the whole posix surface
#include <time.h>       // rpm build time
#ifndef _WIN32
#include <execinfo.h>
#include <sys/file.h>   // flock — serialize external-checkout builds across processes
#include <sys/ioctl.h>
#include <sys/wait.h>   // export funcs run forked; the build waits on them
#include <spawn.h>
#include <fcntl.h>
#include <dlfcn.h>      // coverage libraries run in-process after build
#include <ctype.h>      // package names are lower-case on every distro
static void silver_tree_from_source(silver a);
#endif

#ifdef BUILD_LIBRARY

static void silver_module();
Au_t lexical_traits(array lex, symbol f, u64 traits, int member_type);
bool au_is_expanding(Au_t m);
none au_expanding_push(Au_t m);
none au_expanding_pop();
enode e_convert_or_cast(aether a, etype output, enode input);

etype etype_prep(aether, Au_t);
enode aether_e_frameaddress(aether, enode);
enode aether_e_try(aether, array, array, array, evar,
    subprocedure, subprocedure, subprocedure);
enode parse_statements(silver a);
enode parse_statement(silver a);
enode parse_try(silver a);
void build_fn(silver a, efunc fmem, callback preamble, callback postamble);
bool is_explicit_ref(enode);
enode enode_ref(aether, enode, etype);
void aether_ensure_terminator(aether, enode);
void aether_init_listen(aether);
void aether_import_internal(aether, string, Au_t);
void aether_emit_listen_entry(aether, const char*);
void aether_emit_listen_line(aether, const char*);
bool aether_has_listen(aether);
void aether_clear_listen(aether);
void aether_listen_gate_create(aether);
void aether_listen_gate_store(aether, enode);
etype evar_type(evar a);
enode parse_import(silver a);
static enode parse_import_target(silver a, path *entry);
static void uninstall_products(silver a);
static symbol platform_triple(silver a);
static bool   platform_is_windows(silver a);
static bool   target_is_android(silver a);
static bool   target_is_mobile(silver a);
static string target_dir(silver a);
static string silver_release_version(silver a);
static symbol platform_abi_clang(silver a);
static symbol platform_abi_cxx(silver a);
static symbol platform_abi_link(silver a);
static string device_cmake_toolchain(silver a);
static string device_meson_cross(silver a);
static void silver_mobile_bundle(silver a);
static void device_run(silver a);
static void device_debug(silver a);
static bool ensure_apple_runtime(silver a, symbol triple, string tgt,
                                 string tools, string core_lib);
static bool ensure_android_runtime(silver a, symbol triple, string tgt, string ldld,
                                   string tools, string core_lib);
static bool ensure_core_runtime(silver a, path install, symbol triple,
                                string tgt, string ldld, string tools, string core_lib);
static bool ensure_linux_runtime(silver a, symbol triple, string tgt, string ldld,
                                 string tools, string core_lib);
static symbol platform_abi_llc(silver a);
#ifdef __APPLE__
static void bundle_dylibs(silver a, path bin, path lib_dir, array done);
#endif
path module_exists(silver a, array idents, bool binary_finary, bool* is_bin);
string symbol_name(Au obj);

// per-session module products: name -> path, published only once the link has
// written the file. in-progress builds live in building_list with the owning
// thread, so a concurrent instance waits instead of racing into the same
// output or handing out a path that is mid-relink
static map             silver_compiled = null;
static pthread_mutex_t compiled_lock   = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  compiled_cond   = PTHREAD_COND_INITIALIZER;

typedef struct building {
    char             name[256];
    pthread_t        owner;
    struct building* next;
} building;

static building* building_list = null;

static building* building_find(cstr name) {
    for (building* b = building_list; b; b = b->next)
        if (strcmp(b->name, name) == 0) return b;
    return null;
}

// a laptop idles to sleep mid-build; hold the machine awake for as long as we run
#ifdef _WIN32
__declspec(dllimport) unsigned long __stdcall SetThreadExecutionState(unsigned long flags);
#define ES_SYSTEM_REQUIRED 0x00000001
#define ES_CONTINUOUS      0x80000000
#endif
static void stay_awake(void) {
#if defined(_WIN32)
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);   // per thread, so every caller asks
#elif defined(__APPLE__)
    static bool held = false;
    if (held) return;
    held = true;
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "caffeinate -i -w %i &", (i32)getpid());
    system(cmd);
#endif
}

static void building_add(cstr name) {
    stay_awake();
    building* b = (building*)calloc(1, sizeof(building));
    snprintf(b->name, sizeof(b->name), "%s", name);
    b->owner = pthread_self();
    b->next  = building_list;
    building_list = b;
}

static void building_remove(cstr name) {
    building** p = &building_list;
    while (*p) {
        if (strcmp((*p)->name, name) == 0) {
            building* dead = *p;
            *p = dead->next;
            free(dead);
            return;
        }
        p = &(*p)->next;
    }
}

static void symlink_resources(path src, path dst);

static bool is_silver_repo(silver a) {
    return a->git_owner && a->git_project &&
        cmp(a->git_owner, "ar-visions") == 0 &&
        cmp(a->git_project, "silver") == 0;
}

// a debug build must never share a file name with a release one: staleness is
// decided by timestamps alone, so identically named products silently mix
// configurations -- one module built -O0 -g beside others still optimized
static symbol silver_build_tag(silver a) { return a->debug ? "-dbg" : ""; }

// `import M with ext…` names M's product for its extensions, so an
// extended build never resolves to (or as) the plain one
static string silver_ext_tag(silver a) {
    string ext_tag = string("");
    if (a->extensions && len(a->extensions)) {
        each (a->extensions, path, ep) {
            append(ext_tag, ".");
            concat(ext_tag, stem(ep));
        }
    }
    return ext_tag;
}

static bool module_folder(path dir) {
    return file_exists("%o/%o.ag", dir, path_filename(dir));
}

static silver link_owner(silver a) {
    return a->internal_owner ? a->internal_owner : a;
}

static bool internal_source(silver a, path file) {
    path root = link_owner(a)->module_path;
    path dir = parent_dir(file);
    string prefix = f(string, "%o/", root);
    return dir && starts_with((string)dir, prefix->chars)
        && module_folder(dir);
}

static string internal_name(silver owner, path dir) {
    string key = string(dir->chars + len(owner->module_path) + 1);
    for (int i = 0; i < len(key); i++)
        if (key->chars[i] == '/') key->chars[i] = '.';
    return f(string, "%o__%o", owner->share_name, key);
}

static string silver_install_name(silver a) {
    if (a->internal_owner)
        return internal_name(a->internal_owner, a->module_path);
    if (!a->git_owner) return a->name;
    string prefix = is_silver_repo(a)
        ? string("silver") : a->git_owner;
    return f(string, "%o-%o", prefix, a->name);
}

static string silver_symbol_prefix(silver a) {
    bool system = !a->autype || a->is_Au_import ||
        a->autype->is_system || a->autype->is_au_native;
    string identity = !system && a->share_name && len(a->share_name)
        ? a->share_name : a->name;
    return symbol_name((Au)identity);
}

static silver resource_owner(silver a) {
    if (a->internal_owner) return a;
    while (a->is_external &&
            compare(((silver)a->is_external)->install, a->install) == 0)
        a = (silver)a->is_external;
    return a;
}

static void collect_resource_dirs(array resources, path source) {
    DIR *dir = opendir(source->chars);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        if (entry->d_type != DT_DIR) continue;
        path res = form(path, "%o/%s", source, entry->d_name);
        if (module_folder(res)) continue;
        if (!strcmp(entry->d_name, "gen")) {
            collect_resource_dirs(resources, res);
            continue;
        }
        if (index_of(resources, (Au)res) < 0)
            push(resources, (Au)hold(res));
    }
    closedir(dir);
}

// Keep baked files when a resource becomes a module.
static void prune_links(path dir, path source, path former) {
    DIR *d = opendir(dir->chars);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        path p = form(path, "%o/%s", dir, e->d_name);
        struct stat ls, ts;
        if (lstat(p->chars, &ls) != 0) continue;
        path origin = former;
        if (source && (S_ISLNK(ls.st_mode) || S_ISDIR(ls.st_mode))) {
            path child = f(path, "%o/%s", source, e->d_name);
            if (module_folder(child)) origin = child;
        }
        if (S_ISLNK(ls.st_mode)) {
            bool stale = stat(p->chars, &ts) != 0;
            if (!stale && origin) {
                char target[4096];
                ssize_t n = readlink(p->chars, target, sizeof(target));
                size_t size = strlen(origin->chars);
                stale = n >= (ssize_t)size &&
                    !memcmp(target, origin->chars, size) &&
                    (n == (ssize_t)size || target[size] == '/');
            }
            if (stale) unlink(p->chars);
        } else if (S_ISDIR(ls.st_mode)) {
            prune_links(p, null, origin);
        }
    }
    closedir(d);
}

static void link_resource_dirs(path share, path source, array resources) {
    make_dir(share);
    // The module's own files win over imported resources.
    for (int own = 0; own < 2; own++)
    each(resources, path, res) {
        bool mine = source && starts_with(res, source->chars);
        if (mine != (own == 1)) continue;
        path dst = f(path, "%o/%o", share, stem(res));
        // a stale directory symlink must go before the real dir is made
        struct stat dsts;
        if (lstat(dst->chars, &dsts) == 0 && S_ISLNK(dsts.st_mode))
            unlink(dst->chars);
        make_dir(dst);
        symlink_resources(res, dst);
    }
    prune_links(share, source, null);
}

static void deploy_module_resources(silver a) {
    path root = target_is_android(a)
        ? f(path, "%s/platform/%o", SILVER, target_dir(a)) : a->install;
    path share = f(path, "%o/share/%o", root, silver_install_name(a));
    link_resource_dirs(share, a->module_path, a->resources);
}

// a module has one product per platform: the host copy a cross build
// loads and the device copy it links are both cached, apart
static string compiled_key(silver a) {
    return f(string, "%o@%o", a->name,
        a->platform && len(a->platform) ? a->platform : string("native"));
}

// the product exists on disk at this point; release anyone waiting on it
static void publish_product(silver a) {
    pthread_mutex_lock(&compiled_lock);
    if (a->product && silver_compiled)
        set(silver_compiled, (Au)compiled_key(a), (Au)a->product);
    building_remove(compiled_key(a)->chars);
    pthread_cond_broadcast(&compiled_cond);
    pthread_mutex_unlock(&compiled_lock);
}
// on a clean build, a source dated in the future (a wrong system clock stamped
// it) stays newer than every product forever -> endless rebuild. correct it to
// now, once, on clean only. a normal build reads it untouched.
static u64 source_mtime(silver a, path p) {
    u64 m = modified_time(p);
    if (a->clean && m > (u64)current_time()) {
        utime(p->chars, NULL);        // NULL sets mtime to now
        m = modified_time(p);
    }
    return m;
}

static void bg_build_start(silver a, silver og, path module, map defs);
static enode parse_inline_lambda(silver a);
static enode plain_lambda_static(silver a, efunc f);
enode parse_export(silver a);
enode parse_log(silver a);
enode parse_return(silver a);
enode parse_break(silver a);
enode parse_continue(silver a);
enode parse_expect(silver a);
enode parse_for(silver a);
enode parse_loop_while(silver a);
enode parse_if_else(silver a);
enode parse_ifdef_else(silver a, bool negate);
static enode typed_expr(silver mod, enode n, array expr);
i32 read_enum(silver a, i32 def, Au_t etype);
efunc parse_func(silver, Au_t, enum AU_MEMBER, u64, OPType, string);
etype etype_resolve(etype t);
enode enode_value(enode mem, bool force);

aether au_active(aether);
AU_EXPORT aether au_codegen_active_get(void);
AU_EXPORT void   au_codegen_active_set(aether);
// transient hand-off for `import M with ext…`: parse_import sets this to the ext path
// list right before constructing the external silver(), and silver_init reads it at the
// top into a->extensions (the prop-pair ctor is already at its 22-arg max).
static _Thread_local array g_import_with = null;
// thread-local: imports build in parallel, and the child is constructed on
// the thread that sets this — a process-global would cross between them
static _Thread_local bool g_host_build = false;
// --listen propagates to every imported module's compile
static string g_listen = null;
static void build_record(silver a, etype mrec);
static void parse_extension(silver a, path module_source);
static void build_record_parse(silver a, etype mrec);
static void build_record_implement(silver a, etype mrec);
static void build_record_functions(silver a, etype mrec);

// used in more primitive cases
#define au_lookup(sym) lexical(a->lexical, sym)

#define elookup(sym) ({ \
    (etype)rlookup((aether)a, string(sym)); \
})

token aether_peek_safe(silver);

#undef error
token silver_element(silver, num);
// the token an error is reported at: this parser's own place
static struct _token* silver_where(silver a) {
    struct _token* pk = aether_peek_safe(a);
    struct _token* prev = (struct _token*)silver_element(a, -1);
    if (prev && pk && prev->line != pk->line) pk = prev;
    // replayed tokens carry line 0: use the last consumed
    if (pk && pk->line == 0 && prev && prev->line) pk = prev;
    return pk;
}

// error/validate: their branches live here once
static bool silver_fail(silver a, symbol file, int line, int seq,
        bool trap, symbol t, ...) {
    va_list args;
    va_start(args, t);
    string msg = (string)vformatter((Au_t)null, false, null, (Au)false, seq, t, args);
    va_end(args);
    struct _token* pk = silver_where(a);
    string s = (string)formatter((Au_t)null, false, stderr, (Au)true, seq,
        "\n%o:%i:%i (%s:%i%o)\n%o",
        (pk && pk->source ? (Au)pk->source : (Au)a->module_file),
        pk ? pk->line : 0, pk ? pk->column : 0, file, line,
        seq ? f(string, "@%i", seq) : string(""), msg);
    if (level_err >= fault_level)
        halt(s, aether_peek_safe(a));
    if (trap)
        raise(SIGTRAP);
    return false;
}

// clang joins a quoted include with the native separator, so
// __FILE__ here reads src\silver.c. one spelling in diagnostics
static symbol src_file(symbol f) {
    static char buf[512];
    int i = 0;
    for (; f[i] && i < (int)sizeof(buf) - 1; i++)
        buf[i] = (f[i] == '\\') ? '/' : f[i];
    buf[i] = 0;
    return buf;
}

#define error(t, ...) silver_fail(a, src_file(__FILE__), __LINE__, seq, false, \
    (symbol)t __VA_OPT__(,) __VA_ARGS__)

#define log_tokens(t, ...) ({ \
    string s = (string)formatter((Au_t)null, false, stderr, (Au) true, seq, (symbol) "\n%s: %s:%i@%i, %o:%i:%i\n            " t, a->name->chars, src_file(__FILE__), __LINE__, seq, a->module_file, \
                peek(a)->line, peek(a)->column, ##__VA_ARGS__); \
})

#define validate(cond, t, ...) ((cond) ? true : \
    silver_fail(a, src_file(__FILE__), __LINE__, seq, true, \
        (symbol)t __VA_OPT__(,) __VA_ARGS__))

#define breakpoint(tok, t, ...) ({ \
    string s = (string)formatter((Au_t)null, false, stderr, (Au) true, seq, (symbol) "\n%s: %s:%i@%i, %o:%i:%i\n            " t, a->name->chars, src_file(__FILE__), __LINE__, seq, a->module_file, \
                tok->line, tok->column, ##__VA_ARGS__); \
    raise(SIGTRAP); \
})

// inline initializers can have expression continuations  aclass[something:1].something
// ones that are made with indentation do not   aclass
// however we usually have the option to do both (expr-level-0)
static array read_expression(silver a, etype *mdl_res, bool *is_const);
static array read_enode_tokens(silver a);
static bool  cast_redundant(silver a, token t, token o, token c, i32 n,
                            etype mdl);
static void  cast_fixes_apply(silver a);
enode ternary_expr_builder(silver a, array expr_tokens, Au unused);

token silver_element(silver, num);

// where a type or member was declared. the token already knows its own
// file and line, so a definition never has to be told
static void stamp_source(Au_t m, token t) {
    if (!m || !t || !t->source) return;
    // FIRST writer wins: the declaration is parsed once, and whatever
    // sees the record later is a use, not an origin
    if (m->source) return;
    m->source   = cstr_copy((cstr)t->source->chars);
    m->src_line = (i32)t->line;
}


static map operators;
static array keywords;
static array assign;
static array compare;

#if defined(__x86_64__) || defined(_M_X64)
static symbol arch = "x86_64";
#elif defined(__i386__) || defined(_M_IX86)
static symbol arch = "x86";
#elif defined(__aarch64__) || defined(_M_ARM64)
static symbol arch = "arm64";
#elif defined(__arm__) || defined(_M_ARM)
static symbol arch = "arm32";
#endif

#if defined(__linux__)
static symbol lib_pre = "lib";
static symbol lib_ext = ".so";
static symbol lib_static = ".a";
static symbol app_ext = "";
static symbol platform = "linux";
static symbol shared   = "-shared";
#elif defined(_WIN32)
static symbol lib_pre = "";
static symbol lib_ext = ".dll";
static symbol lib_static = ".lib";
static symbol app_ext = ".exe";
static symbol platform = "windows";
static symbol shared   = "-shared";
#elif defined(__APPLE__)
static symbol lib_pre = "lib";
static symbol lib_ext = ".dylib";
static symbol lib_static = ".a";
static symbol app_ext = "";
static symbol platform = "darwin";
static symbol shared   = "-dynamiclib";
#endif
// the SHARED crt, named outright. a module of pure silver has no object
// asking for a crt, so a vendored static lib's directive decided it --
// and a FILE* from Au's crt is foreign to a static one, which fastfails
// on it. one crt per process, as designed
static symbol crt_libs = " -Wl,/DEFAULTLIB:msvcrt -Wl,/DEFAULTLIB:ucrt"
                         " -Wl,/NODEFAULTLIB:libucrt -Wl,/NODEFAULTLIB:libucrtd"
                         " -Wl,/NODEFAULTLIB:libcmt -Wl,/NODEFAULTLIB:libcmtd"
                         " -Wl,/NODEFAULTLIB:msvcrtd";

// build status, one line per step, flushed: a host pipes this into the
// app's log, and the console shows it while the build runs
// build status lines belong to the build log: printed with --verbose, or when
// nothing is drawing the progress line (stderr not a tty); never over it
#define build_status(a, ...) do { if ((a)->verbose || !isatty(2)) { print(__VA_ARGS__); fflush(stdout); } } while (0)

// the process that ran this build, by its command line (linux)
static void build_asker(char* out, size_t n) {
    out[0] = 0;
#if defined(__linux__)
    char pf[64];
    snprintf(pf, sizeof(pf), "/proc/%d/cmdline", (int)getppid());
    FILE* f = fopen(pf, "r");
    if (!f) return;
    size_t r = fread(out, 1, n - 1, f);
    fclose(f);
    if (r > 160) r = 160;
    for (size_t i = 0; i < r; i++) if (!out[i]) out[i] = ' ';
    out[r] = 0;
#endif
}

#define next_is(a, ...) silver_next_is_eq(a, __VA_ARGS__, null)

static bool target_is_apple(silver a);
static bool is_cpp_source_ext(silver a, string ext);
static bool is_native_source_ext(silver a, string ext);
static cstr source_lang_flag(silver a, string ext);
static string framework_name(string fw);
static string framework_import_name(array mpath, string single);

static bool is_dbg(import t, string query, cstr name, bool is_remote) {
    cstr dbg = (cstr)query->chars; // getenv("DBG");
    char dbg_str[PATH_MAX];
    char name_str[PATH_MAX];
    sprintf(dbg_str, ",%s,", dbg);
    sprintf(name_str, "%s,", name);
    int name_len = strlen(name);
    int dbg_len = strlen(dbg_str);
    int has_astrick = 0;

    for (int i = 0, ln = strlen(dbg_str); i < ln; i++) {
        if (dbg_str[i] == '*') {
            if (dbg_str[i + 1] == '*')
                has_astrick = 2;
            else if (has_astrick == 0)
                has_astrick = 1;
        }
        if (strncmp(&dbg_str[i], name, name_len) == 0) {
            if (i == 0 || dbg_str[i - 1] != '-')
                return true;
            else
                return false;
        }
    }
    bool is_local = !is_remote;
    return has_astrick > 1 ||
           (has_astrick && has_astrick == (int)is_local);
}

none print_tokens(silver a, int seq) {
    log_tokens("%o %o %o %o %o %o %o %o - %i",
        element(a, 0), element(a, 1), element(a, 2),
        element(a, 3), element(a, 4), element(a, 5), element(a, 6), element(a, 7), seq);
}

void print_all(array tokens) {
    if (!tokens) { fprintf(stderr, "(null tokens)\n"); return; }
    fprintf(stderr, "--- tokens (%i) ---\n", (int)len(tokens));
    each(tokens, token, t) {
        fprintf(stderr, "%s ", t->chars);
    }
    fprintf(stderr, "\n");
}

etype read_etype(silver a, array*);
static Au_t  vec_elem_of(etype t);
static enode vector_literal(silver a, Au_t elem);
AU_EXPORT bool au_is_vector(Au_t t);

num index_of_cstr(Au a, cstr f) {
    Au_t t = isa(a);
    if (t == typeid(string))
        return index_of((string)a, f);
    if (t == typeid(array))
        return index_of((array)a, (Au)string(f));
    if (t == typeid(cstr) || t == typeid(symbol) || t == typeid(cereal)) {
        cstr v = strstr((cstr)a, f);
        return v ? (num)(v - (cstr)a) : (num)-1;
    }
    fault("len not handled for type %s", t->ident);
    return 0;
}

#define is_alpha(any) _is_alpha((Au)any)
static bool _is_alpha(Au any) {
    if (!any)
        return false;
    Au_t type = isa(any);
    string s;
    if (type == typeid(string)) {
        s = (string)any;
    } else if (type == typeid(token)) {
        token t = (token)any;
        s = string(t->chars);
    }
    if (index_of_cstr((Au)keywords, cstring(s)) >= 0)
        return false;
    return len(s) > 0 && au_name_start(s->chars);
}

string silver_read_alpha(silver a) {
    token n = element(a, 0);
    if (is_alpha(n)) {
        next(a, Syntax__none);
        return string(n->chars);
    }
    return null;
}

bool silver_is_cmode(silver a) {
    token n = element(a, 0);
    return (n && n->cmode);
}

string git_remote_info(path path, string *out_service, string *out_owner, string *out_project) {
    // run git command
    // no 2>/dev/null: popen has no shell here, and command_run already
    // merges stderr -- the redirect would reach git as an argument
    // config --get says nothing when there is no origin
    string cmd = f(string, "git -C %s config --get remote.origin.url",
                   path->chars);
    string remote = command_run((command)cmd, false);

    // no repository or no origin: the module goes by its own name
    if (!remote || !remote->count)
        return null;

    cstr url = remote->chars;

    // strip trailing newline(s)
    for (int i = remote->count - 1; i >= 0 && (url[i] == '\n' || url[i] == '\r'); i--)
        url[i] = '\0';

    cstr domain = NULL, owner = NULL, repo = NULL;

    if (strstr(url, "://")) {
        // HTTPS form: https://github.com/owner/repo.git
        domain = strstr(url, "://") + 3;

        cstr at = strchr(domain, '@');
        if (at && at < strpbrk(domain, ":/"))
            domain = at + 1;

    } else if (strchr(url, '@')) {
        // SSH form: git@github.com:owner/repo.git
        domain = strchr(url, '@') + 1;
    } else {
        // git's own error text lands here: no origin, so go by name
        return null;
    }

    // domain ends at first ':' or '/'
    cstr domain_end = strpbrk(domain, ":/");
    if (!domain_end)
        fault("git_remote_info: malformed URL");
    *domain_end = '\0';

    // next part: owner/repo
    cstr next = domain_end + 1;
    owner = next;

    cstr slash = strchr(owner, '/');
    if (!slash)
        fault("git_remote_info: missing owner/repo");
    *slash = '\0';
    repo = slash + 1;

    // remove .git if present
    cstr dot = strrchr(repo, '.');
    if (dot && strcmp(dot, ".git") == 0)
        *dot = '\0';

    if (!*out_service)
         *out_service = string(domain);
    if (!*out_owner)
         *out_owner   = string(owner);
    if (!*out_project)
         *out_project = string(repo);

    return remote; // optional if you want to keep full URL
}

none sync_tokens(import t, path build_path, string name) {
    path t0 = form(path, "%o/import-token", build_path);
    path t1 = form(path, "%o/tokens/%o", t->mod->install, name);
    struct stat build_token, installed_token;
    /// create token pair (build & install) to indicate no errors during config/build/install
    cstr both[2] = {cstring(t0), cstring(t1)};
    for (int i = 0; i < 2; i++) {
        FILE *ftoken = fopen(both[i], "wb");
        fwrite("im-a-token", 10, 1, ftoken);
        fclose(ftoken);
    }
    int istat_build = stat(cstring(t0), &build_token);
    int istat_install = stat(cstring(t1), &installed_token);
    struct utimbuf times;
    times.actime = build_token.st_atime;  // access time
    times.modtime = build_token.st_mtime; // modification time
    utime(cstring(t1), &times);
}

string serialize_environment(map environment, bool b_export);

// windows sdk libs sit in the linker's own search path, never in our install
// tree, so every file-existence check for them fails and drops the flag
static bool is_sdk_lib(cstr nm) {
#ifdef _WIN32
    static const char* sdk[] = {"ole32","oleaut32","uuid","user32","kernel32",
        "gdi32","shell32","advapi32","winmm","ws2_32","avrt","dbghelp",
        "shlwapi","comdlg32","version","setupapi","imm32",0};
    for (int i = 0; sdk[i]; i++)
        if (strcmp(nm, sdk[i]) == 0) return true;
#else
    (void)nm;
#endif
    return false;
}

// unix resolves -lfoo through the libfoo.so symlink; windows bakes the version
// into the filename (opencv_core4140.lib, OpenEXR-3_4.lib), so find that name
static string resolve_versioned_lib(silver a, string nm) {
#ifdef _WIN32
    if (is_sdk_lib((cstr)nm->chars)) return nm;
    // the crt covers these, or posix.cc does; there is no such .lib here
    static symbol none[] = {"m","c","dl","pthread","util","ncurses","tinfo",
                            "stdc++","c++","c++abi","objc","System",0};
    for (int i = 0; none[i]; i++)
        if (cmp(nm, none[i]) == 0) return null;
    // spelled differently here; png keeps its version, so let the scan below
    // finish that one (libpng -> libpng16)
    if (cmp(nm, "z")   == 0) nm = string("zlib");
    if (cmp(nm, "png") == 0) nm = string("libpng");
    // mbedtls 4 folded the crypto library into tf-psa-crypto
    if (cmp(nm, "mbedcrypto") == 0) nm = string("tfpsacrypto");
    // our own src/lldb.c installs lldb.lib, which shadows lldb's real
    // import library -- that one is spelled liblldb here
    if (cmp(nm, "lldb") == 0) nm = string("liblldb");
    // -l:libfoo.so.N names an exact file for gnu ld; nothing here answers to it
    if (len(nm) && nm->chars[0] == ':') return null;

    if (file_exists("%o/lib/%s%o%s", a->install, lib_pre, nm, lib_ext) ||
        file_exists("%o/lib/%s%o%s", a->install, lib_pre, nm, lib_static))
        return nm;
    array  all  = ls(f(path, "%o/lib", a->install), null, false);
    string pick = null;
    int    nlen = (int)len(nm);
    each (all, path, p) {
        string base = stem(p);
        string e    = ext(p);
        // ext() reports the extension without its dot
        if (!base || !e || cmp(e, &lib_static[1]) != 0)     continue;
        if (strncmp((cstr)base->chars, (cstr)nm->chars, nlen) != 0) continue;
        cstr rest = &((cstr)base->chars)[nlen];
        if (!*rest)                                         continue;
        if (!isdigit((unsigned char)*rest) && *rest != '-') continue;
        if (!pick || len(base) < len(pick)) pick = base;
    }
    if (pick) return pick;
#endif
    return nm;
}

static array headers(path dir) {
    array all = ls(dir, null, false);
    array res = array();
    each(all, path, f) {
        string e = ext(f);
        if (len(e) == 0 || cmp(e, ".h") == 0)
            push(res, (Au)f);
    }
    drop(all);
    return res;
}

static int filename_index(array files, path f) {
    string fname = filename(f);
    int index = 0;
    each(files, path, p) {
        string n = filename(p);
        if (compare(n, fname) == 0)
            return index;
        index++;
    }
    return -1;
}

static bool sync_symlink(path src, path dst) {
    return false;
}

static bool is_checkout(path a) {
    path par = parent_dir(a);
    string st = stem(par);
    if (eq(st, "checkout")) {
        return true;
    }
    return eq(stem(parent_dir(par)), "checkout");
}

array compact_tokens(array tokens) {
    if (len(tokens) <= 1)
        return tokens;

    array res = array(32);
    int ln = len(tokens);
    token prev = null;
    token current = null;

    for (int i = 1; i < ln; i++) {
        token t = (token)tokens->origin[i];
        token prev = (token)tokens->origin[i - 1];
        if (!current)
            current = copy(prev);

        if (prev->line == t->line && (prev->column + prev->count) == t->column) {
            concat(current, (string)t);
            current->column += t->count;
        } else {
            push(res, (Au)current);
            current = copy(t);
        }
    }
    if (current)
        push(res, (Au)current);
    return res;
}

string model_keyword() {
    return null;
}

typedef struct {
    OPType ops[3];
    string method[3];
    string token[3];
} precedence;

static precedence levels[] = {
    {{OPType__bitwise_and,      OPType__bitwise_or}},
    {{OPType__and,              OPType__or}},
    {{OPType__xor,              OPType__xor}},
    {{OPType__equal,            OPType__not_equal,  OPType__compare}},
    {{OPType__greater,          OPType__less}},
    {{OPType__greater_eq,       OPType__less_eq}},
    {{OPType__right,            OPType__left}},
    {{OPType__add,              OPType__sub}},
    {{OPType__mul,              OPType__div,        OPType__mod}},  // same precedence
    {{OPType__is,               OPType__inherits}},
};

token silver_read_if(silver a, symbol cs);

enode parse_object(silver a, etype mdl_schema, bool in_expr);
static bool peek_fields(silver a);

static bool silver_next_is_eq(silver a, symbol first, ...);

static enode reverse_descent(silver a, etype expect);

static bool is_loaded(Au n) {
    Au_t i = isa(n);
    if (i == typeid(etype)) return false;
    enode node = (enode)n;
    return node->loaded;
}

static inline enode expr_load(enode result, bool load) {
    if (load && result && !is_loaded((Au)result))
        result = enode_value(result, false);
    return result;
}

static enode ternary_tail(silver a, enode cond, etype mdl_expect);

static enode parse_expression(silver a, etype expect, bool hint, bool load) { sequencer
    // a [ v1, v2 ] literal against a vec-typed slot seeds a vector
    Au_t vex = vec_elem_of(expect);
    if (vex && next_is(a, "[")) {
        consume(a, Syntax__none);
        return vector_literal(a, vex);
    }
    if (is_rec(expect) && next_is(a, "[")) {
        // collections and structs go straight to parse_object
        if (inherits(expect->autype, typeid(collective)) || expect->autype->is_struct) {
            enode res = parse_object(a, expect, false);
            return expr_load(res, load);
        }

        push_current(a);

        consume(a, Syntax__none);
        token pk = peek(a);
        bool is_default = eq(pk, "]");
        bool is_field = peek_fields(a);
        prev(a);
        if (!is_field && !is_default) {
            bool no_build = a->no_build;
            a->no_build   = true;
            enode unbias  = reverse_descent(a, expect);
            a->no_build   = no_build;
        }
        token l = !is_field ? element(a, -1) : null;
        pop_tokens(a, false);

        if (is_default || is_field || !eq(l, "]")) // field parser
            return expr_load(parse_object(a, expect, false), load);
    }

    enode unbias = reverse_descent(a, hint ? expect : null);
    // C: the ternary binds looser than every binary operator
    if (a->cmode && read_if(a, "?"))
        unbias = ternary_tail(a, unbias, hint ? expect : null);
    return expr_load(e_create(a, expect, (Au)unbias, false), load); // parse assignment needs to expect a deref'd type, or, we call it loaded:false,
}

enode e_short_circuit_pair(silver a, OPType combine, enode L, enode R);

static bool is_multi_expression(silver a, OPType match_op) {
    if (match_op != OPType__equal && match_op != OPType__not_equal)
        return false;
    if (!next_is(a, "("))
        return false;
    
    push_current(a);
    consume(a, Syntax__none);
    bool is_const = false;
    etype mdl = null;
    array expr = read_expression(a, &mdl, &is_const);
    bool positive = next_is(a, ",")  || 
                    next_is(a, "...") ||
                    next_is(a, "..<");
    pop_tokens(a, false);    
    return positive;
}

static enode reverse_descent(silver a, etype expect) { sequencer
    bool cmode = is_cmode(a);
    int num_levels = sizeof(levels) / sizeof(precedence);
    

    //print_tokens(a, seq);
    token pk2 = peek(a);
    enode L = read_enode(a, expect, false, true);
    token t = peek(a);
    if (!cmode && !L) {
        etype l = t ? elookup(t->chars) : null;
        error("unexpected %s'%o'", l->autype->member_type == AU_MEMBER_TYPE ? "type " : "", t);
    }
    if (!L)
        return null;

    // Iterative precedence climbing without recursion
    // We use a stack to handle higher-precedence right-hand operands
    // Stack holds: pending left operands and their operator info
    #define MAX_DEPTH 64
    enode   lhs_stack[MAX_DEPTH];
    OPType  op_stack[MAX_DEPTH];
    string  method_stack[MAX_DEPTH];
    int     prec_stack[MAX_DEPTH];
    int     sp = 0;
    
    for (;;) {
        // find which precedence level the next token matches
        int     match_level = -1;
        int     match_j     = -1;
        OPType  match_op;
        string  match_method;
        string  match_tok;
        
        for (int i = num_levels - 1; i >= 0; i--) {
            precedence *prec = &levels[i];
            for (int j = 0; j < 3; j++) {
                string tok = prec->token[j];
                if (tok && next_is(a, cstring(tok))) {
                    match_level  = i;
                    match_j      = j;
                    match_op     = prec->ops[j];
                    match_method = prec->method[j];
                    match_tok    = tok;
                    goto found;
                }
            }
        }
        
    found:
        if (match_level < 0) {
            // no operator found — reduce everything on the stack
            while (sp > 0) {
                sp--;
                L = e_op(a, op_stack[sp], method_stack[sp],
                         (Au)lhs_stack[sp], (Au)L);
            }
            return e_create(a, expect, (Au)L, false);
            //return L;
        }
        
        // reduce any stacked operators that are same or tighter precedence
        // (left-associative: same level reduces left-to-right)
        while (sp > 0 && prec_stack[sp - 1] >= match_level) {
            sp--;
            L = e_op(a, op_stack[sp], method_stack[sp],
                     (Au)lhs_stack[sp], (Au)L);
        }
        
        // consume the token
        read_if(a, cstring(match_tok));
        
        // handle special operators (and/or, is/inherits) inline
        if (match_op == OPType__and || match_op == OPType__or) {
            if (match_op == OPType__or && read_if(a, "return")) {
                etype rtype = return_type(a);
                enode fallback = peek(a) ? parse_expression(a, rtype, false, true) : null;
                verify(fallback || is_void(return_type(a)),
                       "expected expression after return");
                enode cond = e_not(a, L);
                enode ret_node = fallback ? e_create(a, rtype, (Au)fallback, false) : null;
                e_cond_return(a, cond, (Au)ret_node);
                // reduce remaining stack
                while (sp > 0) {
                    sp--;
                    L = e_op(a, op_stack[sp], method_stack[sp],
                             (Au)lhs_stack[sp], (Au)L);
                }
                return L;
            } else {
                L = e_short_circuit(a, match_op, L);
                continue;
            }
        } else if (match_op == OPType__is || match_op == OPType__inherits) {
            etype type = read_etype(a, null);
            enode type_R;
            if (type) {
                type_R = e_typeid(a, (etype)type);
            } else if (next_is(a, "typeid")) {
                type_R = read_enode(a, etypeid(Au_t), false, true);
                verify(type_R, "expected type expression after typeid");
            } else {
                verify(false, "expected type after %s",
                    match_op == OPType__is ? "is" : "inherits");
                type_R = null;
            }
            if (match_op == OPType__inherits) {
                Au_t f_instanceof = find_member(typeid(Au), "instance_of",
                                              AU_MEMBER_FUNC, 0, false);
                enode instanceof_result = e_fn_call(a, u(efunc, f_instanceof), a(L, type_R), false, false);
                L = type ? e_direct_cast(a, instanceof_result, type) : instanceof_result;
            } else {
                enode type_L = e_typeid(a, (etype)L);
                enode cond   = e_cmp_op(a, OPType__equal, type_L, type_R);
                L = type ? e_ternary(a, cond, L, e_null(a, type)) : cond;
            }
            continue;
        }
        
        // ---------------------------------------------------------------
        // Hat operand: b == (1, 2, 3)    -> b == 1 || b == 2 || b == 3
        //              b != (1, 2, 3)    -> b != 1 && b != 2 && b != 3
        // Range hat:   b == (2...10)     -> b >= 2 && b <= 10  (inclusive)
        //              b == (2..<10)     -> b >= 2 && b < 10   (exclusive end)
        //              b != (2...10)     -> b < 2  || b > 10   (outside range)
        //              b != (2..<10)     -> b < 2  || b >= 10  (outside range)
        // Short-circuits: for ==, stops on first true  (||)
        //                 for !=, stops on first false (&&)
        // ---------------------------------------------------------------
        bool is_multi = is_multi_expression(a, match_op);
        if (is_multi) {
            consume(a, Syntax__none);
            OPType combine = (match_op == OPType__not_equal) ? OPType__and : OPType__or;
            
            // read first operand
            enode R0 = parse_expression(a, null, false, true);
            
            // check for range syntax
            bool is_range_inclusive = read_if(a, "...") != null;
            bool is_range_exclusive = !is_range_inclusive && read_if(a, "..<") != null;
            
            if (is_range_inclusive || is_range_exclusive) {
                enode R1 = parse_expression(a, null, false, true);
                validate(read_if(a, ")"), "expected ) after range");
                
                enode lo_cmp, hi_cmp;
                if (match_op == OPType__not_equal) {
                    // b != (2...10) -> b < 2 || b > 10
                    lo_cmp = e_op(a, OPType__less,
                        null, (Au)L, (Au)R0);
                    hi_cmp = e_op(a, is_range_inclusive ? OPType__greater : OPType__greater_eq,
                        null, (Au)L, (Au)R1);
                    L = e_short_circuit_pair(a, OPType__or, lo_cmp, hi_cmp);
                } else {
                    // b == (2...10) -> b >= 2 && b <= 10
                    lo_cmp = e_op(a, OPType__greater_eq,
                        null, (Au)L, (Au)R0);
                    hi_cmp = e_op(a, is_range_inclusive ? OPType__less_eq : OPType__less,
                        null, (Au)L, (Au)R1);
                    L = e_short_circuit_pair(a, OPType__and, lo_cmp, hi_cmp);
                }
                continue;
            }
            
            if (next_is(a, ",")) {
                // regular hat: comma-separated values
                enode cmp = e_op(a, match_op, match_method, (Au)L, (Au)R0);
                
                while (read_if(a, ",")) {
                    enode Rn      = parse_expression(a, null, false, true);
                    enode next_cmp = e_op(a, match_op, match_method, (Au)L, (Au)Rn);
                    cmp = e_short_circuit_pair(a, combine, cmp, next_cmp);
                }
                
                validate(read_if(a, ")"), "expected ) after hat operand list");
                L = cmp;
                continue;
            }
            
            // not a hat — just a parenthesized expression: b == (expr)
            // R0 is already parsed, just consume ) and do normal op
            validate(read_if(a, ")"), "expected )");
            L = e_op(a, match_op, match_method, (Au)L, (Au)R0);
            continue;
        }
        
        // regular binary op: push L and the op onto the stack,
        // then read the next atom as the new L
        verify(sp < MAX_DEPTH, "expression too deep");
        lhs_stack[sp]    = L;
        op_stack[sp]     = match_op;
        method_stack[sp]  = match_method;
        prec_stack[sp]    = match_level;
        sp++;
        
        L = read_enode(a, (match_op == OPType__equal || match_op == OPType__not_equal) ?
            canonical(L) : null, false, true);
    }
}

static array parse_tokens(silver a, Au input, array output);
AU_EXPORT u64 fnv1a_hash(const none* data, size_t length, u64 hash);
etype etype_ptr(aether a, Au_t au, enode eshape);

Au   build_init_preamble(enode f, Au arg);
void aether_emit_recover();
aether aether_clone(aether, int);
void build_fn(silver a, efunc fmem, callback preamble, callback postamble);

typedef struct {
    silver a;
    silver root;
    array  work, wrec;
    map    inits;
    int    first, step;
    int*   done;
    string err;
} fn_worker_t;

static void* build_fn_worker(void* arg) {
    fn_worker_t* w = (fn_worker_t*)arg;
    silver a = w->a;
    au_codegen_active_set((aether)a);
    attempt() {
        int nwork = len(w->work);
        // jobs are dealt out by class group: a class's functions are contiguous
        // in the work list and all build on one worker (a free function is a
        // group of its own), never function by function across the classes
        int   group = -1;
        etype prev  = null;
        for (int i = 0; i < nwork; i++) {
            if (w->root->error) break; // first error stops all workers
            etype    rec = (etype)w->wrec->origin[i];
            if (i == 0 || !rec || rec != prev) group++;
            prev = rec;
            if (group % w->step != w->first) continue;
            efunc    f2  = (efunc)w->work->origin[i];
            callback pre = get(w->inits, (Au)f2) ? build_init_preamble : null;
            if (rec) push_scope(a, (Au)rec, 27);
            build_fn(a, f2, pre, null);
            if (rec) pop_scope(a);
            if (w->done) __atomic_add_fetch(w->done, 1, __ATOMIC_RELAXED);
        }
    }
    on_error() {
        aether_emit_recover();
        // a verify has no token: name this worker's own place
        struct _token* pk = silver_where(a);
        string at = f(string, "%o:%i:%i",
            (pk && pk->source ? (Au)pk->source : (Au)a->module_file),
            pk ? pk->line : 0, pk ? pk->column : 0);
        fprintf(stderr, "%s\n", at->chars);
        string m = _frame.message ? (string)_frame.message
                                  : string("worker error");
        w->err   = (string)hold((Au)f(string, "%o: %o", at, m));
        a->error = true;
        w->root->error = true; // wake the monitor loop on the root
    }
    finally()
    au_codegen_active_set(null);
    // no pool drain: registry/type objects live past the worker
    return null;
}


Au build_init_preamble(enode f, Au arg) {
    silver a = (silver)au_active(f->mod);
    etype  rec = f->target ? resolve((etype)f->target) : (etype)a;

    // emit default + override initializers as part of this class's own init[].
    // baking overrides into the class's init means every construction site —
    // regardless of which module is constructing — gets the override store
    // via the normal init call, without cross-module evar lookup at each site.
    members(rec->autype, mem) {
        if (mem->is_static) continue; // statics emit from module init, not per-instance
        enode n = u(enode, mem);
        if (!n || !n->initializer) continue;
        if (mem->is_override) {
            // override targets the inherited slot via e_inherited_access
            enode self = f->target ? (enode)f->target : null;
            if (self) emit_override_init(a, self, mem);
        } else {
            build_user_initializer(a, (etype)n);
        }
    }
    return null;
}

#if defined(__APPLE__)
    #define SILVER_IS_MAC     1
    #define SILVER_IS_LINUX   0
    #define SILVER_IS_WINDOWS 0
    #define SILVER_IS_EMBEDED 0
#elif defined(_WIN32)
    #define SILVER_IS_MAC     0
    #define SILVER_IS_LINUX   0
    #define SILVER_IS_WINDOWS 1
    #define SILVER_IS_EMBEDED 0
#elif defined(__linux__)
    #define SILVER_IS_MAC     0
    #define SILVER_IS_LINUX   1
    #define SILVER_IS_WINDOWS 0
    #define SILVER_IS_EMBEDED 0
#else
    #error "unsupported platform"
#endif

#ifdef SILVER_SDK
    #define SILVER_IS_EMBEDDED 1
#else
    #define SILVER_IS_EMBEDDED 0
#endif

void implement_type_id(etype);
void etype_register(aether, Au, Au, bool);
int  command_exec_hook(command, bool, bool,
                       bool (*)(void*, cstr, ssize_t), void*);

void finalize_coverage(silver);

// redraw one progress line on stderr
static bool progress_active = false;
static char progress_top[640];
static char progress_sub[640];
static bool progress_sub_active = false;
static int  progress_lines = 0;

// a module made of imports alone says so: export build none
static bool module_build_none(path f) {
    FILE* fp = f ? fopen(f->chars, "r") : NULL;
    if (!fp) return false;
    char ln[512];
    bool none = false;
    while (fgets(ln, sizeof(ln), fp)) {
        char* p = ln;
        // a module's own export starts its line; indented is text
        if (strncmp(p, "export", 6) != 0) continue;
        p += 6;
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, "build", 5) != 0) continue;
        p += 5;
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, "none", 4) == 0) { none = true; break; }
    }
    fclose(fp);
    return none;
}

// a build-none module's proof: install/build/<folder>.imported, named
// by its folder (featured/vscode -> featured-vscode), one import a line
static void imports_record(silver a) {
    path   dir  = absolute(a->module_path);
    cstr   root = SILVER;
    size_t rl   = strlen(root);
    cstr   rel  = dir->chars;
    if (strncmp(rel, root, rl) == 0 && rel[rl] == '/') rel += rl + 1;
    char key[512];
    snprintf(key, sizeof(key), "%s", rel);
    for (char* c = key; *c; c++) if (*c == '/') *c = '-';
    path rec = f(path, "%o/build/%s.imported", a->install, key);
    FILE* fp = fopen(rec->chars, "w");
    if (!fp) return;
    each(a->imports, import, im)
        if (im->external_name)
            fprintf(fp, "%s\n", ((string)im->external_name)->chars);
    fclose(fp);
    build_status(a, "[%o] imports built: %o", a->name, rec);
}

static void progress_bar(char* bar, int width, double frac) {
    static const char* parts[] =
        { "", "▏", "▎", "▍", "▌", "▋", "▊", "▉" };
    double cells = frac * width;
    int full = (int)cells;
    int part = (int)((cells - full) * 8);
    int o = 0;
    for (int i = 0; i < full; i++) o += sprintf(bar + o, "█");
    if (full < width && part)
        o += sprintf(bar + o, "%s", parts[part]);
    int used = full + (part ? 1 : 0);
    for (int i = used; i < width; i++) bar[o++] = ' ';
    bar[o] = 0;
}

static void progress_render() {
    if (!isatty(2) || !progress_top[0]) return;
    int width = 0;
#ifndef _WIN32
    struct winsize ws;
    if (ioctl(2, TIOCGWINSZ, &ws) == 0)
        width = ws.ws_col;
#endif
    if (progress_lines == 2)
        fprintf(stderr, "\r\x1b[K\x1b[1A\r\x1b[K");
    else if (progress_lines == 1)
        fprintf(stderr, "\r\x1b[K");

    char top[640];
    snprintf(top, sizeof(top), "%s", progress_top);
    if (width > 0 && width < (int)sizeof(top) &&
        (int)strlen(top) > width) {
        if (width > 3) {
            top[width - 3] = '.';
            top[width - 2] = '.';
            top[width - 1] = '.';
        }
        top[width] = 0;
    }
    fprintf(stderr, "%s", top);
    progress_lines = 1;
    if (progress_sub_active && progress_sub[0]) {
        char sub[640];
        snprintf(sub, sizeof(sub), "%s", progress_sub);
        if (width > 0 && width < (int)sizeof(sub) &&
            (int)strlen(sub) > width) {
            if (width > 3) {
                sub[width - 3] = '.';
                sub[width - 2] = '.';
                sub[width - 1] = '.';
            }
            sub[width] = 0;
        }
        fprintf(stderr, "\n\r\x1b[K%s", sub);
        progress_lines = 2;
    }
    fflush(stderr);
    progress_active = true;
}

static void progress_clear_line() {
    if (!progress_active || !isatty(2)) return;
    if (progress_lines == 2)
        fprintf(stderr, "\r\x1b[K\x1b[1A\r\x1b[K");
    else
        fprintf(stderr, "\r\x1b[K");
    fflush(stderr);
    progress_active = false;
    progress_lines = 0;
}

// an error never prints on the tail of the progress line
// data crosses a dll only through the import attribute
extern AU_LINK_aether void (*aether_error_prelude)(void);
extern AU_LINK_Au     void (*au_print_prelude)(void);
extern AU_LINK_Au     void (*au_print_after)(void);
extern AU_LINK_Au     FILE* au_print_mirror;
#undef verify
#define verify(a, t, ...) ({ if (!(a)) { progress_clear_line(); \
    au_verify_fail(seq, (symbol)t, ## __VA_ARGS__); } true; })

// SILVER_EVENTS=<file>: the build as lines another program reads as
// they land (orbiter's installs): module <name> <percent>, and
// step <name> <phase> <percent>; terminal or not. without it, every
// build writes install/tmp/builds/<module>.events: begin <pid>, the
// lines, end <exit code> (orbiter shows an app updating)
static char progress_default[1024];

static FILE* progress_events() {
    static bool  tried = false;
    static FILE* ef    = NULL;
    if (tried) return ef;
    const char* p = getenv("SILVER_EVENTS");
    if (p && p[0]) {
        tried = true;
        ef = fopen(p, "a");
    } else if (progress_default[0]) {
        tried = true;
        ef = fopen(progress_default, "w");
        if (ef) {
            fprintf(ef, "begin %d\n", (int)getpid());
            fflush(ef);
        }
    }
    return ef;
}

// the root module's name: its build's events file
static void progress_events_for(cstr module) {
    if (!module || !module[0] || progress_default[0]) return;
    char nm[256];
    size_t n = strlen(module);
    while (n > 1 && module[n - 1] == '/') n--;
    cstr b = module + n;
    while (b > module && b[-1] != '/') b--;
    size_t bn = (size_t)(module + n - b);
    if (bn >= sizeof(nm)) return;
    memcpy(nm, b, bn);
    nm[bn] = 0;
    if (bn > 3 && strcmp(nm + bn - 3, ".ag") == 0) nm[bn - 3] = 0;
    // a folder of their own: install/tmp holds many thousand files
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/install/tmp/builds", SILVER);
    mkdir(dir, 0755);
    snprintf(progress_default, sizeof(progress_default),
        "%s/%s.events", dir, nm);
    progress_events();
    // what it prints, kept beside its events: the build screen's log
    char lp[1024];
    snprintf(lp, sizeof(lp), "%s/%s.log", dir, nm);
    if (!getenv("SILVER_EVENTS")) au_print_mirror = fopen(lp, "w");
}

static void progress_event(const char* fmt, ...) {
    FILE* ef = progress_events();
    if (!ef) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(ef, fmt, ap);
    va_end(ap);
    fputc('\n', ef);
    fflush(ef);
}

// the build's last event: its exit code (written once: a fault's
// exit and the crash handlers end the same build)
AU_EXPORT void silver_build_end(int rc) {
    static bool ended = false;
    if (ended) return;
    ended = true;
    progress_event("end %d", rc);
}

// export reload ['trust']: a good build of the module is its own
// transaction; it marks the module tested and the running app reloads
// after it (reload ['tested'] waits for silver --test instead)
AU_EXPORT void silver_trust_mark(silver a) {
    if (!a || !a->install || !a->name) return;
    char rp[4300], buf[65536];
    snprintf(rp, sizeof(rp), "%s/export/%s.agi", a->install->chars,
             silver_install_name(a)->chars);
    FILE* fh = fopen(rp, "r");
    if (!fh) return;
    size_t n = fread(buf, 1, sizeof(buf) - 1, fh);
    fclose(fh);
    buf[n] = 0;
    char* l = strstr(buf, "\nreload:");
    if (!l && strncmp(buf, "reload:", 7) == 0) l = buf - 1;
    if (!l) return;
    char* end = strchr(l + 1, '\n');
    if (end) *end = 0;
    if (!strstr(l, "trust")) return;
    char tp[4300];
    snprintf(tp, sizeof(tp), "%s/tmp/%s.tested", a->install->chars,
             a->name->chars);
    FILE* tf = fopen(tp, "w");
    if (!tf) return;
    fprintf(tf, "%ld\n", (long)time(NULL));
    fclose(tf);
}

static void progress_draw(silver a, double frac) {
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    static silver last_mod   = null;
    static int    last_mille = -1;
    int mille = (int)(frac * 1000.0);
    if (a == last_mod && mille == last_mille) return;
    last_mod   = a;
    last_mille = mille;
    progress_event("module %s %d", a->name ? a->name->chars : "",
        (int)(frac * 100.0));
    if (a->verbose || !isatty(2)) return;
    const int width = 14;
    char bar[512];
    progress_bar(bar, width, frac);
    snprintf(progress_top, sizeof(progress_top), "%s %3d%% %s",
        bar, (int)(frac * 100.0), a->name ? a->name->chars : "");
    progress_render();
}

static void progress_command(symbol module, symbol phase, int percent,
                             symbol detail, bool done) {
    if (!done && module && phase)
        progress_event("step %s %s %d", module, phase, percent);
    if (!isatty(2)) return;
    if (done) {
        progress_sub_active = false;
        progress_sub[0] = 0;
        progress_render();
        return;
    }
    if (!module || !phase) return;
    const int width = 14;
    char bar[128];
    if (percent >= 0) {
        progress_bar(bar, width, (double)percent / 100.0);
        snprintf(progress_sub, sizeof(progress_sub),
            "%s %3d%% %s %s", bar, percent, module, phase);
    } else {
        progress_bar(bar, width, 0.0);
        snprintf(progress_sub, sizeof(progress_sub),
            "%s      %s %s", bar, module, phase);
    }
    progress_sub_active = true;
    progress_render();
}

static void progress_done(silver a) {
    if (!progress_active) return;
    progress_clear_line();
    progress_top[0] = 0;
    progress_sub[0] = 0;
    progress_sub_active = false;
}

static bool runnable_expect(Au_t mem) {
    if (mem->member_type != AU_MEMBER_FUNC ||
        mem->access_type != interface_expect ||
        mem->rtype != typeid(bool)) return false;
    arg_list(mem, arg) {
        Au_t type = au_arg_type((Au)arg);
        if (!type || !type->is_class) return false;
    }
    return true;
}

void silver_parse(silver a) {
    // aim codegen at the device BEFORE any IR exists: PE import/export
    // storage classes are decided as each global is created, not at emit
    if (a->platform && len(a->platform) && cmp(a->platform, "native") != 0)
        set_target((aether)a, platform_triple(a));

    efunc init = module_initializer(a);

    // what the compiler itself has registered: an import resolves against
    // this list first, so a missing name here is why a module isn't found
    if (a->verbose) {
        i64   n_mods = 0;
        Au_t* mods   = (Au_t*)module_list(&n_mods);
        print("registered modules (%i):", (int)n_mods);
        for (int i = 0; i < n_mods; i++)
            if (mods[i] && mods[i]->ident)
                print("  %s (%i members)%s", mods[i]->ident,
                    (int)mods[i]->members.count, mods[i]->is_hidden ? " hidden" : "");
    }

    // determine target arch/os — use --platform if set, otherwise host
    symbol target_arch = arch;
    bool   target_mac  = SILVER_IS_MAC;
    bool   target_lin  = SILVER_IS_LINUX;
    bool   target_win  = SILVER_IS_WINDOWS;

    if (a->platform && len(a->platform)) {
        string p = a->platform;
        // derive OS from platform name
        target_mac = strstr(p->chars, "apple")   != NULL || strstr(p->chars, "ios")     != NULL;
        target_lin = strstr(p->chars, "linux")   != NULL || strstr(p->chars, "jetson")  != NULL;
        target_win = strstr(p->chars, "windows") != NULL;
        // derive arch from platform name
        if      (strstr(p->chars, "x86_64") || strstr(p->chars, "x86-64"))  target_arch = "x86_64";
        else if (strstr(p->chars, "x86")    || strstr(p->chars, "i686"))    target_arch = "x86";
        else if (strstr(p->chars, "arm64")  || strstr(p->chars, "aarch64")
              || strstr(p->chars, "jetson") || strstr(p->chars, "ios"))     target_arch = "arm64";
        else if (strstr(p->chars, "arm32")  || strstr(p->chars, "armv7"))   target_arch = "arm32";
        else if (strstr(p->chars, "mips"))                                   target_arch = "mips";
        else if (strstr(p->chars, "riscv"))                                  target_arch = "riscv64";
    }
#ifndef NDEBUG
    Au_t m_debug = def_member(a->autype, "debug",   typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
#endif
    Au_t m_mac   = def_member(a->autype, "apple",   typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
    Au_t m_lin   = def_member(a->autype, "linux",   typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
    Au_t m_win   = def_member(a->autype, "windows", typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
    // every posix target: linux, apple, android. hosting, sockets and
    // process code that is the same on all of them gates on this one
    Au_t m_unix  = def_member(a->autype, "unix",    typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
    Au_t m_x86   = def_member(a->autype, "x86_64",  typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
    Au_t m_arm64 = def_member(a->autype, "arm64",   typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
    Au_t m_ios   = def_member(a->autype, "ios",     typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
    Au_t m_and   = def_member(a->autype, "android", typeid(bool), AU_MEMBER_VAR, AU_TRAIT_CONST);
    bool target_ios = a->platform && len(a->platform) && strstr(a->platform->chars, "ios") != NULL;
    bool target_and = target_is_android(a);

    etype_register((aether)a, (Au)m_debug, (Au)hold(e_operand(a, _bool(a->debug), etypeid(bool))), false);
    etype_register((aether)a, (Au)m_mac,   (Au)hold(e_operand(a, _bool(target_mac), etypeid(bool))), false);
    etype_register((aether)a, (Au)m_lin,   (Au)hold(e_operand(a, _bool(target_lin), etypeid(bool))), false);
    etype_register((aether)a, (Au)m_win,   (Au)hold(e_operand(a, _bool(target_win), etypeid(bool))), false);
    etype_register((aether)a, (Au)m_unix,  (Au)hold(e_operand(a, _bool(!target_win), etypeid(bool))), false);
    etype_register((aether)a, (Au)m_x86,   (Au)hold(e_operand(a, _bool(strcmp(target_arch, "x86_64") == 0), etypeid(bool))), false);
    etype_register((aether)a, (Au)m_arm64, (Au)hold(e_operand(a, _bool(strcmp(target_arch, "arm64")  == 0), etypeid(bool))), false);
    etype_register((aether)a, (Au)m_ios,   (Au)hold(e_operand(a, _bool(target_ios), etypeid(bool))), false);
    etype_register((aether)a, (Au)m_and,   (Au)hold(e_operand(a, _bool(target_and), etypeid(bool))), false);
    // the module's own share directory name (install/share/<share_name>)
    Au_t m_share = def_member(a->autype, "share_name", typeid(symbol), AU_MEMBER_VAR, AU_TRAIT_CONST);
    etype_register((aether)a, (Au)m_share, (Au)hold(e_operand(a,
        (Au)const_string(chars, silver_install_name(a)->chars), etypeid(symbol))), false);

    // AU_MEMBER_* constants — available as const i32 in all .ag code
    struct { const char* name; int value; } au_consts[] = {
        {"AU_MEMBER_NONE",      AU_MEMBER_NONE},
        {"AU_MEMBER_MODULE",    AU_MEMBER_MODULE},
        {"AU_MEMBER_TYPE",      AU_MEMBER_TYPE},
        {"AU_MEMBER_CONSTRUCT", AU_MEMBER_CONSTRUCT},
        {"AU_MEMBER_VAR",       AU_MEMBER_VAR},
        {"AU_MEMBER_FUNC",      AU_MEMBER_FUNC},
        {"AU_MEMBER_OPERATOR",  AU_MEMBER_OPERATOR},
        {"AU_MEMBER_CAST",      AU_MEMBER_CAST},
        {"AU_MEMBER_GETTER",    AU_MEMBER_GETTER},
        {"AU_MEMBER_SETTER",    AU_MEMBER_SETTER},
        {"AU_MEMBER_ENUMV",     AU_MEMBER_ENUMV},
        {"AU_MEMBER_OVERRIDE",  AU_MEMBER_OVERRIDE},
        {"AU_MEMBER_NAMESPACE", AU_MEMBER_NAMESPACE},
        {"AU_MEMBER_DECL",      AU_MEMBER_DECL},
        {"AU_MEMBER_MACRO",     AU_MEMBER_MACRO},
        {NULL, 0}
    };
    for (int i = 0; au_consts[i].name; i++) {
        Au_t m = def_member(a->autype, au_consts[i].name, typeid(i32), AU_MEMBER_VAR, AU_TRAIT_CONST);
        etype_register((aether)a, (Au)m, (Au)hold(e_operand(a, _i32(au_consts[i].value), etypeid(i32))), false);
    }

    // module-stem rust companion: <module>.rs binds automatically —
    // cbindgen emits its extern "C" header, imported like a C header
    string rs_stem = stem(a->module);
    path rs_file = f(path, "%o/%o.rs", a->module_path, rs_stem);
    if (exists(rs_file)) {
        path gen = f(path, "%o/%o_rs.h", a->build_dir, rs_stem);
        string cbg = f(string, "%o/bin/cbindgen", a->base_install ? a->base_install : a->install);
        if (!file_exists("%o", cbg)) cbg = string("cbindgen");
        validate(exec(a->verbose, "%o --lang c -o %o %o", cbg, gen, rs_file) == 0,
            "cbindgen failed for %o", rs_file);
        import rs_mdl = import(
            mod,           (aether)a,
            external_name, f(string, "%o_rs", rs_stem),
            module_source, rs_file,
            // a C header only: no Au headers are made for it
            is_au_rt,      true);
        rs_mdl->include_paths = hold(a(gen));
        push(a->imports, (Au)rs_mdl);
    }

    // suppress body parsing during statement loop — register names only
    void* saved_prepare = a->prepare_record;
    a->prepare_record = null;

    // the leading imports are known before we parse them: start the silver
    // module builds now so they overlap the imports that follow. only the
    // plain `import <name>` form — qualified and `with` forms stay serial.
    push_current(a);
    while (peek(a) && next_is(a, "import")) {
        token it   = peek(a);
        i64   line = it->line;
        consume(a, Syntax__keyword);
        token nm    = peek(a);
        token after = element(a, 1);
        bool  plain = nm && nm->chars && au_name_start(nm->chars) &&
                      !(after && after->line == line);
        if (plain) {
            bool  is_bin = false;
            path  m = module_exists(a, a(string(nm->chars)), true, &is_bin);
            if (m && !is_bin && eq(ext(m), "ag") &&
                compare(parent_dir(m), absolute(a->module)) != 0 &&
                !internal_source(a, m)) {
                silver og = a; while (og->is_external) og = og->is_external;
                bg_build_start(a, og, m, a->defs);
            }
        }
        while (peek(a) && peek(a)->line == line) consume(a, Syntax__none);
    }
    pop_tokens(a, false);

    i64 ntok = len(a->tokens);
    while (peek(a)) {
        progress_draw(a, 0.5 * (double)a->cursor / (double)(ntok ? ntok : 1));
        validate(parse_statement(a), "unexpected token found for statement: %o", peek(a));
        incremental_resolve(a);
    }

    // One pass after the module has declared its types.
    if (a->extensions) {
        each (a->extensions, path, ep)
            parse_extension(a, ep);
    }

    if ((a->test || a->publish) && !a->is_external) {
        bool any = false;
        members(a->autype, mem) {
            if (runnable_expect(mem)) { any = true; break; }
            if (mem->member_type == AU_MEMBER_TYPE && mem->is_class)
                members(mem, cm)
                    if (runnable_expect(cm)) { any = true; break; }
            if (any) break;
        }
        validate(any && !a->build_none,
            "--%s: module %o has no runnable expect tests",
            a->publish ? "publish" : "test", a->name);
    }


    /// resolve deferred aliases (types that weren't available during initial parse)
    /// multi-pass: aliases may depend on each other
    if (a->pending_aliases && len(a->pending_aliases)) {
        int count = len(a->pending_aliases) / 2;
        int resolved = 1;
        while (resolved) {
            resolved = 0;
            for (int i = 0; i < count; i++) {
                Au_t  alias_au     = (Au_t)a->pending_aliases->origin[i * 2];
                if (alias_au->src) continue;
                array alias_tokens = (array)a->pending_aliases->origin[i * 2 + 1];
                push_tokens(a, (tokens)alias_tokens, 0);
                etype target = read_etype(a, null);
                pop_tokens(a, false);
                if (target) {
                    alias_au->src = target->autype;
                    alias_au->meta.a = (Au_t)target->meta_a;
                    alias_au->meta.b = target->meta_b;
                    etype ealias = etype(mod, (aether)a, autype, alias_au,
                        meta_a, (Au)alias_au->meta.a, meta_b, alias_au->meta.b);
                    etype_register((aether)a, (Au)alias_au, (Au)hold(ealias), true);
                    e_typeid((aether)a, u(etype, alias_au));
                    resolved++;
                }
            }
        }
        for (int i = 0; i < count; i++) {
            Au_t alias_au = (Au_t)a->pending_aliases->origin[i * 2];
            validate(alias_au->src, "could not resolve deferred alias '%s'",
                alias_au->ident ? alias_au->ident : "?");
        }
    }

    // restore body parsing now that all type names are registered
    a->prepare_record = saved_prepare;

    /// phase 1: parse all record bodies so every class/struct name and member is registered
    members(a->autype, mem) {
        etype rec = (mem->is_class || mem->is_struct) ? u(etype, mem) : null;
        if (rec && !mem->is_system && !mem->is_schema && !rec->parsing && !rec->user_built)
            build_record_parse(a, rec);
    }

    // every func Class.method body must have met its declaration in the class
    if (a->out_defs)
        pairs(a->out_defs, i) {
            array d = (array)i->value;
            validate(!d || !len(d),
                "func %o: declare the method inside its class first", i->key);
        }

    /// phase 2: implement all LLVM types (records and free functions)
    members(a->autype, mem) {
        etype rec = (mem->is_class || mem->is_struct) ? u(etype, mem) : null;
        if (rec && !mem->is_system && !mem->is_schema && rec->user_built)
            build_record_implement(a, rec);
    }
    members(a->autype, mem) {
        etype e = u(etype, mem);
        if (is_func((Au)mem) && !mem->is_system && e && e != a->fn_init && !e->user_built)
            implement(e, false);
    }

    /// phase 3: build all functions (all LLVM types now complete)
    /// Flatten every function to a work-list, then build each body. The work-list
    /// is the unit of distribution for the per-context (lltype[core]) threaded
    /// codegen that builds on this; for now it runs serially in this instance.
    array work  = array(256);  // efuncs to implement, in deterministic order
    array wrec  = array(256);  // owning record per work item (etype, null for free fns)
    map   inits = map(hsize, 32);  // efunc -> needs build_init_preamble

    members(a->autype, mem) {
        etype rec = (mem->is_class || mem->is_struct) ? u(etype, mem) : null;
        if (!rec || mem->is_system || mem->is_schema || !rec->user_built) continue;
        if (!(rec->autype->is_class || rec->autype->is_struct)) continue;

        Au_t m_init = find_member(rec->autype, "init", AU_MEMBER_FUNC, 0, false);
        efunc init  = m_init ? u(efunc, m_init) : null;
        if (init) {
            push(work, (Au)init); push(wrec, (Au)rec);
            set(inits, (Au)init, (Au)_bool(true));
        }
        members(rec->autype, m) {
            efunc n = u(efunc, m);
            if (n && n != init) { push(work, (Au)n); push(wrec, (Au)rec); }
        }
    }
    members(a->autype, mem) {
        etype e = u(etype, mem);
        // strip_expect: expect tests are not emitted at all
        if (a->strip_expect && is_func((Au)mem) && mem->access_type == interface_expect)
            continue;
        if (is_func((Au)mem) && !mem->is_system && e && e != a->fn_init && !e->user_built) {
            push(work, (Au)e); push(wrec, null);
        }
    }

    int nwork    = len(work);
    silver aroot = a->is_external ? a->is_external : a;
    int    njobs = a->jobs > 0 ? a->jobs : aroot->jobs;
    int nthreads = njobs > 0 ? njobs : (int)sysconf(_SC_NPROCESSORS_ONLN) - 2;
    if (nthreads > nwork)     nthreads = nwork;
    if (nthreads > AU_CORES)  nthreads = AU_CORES; // one context per worker

    if (nthreads <= 1) {
        for (int i = 0; i < nwork; i++) {
            progress_draw(a, 0.5 + 0.5 * (double)i / (double)nwork);
            efunc    f2  = (efunc)work->origin[i];
            etype    rec = (etype)wrec->origin[i];
            callback pre = get(inits, (Au)f2) ? build_init_preamble : null;
            if (rec) push_scope(a, (Au)rec, 27);
            build_fn(a, f2, pre, null);
            if (rec) pop_scope(a);
        }
    } else {
        fn_worker_t* ws = (fn_worker_t*)calloc(nthreads, sizeof(fn_worker_t));
        pthread_t*   ts = (pthread_t*)  calloc(nthreads, sizeof(pthread_t));
        int done_ct = 0;
        for (int t = 0; t < nthreads; t++) {
            ws[t].a     = (silver)aether_clone((aether)a, t);
            ws[t].root  = a;
            ws[t].work  = work;
            ws[t].wrec  = wrec;
            ws[t].inits = inits;
            ws[t].first = t;
            ws[t].step  = nthreads;
            ws[t].done  = &done_ct;
            pthread_create(&ts[t], null, build_fn_worker, &ws[t]);
        }
        // the bar tracks completed functions; joins happen once all land
        for (;;) {
            int d = __atomic_load_n(&done_ct, __ATOMIC_RELAXED);
            progress_draw(a, 0.5 + 0.5 * (double)d / (double)(nwork ? nwork : 1));
            if (d >= nwork || a->error) break;
            usleep(20000);
        }
        string werr = null;
        for (int t = 0; t < nthreads; t++) {
            pthread_join(ts[t], null);
            if (ws[t].err && !werr) werr = ws[t].err;
            if (ws[t].a->error) a->error = true;
            // each worker's casts to take out, with the module's
            array we = ws[t].a->cast_edits;
            if (we && we != a->cast_edits) {
                if (!a->cast_edits) a->cast_edits = hold(array(alloc, 64));
                for (int k = 0; k < len(we); k++)
                    push(a->cast_edits, we->origin[k]);
            }
        }
        free(ts);
        // worker clones stay alive: dealloc would dispose shared LLVM state
        free(ws);
        if (werr) halt(werr, null);
    }


    members(a->autype, mem) {
        etype e = u(etype, mem);
        if (e && e->autype->is_alias)
            e_typeid(a, (etype)e);
    }


    // when done parsing, we are able to create a module schema (type_id definition) and the evar instance for the type_id (module_m with info/type)
    implement_type_id((etype)a);

    // explicit call to finalize the coverage globals
    // we need to not emit during init
    finalize_coverage(a);

    a->building_initializer = true;
    build_fn(a, init, build_init_preamble, null);
    a->building_initializer = false;
    cast_fixes_apply(a);
    progress_draw(a, 1.0);
    progress_done(a);
}

none aether_test_write(aether a);


// who throws away a Perfectly Good Watch?
#ifdef __linux__
i64 silver_watch(silver mod, path a, i64 last_mod, i64 millis) {
    int    fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    int    wd = inotify_add_watch(fd, a->chars, IN_MODIFY | IN_CLOSE_WRITE);
    char   buf[4096];
    struct stat st;

    while (1) {
        i64 ark_time = 0;
        each (mod->artifacts, path, ark) {
            i64 n = modified_time(ark);
            if (!ark_time || n > ark_time)
                ark_time = n;
        }
        i64 m = modified_time(a);
        if ((m > last_mod || ark_time > last_mod) && m != 0) {
            if (m > last_mod)
                last_mod = m;
            if (ark_time > last_mod)
                last_mod = ark_time;
            break;
        }
        // drain any pending events (old ones)
        read(fd, buf, sizeof(buf));

        // block until something *new* arrives
        int ln = read(fd, buf, sizeof(buf));
        if (ln > 0) continue;
        usleep(100000); // 100 ms safety
    }

    inotify_rm_watch(fd, wd);
    #undef close
    close(fd);
    return last_mod;
}
#else
i64 silver_watch(silver mod, path a, i64 last_mod, i64 millis) {
    while (1) {
        i64 ark_time = 0;
        each (mod->artifacts, path, ark) {
            i64 n = modified_time(ark);
            if (!ark_time || n > ark_time)
                ark_time = n;
        }
        i64 m = modified_time(a);
        if ((m > last_mod || ark_time > last_mod) && m != 0) {
            if (m > last_mod)
                last_mod = m;
            if (ark_time > last_mod)
                last_mod = ark_time;
            break;
        }
        usleep(100000); // 100 ms poll
    }
    return last_mod;
}
#endif

// not sure what this does on windows without a repo -- probably freezes everything.
// Au's byte hash (Au.c): exported, not in its header
u64 fnv1a_hash(const none* data, size_t length, u64 hash);

// the git repository holding a module's folder; null when none
static path git_project_of(path module_dir) {
    path dir = parent_dir(module_dir);
    while (dir && len(dir) > 1 && !dir_exists("%o/.git", dir))
        dir = parent_dir(dir);

    return (dir && len(dir) > 1) ? dir : null;
}

static path local_project(path dir) {
    if (!dir || !starts_with((string)dir, SILVER "/")) return null;
    if (starts_with((string)dir, SILVER "/checkout/"))
        return parent_dir(dir);
    return path(SILVER);
}

// a module's project: its repository, else the folder its own sits in
static path project_of(path module_file) {
    path md = parent_dir(module_file);
    path local = local_project(md);
    if (local) return local;
    path gp = md ? git_project_of(md) : null;
    return gp ? gp : (md ? parent_dir(md) : null);
}

static void exporter(silver a) {
    if (a->is_external || !len(a->exports))
        return;

    pairs(a->exports, i) {
        exports exp = (exports)i->value;
        if (!exp->version && !exp->areas)
            continue;
        path edir = f(path, "%o/export", a->install);
        make_dir(edir);
        string install_name = exp->install_name
            ? exp->install_name : (string)i->key;
        path efile = f(path, "%o/%o.agi", edir, install_name);
        if (compare(install_name, (string)i->key) != 0) {
            path legacy = f(path, "%o/%o.agi", edir, i->key);
            unlink(legacy->chars);
        }
        string body  = string(alloc, 256);
        if (exp->version)
            concat(body, f(string, "version: %o\n", exp->version));
        if (exp->areas)
            pairs(exp->areas, j) {
                array vals = (array)j->value;
                char line[1024];
                int  off = snprintf(line, sizeof(line), "%s: [", ((string)j->key)->chars);
                bool first = true;
                each(vals, string, v) {
                    char* col = strchr(v->chars, ':');
                    if (col)
                        off += snprintf(line + off, sizeof(line) - off, "%s'%.*s': %s",
                                        first ? "" : ", ", (int)(col - v->chars), v->chars, col + 1);
                    else
                        off += snprintf(line + off, sizeof(line) - off, "%s'%s'",
                                        first ? "" : ", ", v->chars);
                    first = false;
                }
                snprintf(line + off, sizeof(line) - off, "]\n");
                append(body, line);
            }
        save(efile, (Au)body, null);
    }
}

void llvm_reinit(silver);
aether aether_clone(aether, int);
void aether_reinit_startup(aether);
void emit_debug_loc(aether, cstr, u32, u32);
void update_current_file(aether, path);


static void prepare_record_cb(Au a_au, Au t_au) {
    silver a = (silver)a_au;
    etype  t = (etype)t_au;
    build_record_parse(a, t);
}

// --format output: a binary token-syntax map written to a caller-provided FILE (a->format)
// as a BYPRODUCT of the normal build — not a separate parse. a standalone --format pass
// would compete with the watcher's build and throw the build work away; instead the same
// parse that feeds codegen also stamps tokens (lexer + parser), and we dump that map to the
// file. the watcher re-runs the build on change, so the file stays current; the caller
// (orbiter) reads it and recolors. logging is irrelevant — the map is in the file, not
// stdout. the same build's stderr carries compilation diagnostics (file:line) for free.
//
// file layout (little-endian — root truncates + writes header, every module in the graph
// appends its sections during the build, root appends the end marker; magic words let the
// reader frame + resync, and detect a truncated/incomplete write):
//   header : u32 0x53464D54 ('SFMT')   u32 version(=2)
//   section: u32 0xC0DEFACE             u32 path_len, path_len bytes (canonical abs path),
//            i64 mtime (source modified time, ms — for incremental: skip re-tokenizing a
//            file whose section mtime matches the file on disk),
//            u32 token_count, token_count * { u32 line, u32 col, u32 len, u32 syntax }
//   end    : u32 0x00000000             (zero — can't collide with the section magic)
// the section path is the symlink-resolved absolute identity of the source file, so the
// caller matches a buffer regardless of how it opened it — we don't mess with identities.
// reader: read a u32 — C0DEFACE = section follows, 0 = clean end, EOF-before-either = truncated.
// SILVER_FMT_* live in the Au header: the reader is in Au.c and a version
// that moved on only one side is exactly the failure this prevents

static void fmt_u32(FILE* f, u32 v) { fwrite(&v, 4, 1, f); }

// the declared type of a name (a variable's or member's type, or a
// type itself), walked through pointers; sourced: only one with a
// source line (else any named type: Au's own have no line)
static Au_t fmt_type_walk(Au_t d, bool sourced) {
    if (!d) return null;
    Au_t t = d;
    if (d->member_type == AU_MEMBER_VAR) {
        // a collection's members are its element's: vec T, map T [K]
        if (d->meta.a && (d->meta.a->source || !sourced)) t = d->meta.a;
        else t = d->src;
    }
    for (int i = 0; t && i < 8; i++) {
        bool is_type = t->member_type == AU_MEMBER_TYPE || t->member_type == AU_MEMBER_NONE;
        if (!t->is_pointer && is_type && t->ident &&
            (!sourced || (t->source && t->src_line > 0)))
            return t;
        if (t->meta.a && t->meta.a != t) { t = t->meta.a; continue; }
        t = t->src;
    }
    return null;
}

static Au_t fmt_type_of(Au_t d)   { return fmt_type_walk(d, true); }
static Au_t fmt_type_name(Au_t d) { return fmt_type_walk(d, false); }

// a declaring file's 1-based index in the section's table
static u32 fmt_path_ix(cstr* dp, u32 np, cstr p) {
    for (u32 i = 0; i < np; i++) if (strcmp(dp[i], p) == 0) return i + 1;
    return 0;
}

typedef struct fmt_sec { char* path; unsigned char* buf; unsigned len; i64 mtime; } fmt_sec;
static fmt_sec* fmt_secs = null;
static int      fmt_nsec = 0;
static int      fmt_cap  = 0;

static void fmt_put(symbol path, unsigned char* buf, unsigned len, i64 mtime) {
    for (int i = 0; i < fmt_nsec; i++)
        if (strcmp(fmt_secs[i].path, path) == 0) {
            free(fmt_secs[i].buf);
            fmt_secs[i].buf = buf;
            fmt_secs[i].len = len;
            fmt_secs[i].mtime = mtime;
            return;
        }
    if (fmt_nsec == fmt_cap) {
        fmt_cap  = fmt_cap ? fmt_cap * 2 : 32;
        fmt_secs = realloc(fmt_secs, fmt_cap * sizeof(fmt_sec));
    }
    fmt_secs[fmt_nsec].path  = strdup(path);
    fmt_secs[fmt_nsec].buf   = buf;
    fmt_secs[fmt_nsec].len   = len;
    fmt_secs[fmt_nsec].mtime = mtime;
    fmt_nsec++;
}

// true if the format map already holds this file's section AND its stored mtime equals
// the file on disk — i.e. nothing changed, so re-tokenizing it would be a no-op.
static bool fmt_current(symbol path, i64 mtime) {
    if (mtime == 0) return false;
    for (int i = 0; i < fmt_nsec; i++)
        if (strcmp(fmt_secs[i].path, path) == 0)
            return fmt_secs[i].mtime == mtime;
    return false;
}

// serialize one parsed fmt_file (from Au's shared read_format) back into the exact .f
// section bytes, so silver_fmt_end can re-emit an unchanged file's section verbatim.
static unsigned char* fmt_serialize(fmt_file ff, u32* out_total) {
    cstr cp = (ff->source && len(ff->source)) ? ff->source->chars : "";
    u32  cl = (u32)strlen(cp);
    // lines is a vector of vector fmt_token
    vector  lv     = (vector)ff->lines;
    u32     nlines = lv ? (u32)lv->count : 0;
    vector* lns    = lv ? (vector*)lv->origin : null;
    u32  n = 0;
    for (u32 L = 0; L < nlines; L++) n += (u32)lns[L]->count;
    cstr* dp = calloc(n ? n * 3 : 1, sizeof(cstr));
    u32   np = 0;
    for (u32 L = 0; L < nlines; L++) {
        u32        nt  = (u32)lns[L]->count;
        fmt_token* tks = (fmt_token*)lns[L]->origin;
        for (u32 t = 0; t < nt; t++) {
            fmt_token tk = tks[t];
            if (tk->decl_source && !fmt_path_ix(dp, np, tk->decl_source->chars))
                dp[np++] = tk->decl_source->chars;
            if (tk->type_source && !fmt_path_ix(dp, np, tk->type_source->chars))
                dp[np++] = tk->type_source->chars;
            if (tk->type_name && !fmt_path_ix(dp, np, tk->type_name->chars))
                dp[np++] = tk->type_name->chars;
        }
    }
    u32 ptotal = 4;
    for (u32 i = 0; i < np; i++) ptotal += 4 + (u32)strlen(dp[i]);

    u32  total = 4 + 4 + cl + 8 + ptotal + 4 + nlines * 4 + n * 32;
    unsigned char* b = malloc(total);
    u32 o = 0;
    #define SP(v) do { u32 _v = (u32)(v); memcpy(b + o, &_v, 4); o += 4; } while (0)
    SP(SILVER_FMT_SECTION);
    SP(cl);
    memcpy(b + o, cp, cl); o += cl;
    i64 mt = ff->mtime; memcpy(b + o, &mt, 8); o += 8;
    SP(np);
    for (u32 i = 0; i < np; i++) {
        u32 pl = (u32)strlen(dp[i]);
        SP(pl);
        memcpy(b + o, dp[i], pl); o += pl;
    }
    SP(nlines);
    for (u32 L = 0; L < nlines; L++) {
        u32        nt  = (u32)lns[L]->count;
        fmt_token* tks = (fmt_token*)lns[L]->origin;
        SP(nt);
        for (u32 t = 0; t < nt; t++) {
            fmt_token tk = tks[t];
            u32 px = tk->decl_source ? fmt_path_ix(dp, np, tk->decl_source->chars) : 0;
            u32 tx = tk->type_source ? fmt_path_ix(dp, np, tk->type_source->chars) : 0;
            u32 nx = tk->type_name ? fmt_path_ix(dp, np, tk->type_name->chars) : 0;
            SP(tk->column); SP(tk->length); SP(tk->syntax);
            SP(px); SP(tk->decl_line); SP(tx); SP(tk->type_line); SP(nx);
        }
    }
    #undef SP
    free(dp);
    *out_total = total;
    return b;
}

// load the caller-provided map into memory (via Au's single shared read_format) so an
// unchanged module's section is reused and re-emitted as-is instead of rebuilt.
static void fmt_load(silver a) {
    for (int i = 0; i < fmt_nsec; i++) { free(fmt_secs[i].path); free(fmt_secs[i].buf); }
    fmt_nsec = 0;
    if (!a->format || !len(a->format)) return;
    vector files  = (vector)read_format(a->format);
    u32    nf     = files ? (u32)files->count : 0;
    Au*    fitems = files ? (Au*)files->origin : null;
    for (u32 fx = 0; fx < nf; fx++) {
        fmt_file ff = (fmt_file)fitems[fx];
        if (!ff->source || !len(ff->source)) continue;
        // a section for a moved/deleted file never re-tokenizes: drop it
        struct stat st;
        if (stat(ff->source->chars, &st) != 0) continue;
        u32 total = 0;
        unsigned char* b = fmt_serialize(ff, &total);
        fmt_put(ff->source->chars, b, total, ff->mtime);
    }
}

void silver_fmt_header(silver a) { fmt_load(a); }

void silver_fmt_end(silver a) {
    if (!a->format || !len(a->format)) return;
    // write to a sibling temp file, then atomically rename it into place. a reader
    // (orbiter's fmt_poll) therefore only ever opens a COMPLETE map — never a half-written
    // one mid-truncate, which showed up as random / missing syntax highlighting.
    path tmp = form(path, "%o.tmp", a->format);
    FILE* f = fopen(tmp->chars, "wb");
    if (!f) return;
    fmt_u32(f, SILVER_FMT_MAGIC);
    fmt_u32(f, SILVER_FMT_VERSION);
    for (int i = 0; i < fmt_nsec; i++)
        fwrite(fmt_secs[i].buf, 1, fmt_secs[i].len, f);
    fmt_u32(f, SILVER_FMT_END);
    fclose(f);
    rename(tmp->chars, a->format->chars);
}

// a token of this section's file (a replayed or imported token
// names another file, and its line is not this file's line)
static bool fmt_mine(token t, path src) {
    return !t->source || t->source == src
        || strcmp(t->source->chars, src->chars) == 0;
}

void silver_write_fmt(silver a, array toks) {
    if (!a->format || !a->format->count || !toks || !toks->count) return;
    path src = null;
    each(toks, token, t) if (t->source) { src = t->source; break; }
    if (!src) src = a->module_file;
    if (!src) return;
    path canon = absolute(src);                 // realpath: absolute + symlinks resolved
    cstr cp = (canon && len(canon)) ? canon->chars : src->chars;
    u32  cl = (u32)strlen(cp);
    i64  mt = modified_time((canon && len(canon)) ? canon : src);  // source mtime (ms)
    // unchanged file: the cached section from fmt_load is current — keep it, don't
    // overwrite with the (possibly under-classified) tokens of a skipped-body parse.
    if (fmt_current(cp, mt)) return;
    u32  n  = (u32)len(toks);

    // EXTERNALS. a token whose identifier resolves to a declaration in
    // another file: record which token, where it lives, and its kind.
    // never the Au_t itself -- the whole point is that jumping needs a
    // file and a line, and serializing type records is what costs
    // a POTENTIAL declaration per token, resolved by name: a type, or a
    // member of this module (which covers free functions). the map only
    // ever offers a candidate -- the editor is free to find nothing
    // declaring files interned once; each token names one by index. the
    // Au_t was stamped on the token as it parsed -- nothing resolves here
    cstr* dp = calloc(n ? n * 3 : 1, sizeof(cstr));
    u32   np = 0;
    each(toks, token, t) {
        Au_t d = t->decl;
        if (!d || !fmt_mine(t, src)) continue;
        if (d->source && d->src_line > 0 && !fmt_path_ix(dp, np, d->source))
            dp[np++] = d->source;
        Au_t ty = fmt_type_of(d);
        if (ty && !fmt_path_ix(dp, np, ty->source)) dp[np++] = ty->source;
        Au_t tn = fmt_type_name(d);
        if (tn && !fmt_path_ix(dp, np, tn->ident)) dp[np++] = tn->ident;
    }
    u32 ptotal = 4;
    for (u32 i = 0; i < np; i++) ptotal += 4 + (u32)strlen(dp[i]);

    // line-major: bucket the tokens by their 1-based source line
    u32 nlines = 0;
    each(toks, token, t) if (t->line >= 1 && fmt_mine(t, src) && (u32)t->line > nlines) nlines = (u32)t->line;
    u32* lcount = calloc(nlines ? nlines : 1, 4);
    u32  nv = 0;
    each(toks, token, t) if (t->line >= 1 && fmt_mine(t, src)) { lcount[t->line - 1]++; nv++; }

    u32  total = 4 + 4 + cl + 8 + ptotal + 4 + nlines * 4 + nv * 32;
    unsigned char* b = malloc(total);
    u32 o = 0;
    #define FMT_PUT(v) do { u32 _v = (u32)(v); memcpy(b + o, &_v, 4); o += 4; } while (0)
    FMT_PUT(SILVER_FMT_SECTION);
    FMT_PUT(cl);
    memcpy(b + o, cp, cl); o += cl;
    memcpy(b + o, &mt, 8); o += 8;              // i64 source mtime
    FMT_PUT(np);
    for (u32 i = 0; i < np; i++) {
        u32 pl = (u32)strlen(dp[i]);
        FMT_PUT(pl);
        memcpy(b + o, dp[i], pl); o += pl;
    }
    FMT_PUT(nlines);
    // records are variable-length: place each line's count now, then
    // drop tokens into their line's slots in one pass over toks
    u32* tpos = malloc((nlines ? nlines : 1) * sizeof(u32));
    for (u32 L = 0; L < nlines; L++) {
        memcpy(b + o, &lcount[L], 4);
        tpos[L] = o + 4;
        o += 4 + lcount[L] * 32;
    }
    each(toks, token, t) {
        if (t->line < 1 || !fmt_mine(t, src)) continue;
        Au_t d = t->decl;
        u32  px = 0, dln = 0;                   // 1-based; 0 = resolves nowhere
        if (d && d->source && d->src_line > 0) {
            for (u32 i = 0; i < np; i++)
                if (strcmp(dp[i], d->source) == 0) { px = i + 1; break; }
            dln = (u32)d->src_line;
        }
        Au_t ty = fmt_type_of(d);
        u32  tx = ty ? fmt_path_ix(dp, np, ty->source) : 0;
        u32  tln = ty ? (u32)ty->src_line : 0;
        Au_t tnm = fmt_type_name(d);
        u32  nx = tnm ? fmt_path_ix(dp, np, tnm->ident) : 0;
        u32 rec[8] = { (u32)t->column, (u32)len(t), (u32)t->syntax, px, dln, tx, tln, nx };
        memcpy(b + tpos[t->line - 1], rec, 32);
        tpos[t->line - 1] += 32;
    }
    #undef FMT_PUT
    free(tpos);
    free(lcount);
    free(dp);
    fmt_put(cp, b, total, mt);
}

// run a live app by default (build+run when invoked directly). recovers is_live for
// compile silver-host.c into build_dir/name (the live-app launcher binary) and
// return that path. rebuilt when silver-host.c is newer than the binary or
// the compile command changed. callers own their guard + symlink/live_binary.
static path build_silver_host(silver a) {
    path host_src = f(path, "%s/src/silver-host.c", SILVER);
    string share_name = silver_install_name(a);
    // app_ext is "" on unix and ".exe" here; exec cannot find it without one
    path host_dst = f(path, "%o/%o%s%s", a->build_dir, a->name,
        silver_build_tag(a), app_ext);
    verify(file_exists("%o", host_src), "silver-host.c not found at %o", host_src);
#ifdef __APPLE__
    cstr host_libs = ((string)f(string, "-isysroot \"%o\" -lAu -lm "
        "-framework Cocoa -framework IOKit -framework CoreFoundation "
        "-framework CoreGraphics -framework QuartzCore", a->isysroot))->chars;
#elif defined(_WIN32)
    // -lAu: the posix shims (dlopen, backtrace, basename, ...) live in posix.obj
    cstr host_libs = "-lAu -luser32 -lkernel32 -lshell32";
#else
    cstr host_libs = "-lAu -ldl -lm";
#endif
#ifdef _WIN32
    // the define cannot use shell quoting: nothing expands it before
    // CreateProcess, so the quotes are escaped for the command line instead.
    // the vk target enters at WinMain, so it links /SUBSYSTEM:WINDOWS and no
    // console opens beside the app; the console target keeps the default
    cstr subsystem = ((aether)a)->is_live ? "-Wl,/SUBSYSTEM:WINDOWS" : "";
    // link to a temp, then replace: a running app or a mid-scan file locks
    // the exe against in-place relink (LNK1168). the temp always writes.
    path host_out = f(path, "%o.new%i", host_dst, (i32)getpid());
    cstr host_fmt = "%s/install/bin/clang %s %s -o %o %o %s %s -D_CRT_SECURE_NO_WARNINGS -D_CRT_NONSTDC_NO_WARNINGS -D_CRT_DECLARE_NONSTDC_NAMES=0 -I%s/install/include -L%s/install/lib -DSILVER_ROOT=\\\"%s\\\" -DSILVER_SHARE_NAME=\\\"%o\\\" -DSILVER_BUILD_TAG=\\\"%s\\\"";
    // three SILVER slots here (-I, -L, SILVER_ROOT), not the four the
    // unix format takes: it has one more for -Wl,-rpath. a fourth made
    // every later argument land one slot early, and SILVER then met the
    // %o meant for share_name
    string cmd = f(string, host_fmt,
        SILVER, a->debug ? "-O0 -g" : "-O2", a->asan ? "-fsanitize=address -shared-libasan" : "", host_out, host_src, host_libs, subsystem, SILVER, SILVER, SILVER, share_name, silver_build_tag(a));
    // the temp name carries the pid: the record names the real output
    string key = f(string, host_fmt,
        SILVER, a->debug ? "-O0 -g" : "-O2", a->asan ? "-fsanitize=address -shared-libasan" : "", host_dst, host_src, host_libs, subsystem, SILVER, SILVER, SILVER, share_name, silver_build_tag(a));
#else
    // libAu resolves by soname: the tree's lib/ here, /usr/lib/<app>/ packaged
#ifdef __linux__
    // our lld: orbiter-os carries no system ld
    cstr  host_ld = "-fuse-ld=lld";
#else
    cstr  host_ld = "";
#endif
    string cmd = f(string, "%s/install/bin/clang %s %s %s -o %o %o %s -I%s/install/include -L%s/install/lib -Wl,-rpath,%s/install/lib -Wl,-rpath,'$ORIGIN/../lib/%o' -DSILVER_ROOT='\"%s\"' -DSILVER_SHARE_NAME='\"%o\"' -DSILVER_BUILD_TAG='\"%s\"'",
        SILVER, host_ld, a->debug ? "-O0 -g" : "-O2", a->asan ? "-fsanitize=address -shared-libasan" : "", host_dst, host_src, host_libs, SILVER, SILVER, SILVER, a->name, SILVER, share_name, silver_build_tag(a));
    // a glibc board's launcher: its arch, its sysroot, its own libAu
    // (the tree puts build/ beside lib/, as install has them)
    symbol tri = a->sysroot ? platform_triple(a) : "";
    if (a->sysroot && strstr(tri, "linux-gnu"))
        cmd = f(string, "%s/install/bin/clang -target %s --sysroot=%o -fuse-ld=lld %s -o %o %o -lAu -ldl -lm -I%s/install/include -L%s/platform/%o/lib -Wl,-rpath,'$ORIGIN/../lib' -DSILVER_ROOT='\"%s\"' -DSILVER_SHARE_NAME='\"%o\"' -DSILVER_BUILD_TAG='\"%s\"'",
            SILVER, tri, a->sysroot, a->debug ? "-O0 -g" : "-O2", host_dst, host_src, SILVER, SILVER, target_dir(a), SILVER, share_name, silver_build_tag(a));
    string key = cmd;
#endif
    // same source, same command: the host already built is the host
    path  cmd_rec = f(path, "%o.cmd", host_dst);
    if (file_exists("%o", host_dst) && file_exists("%o", cmd_rec) &&
        modified_time(host_dst) >= modified_time(host_src)) {
        string was = (string)load(cmd_rec, typeid(string), null);
        if (was && eq(was, key->chars)) return host_dst;
    }
    vexec(a->verbose, "silver-host", "%o", cmd);
#ifdef _WIN32
    verify(au_replace_file(host_out->chars, host_dst->chars) == 0,
        "could not replace %o: locked by another process", host_dst);
#endif
    save(cmd_rec, (Au)key, null);
    return host_dst;
}

// CACHED builds — the host binary (build_dir/name) persists from a prior build, so a
// fully-cached `silver <app>` still runs instead of silently building and exiting.
// execvp replaces this process; returns only when there's nothing to run (library /
// external sub-module / no host binary). windows cannot replace a process, so there
// it runs the app as a child and exits with its code — and the child is held in a
// kill-on-close job, so quitting silver quits the app with it.

#ifdef _WIN32
// the app cannot print to a console: it is linked /SUBSYSTEM:WINDOWS and its
// descriptors come back -2 (a live fd with nothing behind it), so its writes
// fail EBADF wherever they are made. it logs to install/tmp/<app>.log, and
// THIS process owns the console -- so tail that file while the app runs. this
// is what puts the app's output on screen the way an exec'd app does on unix
static void* live_log_tail(void* arg) {
    const char* path = (const char*)arg;
    long        pos  = 0;
    char        buf[4096];
    for (;;) {
        FILE* f = fopen(path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long end = ftell(f);
            if (end < pos) pos = 0;          // truncated: the app restarted it
            if (end > pos) {
                fseek(f, pos, SEEK_SET);
                size_t n;
                while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
                    fwrite(buf, 1, n, stdout);
                fflush(stdout);
                pos = end;
            }
            fclose(f);
        }
        usleep(50000);
    }
    return null;
}
#endif



// A first build has no registry to find these modules in.
static bool depends_on(path file, string app) {
    FILE* f = fopen(file->chars, "r");
    if (!f) return false;
    char line[1024];
    bool match = false, list = false;
    while (!match && fgets(line, sizeof(line), f)) {
        char* p = line;
        if (!list) {
            if (strncmp(p, "export", 6)) continue;
            p += 6;
            p += strspn(p, " \t");
            if (strncmp(p, "dependencies", 12)) continue;
            p += 12;
            p += strspn(p, " \t");
            if (*p != '[') continue;
            list = true;
        }
        for (; *p && *p != '#' && *p != ']'; p++) {
            if (*p != '\'' && *p != '"') continue;
            char* end = strchr(p + 1, *p);
            if (!end) break;
            if (!app || (end - p - 1 == len(app) &&
                !strncmp(p + 1, app->chars, len(app)))) {
                match = true;
                break;
            }
            p = end;
        }
        if (*p == ']') list = false;
    }
    fclose(f);
    return match;
}

static bool silver_recover_app(silver a);
static void silver_run_exports(silver a, bool dependent);

static void build_dependents(silver a) {
    if (a->is_external || a->target) return;
    path root = parent_dir(a->module_path);
    DIR* d = opendir(root->chars);
    if (!d) return;
    num count = len(a->exports);
    struct dirent* e;
    while ((e = readdir(d))) {
        cstr nm = e->d_name;
        if (*nm == '.' || !strcmp(nm, a->name->chars)) continue;
        if (e->d_type != DT_DIR && e->d_type != DT_LNK &&
            e->d_type != DT_UNKNOWN) continue;
        path file = f(path, "%o/%s/%s.ag", root, nm, nm);
        if (!depends_on(file, a->name)) continue;
        path mdir = parent_dir(file);
        silver dep = silver(module, mdir, breakpoint, a->breakpoint,
            verbose, a->verbose, is_external, a, is_child, a, release, a->release,
            clean, false, format, a->format,
            debug_type, a->debug_type, debugmember, a->debugmember);
        if (!dep) continue;
        if (dep->error) { a->error = true; continue; }
        // Runtime plugins install their own assets.
        silver_recover_app(dep);
        silver_run_exports(dep, true);
    }
    closedir(d);
    if (!a->error && len(a->exports) > count) exporter(a);
}

// --uninstall: everything the build wrote for this module goes — products,
// registry, share, syntax map. the imports were walked first, each dep
// removing itself by its manifest, so this is the last step before exit
static void uninstall_products(silver a) {
    string install_name = silver_install_name(a);
    exec(a->verbose,
        "rm -rf %o/lib%o.so %o/%o.artifacts %o/%o.product %o/%o.source "
        "%o/%o.o %o/%o.o.core*.o %o/%o-dbg.o %o/%o-dbg.o.core*.o %o/%o.bc %o/%o.ll %o/%o "
        "%o/export/%o.agi %o/share/%o %o/share/%o %o/syntax/%o.f",
        a->build_dir, install_name, a->build_dir, install_name,
        a->build_dir, install_name, a->build_dir, install_name,
        a->build_dir, a->name, a->build_dir, a->name,
        a->build_dir, a->name, a->build_dir, a->name,
        a->build_dir, a->name, a->build_dir, a->name, a->build_dir, a->name,
        a->install, install_name, a->install, install_name,
        a->install, a->name, a->install, a->name);
    print("[%o] uninstalled", a->name);
    exit(0);
}

// A plain app is its own product. A live app has a host.
static bool silver_recover_app(silver a) {
    if (((aether)a)->is_live) return true;
    if (a->platform && strstr(a->platform->chars, "ios")) {
        bool live = a->product && exec(false,
            "xcrun nm -gjU %o | grep -qx _silver_live_init", a->product) == 0;
        ((aether)a)->is_live = live;
        return live;
    }
    path host = f(path, "%o/%o%s%s", a->build_dir, a->name,
        silver_build_tag(a), app_ext);
    if (!file_exists("%o", host)) return false;
    if (a->product && !strcmp(host->chars, a->product->chars)) return true;
    ((aether)a)->is_live = true;
    if (!a->live_binary) a->live_binary = hold(host);
    return true;
}


static int silver_spawn_product(silver a, path bin, bool lib, path cwd,
                                cstr env, cstr env_force);
static string late_entry_name(silver a);

static void silver_live_run(silver a) {
    // a failed build must NOT launch (or relaunch) the app. execvp'ing the host on an
    // error makes the host re-trigger `silver <app>`, which fails and re-execs — the
    // infinite rebuild loop. on the first build (app never ran) we simply quit; main
    // returns non-zero so the live-host's rebuild sees the failure and aborts.
    if (a->error) {
        // silent before: a build that printed nothing still declined to launch,
        // which reads as "silver did nothing" -- say so instead
        if (!a->is_external && !a->build)
            print("[%o] not launching: the build reported an error", a->name);
        return;
    }
    build_dependents(a);
    if (a->error) return;
    // one map: the last coverage run's, cleared as this one starts
    if (((aether)a)->coverage && !a->is_external) {
        path lcov = f(path, "%o/tmp/coverage.lcov", a->install);
        make_dir(f(path, "%o/tmp", a->install));
        unlink(lcov->chars);
        setenv("SILVER_COVERAGE_LCOV", lcov->chars, 1);
    }
    // --lldb goes straight into a session, here or on the device. it execs
    // into lldb, so returning at all means it could not start one
    if (a->lldb && !a->is_external && !a->build) {
        device_debug(a);
        return;
    }
    // a device build runs THERE, not here — unless --build says stop at build
    if (a->target && !a->is_external) {
        if (!a->build) device_run(a);
        return;
    }
    // coverage library built directly: load it and run its exported tests
    if (((aether)a)->has_coverage && !a->is_external && !a->build) {
        void* h = dlopen(a->product->chars, RTLD_NOW);
        verify(h, "coverage: cannot load %o: %s", a->product, dlerror());
        int (*cov)(void) = (int(*)(void))dlsym(h, "silver_coverage_run");
        verify(cov, "coverage: silver_coverage_run not found in %o", a->product);
        exit(cov());
    }
    bool runnable = !a->is_external && silver_recover_app(a);
    if (!a->build && (a->run || runnable)) {
        int n = a->run ? len(a->run) : 0;
        char** argv = calloc(n + 4, sizeof(char*));
        path run_binary = a->live_binary ? a->live_binary : a->product;
        argv[0] = run_binary->chars;
        int i = 1;
        char leaks_n[16];
        if (au_leaks()) {
            snprintf(leaks_n, sizeof(leaks_n), "%d", au_leaks());
            argv[i++] = "--leaks";
            argv[i++] = leaks_n;
        }
        if (a->run) each(a->run, Au, arg) {
            argv[i++] = cast(string, arg)->chars;
        }
        argv[i] = NULL;
        verify(run_binary && file_exists("%o", run_binary),
            "cannot launch %o: no binary at %o", a->name, run_binary);
#ifdef _WIN32
        {   // put the app's output on this console while it runs
            static char lp[512];
            snprintf(lp, sizeof(lp), "%s/%s.log", temp_dir(), a->name->chars);
            // clear it FIRST: the tail starts at offset 0, so whatever the
            // last run left behind would be replayed to the console as if the
            // app had just printed it
            FILE* clr = fopen(lp, "wb");
            if (clr) fclose(clr);
            pthread_t lt;
            if (pthread_create(&lt, 0, live_log_tail, lp) == 0) {
                pthread_detach(lt);
                // WE are the console writer now. an app that also wrote to its
                // own stdout would print every line twice -- which it can do
                // whenever it happens to inherit a usable one (a pipe, say)
                setenv("SILVER_LOG_TAIL", "1", 1);
            }
        }
#endif
        // --test: the app runs its expect tests, reports, and exits
        if (a->test) setenv("SILVER_EXPECT", "1", 1);
        // the build is over: the app's run is not an update
        silver_build_end(0);
        execvp(argv[0], argv);
        fprintf(stderr, "execvp failed for %s: %s\n", argv[0], strerror(errno));
        _exit(1);
    }
    // --test on a library: there is no exe to run, so load it and let its module
    // init run the expects (the same load a --release gate does)
    if (a->test && !a->is_external && !a->build && a->product && file_exists("%o", a->product)) {
        string ex = ext(a->product);
        if (eq(ex, "so") || eq(ex, "dylib") || eq(ex, "dll")) {
            path share = f(path, "%o/share/%o", a->install, silver_install_name(a));
            make_dir(share);
            int st = silver_spawn_product(a, a->product, true, share, "SILVER_EXPECT", null);
            verify(WIFEXITED(st) && WEXITSTATUS(st) == 0, "expect tests failed for %o", a->name);
            return;
        }
    }
    // declining to run a directly-invoked app is never the intent: name the
    // flags that stopped it rather than exiting 0 with nothing said. NOT gated
    // on is_library -- a live app sets that true, which is exactly this case
    if (!a->is_external && !a->build)
        print("[%o] not launching: is_live=%s is_library=%s run=%i live_binary=%o product=%o",
            a->name, ((aether)a)->is_live ? "true" : "false",
            a->is_library ? "true" : "false",
            a->run ? (int)len(a->run) : 0, a->live_binary, a->product);
}

// run the product with an env flag set (SILVER_EXPORT / SILVER_EXPECT):
// module init does the work and exits 0. a library has no exe to spawn,
// so it is dlopen'd and its global ctor runs the init. returns wait status
static int silver_spawn_product(silver a, path bin, bool lib, path cwd,
                                cstr env, cstr env_force) {
#ifdef _WIN32
    // no fork: a library loads in a child silver instead
    setenv(env, "1", 1);
    if (env_force) setenv(env_force, "1", 1);
    // its own project, wherever silver was run
    string was_startup = getenv("SILVER_STARTUP") ?
        string(getenv("SILVER_STARTUP")) : null;
    path start = a->project_path ? a->project_path : path_startup();
    setenv("SILVER_STARTUP", start->chars, 1);
    int st = 0;
    {
        char self[4096];
        ssize_t sn = readlink("/proc/self/exe", self, sizeof(self) - 1);
        verify(sn > 0, "%s: cannot find silver's own exe", env);
        self[sn] = 0;
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        // an exe is the host: it records the launch dir, then cd's
        if (lib) posix_spawn_file_actions_addchdir_np(&fa, cwd->chars);
        string entry = late_entry_name(a);
        char* argv_lib[5] = { self, "--load-product", bin->chars,
            (char*)entry->chars, NULL };
        if (lib) setenv("SILVER_LATE_DEFER", "1", 1);
        char* argv_exe[2] = { bin->chars, NULL };
        char** argv = lib ? argv_lib : argv_exe;
        pid_t pid = 0;
        int   sp  = posix_spawn(&pid, argv[0], &fa, NULL, argv, environ);
        posix_spawn_file_actions_destroy(&fa);
        verify(sp == 0, "%s: cannot spawn %o: %s", env, bin, strerror(sp));
        verify(waitpid(pid, &st, 0) == pid, "%s: wait failed", env);
    }
    unsetenv(env);
    if (env_force) unsetenv(env_force);
    if (was_startup) setenv("SILVER_STARTUP", was_startup->chars, 1);
    else unsetenv("SILVER_STARTUP");
    unsetenv("SILVER_LATE_DEFER");
#else
    pid_t pid = fork();
    verify(pid >= 0, "%s: cannot start %o", env, bin);
    if (pid == 0) {
        auto_forget();
        setenv(env, "1", 1);
        if (env_force) setenv(env_force, "1", 1);
        // tests and exports resolve assets against their own project
        // through path_startup, wherever silver was run
        path start = a->project_path ? a->project_path : path_startup();
        setenv("SILVER_STARTUP", start->chars, 1);
        if (a->verbose) fprintf(stderr, "%s: startup %s\n", env, getenv("SILVER_STARTUP"));
        if (lib) {
            // a library has no main: module init does the work, exits 0.
            // an exe is the host: it records its launch cwd as the startup
            // and cd's to the share itself, so only a library is cd'd here
            chdir(cwd->chars);
#ifdef __APPLE__
            // metal dies in a forked child: a fresh silver loads it
            {
                path   self  = f(path, "%o/build/silver", a->install);
                string entry = late_entry_name(a);
                setenv("SILVER_LATE_DEFER", "1", 1);
                char* av[5] = { (char*)self->chars, "--load-product",
                    (char*)bin->chars, (char*)entry->chars, NULL };
                execv(av[0], av);
                _exit(1);
            }
#endif
            // an import the compiler already mapped comes back as the same
            // handle and its init never runs again: load a fresh copy
            path load = bin;
            void* pre = dlopen(bin->chars, RTLD_NOW | RTLD_NOLOAD);
            if (pre) {
                load = f(path, "%o/tmp/%s-%i.so", a->install, env, (i32)getpid());
                make_dir(f(path, "%o/tmp", a->install));
                exec(false, "cp %o %o", bin, load);
            }
            setenv("SILVER_LATE_DEFER", "1", 1);
            void* h = dlopen(load->chars, RTLD_NOW);
            if (!h) fprintf(stderr, "\x1b[38;2;255;140;140m%s: dlopen %s: %s\x1b[0m\n",
                env, load->chars, dlerror());
            // its tests and exports, outside the loader lock
            string entry = late_entry_name(a);
            void (*late)(void) = h ? (void(*)(void))dlsym(h, entry->chars) : null;
            if (late) late();
            if (pre) unlink(load->chars);
            _exit(late ? 0 : 1);
        }
        char* argv[2] = { bin->chars, NULL };
        execvp(argv[0], argv);
        _exit(1);
    }
    int st = 0;
    verify(waitpid(pid, &st, 0) == pid, "%s: wait failed", env);
#endif
    return st;
}


// the module's icon: images/icon.png, icons/icon.png or icon.png
static path silver_module_icon(silver a) {
    path icon = f(path, "%o/images/icon.png", a->module_path);
    if (!file_exists("%o", icon)) icon = f(path, "%o/icons/icon.png", a->module_path);
    if (!file_exists("%o", icon)) icon = f(path, "%o/icon.png", a->module_path);
    return file_exists("%o", icon) ? icon : null;
}

// the hicolor icon set under <icons>/<n>x<n>/apps/<name>.png: img's
// icons export scales the module's icon; SILVER_ICONS tells it what
static void silver_icon_set(silver a, path icons) {
    path icon = silver_module_icon(a);
    if (!icon) return;
    path img_so = f(path, "%o/libsilver-img.so", a->build_dir);
    verify(file_exists("%o", img_so), "icons need img built (silver --build img)");
    path img_share = f(path, "%o/share/silver-img", a->install);
    make_dir(img_share);
    make_dir(icons);
    string icon_spec = f(string, "%o;%o;%o", icon, icons, a->name);
    setenv("SILVER_ICONS", icon_spec->chars, 1);
    int ist = silver_spawn_product(a, img_so, true, img_share, "SILVER_EXPORT", "SILVER_EXPORT_FORCE");
    unsetenv("SILVER_ICONS");
    verify(WIFEXITED(ist) && WEXITSTATUS(ist) == 0, "icons failed for %o", a->name);
}

// <apps>/<name>.desktop running exec, with the icon by name
static void silver_desktop_entry(silver a, path apps, path exec) {
    make_dir(apps);
    string desktop = f(string,
        "[Desktop Entry]\nType=Application\nName=%o\nExec=%o\n"
        "Icon=%o\nCategories=Utility;\nTerminal=false\n", a->name, exec, a->name);
    path_save(f(path, "%o/%o.desktop", apps, a->name), (Au)desktop, null);
}

// --link: the user's own install of this app, as a package would do it
// system-wide: ~/.local/bin/<name> -> the binary, the hicolor icon set
// in ~/.local/share/icons and a .desktop in ~/.local/share/applications
static void silver_user_link(silver a) {
    if (!a->link) return;
    path bin  = a->live_binary ? a->live_binary : a->product;
    cstr home = getenv("HOME");
    if (!bin || !home || !*home) {
        print("--link: no binary or no HOME");
        return;
    }
    path ubin = f(path, "%s/.local/bin", home);
    make_dir(ubin);
    path lnk = f(path, "%o/%o", ubin, a->name);
    unlink(lnk->chars);
    if (symlink(bin->chars, lnk->chars) == 0)
        print("linked %o -> %o", lnk, bin);
    else
        print("--link: could not symlink into %o", ubin);
    cstr pathenv = getenv("PATH");
    if (!pathenv || !strstr(pathenv, ubin->chars))
        print("--link: %o is not on PATH", ubin);
    if (!silver_module_icon(a)) {
        print("--link: %o has no icon (images/icon.png): no desktop entry", a->name);
        return;
    }
    silver_icon_set(a, f(path, "%s/.local/share/icons/hicolor", home));
    silver_desktop_entry(a, f(path, "%s/.local/share/applications", home), lnk);
    print("linked %o.desktop with its icon", a->name);
}

#ifdef __APPLE__

// --release on an app: stage <Name>.app (MacOS/, lib/, share/<name>/ —
// the same shape path_share_path and the @executable_path/../lib rpath
// already resolve), sign it, and wrap it in a .dmg under install/packages
static void silver_package(silver a) {
    if (a->error || a->is_external || !a->release || a->test) return;
    if (!a->product || !file_exists("%o", a->product)) return;
    string name  = a->name;
    string share = silver_install_name(a);
    string ver = silver_release_version(a);
    verify(ver, "--release: %o exports no version (export 1.0.0)", name);
#if defined(__aarch64__)
    cstr arch = "arm64";
#else
    cstr arch = "x86_64";
#endif
    // packages outlive the install tree: they land in the module's own
    // repository, every platform's side by side
    path pkgs  = f(path, "%o/packages", a->project_path);
    path stage = f(path, "%o/tmp/%o-stage", a->install, name);
    path app   = f(path, "%o/%o.app", stage, name);
    path cts   = f(path, "%o/Contents", app);
    path macos = f(path, "%o/MacOS", cts);
    path lib   = f(path, "%o/lib", cts);
    path res   = f(path, "%o/Resources", cts);
    path shd   = f(path, "%o/share", cts);
    make_dir(pkgs);
    vexec(a->verbose, "package", "rm -rf %o", stage);
    make_dir(macos); make_dir(lib); make_dir(res); make_dir(shd);
    print("[%o] package: staging %o", name, app);

    path exe = f(path, "%o/%o", macos, name);
    vexec(a->verbose, "package", "cp %o %o", a->product, exe);
    vexec(a->verbose, "package", "chmod u+w %o", exe);
    array done = array(alloc, 64);
    bundle_dylibs(a, exe, lib, done);
    // only the bundle-relative rpath survives: the build tree's absolute
    // ones would resolve first on this machine and hide a packaging gap
    string rp = command_run((command)f(string,
        "otool -l %o | grep -A2 LC_RPATH | grep path | awk '{print $2}'", exe), false);
    array rps = split(rp, "\n");
    each(rps, string, r) {
        string t = trim(r);
        if (len(t) && t->chars[0] == '/')
            exec(false, "install_name_tool -delete_rpath %o %o", t, exe);
    }
    exec(false, "install_name_tool -add_rpath @executable_path/../lib %o 2>/dev/null", exe);

    path share_src = f(path, "%o/share/%o", a->install, share);
    if (dir_exists("%o", share_src))
        vexec(a->verbose, "package", "cp -RL %o %o/%o", share_src, shd, share);

    // icon: <module>/images/icon.png or <module>/icon.png; a release needs one
    path icon = f(path, "%o/images/icon.png", a->module_path);
    if (!file_exists("%o", icon)) icon = f(path, "%o/icon.png", a->module_path);
    verify(file_exists("%o", icon), "--release: %o has no icon (images/icon.png)", name);
    bool has_icon = true;
    {
        path iset = f(path, "%o/icon.iconset", stage);
        make_dir(iset);
        // icon.png is the master; a hand-drawn images/icon-<16..256>.png
        // replaces the scaled copy at that size
        int sizes[] = { 16, 32, 64, 128, 256, 512, 1024 };
        path by_size[7] = { 0 };
        for (int i = 0; i < 5; i++) {
            path alt = f(path, "%o/images/icon-%i.png", a->module_path, sizes[i]);
            by_size[i] = file_exists("%o", alt) ? alt : null;
        }
        for (int i = 0; i < 6; i++) {
            path s1 = by_size[i]     ? by_size[i]     : icon;
            path s2 = by_size[i + 1] ? by_size[i + 1] : icon;
            exec(false, "sips -z %i %i %o --out %o/icon_%ix%i.png >/dev/null",
                sizes[i], sizes[i], s1, iset, sizes[i], sizes[i]);
            exec(false, "sips -z %i %i %o --out %o/icon_%ix%i@2x.png >/dev/null",
                sizes[i] * 2, sizes[i] * 2, s2, iset, sizes[i], sizes[i]);
        }
        has_icon = exec(a->verbose, "iconutil -c icns %o -o %o/%o.icns", iset, res, name) == 0;
    }

    string icon_line = has_icon ?
        f(string, "  <key>CFBundleIconFile</key><string>%o.icns</string>\n", name) : string("");
    string plist = f(string,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\"><dict>\n"
        "  <key>CFBundleName</key><string>%o</string>\n"
        "  <key>CFBundleDisplayName</key><string>%o</string>\n"
        "  <key>CFBundleIdentifier</key><string>com.silver.%o</string>\n"
        "  <key>CFBundleExecutable</key><string>%o</string>\n"
        "  <key>CFBundlePackageType</key><string>APPL</string>\n"
        "  <key>CFBundleVersion</key><string>%o</string>\n"
        "  <key>CFBundleShortVersionString</key><string>%o</string>\n"
        "%s"
        "  <key>LSMinimumSystemVersion</key><string>12.0</string>\n"
        "  <key>NSHighResolutionCapable</key><true/>\n"
        "</dict></plist>\n",
        name, name, name, name, ver, ver, icon_line->chars);
    path_save(f(path, "%o/Info.plist", cts), (Au)plist, null);

    // ad-hoc signing runs locally; a Developer ID (--sign) ships. the
    // hardened runtime is what notarization checks for, and its library
    // validation rejects ad-hoc dylibs, so it comes only with an identity
    // a Developer ID in the keychain signs by itself; --sign overrides
    string ident = a->sign && len(a->sign) ? a->sign : trim(command_run((command)string(
        "security find-identity -v -p codesigning 2>/dev/null | "
        "grep 'Developer ID Application' | head -1 | sed 's/.*\"\\(.*\\)\"/\\1/'"), false));
    bool signed_ = ident && len(ident);
    verify(signed_, "--release: no Developer ID Application certificate in the keychain "
        "(developer.apple.com > Certificates)");
    cstr id      = signed_ ? ident->chars : "-";
    if (signed_) print("[%o] package: signing as %s", name, id);
    // --deep skips Contents/lib (not a standard nested-code dir), and the
    // hardened runtime's library validation rejects an unsigned dylib
    // one codesign process for all of it: the keychain asks once per process
    cstr   opts  = signed_ ? "--options runtime --timestamp" : "";
    string paths = string(alloc, 1024);
    each(done, string, leaf)
        concat(paths, f(string, "%o/%o ", lib, leaf));
    cstr quiet = a->verbose ? "" : " 2>/dev/null";
    verify(exec(a->verbose, "codesign --force %s --sign \"%s\" %o%o%s",
        opts, id, paths, app, quiet) == 0, "package: codesign failed for %o", app);

    path dmgdir = f(path, "%o/dmg", stage);
    make_dir(dmgdir);
    vexec(a->verbose, "package", "cp -R %o %o/", app, dmgdir);
    vexec(a->verbose, "package", "ln -s /Applications %o/Applications", dmgdir);
    path dmg = f(path, "%o/%o-%o-macos-%s.dmg", pkgs, name, ver, arch);
    verify(exec(a->verbose, "hdiutil create -quiet -volname %o -srcfolder %o -ov -format UDZO %o",
        name, dmgdir, dmg) == 0, "package: hdiutil failed for %o", dmg);
    if (signed_)
        verify(exec(a->verbose, "codesign --force --timestamp --sign \"%s\" %o%s", id, dmg, quiet) == 0,
            "package: codesign failed for %o", dmg);
    // notarytool store-credentials leaves a keychain item whose account is
    // the profile name: a stored profile notarizes by itself; --notarize picks one
    string profile = a->notarize && len(a->notarize) ? a->notarize : !signed_ ? null :
        trim(command_run((command)string(
            "security find-generic-password -s com.apple.gke.notary.tool 2>/dev/null | "
            "sed -n 's/.*\"acct\"<blob>=\"\\(.*\\)\"/\\1/p' | head -1"), false));
    // a Developer ID release ships notarized; --skip_notary is the opt-out
    if (signed_ && !a->skip_notary && !(profile && len(profile))) {
        // the team id is the parenthesized tail of the identity name
        cstr lp = strrchr(id, '('), rp = strrchr(id, ')');
        string team = lp && rp && rp > lp ? string(chars, lp + 1, ref_length, (int)(rp - lp - 1)) : string("<team-id>");
        fault("--release: notarization needs your Apple ID stored once (asks for an "
              "app-specific password from appleid.apple.com):\n"
              "  xcrun notarytool store-credentials silver --apple-id <apple-id> --team-id %o\n"
              "or pass --skip_notary to ship unnotarized", team);
    }
    if (profile && len(profile) && !a->skip_notary) {
        print("[%o] package: notarizing with profile %o", name, profile);
        verify(exec(a->verbose, "xcrun notarytool submit %o --keychain-profile \"%o\" --wait",
            dmg, profile) == 0, "package: notarization failed for %o", dmg);
        verify(exec(a->verbose, "xcrun stapler staple %o", dmg) == 0,
            "package: staple failed for %o", dmg);
    }
    print("[%o] package: %o", name, dmg);
    vexec(a->verbose, "package", "rm -rf %o", stage);
    a->build = true; // a packaged release does not launch
}
#elif defined(__linux__)
// the ELF closure: every dependency ldd resolves under our install or build
// tree ships in lib/ (real files, not the versioned links); system libs stay
static void bundle_sos(silver a, path bin, path lib_dir, array done) {
    string inst  = trim(command_run((command)f(string, "readlink -f %o", a->install), false));
    string bld   = trim(command_run((command)f(string, "readlink -f %o", a->build_dir), false));
    string out   = command_run((command)f(string, "ldd %o", bin), false);
    array  lines = split(out, "\n");
    each(lines, string, ln0) {
        string ln  = trim(ln0);
        int    ar  = index_of(ln, "=> ");
        string dep = ar >= 0 ? mid(ln, ar + 3, len(ln) - ar - 3) : ln;
        int    sp  = index_of(dep, " (");
        if (sp > 0) dep = mid(dep, 0, sp);
        dep = trim(dep);
        if (!len(dep) || dep->chars[0] != '/') continue;
        string real = trim(command_run((command)f(string, "readlink -f %o", dep), false));
        if (!(starts_with(real, inst->chars) || starts_with(real, bld->chars))) continue;
        cstr   slash = strrchr(dep->chars, '/');
        string leaf  = string(slash + 1);
        if (index_of(done, (Au)leaf) >= 0) continue;
        push(done, (Au)leaf);
        vexec(a->verbose, "package", "cp -L %o %o/%o", dep, lib_dir, leaf);
        vexec(a->verbose, "package", "chmod u+w %o/%o", lib_dir, leaf);
    }
}

// ---- package writers: no distro tooling. tar, gzip and the coreutils sums
// are on every linux; the formats themselves are written here

static string sum_of(cstr tool, path p) {
    return trim(command_run((command)f(string, "%s %o | cut -d' ' -f1", tool, p), false));
}

static long size_of(path p) {
    struct stat st;
    return stat(p->chars, &st) == 0 ? (long)st.st_size : 0;
}

static void copy_into(FILE* out, path src) {
    FILE* in = fopen(src->chars, "rb");
    if (!in) return;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
}

// .deb = an ar archive of debian-binary, control.tar.gz, data.tar.gz, in
// that order; the 60-byte ar header is the whole format
static void ar_member(FILE* out, cstr name, path src) {
    long sz = size_of(src);
    fprintf(out, "%-16s%-12ld%-6d%-6d%-8s%-10ld`\n", name, 0L, 0, 0, "100644", sz);
    copy_into(out, src);
    if (sz & 1) fputc('\n', out);
}

static void write_deb(silver a, path stage, path root, string control, path deb) {
    path w = f(path, "%o/deb", stage);
    path c = f(path, "%o/control", w);
    make_dir(c);
    path_save(f(path, "%o/debian-binary", w), (Au)string("2.0\n"), null);
    path_save(f(path, "%o/control", c), (Au)control, null);
    vexec(a->verbose, "package", "tar --owner=0 --group=0 -C %o -czf %o/control.tar.gz ./control", c, w);
    vexec(a->verbose, "package", "tar --owner=0 --group=0 -C %o -czf %o/data.tar.gz ./usr", root, w);
    FILE* out = fopen(deb->chars, "wb");
    verify(out, "package: cannot write %o", deb);
    fputs("!<arch>\n", out);
    ar_member(out, "debian-binary",  f(path, "%o/debian-binary",  w));
    ar_member(out, "control.tar.gz", f(path, "%o/control.tar.gz", w));
    ar_member(out, "data.tar.gz",    f(path, "%o/data.tar.gz",    w));
    fclose(out);
}

// rpm: a lead, a signature header, the main header and a gzip'd newc cpio.
// a header is an index of 16-byte entries over a data store, all big-endian;
// entries ascend by tag and an immutable region entry at index 0 points at
// a trailer that closes the region (what the header digests cover)
typedef struct { i32 tag, type, offset, count; } rpm_ent;
typedef struct { rpm_ent ents[80]; int n; u8* data; int len, cap; } rpm_hdr;

enum { RT_CHAR = 1, RT_INT8, RT_INT16, RT_INT32, RT_INT64, RT_STRING, RT_BIN, RT_STRINGS, RT_I18N };

static void be32(u8* p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void be16(u8* p, u16 v) { p[0] = v >> 8; p[1] = v; }

static void rh_put(rpm_hdr* h, const void* p, int n) {
    if (h->len + n > h->cap) {
        h->cap = (h->len + n) * 2 + 256;
        h->data = realloc(h->data, h->cap);
    }
    memcpy(h->data + h->len, p, n);
    h->len += n;
}

static void rh_align(rpm_hdr* h, int al) {
    u8 z = 0;
    while (h->len % al) rh_put(h, &z, 1);
}

static rpm_ent* rh_ent(rpm_hdr* h, int tag, int type, int count) {
    verify(h->n < 80, "rpm: header entries exceeded");
    rpm_ent* e = &h->ents[h->n++];
    e->tag = tag; e->type = type; e->offset = h->len; e->count = count;
    return e;
}

static void rh_str(rpm_hdr* h, int tag, int type, cstr s) {
    rh_ent(h, tag, type, 1);
    rh_put(h, s, (int)strlen(s) + 1);
}

static void rh_strs(rpm_hdr* h, int tag, cstr* v, int n) {
    rh_ent(h, tag, RT_STRINGS, n);
    for (int i = 0; i < n; i++) rh_put(h, v[i], (int)strlen(v[i]) + 1);
}

static void rh_i32s(rpm_hdr* h, int tag, i32* v, int n) {
    rh_align(h, 4);
    rh_ent(h, tag, RT_INT32, n);
    for (int i = 0; i < n; i++) { u8 b[4]; be32(b, (u32)v[i]); rh_put(h, b, 4); }
}

static void rh_i16s(rpm_hdr* h, int tag, i32* v, int n) {
    rh_align(h, 2);
    rh_ent(h, tag, RT_INT16, n);
    for (int i = 0; i < n; i++) { u8 b[2]; be16(b, (u16)v[i]); rh_put(h, b, 2); }
}

static void rh_bin(rpm_hdr* h, int tag, u8* v, int n) {
    rh_ent(h, tag, RT_BIN, n);
    rh_put(h, v, n);
}

// index 0 is reserved for the region; close it with the trailer and write
static void rh_write(rpm_hdr* h, int region_tag, FILE* out) {
    u8 tr[16];
    be32(tr, region_tag); be32(tr + 4, RT_BIN); be32(tr + 8, (u32)(-(h->n * 16))); be32(tr + 12, 16);
    h->ents[0].tag = region_tag; h->ents[0].type = RT_BIN; h->ents[0].offset = h->len; h->ents[0].count = 16;
    rh_put(h, tr, 16);
    u8 magic[8] = { 0x8e, 0xad, 0xe8, 0x01, 0, 0, 0, 0 }, b[16];
    fwrite(magic, 1, 8, out);
    be32(b, h->n); be32(b + 4, h->len); fwrite(b, 1, 8, out);
    for (int i = 0; i < h->n; i++) {
        be32(b, h->ents[i].tag); be32(b + 4, h->ents[i].type);
        be32(b + 8, h->ents[i].offset); be32(b + 12, h->ents[i].count);
        fwrite(b, 1, 16, out);
    }
    fwrite(h->data, 1, h->len, out);
}

// the staged tree as rpm sees it: every file and link, and the dirs the
// package owns (its own under lib/ and share/; the system's are not ours)
typedef struct { char rel[1024]; struct stat st; char link[1024]; } rpm_file;
typedef struct { rpm_file* v; int n, cap; } rpm_files;

static int cstr_compare(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

static void rpm_walk(rpm_files* fs, path root, cstr rel, cstr own_lib, cstr own_share) {
    path dir = strlen(rel) ? f(path, "%o/%s", root, rel) : root;
    DIR* d = opendir(dir->chars);
    if (!d) return;
    // sorted, so the header and the payload agree with rpm's own order
    struct dirent* e;
    char** names = null;
    int    nn = 0, ncap = 0;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (nn == ncap) { ncap = ncap * 2 + 32; names = realloc(names, ncap * sizeof(char*)); }
        names[nn++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, nn, sizeof(char*), cstr_compare);
    for (int ni = 0; ni < nn; ni++) {
        char sub[1024];
        snprintf(sub, sizeof(sub), "%s%s%s", rel, strlen(rel) ? "/" : "", names[ni]);
        path p = f(path, "%o/%s", root, sub);
        struct stat st;
        if (lstat(p->chars, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        bool owned  = strncmp(sub, own_lib, strlen(own_lib)) == 0 ||
                      strncmp(sub, own_share, strlen(own_share)) == 0;
        if (!is_dir || owned) {
            if (fs->n == fs->cap) { fs->cap = fs->cap * 2 + 64; fs->v = realloc(fs->v, fs->cap * sizeof(rpm_file)); }
            rpm_file* rf = &fs->v[fs->n++];
            snprintf(rf->rel, sizeof(rf->rel), "%s", sub);
            rf->st = st;
            rf->link[0] = 0;
            if (S_ISLNK(st.st_mode)) {
                ssize_t ln = readlink(p->chars, rf->link, sizeof(rf->link) - 1);
                rf->link[ln > 0 ? ln : 0] = 0;
            }
        }
        if (is_dir) rpm_walk(fs, root, sub, own_lib, own_share);
    }
    for (int ni = 0; ni < nn; ni++) free(names[ni]);
    free(names);
}

static void cpio_entry(FILE* out, cstr name, u32 ino, u32 mode, u32 mtime, u32 nlink, u32 fsize) {
    u32 nsz = (u32)strlen(name) + 1;
    fprintf(out, "070701%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x%08x",
        ino, mode, 0u, 0u, nlink, mtime, fsize, 0u, 0u, 0u, 0u, nsz, 0u);
    fwrite(name, 1, nsz, out);
    for (u32 pad = (110 + nsz) % 4; pad && pad < 4; pad++) fputc(0, out);
}

static void cpio_pad(FILE* out, u32 n) {
    for (u32 pad = n % 4; pad && pad < 4; pad++) fputc(0, out);
}

static void write_rpm(silver a, path stage, path root, cstr lower, string ver, cstr arch,
                      string name, string who, path rpm) {
    path w = f(path, "%o/rpm", stage);
    make_dir(w);
    char own_lib[256], own_share[256];
    snprintf(own_lib,   sizeof(own_lib),   "usr/lib/%s",   name->chars);
    snprintf(own_share, sizeof(own_share), "usr/share/%s", name->chars);
    rpm_files fs = { 0 };
    rpm_walk(&fs, root, "", own_lib, own_share);
    int n = fs.n;
    verify(n > 0, "package: nothing staged for %o", name);

    // the payload: newc cpio, names ./-prefixed, then gzip
    path cpio = f(path, "%o/payload.cpio", w);
    FILE* pf = fopen(cpio->chars, "wb");
    verify(pf, "package: cannot write %o", cpio);
    long total = 0;
    for (int i = 0; i < n; i++) {
        rpm_file* rf = &fs.v[i];
        char nm[1100];
        snprintf(nm, sizeof(nm), "./%s", rf->rel);
        bool lnk = S_ISLNK(rf->st.st_mode), dir = S_ISDIR(rf->st.st_mode);
        u32 fsz = lnk ? (u32)strlen(rf->link) : dir ? 0 : (u32)rf->st.st_size;
        cpio_entry(pf, nm, (u32)(i + 1), (u32)rf->st.st_mode, (u32)rf->st.st_mtime, dir ? 2 : 1, fsz);
        if (lnk)      fwrite(rf->link, 1, fsz, pf);
        else if (!dir) copy_into(pf, f(path, "%o/%s", root, rf->rel));
        cpio_pad(pf, fsz);
        total += fsz;
    }
    cpio_entry(pf, "TRAILER!!!", 0, 0, 0, 1, 0);
    fclose(pf);
    long payload_size = size_of(cpio);
    vexec(a->verbose, "package", "gzip -9 -n -f %o", cpio);
    path gz = f(path, "%o/payload.cpio.gz", w);

    // the main header
    rpm_hdr h = { 0 };
    rh_ent(&h, 0, 0, 0); // region, filled on write
    cstr  i18n[1] = { "C" };
    rh_strs(&h, 100, i18n, 1);
    string nvr = f(string, "%s-%o-1", lower, ver);
    rh_str(&h, 1000, RT_STRING, lower);
    rh_str(&h, 1001, RT_STRING, ver->chars);
    rh_str(&h, 1002, RT_STRING, "1");
    rh_str(&h, 1004, RT_I18N, name->chars);
    string desc = f(string, "%o %o", name, ver);
    rh_str(&h, 1005, RT_I18N, desc->chars);
    i32 now = (i32)time(NULL);
    rh_i32s(&h, 1006, &now, 1);
    i32 tsz = (i32)total;
    rh_i32s(&h, 1009, &tsz, 1);
    rh_str(&h, 1014, RT_STRING, "Proprietary");
    rh_str(&h, 1016, RT_I18N, "Applications");
    rh_str(&h, 1021, RT_STRING, "linux");
    rh_str(&h, 1022, RT_STRING, arch);
    i32*  sizes  = calloc(n, sizeof(i32)); i32* modes = calloc(n, sizeof(i32));
    i32*  zeros  = calloc(n, sizeof(i32)); i32* mtimes = calloc(n, sizeof(i32));
    i32*  vflags = calloc(n, sizeof(i32)); i32* ones  = calloc(n, sizeof(i32));
    i32*  inodes = calloc(n, sizeof(i32)); i32* diridx = calloc(n, sizeof(i32));
    cstr* digests = calloc(n, sizeof(cstr)); cstr* links = calloc(n, sizeof(cstr));
    cstr* users   = calloc(n, sizeof(cstr)); cstr* langs = calloc(n, sizeof(cstr));
    cstr* bases   = calloc(n, sizeof(cstr)); cstr* dirs  = calloc(n, sizeof(cstr));
    int   ndirs   = 0;
    for (int i = 0; i < n; i++) {
        rpm_file* rf = &fs.v[i];
        bool lnk = S_ISLNK(rf->st.st_mode), dir = S_ISDIR(rf->st.st_mode);
        sizes[i]  = lnk ? (i32)strlen(rf->link) : dir ? 0 : (i32)rf->st.st_size;
        modes[i]  = (i32)rf->st.st_mode;
        mtimes[i] = (i32)rf->st.st_mtime;
        vflags[i] = -1;
        ones[i]   = 1;
        inodes[i] = i + 1;
        digests[i] = (lnk || dir) ? "" : strdup(sum_of("sha256sum", f(path, "%o/%s", root, rf->rel))->chars);
        links[i]  = lnk ? rf->link : "";
        users[i]  = "root";
        langs[i]  = "";
        // /dir/ + base
        char full[1100];
        snprintf(full, sizeof(full), "/%s", rf->rel);
        cstr slash = strrchr(full, '/');
        bases[i] = strdup(slash + 1);
        char dn[1100];
        snprintf(dn, sizeof(dn), "%.*s/", (int)(slash - full), full);
        int di = -1;
        for (int k = 0; k < ndirs; k++) if (strcmp(dirs[k], dn) == 0) { di = k; break; }
        if (di < 0) { di = ndirs; dirs[ndirs++] = strdup(dn); }
        diridx[i] = di;
    }
    rh_i32s(&h, 1028, sizes, n);
    rh_i16s(&h, 1030, modes, n);
    rh_i16s(&h, 1033, zeros, n);
    rh_i32s(&h, 1034, mtimes, n);
    rh_strs(&h, 1035, digests, n);
    rh_strs(&h, 1036, links, n);
    rh_i32s(&h, 1037, zeros, n);
    rh_strs(&h, 1039, users, n);
    rh_strs(&h, 1040, users, n);
    string srpm = f(string, "%o.src.rpm", nvr);
    rh_str (&h, 1044, RT_STRING, srpm->chars);
    rh_i32s(&h, 1045, vflags, n);
    cstr prov[1] = { lower };
    rh_strs(&h, 1047, prov, 1);
    // what the payload relies on: ./-prefixed names, compressed file names,
    // sha256 file digests. rpm itself provides these
    i32  rflags[3] = { 0x100000A, 0x100000A, 0x100000A };
    cstr rnames[3] = { "rpmlib(CompressedFileNames)", "rpmlib(FileDigests)", "rpmlib(PayloadFilesHavePrefix)" };
    cstr rvers[3]  = { "3.0.4-1", "4.6.0-1", "4.0-1" };
    rh_i32s(&h, 1048, rflags, 3);
    rh_strs(&h, 1049, rnames, 3);
    rh_strs(&h, 1050, rvers, 3);
    rh_i32s(&h, 1095, ones, n);
    rh_i32s(&h, 1096, inodes, n);
    rh_strs(&h, 1097, langs, n);
    i32 pflags[1] = { 8 };
    rh_i32s(&h, 1112, pflags, 1);
    string pv = f(string, "%o-1", ver);
    cstr pver[1] = { pv->chars };
    rh_strs(&h, 1113, pver, 1);
    rh_i32s(&h, 1116, diridx, n);
    rh_strs(&h, 1117, bases, n);
    rh_strs(&h, 1118, dirs, ndirs);
    rh_str (&h, 1124, RT_STRING, "cpio");
    rh_str (&h, 1125, RT_STRING, "gzip");
    rh_str (&h, 1126, RT_STRING, "9");
    i32 algo[1] = { 8 };
    rh_i32s(&h, 5011, algo, 1);
    path hdr = f(path, "%o/header.bin", w);
    FILE* hf = fopen(hdr->chars, "wb");
    verify(hf, "package: cannot write %o", hdr);
    rh_write(&h, 63, hf);
    fclose(hf);

    // the signature header: digests of the main header, and of header+payload
    path both = f(path, "%o/header+payload.bin", w);
    vexec(a->verbose, "package", "cat %o %o > %o", hdr, gz, both);
    string sha1   = sum_of("sha1sum",   hdr);
    string sha256 = sum_of("sha256sum", hdr);
    string md5hex = sum_of("md5sum",    both);
    u8 md5[16];
    for (int i = 0; i < 16; i++) {
        unsigned v = 0;
        sscanf(md5hex->chars + i * 2, "%2x", &v);
        md5[i] = (u8)v;
    }
    rpm_hdr s = { 0 };
    rh_ent(&s, 0, 0, 0);
    rh_str(&s, 269, RT_STRING, sha1->chars);
    rh_str(&s, 273, RT_STRING, sha256->chars);
    i32 ssz = (i32)size_of(both);
    rh_i32s(&s, 1000, &ssz, 1);
    rh_bin(&s, 1004, md5, 16);
    i32 psz = (i32)payload_size;
    rh_i32s(&s, 1007, &psz, 1);
    path sig = f(path, "%o/sig.bin", w);
    FILE* sf = fopen(sig->chars, "wb");
    verify(sf, "package: cannot write %o", sig);
    rh_write(&s, 62, sf);
    // the main header starts 8-aligned
    for (long at = ftell(sf); at % 8; at++) fputc(0, sf);
    fclose(sf);

    // the lead, then the parts
    FILE* out = fopen(rpm->chars, "wb");
    verify(out, "package: cannot write %o", rpm);
    u8 lead[96] = { 0xed, 0xab, 0xee, 0xdb, 3, 0 };
    be16(lead + 6, 0);
    be16(lead + 8, (u16)(strcmp(arch, "aarch64") == 0 ? 19 : 1));
    snprintf((char*)lead + 10, 66, "%s", nvr->chars);
    be16(lead + 76, 1);
    be16(lead + 78, 5);
    fwrite(lead, 1, 96, out);
    copy_into(out, sig);
    copy_into(out, hdr);
    copy_into(out, gz);
    fclose(out);
    free(fs.v); free(h.data); free(s.data);
    free(sizes); free(modes); free(zeros); free(mtimes); free(vflags); free(ones);
    free(inodes); free(diridx); free(digests); free(links); free(users); free(langs); free(bases); free(dirs);
}

// --release on an app: stage the distros' own layout (/usr/bin/<name>,
// /usr/lib/<name>/, /usr/share/<name>/), a .desktop and the hicolor icon set
// (img's icons export scales it), then write .deb (debian/ubuntu), .rpm
// (fedora/suse) and .pkg.tar.zst (arch) into the module's packages/
static void silver_package(silver a) {
    if (a->error || a->is_external || !a->release || a->test) return;
    if (!a->product || !file_exists("%o", a->product)) return;
    string name  = a->name;
    string share = silver_install_name(a);
    string ver = silver_release_version(a);
    verify(ver, "--release: %o exports no version (export 1.0.0)", name);
#if defined(__aarch64__)
    cstr arch = "aarch64", deb_arch = "arm64";
#else
    cstr arch = "x86_64",  deb_arch = "amd64";
#endif
    // package names are lower-case on every distro
    char lower[128];
    int  li = 0;
    for (cstr c = name->chars; *c && li < 127; c++) lower[li++] = (char)tolower((unsigned char)*c);
    lower[li] = 0;
    cstr quiet = a->verbose ? "" : " >/dev/null 2>&1";

    // the distros' own layout: /usr/bin/<app>, its private closure in
    // /usr/lib/<app>/ (never bare /usr/lib), data in /usr/share/<share>/
    // packages outlive the install tree: they land in the module's own
    // repository, every platform's side by side
    path pkgs  = f(path, "%o/packages", a->project_path);
    path stage = f(path, "%o/tmp/%o-stage", a->install, name);
    path root  = f(path, "%o/root", stage);
    path bin   = f(path, "%o/usr/bin", root);
    path lib   = f(path, "%o/usr/lib/%o", root, name);
    path shd   = f(path, "%o/usr/share", root);
    path apps  = f(path, "%o/usr/share/applications", root);
    path icons = f(path, "%o/usr/share/icons/hicolor", root);
    make_dir(pkgs);
    vexec(a->verbose, "package", "rm -rf %o", stage);
    make_dir(bin); make_dir(lib); make_dir(shd); make_dir(apps); make_dir(icons);
    print("[%o] package: staging %o", name, root);

    // a live app: the host is the exe, the module .so rides in lib/<app>/
    // with <share>.product pointing the host at it (it readlinks that); an
    // empty <share>.source says no source is newer, so it never rebuilds
    bool live    = ((aether)a)->is_live && a->live_binary;
    path src_exe = live ? a->live_binary : a->product;
    path exe = f(path, "%o/%o", bin, name);
    vexec(a->verbose, "package", "cp -L %o %o", src_exe, exe);
    vexec(a->verbose, "package", "chmod u+w %o", exe);
    array done = array(alloc, 64);
    bundle_sos(a, exe, lib, done);
    if (live) {
        string leaf = path_filename(a->product);
        vexec(a->verbose, "package", "cp -L %o %o/%o", a->product, lib, leaf);
        vexec(a->verbose, "package", "chmod u+w %o/%o", lib, leaf);
        push(done, (Au)leaf);
        bundle_sos(a, f(path, "%o/%o", lib, leaf), lib, done);
        vexec(a->verbose, "package", "ln -sfn %o %o/%o.product", leaf, lib, share);
        path_save(f(path, "%o/%o.source", lib, share), (Au)string(""), null);
    }

    // the share is named after the app, as the bin is: no owner prefix
    path share_src = f(path, "%o/share/%o", a->install, share);
    if (dir_exists("%o", share_src))
        vexec(a->verbose, "package", "cp -RL %o %o/%o", share_src, shd, name);

    verify(silver_module_icon(a), "--release: %o has no icon (images/icon.png)", name);
    silver_icon_set(a, icons);
    silver_desktop_entry(a, apps, f(path, "/usr/bin/%o", name));

    string who_n =
        trim(command_run((command)string("git config user.name"), false));
    string who_e =
        trim(command_run((command)string("git config user.email"), false));
    string who   = f(string, "%o <%o>", len(who_n) ? who_n : string("silver"),
                                        len(who_e) ? who_e : string("silver@localhost"));

    // debian / ubuntu
    string control = f(string,
        "Package: %s\nVersion: %o\nSection: misc\nPriority: optional\nArchitecture: %s\n"
        "Maintainer: %o\nDescription: %o %o\n", lower, ver, deb_arch, who, name, ver);
    path deb = f(path, "%o/%s_%o_%s.deb", pkgs, lower, ver, deb_arch);
    write_deb(a, stage, root, control, deb);
    print("[%o] package: %o", name, deb);

    // fedora / suse: one rpm serves both
    path rpm = f(path, "%o/%s-%o-1.%s.rpm", pkgs, lower, ver, arch);
    write_rpm(a, stage, root, lower, ver, arch, name, who, rpm);
    print("[%o] package: %o", name, rpm);

    // arch: pacman reads .PKGINFO first in a zstd tar; no tool needed
    string size  = trim(command_run((command)f(string, "du -sb %o | cut -f1", root), false));
    string bdate = trim(command_run((command)string("date +%s"), false));
    string pkginfo = f(string,
        "pkgname = %s\npkgbase = %s\npkgver = %o-1\npkgdesc = %o %o\nurl = \n"
        "builddate = %o\npackager = %o\nsize = %o\narch = %s\n",
        lower, lower, ver, name, ver, bdate, who, size, arch);
    path_save(f(path, "%o/.PKGINFO", root), (Au)pkginfo, null);
    path arc = f(path, "%o/%s-%o-1-%s.pkg.tar.zst", pkgs, lower, ver, arch);
    verify(exec(a->verbose, "tar --zstd --owner=0 --group=0 -C %o -cf %o .PKGINFO usr", root, arc) == 0,
        "package: tar failed for %o", arc);
    print("[%o] package: %o", name, arc);
    vexec(a->verbose, "package", "rm -rf %o", stage);
    a->build = true; // a packaged release does not launch
}
#else
static void silver_package(silver a) { }
#endif

// export funcs are installation: run the product under SILVER_EXPORT
// (module init runs them, then exits 0) and wait — the build is not
// complete until the module's assets are baked. same launch as --test.
static void silver_run_exports(silver a, bool dependent) {
    if (a->error || (a->is_external && !dependent)) return;
    // a --fix_casts build rewrites source, it installs nothing
    for (silver p = a; p; p = p->is_child) if (p->fix_casts) return;
    // a cross product cannot run here; the native build ran them
    if (a->platform && len(a->platform) && cmp(a->platform, "native") != 0)
        return;
    path bin = a->live_binary ? a->live_binary : a->product;
    if (!bin || !file_exists("%o", bin)) return;
    // a cached build never learns is_library: the product's ext says it
    string ex  = ext(bin);
    bool   lib = eq(ex, "dylib") || eq(ex, "so") || eq(ex, "dll");
    // A cached plugin has no members. Its stamps decide.
    if (lib && !dependent && !a->export) {
        bool any = false;
        members(a->autype, mem)
            if (mem->member_type == AU_MEMBER_FUNC &&
                mem->access_type == interface_export) any = true;
        if (!any) return;
    }
    // exports write into the module's own share bundle
    path share = f(path, "%o/share/%o", a->install,
        silver_install_name(a));
    make_dir(share);
    print("[%o] export: running %o", a->name, bin);
    int st = silver_spawn_product(a, bin, lib, share, "SILVER_EXPORT",
        a->export ? "SILVER_EXPORT_FORCE" : null);
    // killed: say by what (a kill for memory prints no stack)
    verify(!WIFSIGNALED(st), "export funcs for %o died: signal %i (%s)",
        a->name, WTERMSIG(st), strsignal(WTERMSIG(st)));
    verify(WIFEXITED(st) && WEXITSTATUS(st) == 0,
        "export funcs failed for %o", a->name);
}

// One test run covers the product and its imports.
static void silver_run_tests(silver a) {
    if (a->error || a->is_external) return;
    if (!a->publish && (!a->release || a->test)) return;
    symbol action = a->publish ? "publish" : "release";
    path bin = a->live_binary ? a->live_binary : a->product;
    if (!bin || !file_exists("%o", bin))
        fault("%s: no test product for %o", action, a->name);
    // a cached build never learns is_library: the product's ext says it
    string ex  = ext(bin);
    bool   lib = eq(ex, "dylib") || eq(ex, "so") || eq(ex, "dll");
    path share = f(path, "%o/share/%o", a->install,
        silver_install_name(a));
    make_dir(share);
    print("[%o] %s: running expect tests in %o", a->name, action, bin);
    int st = silver_spawn_product(a, bin, lib, share, "SILVER_EXPECT", null);
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
        fault("%s: expect tests failed for %o", action, a->name);
    if (!a->publish) return;
    if (!a->exported_version || !len(a->exported_version))
        fault("--publish: module %o must export a version", a->name);
    string tag = f(string, "%o-%o", a->name, a->exported_version);
    command cmd = f(command, "git -C %o tag %o", a->project_path, tag);
    if (command_exec(cmd, false) != 0)
        fault("--publish: could not create tag %o", tag);
    print("[%o] created tag %o", a->name, tag);
}

// the ABI of what silver emits: bump it when object layouts, method
// slots, calls or the runtime calls change. a fix that leaves the
// emitted code as it was keeps it, and nothing rebuilds for it
#define SILVER_ABI 10

// the stamp a product is built under: the number above, and a hash
// of Au's own headers (its object layout), so that never goes unseen
static string silver_abi(path install) {
    static string stamp;
    if (stamp) return stamp;
    symbol names[] = { "Au", "object.h", "macros.h", "intern", "init",
                       "methods", "public" };
    u64 h = 0xcbf29ce484222325ull;
    for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++) {
        path   hp = f(path, "%o/include/Au/%s", install, names[i]);
        string tx = file_exists("%o", hp)
            ? (string)load(hp, typeid(string), null) : null;
        if (tx) h = fnv1a_hash(tx->chars, len(tx), h);
    }
    stamp = hold(f(string, "%i-%llx", SILVER_ABI,
                   (unsigned long long)h));
    return stamp;
}

// the stamp beside a product: <product>.abi
static path abi_path(path product) {
    return f(path, "%o.abi", product);
}

// built under the ABI this silver emits
static bool abi_current(path install, path product) {
    path p = abi_path(product);
    if (!file_exists("%o", p)) return false;
    string s = (string)load(p, typeid(string), null);
    return s && eq(s, silver_abi(install)->chars);
}

extern void aether_overlay(path install, path base);

// a line's indent, tabs as 4
static int line_indent(cstr s) {
    int n = 0;
    for (; *s == ' ' || *s == '\t'; s++) n += (*s == '\t') ? 4 : 1;
    return n;
}

// a func's header: words before 'func' are its modifiers only
static bool line_is_func(cstr s) {
    while (*s == ' ' || *s == '\t') s++;
    cstr fn = strstr(s, "func ");
    if (!fn) return false;
    cstr br = strchr(s, '[');
    if (br && br < fn) return false;
    for (cstr c = s; c < fn; c++)
        if (!isalpha((u8)*c) && *c != ' ') return false;
    return fn == s || fn[-1] == ' ';
}

// what another module sees of a source: its lines but comments,
// blank lines and the bodies of its funcs (a signature is kept
// whole, across its lines)
static u64 shape_hash(path p, u64 h) {
    string tx = file_exists("%o", p)
        ? (string)load(p, typeid(string), null) : null;
    if (!tx) return h ^ 0x9e3779b97f4a7c15ull;
    cstr s = tx->chars;
    int  body = -1;
    int  open = 0;
    while (*s) {
        cstr e = strchr(s, '\n');
        int  n = e ? (int)(e - s) : (int)strlen(s);
        char ln[4096];
        int  m = n < 4095 ? n : 4095;
        memcpy(ln, s, m);
        ln[m] = 0;
        while (m > 0 && (ln[m - 1] == ' ' || ln[m - 1] == '\t' ||
                         ln[m - 1] == '\r'))
            ln[--m] = 0;
        s = e ? e + 1 : s + n;
        int in = line_indent(ln);
        cstr t = ln + strspn(ln, " \t");
        if (!*t || *t == '#') continue;
        if (open > 0) {
            for (cstr c = t; *c; c++) open += (*c == '[') - (*c == ']');
            h = fnv1a_hash(t, strlen(t), h);
            continue;
        }
        if (body >= 0 && in > body) continue;
        body = -1;
        h = fnv1a_hash(t, strlen(t), h);
        if (line_is_func(ln)) {
            body = in;
            for (cstr c = t; *c; c++) open += (*c == '[') - (*c == ']');
            if (open < 0) open = 0;
        }
    }
    return h;
}

// an import's sources from its tree, its own imports' too
static void tree_files(map tree, array out) {
    if (!tree) return;
    pairs(tree, i) {
        push(out, i->key);
        if (instanceof(i->value, map))
            tree_files((map)i->value, out);
    }
}

// a silver source: its shape counts; a native one only its time
static bool is_ag(cstr s) {
    int n = (int)strlen(s);
    return n > 3 && strcmp(s + n - 3, ".ag") == 0;
}

// <product>.deps: each silver import, its shape, then its files:
//   M <module file> <shape>
//   F <source>
static path deps_path(path product) {
    return f(path, "%o.deps", product);
}

// Record nearer locations that would change an import.
static void record_lookup(FILE *fp, silver a) {
    path root = link_owner(a)->module_path;
    each(a->imports, import, im) {
        path src = im->module_source;
        if (!src || !is_ag(src->chars)) continue;
        string name = stem(src);
        for (path dir = a->module_path; dir; dir = parent_dir(dir)) {
            path file = f(path, "%o/%o/%o.ag", dir, name, name);
            if (!compare(file, src)) break;
            fprintf(fp, "L %s\n", file->chars);
            if (!compare(dir, root)) break;
        }
    }
}

static path new_internal_module(silver a) {
    path dp = deps_path(a->product_link);
    FILE *fp = fopen(dp->chars, "r");
    if (!fp) return null;
    char buf[4096];
    path found = null;
    while (fgets(buf, sizeof(buf), fp) && buf[0] == 'L') {
        buf[strcspn(buf, "\n")] = 0;
        if (file_exists("%s", buf + 2)) {
            found = path(buf + 2);
            break;
        }
    }
    fclose(fp);
    return found;
}

static void deps_write(silver a) {
    path dp = deps_path(a->product_link);
    FILE* fp = fopen(dp->chars, "w");
    if (!fp) return;
    record_lookup(fp, a);
    pairs(a->internal_modules, child)
        record_lookup(fp, (silver)child->value);
    if (a->deps_partial || !a->tree) {
        fputs("P\n", fp);
        fclose(fp);
        return;
    }
    pairs(a->tree, i) {
        map sub = instanceof(i->value, map);
        if (!sub || !len(sub)) continue;
        array files = array(alloc, 64);
        tree_files(sub, files);
        u64 h = 0xcbf29ce484222325ull;
        each(files, string, fl)
            if (is_ag(fl->chars)) h = shape_hash(path(fl->chars), h);
        fprintf(fp, "M %s %llx\n", ((string)i->key)->chars,
            (unsigned long long)h);
        each(files, string, fl) fprintf(fp, "F %s\n", fl->chars);
    }
    fclose(fp);
}

// every import's shape as the product was built against: the same,
// those whose sources are newer are rebuilt here and the product
// stands; changed, or nothing recorded, false
static bool deps_shapes_hold(silver a, silver og, u64 product_m) {
    path dp = deps_path(a->product_link);
    if (!file_exists("%o", dp)) return false;
    FILE* fp = fopen(dp->chars, "r");
    if (!fp) return false;
    array mods  = array(alloc, 16);
    array stale = array(alloc, 16);
    char  buf[4096];
    string mod = null;
    u64 want = 0, h = 0, newest = 0;
    bool ok = true;
    for (;;) {
        bool more = fgets(buf, sizeof(buf), fp) != null;
        if (more) buf[strcspn(buf, "\n")] = 0;
        // a module's lines end: its shape compared
        if (mod && (!more || buf[0] == 'M')) {
            if (h != want) { ok = false; break; }
            if (newest > product_m) push(stale, (Au)mod);
            mod = null;
        }
        if (!more) break;
        if (buf[0] == 'P') { ok = false; break; }
        if (buf[0] == 'M') {
            char mf[4000];
            unsigned long long w = 0;
            if (sscanf(buf + 2, "%3999s %llx", mf, &w) != 2) {
                ok = false; break;
            }
            mod = string(mf);
            push(mods, (Au)mod);
            want = w;
            h = 0xcbf29ce484222325ull;
            newest = 0;
        } else if (buf[0] == 'F' && mod) {
            path fl = path(buf + 2);
            if (!file_exists("%o", fl)) { ok = false; break; }
            if (is_ag(buf + 2)) h = shape_hash(fl, h);
            u64 m = modified_time(fl);
            if (m > newest) newest = m;
        }
    }
    fclose(fp);
    if (!ok) return false;
    // body edits only: those imports are built now, ours stands
    each(stale, string, sm) {
        if (internal_source(a, path(sm->chars))) return false;
        if (a->base_install) aether_overlay(a->install, a->base_install);
        silver(module, path(sm->chars), breakpoint, a->breakpoint,
            verbose, a->verbose, is_external, og, is_child, a,
            release, a->release, clean, false, format, og->format,
            defs, null, debug_type, a->debug_type,
            debugmember, a->debugmember);
    }
    return true;
}

static void abi_write(path install, path product) {
    FILE* fp = fopen(abi_path(product)->chars, "w");
    if (!fp) return;
    fputs(silver_abi(install)->chars, fp);
    fclose(fp);
}

AU_EXPORT void silver_init(silver a) {
    if (a->publish) a->build = true;
    au_print_prelude     = progress_clear_line;
    au_print_after       = progress_render;
    aether_error_prelude = progress_clear_line;   // an error never prints on the tail of the progress line
    hold(a);

    // silver [flags] module [app-args…] — the module name is the separator;
    // Au stopped parsing there and the rest rides to the launched app as-is
    if (!a->is_external && !a->run && au_argv() && au_argv_stop() > 0) {
        cstrs av = au_argv();
        array r  = array(8);
        int i = au_argv_stop();
        if (!a->device && av[i] && !strcmp(av[i], "--device")) {
            verify(av[i + 1] && *av[i + 1], "--device needs a name");
            a->device = hold(string(av[i + 1]));
            i += 2;
        }
        for (; av[i]; i++) push(r, (Au)string(av[i]));
        if (len(r))
            a->run = hold(r);
    }

    // claimed before any device is inherited: the importer stashed this right
    // before constructing us, and the ctor is already at its prop-pair max
    if (g_host_build) {
        a->host_build = true;
        g_host_build  = false;
    }

    // an imported module builds for the SAME device as the module importing
    // it — the importer is linked here, so take it from there. a host_build
    // is the exception: the compiler runs HERE, so it has to load a library
    // this machine can open, and that copy is never linked into the product
    if ((!a->device || !len(a->device)) && a->is_child && !a->host_build) {
        silver up = (silver)a->is_child;
        if (up->device && len(up->device)) a->device = hold(up->device);
    }
    // the root's build is written down for orbiter
    if (!a->is_child && !a->is_external && a->module)
        progress_events_for(((path)a->module)->chars);
    // a timing run instruments every module in the tree, not just the root
    if (a->is_child && ((aether)(silver)a->is_child)->timing)
        ((aether)a)->timing = true;

    // --rsync pulls a device's sysroot again; with no device there is
    // nothing to pull, and silently doing nothing reads as success
    verify(!a->rsync || (a->device && len(a->device)),
        "--rsync names no device: pass -d <alias> to pull its sysroot again");

    // --device <name>: the device names its own platform, so no triple is typed.
    // a device serves its own sysroot — that is why no emulation is involved
    if (a->device && len(a->device)) {
        // the device list belongs to the USER, not to silver: look where the
        // command was typed first, then fall back to the silver root
        path here  = path_startup();
        path dpath = here ? f(path, "%o/devices.agi", here) : null;
        if (!dpath || !file_exists("%o", dpath))
            dpath = f(path, "%s/devices.agi", SILVER);
        Au   dent  = null;
        if (file_exists("%o", dpath)) {
            string dtext = (string)load(dpath, typeid(string), null);
            // the file IS the map: alias -> Device
            map dmap = (dtext && len(dtext)) ?
                (map)parse_agi(typeid(map), dtext->chars, null) : null;
            dent = dmap ? get(dmap, (Au)a->device) : null;
        }
        // Project modules take precedence over Silver's.
        const char* roots[] = {here ? here->chars : SILVER, SILVER};
        for (int i = 0; !dent && i < 2; ++i) {
            if (i && !strcmp(roots[0], roots[i])) break;
            DIR* sd = opendir(roots[i]);
            struct dirent* de;
            while (sd && !dent && (de = readdir(sd))) {
                if (de->d_name[0] == '.') continue;
                path ship = f(path, "%s/%s/%o.agi", roots[i],
                    de->d_name, a->device);
                if (!file_exists("%o", ship)) continue;
                string st = (string)load(ship, typeid(string), null);
                map sm = (st && len(st)) ?
                    (map)parse_agi(typeid(map), st->chars, null) : null;
                dent = sm ? get(sm, (Au)a->device) : null;
                if (dent) dpath = ship;
            }
            if (sd) closedir(sd);
        }
        verify(dent, "device '%o' not found in %o or any module's %o.agi",
            a->device, dpath, a->device);
        Device dev  = (Device)instanceof(dent, Device);
        if (!dev) {
            // untyped block (no 'alias: Device' on the line): take the fields
            map dinfo = (map)instanceof(dent, map);
            verify(dinfo, "device '%o': expected a Device block", a->device);
            string droot = (string)instanceof(get(dinfo, (Au)string("root")), string);
            dev = new0(Device);
            dev->platform = hold((string)instanceof(get(dinfo, (Au)string("platform")), string));
            dev->host     = hold((string)instanceof(get(dinfo, (Au)string("host")),     string));
            dev->run      = hold((string)instanceof(get(dinfo, (Au)string("run")),      string));
            if (droot) dev->root = hold(path(droot->chars));
        }
        verify(dev->platform && len(dev->platform),
            "device '%o' has no platform", a->device);
        a->target = hold(dev);
        // the device names the platform; a child's default "native" yields too
        if (!a->platform || !len(a->platform) || cmp(a->platform, "native") == 0) {
            drop(a->platform);
            a->platform = hold(dev->platform);
        }

        // the device IS the sysroot: the exact libc, headers and library
        // versions the binary will run against. pulled once, then cached —
        // no image, no emulation. --rsync refreshes it
        path target = f(path, "%s/platform/%o", SILVER, target_dir(a));
        make_dir(target);
        path sysroot = f(path, "%o/sysroot", target);
        if (strstr(a->platform->chars, "ios") && !dev->fetch &&
                !dev->sysroot && !is_dir(sysroot)) {
            cstr sdk = strstr(a->platform->chars, "simulator")
                ? "iphonesimulator" : "iphoneos";
            string dir = trim(command_run((command)f(string,
                "xcrun --sdk %s --show-sdk-path", sdk), false));
            verify(dir && dir_exists("%o/usr", dir),
                "Xcode could not locate the %s SDK", sdk);
            sysroot = path(dir->chars);
        }
        a->sysroot   = hold(sysroot);
        // posix sysroots carry usr/, a windows SDK carries crt/ — either
        // one standing means the sysroot is already laid out
        path marker  = f(path, "%o/usr", sysroot);
        path marker2 = f(path, "%o/include", sysroot);
        // a fetched sysroot keeps the hash of the lines that made it:
        // a device whose lines changed fetches it again, from clean
        // one fetch at a time: two builds for a device share its
        // sysroot (a second waits, then finds it done)
        path   lockp   = f(path, "%o/.sysroot.lock", target);
        int    lockfd  = open(lockp->chars, O_CREAT | O_RDWR, 0644);
        if (lockfd >= 0) flock(lockfd, LOCK_EX);
        path   fetched = f(path, "%o/.fetched", sysroot);
        string fhash   = (dev->fetch && len(dev->fetch)) ? f(string, "%llx",
            (unsigned long long)fnv1a_hash(dev->fetch->chars,
                len(dev->fetch), 0xcbf29ce484222325ull)) : null;
        string had     = (fhash && file_exists("%o", fetched)) ?
            (string)load(fetched, typeid(string), null) : null;
        bool   changed = fhash && (is_dir(marker) || is_dir(marker2)) &&
            (!had || compare(trim(had), fhash) != 0);
        if (changed)
            print("[%o] its fetch lines changed: fetching the sysroot again",
                a->device);
        if (a->rsync || changed || (!is_dir(marker) && !is_dir(marker2))) {
            make_dir(sysroot);
            // the DEVICE says which paths are its sysroot and what to skip —
            // only it knows. these are its .devices.agi directives
            verify((dev->sysroot && len(dev->sysroot)) || (dev->fetch && len(dev->fetch)),
                "device '%o': add a 'sysroot:' line naming the paths to pull "
                "(e.g. /usr/include /usr/lib/*-linux-*), or a 'fetch:' command "
                "that lays one out", a->device);

            // some sysroots are assembled by a tool rather than copied: the
            // device names those commands; {sysroot} and every other property
            // of this build interpolate into them
            if (dev->fetch && len(dev->fetch)) {
                // a tarball transfers in full either way, and untarring over
                // the old tree can only add — so a rsync starts clean here
                if (a->rsync || changed) {
                    exec(false, "rm -rf %o", sysroot);
                    make_dir(sysroot);
                }
                print("[%o] fetching sysroot", a->device);
                // the fetch block is a list of commands, one per line; each
                // runs in turn and the first failure stops the pull
                array lines = split(dev->fetch, "\n");
                each (lines, string, ln) {
                    if (!len(ln)) continue;
                    string cmd = interpolate(ln, (Au)a);
                    if (exec(a->verbose, "%o", cmd) != 0) {
                        print("[%o] sysroot fetch failed: %o", a->device, cmd);
                        a->error = true;
                        if (lockfd >= 0) { flock(lockfd, LOCK_UN); close(lockfd); }
                        return;
                    }
                }
                save(fetched, (Au)fhash, null);
            } else {
                // no host means this machine — a device you can test against
                string src = (dev->host && len(dev->host)) ?
                    f(string, "%o:'%o'", dev->host, dev->sysroot) : hold(dev->sysroot);
                string skip = string(alloc, 128);
                if (dev->exclude && len(dev->exclude)) {
                    array pats = split(dev->exclude, " ");
                    each (pats, string, p)
                        if (len(p)) concat(skip, f(string, "--exclude='%o' ", p));
                }
                print("[%o] pulling sysroot from %s", a->device,
                    (dev->host && len(dev->host)) ? dev->host->chars : "this machine");
                // a glob that matches nothing is not an error: a device need
                // not carry every path a sibling device does
                // --delete prunes what the device dropped; never clear first,
                // since transferring only the differences is the whole point
                verify(exec(a->verbose,
                    "rsync -a --relative --copy-unsafe-links --ignore-missing-args "
                    "--delete %o%o %o/", skip, src, sysroot) == 0,
                    "sysroot pull failed for device '%o' — is rsync present on both ends?",
                    a->device);
            }
            verify(is_dir(marker) || is_dir(marker2),
                "device '%o': nothing landed in %o — check its sysroot: paths",
                a->device, sysroot);
            // merged-usr devices have /lib -> usr/lib, and libc.so's linker
            // script names the /lib form; mirror it so lld resolves inside
            if (!is_dir(f(path, "%o/lib", sysroot)))
                exec(false, "ln -sfn usr/lib %o/lib", sysroot);
            if (!is_dir(f(path, "%o/lib64", sysroot)) &&
                 is_dir(f(path, "%o/usr/lib64", sysroot)))
                exec(false, "ln -sfn usr/lib64 %o/lib64", sysroot);
        }
        if (lockfd >= 0) { flock(lockfd, LOCK_UN); close(lockfd); }
        // the header parse must see the DEVICE's headers: posix.h hides its
        // whole surface behind _WIN32, which a host parse never defines
        ((aether)a)->target_sysroot = hold(sysroot);
        // write the device's toolchain files now, so every build system has
        // them and you can point other tools at them too
        device_cmake_toolchain(a);
        device_meson_cross(a);
    }

    // codegen targets the device from here on: llvm emits every core's
    // object for that machine, so nothing external lowers the IR
    if (a->platform && len(a->platform) && cmp(a->platform, "native") != 0) {
        set_target((aether)a, platform_triple(a));
    }

    // expects live in every build, release included: --release runs them
    // as its gate (silver_run_tests) and they stay in the shipped product
    a->strip_expect = false;

    // `import M with ext…`: the importer stashed the ext path list here right before
    // constructing this instance — claim it (and clear) before the build runs below.
    if (g_import_with) {
        a->extensions = hold(g_import_with);
        g_import_with = null;
    }

    // top-level --listen flows down; imports inherit it here
    if (a->listen && !g_listen)
        g_listen = (string)hold((Au)a->listen);
    else if (!a->listen && g_listen)
        a->listen = (string)hold((Au)g_listen);

    if (!keywords) silver_module();

    bool is_once = !a->watch || a->is_external;

    if (a->version) {
        printf("silver 0.88\n");
        printf("Copyright (C) 2017 Kalen Novis White\n");
        printf("This is free software; see the source for LICENSE.  There is NO\n");
        printf("warranty; not even for MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.\n");
        return;
    }


    // this is a means by which we cache configurations of our module,
    // and prevent re-compilation when the date of the source is less than the product with name
    string defs_hash;
    if (len(a->defs)) {
        u64 hash = hash(a->defs);

        // lets get the first 6
        defs_hash = f(string, "%llx", hash);
        defs_hash = mid(defs_hash, 0, 6);
    } else
        defs_hash = string("");

#ifndef NDEBUG
    //a->asan         = true;
#endif
    a->exports      = map(hsize, 16);
    a->codegens     = map(hsize, 8);
    // a cross build keeps its own build dir: the toolchain stays at install
    // (native), but mips objects must never land beside the native ones
    a->build_dir    = (a->platform && len(a->platform) && cmp(a->platform, "native") != 0)
        ? f(path, "%s/platform/%o/build", SILVER, target_dir(a))
        : f(path, "%o/build", a->install);
    make_dir(a->build_dir);

    cstr src = getenv("SRC");
    a->src_loc = absolute(path(src ? src : "."));
    verify(dir_exists("%o", a->src_loc), "SRC path does not exist");

    // A drive letter is not a repository selector.
    if (!a->is_external && a->module) {
        cstr ms  = ((path)a->module)->chars;
        cstr col = strchr(ms, ':');
        cstr sl  = strchr(ms, '/');
        if (col && col - ms > 1 && (!sl || col < sl)) {
            cstr pe = sl ? sl : ms + strlen(ms);
            cstr nm = pe;
            while (nm > ms && nm[-1] != ':') nm--;
            drop(a->name);
            a->name = hold(string(chars, nm, ref_length, (int)(pe - nm)));
            a->imports = array(32);
            a->artifacts = array(32);
            a->resources = array(32);
            a->parse_f = parse_tokens;
            if (!a->git_service)
                a->git_service = hold(string("github.com"));
            cstr col2 = memchr(col + 1, ':', (size_t)(pe - col - 1));
            drop(a->git_owner);
            a->git_owner = hold(string(chars, ms, ref_length,
                (int)(col - ms)));
            drop(a->git_project);
            a->git_project = hold(string(chars, col + 1, ref_length,
                (int)((col2 ? col2 : pe) - col - 1)));
            // llvm_reinit is gated on module_file; give it one
            a->module_file = hold(f(path, "%o/%o.ag", a->build_dir, a->name));
            aether_reinit_startup((aether)a);
            string raw = string(ms);
            string import_text = f(string, "import %o", raw);
            if (!memchr(col + 1, ':', (size_t)(pe - col - 1))) {
                string head = mid(raw, 0, (int)(pe - ms));
                string selector = mid(raw, (int)(col - ms + 1),
                    (int)(pe - col - 1));
                string tail = sl ? mid(raw, (int)(sl - ms),
                    len(raw) - (int)(sl - ms)) : string("");
                import_text = f(string, "import %o:%o%o",
                    head, selector, tail);
            }
            a->tokens = hold(tokens(target, (Au)a, parser, parse_tokens,
                input, (Au)import_text));
            path entry = null;
            parse_import_target(a, a->build ? &entry : null);
            if (entry) {
                a->module = entry;
                drop(a->module_file);
                a->module_file = null;
                drop(a->tokens);
                a->tokens = null;
            } else {
                deploy_module_resources(a);
                if (!a->url_product) {
                    path p = f(path, "%o/build/%o", a->install, a->name);
                    if (exists(p)) a->url_product = hold(p);
                }
                if (!a->build && a->url_product && exists(a->url_product)) {
                    print("[silver] running %o", a->url_product);
                    fflush(stdout);
                    char* args[] = { (cstr)a->url_product->chars, NULL };
                    silver_build_end(0);
                    execvp(args[0], args);
                }
                return;
            }
        }
    }

    // module optimization is the module's own switch: -O2 unless --debug
    // (-O0 -g). --release is the separate test-then-ship path, and it never
    // builds a debug module
    if (a->release) a->debug = false;
    if (a->is_external) a->debug = ((silver)a->is_external)->debug;   // imports build the way the root does
    a->defs_expect  = map(hsize, 4);
    a->defs_used    = map(hsize, 4);
    a->defs_hash    = defs_hash;
    //a->import_cache = map();
    a->artifacts    = array(32);
    a->resources    = array(32);

    // each module owns its OWN tree node (this map): it holds this module's source files
    // and, as children, the tree map of every module it imports — so the nesting forms a
    // real dependency tree, with the root instance (from main) as the tree's root node.
    a->tree = hold(map(hsize, 16));

    verify(a->module && len(a->module), "required argument: module (path/to/module)");

    path cwd = path_cwd();
    // a relative name is from where silver ran, not its share dir
#ifndef _WIN32
    if (a->module->chars[0] != '/')
        a->module = f(path, "%o/%o", path_startup(), a->module);
#endif
    // accept dir or .ag file
    bool retry_path = false;
    if (cmp(ext(a->module), "ag") == 0) {
        a->module_file = hold(absolute(a->module));
        a->module      = parent_dir(a->module_file);
    } else {
        string m_stem  = stem(a->module);
        // realpath empties a path not there: the retry needs it
        if (dir_exists("%o", a->module))
            a->module  = absolute(a->module);
        a->module_file = f(path, "%o/%o.ag", a->module, m_stem);
        retry_path = true;
    }

    a->module_path = hold(a->module);
    u64  module_file_m  = modified_time(a->module_file);

    // see if we are specifying the module by its name alone, while inside the module folder
    // in that case we validate its parent folder to be the same name
    if (!module_file_m && retry_path && file_exists("%o.ag", a->module)) {
        a->module_file = absolute(f(path, "%o.ag", a->module));
        a->module      = parent_dir(a->module_file);
        drop(a->module_path);
        a->module_path = hold(a->module);
        module_file_m  = modified_time(a->module_file);
    }

    // search fallback paths if module file not found
    if (!module_file_m) {
        path silver_root = absolute(path(SILVER));
        path search_paths[] = {
            silver_root,
            f(path, "%o/featured", silver_root),
            NULL
        };
        string m_stem = stem(a->module_file);
        for (int i = 0; search_paths[i]; i++) {
            path try = f(path, "%o/%o/%o.ag", search_paths[i], m_stem, m_stem);
            u64  try_m = modified_time(try);
            if (try_m) {
                a->module_file = hold(try);
                a->module      = parent_dir(a->module_file);
                drop(a->module_path);
                a->module_path = hold(a->module);
                module_file_m  = try_m;
                break;
            }
        }
    }

    if (a->is_child && internal_source(a->is_child, a->module_file)) {
        silver owner = link_owner(a->is_child);
        a->internal_owner = owner;
        ((aether)a)->internal_module = true;
        a->project_path = hold(owner->project_path);
        a->git_owner = hold(owner->git_owner);
        a->git_project = hold(owner->git_project);
        a->git_service = hold(owner->git_service);
        cstr rel = a->module_path->chars + len(owner->module_path);
        a->build_dir = f(path, "%o/.internal/%o%s%s", a->build_dir,
            owner->share_name, silver_build_tag(a), rel);
        make_dir(a->build_dir);
    } else if ((a->project_path = local_project(a->module_path))) {
        if (eq(a->project_path, SILVER)) {
            a->git_owner = hold(string("ar-visions"));
            a->git_project = hold(string("silver"));
        } else if (starts_with((string)a->project_path, SILVER "/checkout/")) {
            path owner = parent_dir(a->project_path);
            a->git_owner = hold(path_filename(owner));
            a->git_project = hold(path_filename(a->project_path));
        }
        if (!a->git_service) a->git_service = hold(string("github.com"));
    } else if ((a->project_path = git_project_of(a->module_path))) {
        path af = a->module ? directory(a->module) : path_cwd();
        git_remote_info(af, &a->git_service, &a->git_owner,
            &a->git_project);
        // a repository git refuses (another user's files, as root
        // at a boot) must not build under another product name
        if (!a->git_owner) {
            command chk = (command)f(string,
                "git -C %o rev-parse --git-dir", a->project_path);
            verify(command_exec(chk, false) == 0,
                "git cannot read the repository %o: a product is "
                "never named without it", a->project_path);
        }
    } else
        a->project_path = parent_dir(a->module_path);
    string install_name = silver_install_name(a);
    drop(((aether)a)->share_name);
    ((aether)a)->share_name = hold(install_name);
    symbol build_tag = silver_build_tag(a);
    string ext_tag   = silver_ext_tag(a);
    // an import built with its importer's settings keeps its own link
    // and records, as its product: a plain build never takes its place
    string dh = len(a->defs_hash) ? f(string, "-%o", a->defs_hash)
                                  : string("");
    a->product_link = f(path, "%o/%o%o%o%s.product", a->build_dir,
        install_name, ext_tag, dh, build_tag);
    a->artifacts_path = f(path, "%o/%o%o%o%s.artifacts", a->build_dir,
        install_name, ext_tag, dh, build_tag);
    a->source_path = f(path, "%o/%o%o%o%s.source", a->build_dir,
        install_name, ext_tag, dh, build_tag);
    if (!a->format || !len(a->format))
        a->format = f(path, "%o/syntax/%o.f", a->install, a->name);

    aether_reinit_startup((aether)a);
    
    // discover resource folders within module directory and register on the
    // nearest install owner: an overlay build keeps its own share bundle
    {
        silver og = resource_owner(a);
        collect_resource_dirs(og->resources, a->module_path);
        // A loaded plugin also reads its own share.
        if (og != a)
            collect_resource_dirs(a->resources, a->module_path);
        // bundle exists before imports parse: their > commands write into it
        deploy_module_resources(og);
    }

    // the newest own file, named in the build's reason
    path newer = null;
    // check extension modules (.ag files in same dir) — if any are newer, bust the cache
    // gen/ holds generated bodies: an edit there rebuilds too
    path ext_dirs[2] = { a->module_path, f(path, "%o/gen", a->module_path) };
    // a file removed from gen/ changes only the folder's time
    if (dir_exists("%o", ext_dirs[1])) {
        u64 gm = modified_time(ext_dirs[1]);
        if (gm > module_file_m) module_file_m = gm;
    }
    for (int di = 0; di < 2; di++) {
        DIR *dir = opendir(ext_dirs[di]->chars);
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL) {
                cstr n = entry->d_name;
                int  nl = strlen(n);
                if (nl <= 3 || strcmp(n + nl - 3, ".ag") != 0) continue;
                path ag = form(path, "%o/%s", ext_dirs[di], n);
                u64  m  = source_mtime(a, ag);
                if (m > module_file_m) { module_file_m = m; newer = ag; }
            }
            closedir(dir);
        }
    }

    // check all sources from previous build (stored in .source) — if any import's .ag is newer, bust cache
    // ours and our imports' apart: an import's own edit may leave
    // what we see of it as it was (deps_shapes_hold)
    u64    own_m   = module_file_m;
    string own_src = f(string, "%o/", parent_dir(a->module_file));
    if (file_exists("%o", a->source_path)) {
        FILE *sf = fopen(a->source_path->chars, "r");
        if (sf) {
            char buf[4096];
            while (fgets(buf, sizeof(buf), sf)) {
                buf[strcspn(buf, "\n")] = '\0';
                if (!*buf) continue;
                path src = path(buf);
                // a source the last build used is gone: rebuild
                u64  m   = file_exists("%o", src) ?
                    source_mtime(a, src) : (u64)current_time();
                if (m > module_file_m) { module_file_m = m; newer = src; }
                if (strncmp(buf, own_src->chars, len(own_src)) == 0
                        && m > own_m)
                    own_m = m;
                // also check sibling .ag files in the same dir (extension modules)
                path src_dir = parent_dir(src);
                if (src_dir) {
                    DIR *dir = opendir(src_dir->chars);
                    if (dir) {
                        struct dirent *entry;
                        while ((entry = readdir(dir)) != NULL) {
                            cstr n = entry->d_name;
                            int  nl = strlen(n);
                            if (nl <= 3 || strcmp(n + nl - 3, ".ag") != 0) continue;
                            path ag = form(path, "%o/%s", src_dir, n);
                            u64  am = source_mtime(a, ag);
                            if (am > module_file_m) {
                                module_file_m = am;
                                newer = ag;
                            }
                        }
                        closedir(dir);
                    }
                }
            }
            fclose(sf);
        }
    }

    // 1ms resolution time comparison (it could be nano-second based)
    bool update_product = true; //!a->is_external;
    string why       = null;   // the build's reason, said in the log
    path   rec_newer = null;   // a recorded source newer than the product

    // its own file, never one of the last build's sources standing in
    verify(modified_time(a->module_file), "module file not found: %o",
        a->module_file);
    push(a->include_paths, (Au)a->module); // add include folder just for our module (this was in aether's init, interfering with our filter logic)

    bool product_exists = !a->internal_owner &&
        file_exists("%o", a->product_link);
    u64  product_m      = product_exists ? modified_time(a->product_link) : 0;

    // a product built under another ABI (silver_abi) is stale; a
    // compiler rebuilt with the same one leaves it be
    bool abi_ok = product_exists && abi_current(a->install, a->product_link);
    // only imports newer: their shapes as built against, it stands
    bool shapes = false;
    if (abi_ok && !a->clean && product_m > own_m && product_m <= module_file_m) {
        silver og = a;
        while (og->is_external &&
               compare(((silver)og->is_external)->install, og->install) == 0)
            og = (silver)og->is_external;
        shapes = deps_shapes_hold(a, og, product_m);
    }
    if (abi_ok && (product_m > module_file_m || shapes)) {

        // .source, not .artifacts: the writer sends .ag/.c/.cc to .source and
        // everything else to .artifacts, so .artifacts holds ONLY .so/.a — which
        // the loop below skips. reading it made newest always 0, so a changed
        // dependency source never invalidated this product
        if (file_exists("%o", a->source_path) && modified_time(a->source_path) > 0) {
            string own_dir = f(string, "%o/", parent_dir(a->module_file));
            FILE *f = fopen(a->source_path->chars, "r");
            u64 newest = 0;
            if (f) {
                char buf[4096];
                while (fgets(buf, sizeof(buf), f)) {
                    buf[strcspn(buf, "\n")] = '\0';
                    if (!*buf) continue;
                    // a submodule's .so/.a is a LINK input, not a source: it
                    // being newer means the dep recompiled, which never
                    // invalidates OUR object code. only real sources (.source)
                    // decide staleness.
                    int bl = (int)strlen(buf);
                    if ((bl > 3 && strcmp(buf + bl - 3, ".so") == 0) ||
                        (bl > 2 && strcmp(buf + bl - 2, ".a")  == 0)) continue;
                    // an import's sources are its own: only ours decide
                    if (strncmp(buf, own_dir->chars, len(own_dir)) != 0)
                        continue;
                    path artifact = path(buf);
                    u64 m = modified_time(artifact);
                    if (m > newest) { newest = m; rec_newer = artifact; }
                }
                fclose(f);
            }
            // a dep .so is "stale relative to us" only if it's newer than OUR product —
            // deps are always rebuilt after our sources, so comparing to module_file_m
            // marked us dirty on every build. if no artifact post-dates the product, the
            // product already incorporates them → cached.
            if (!newest || newest < product_m)
                update_product = false;
        } else
            update_product = target_is_mobile(a);
    }

    // the reason so far: the product itself, or a source past it
    if (update_product) {
        if (a->internal_owner)
            why = f(string, "linked into %o", a->internal_owner->name);
        else if (!product_exists)
            why = f(string, "no product at %o", a->product_link);
        else if (!abi_ok)
            why = string("the product was built against another compiler (abi)");
        else if (product_m <= module_file_m)
            why = f(string, "%o (%llu) is newer than the product (%llu)",
                newer ? newer : a->module_file,
                (unsigned long long)module_file_m,
                (unsigned long long)product_m);
        else if (rec_newer)
            why = f(string, "a recorded source %o is newer than the product",
                rec_newer);
        else
            why = string("its sources changed");
    }
    if (!update_product) {
        path added = new_internal_module(a);
        if (added) {
            update_product = true;
            why = f(string, "new internal module %o", added);
        }
    }
    // Imports can be runtime plugins too.
    if (!update_product && !a->internal_owner &&
        !file_exists("%o/export/%o.agi", a->install, install_name) &&
        depends_on(a->module_file, null)) {
        update_product = true;
        why = string("the module registration is missing");
    }
    // an uninstall walks the imports for their ledgers: that is a parse
    if (a->clean || a->uninstall) {
        update_product = true;
        why = string(a->clean ? "--clean" : "--uninstall");
    }
    // export build none: always walk the imports (each is cached by its
    // own token); no product of ours decides it
    if (module_build_none(a->module_file)) {
        if (!update_product) why = string("export build none: its imports are walked");
        update_product = true;
    }
    // instrumented code is not the cached product: a timing run rebuilds
    if (((aether)a)->timing || ((aether)a)->coverage) {
        if (!update_product) why = string("an instrumented build (timing or coverage)");
        update_product = true;
    }
    // the syntax map is a product too: cached runs must not leave a map
    // older than the source (the editor withholds stale coloring)
    // none at all is no stale map: a shipped build (a phone) has none
    if (!a->is_external && a->format && len(a->format) &&
        file_exists("%o", a->format)) {
        u64 fmt_m = modified_time(a->format);
        // imports whose shapes held change nothing it shows
        if (fmt_m < ((shapes) ? own_m : module_file_m)) {
            if (!update_product)
                why = f(string, "the syntax map %o is older than the source", a->format);
            update_product = true;
        }
    }
    if (a->publish) {
        if (!update_product) why = string("--publish reads the version and tests");
        update_product = true;
    } else if (a->release && a->test) {
        if (!update_product) why = string("--release --test is never cached");
        update_product = true;
    }
    // (removed) root no longer force-rebuilt on --run: the dependency tree's transitive
    // .source now busts the root's cache precisely when any inner source changed, so the
    // blanket force is redundant — a no-change --run relinks/relaunches from cache.
    // --format is just the language service: the syntax map is written as a normal byproduct
    // of the build, with no special cache logic. a changed source rebuilds (and rewrites its
    // section); --clean forces a full rebuild (full map); an unchanged module is a cache hit
    // and keeps its existing section. nothing special here.

    a->mod = (aether)a;
    // one build per module per session, and concurrent instances WAIT for it.
    // the link unlinks its .so before writing it (silver_build_product), so a
    // second instance that proceeds on the same module either races into the
    // same output file or hands out a path whose file is mid-relink — which
    // reached dlopen as ENOENT ("cannot open shared object file")
    if (!a->internal_owner) {
        if (!silver_compiled) silver_compiled = hold(hold(map(hsize, 16)));
        pthread_mutex_lock(&compiled_lock);
        for (;;) {
            Au done = get(silver_compiled, (Au)compiled_key(a));
            if (done && instanceof(done, path)) {
                a->product = hold((path)done);
                pthread_mutex_unlock(&compiled_lock);
                // The importer needs the earlier build's sources.
                silver_tree_from_source(a);
                return;
            }
            building* owner = building_find(compiled_key(a)->chars);
            if (!owner) {
                building_add(compiled_key(a)->chars);
                break;
            }
            // A recursive import cannot wait for itself.
            if (pthread_equal(owner->owner, pthread_self())) break;
            pthread_cond_wait(&compiled_cond, &compiled_lock);
        }
        pthread_mutex_unlock(&compiled_lock);
    }

    // the root build says who asked for it and what it is named
    if (!a->is_external) {
        char asker[1024];
        build_asker(asker, sizeof(asker));
        build_status(a, "[%o] build asked by pid %d (%s) uid %d in %o; "
            "project %o, owner %s, product %o",
            a->name, (int)getppid(), asker, (int)getuid(), path_cwd(),
            a->project_path, a->git_owner ? a->git_owner->chars : "none",
            a->product_link);
    }
    if (update_product && !why) why = string("its sources changed");
    if (!update_product) {
        build_status(a, "[%o] up to date: %o", a->name, a->product_link);
        // a cached module still owns its dependency tree: the parent flattens
        // it into ITS .source, and an empty subtree here was why a module
        // built while its imports were current (spectra, speech) never saw
        // a later trinity change. the tree comes back from our own .source
        silver_tree_from_source(a);
        a->product = hold(absolute(a->product_link));
        deploy_module_resources(a);
        publish_product(a);
        module_erase(a->autype, null);
        if (!a->is_external) silver_recover_app(a);
        // the bundle is re-staged and re-signed even when the product is
        // current: profiles and devices change without a source edit
        if (target_is_mobile(a) && !a->is_external && ((aether)a)->is_live)
            silver_mobile_bundle(a);
        // silver-host.c is the LIVE-app launcher ONLY — a plain app has its own
        // main, so never build the host for it (it would overwrite the real exe).
        // recompiled (never cached) for live apps, matching the gated build below.
        if (((aether)a)->is_live) {
            // with app_ext missing this never found the host, so a cached build
            // silently SKIPPED recompiling it -- an edit to silver-host.c only
            // took effect on a full build, and only there did its errors appear
            path host_dst = f(path, "%o/%o%s%s", a->build_dir, a->name,
                silver_build_tag(a), app_ext);
            if (file_exists("%o", host_dst) && !target_is_mobile(a))
                build_silver_host(a);
        }
        // the user link and icon refresh on a cached build too
        silver_user_link(a);
        // --export: run export funcs even on a cached build, no launch
        if (a->export) { silver_run_exports(a, false); return; }
        if (!a->is_external && !a->target &&
            depends_on(a->module_file, null))
            silver_run_exports(a, true);
        silver_run_tests(a);
        silver_package(a);
        // cached build still runs by default (recovers is_live from the host binary)
        silver_live_run(a);
        return;
    }

    build_status(a, "[%o] compiling %o: %o", a->name,
        path_filename(a->module_file), why);
    verify(dir_exists("%o", a->install), "silver-import location not found");
    verify(len(a->module), "no source given");
    verify(file_exists("%o", a->module_file), "module-source not found: %o", a->module_file);

    verify(exists(a->module), "source (%o) does not exist", a->module);

    cstr _DBG    = getenv("DBG");
    //cstr _IMPORT = getenv("IMPORT");
    //if (!_IMPORT) _IMPORT = cstr_copy(path_cwd()->chars);
    verify(dir_exists("%s", SILVER), "silver environment moved; please re-build for secure builds");
    cstr _SILVER = cstr_copy(absolute(path(SILVER))->chars);
    a->imports      = array(32);
    a->parse_f        = parse_tokens;
    a->parse_expr     = parse_expression;
    //a->parse_enode  = silver_read_enode;
    //a->reverse_descent = reverse_descent;
    a->read_etype     = read_etype;
    a->prepare_record  = (callback)prepare_record_cb;
    void silver_emit_overrides_cb(silver, enode);
    a->emit_overrides  = (callback_extra)silver_emit_overrides_cb;

    path install    = (a->platform && len(a->platform) && cmp(a->platform, "native") != 0)
                    ? f(path, "%s/platform/%o", _SILVER, target_dir(a))
                    : f(path, "%s/install",     _SILVER);

    bool retry = false;
    i64 mtime = current_time();// modified_time(a->module);
    hold_members(a);
    
    if (update_product)
    do {
        if (retry) {
            print("awaiting iteration: %o", a->module);
            auto_free();
            if (silver_compiled) {
                silver_compiled->unmanaged = true;
                clear(silver_compiled);
                silver_compiled->unmanaged = false;
            }
            mtime = silver_watch(a, a->module, mtime, 0); // it was easiest to fork path's implementation and add arks
            print("rebuilding...");
            drop(a->tokens);
            a->tokens = null;
            drop(a->stack);
            a->stack = null;
            // clear(a->artifacts); [ its best to accumulate with dupe-checking -- otherwise design stage fail can result in less hooks on your workflow]
            a->internal_modules = null;
            a->tree = hold(map(hsize, 16));
            reinit_startup(a);
            a->processed_imports = false;
            a->imports = array();
        }

        retry = false;
        a->cursor = 0;
        a->tokens = hold(tokens(
            target, (Au)a, parser, parse_tokens, input, (Au)a->module_file));
        a->stack = hold(array(4));
        a->implements = hold(array());
        // our verify infrastructure is now production useful
        attempt() {
            string m = stem(a->module);
            path i_gen = f(path, "%o/%o.i", a->module_path, m);
            bool target_apple = target_is_apple(a);
            path c_file = f(path, "%o/%o.c", a->module_path, m);
            path cc_file = f(path, "%o/%o.cc", a->module_path, m);
            path rs_file = f(path, "%o/%o.rs", a->module_path, m);
            path mm_file = f(path, "%o/%o.mm", a->module_path, m);
            path files[4] = {c_file, cc_file, rs_file, mm_file};
            int file_count = target_apple ? 4 : 3;
            for (int i = 0; i < file_count; i++)
                if (exists(files[i])) {
                    if (!a->implements)
                        a->implements = hold(array(2));
                    push(a->implements, (Au)files[i]);
                }
            
            // --format root: truncate + header the map file BEFORE parse, so the deps
            // built during parse append their sections into it.
            if (a->format && len(a->format) && !a->is_external)
                silver_fmt_header(a);

            parse(a);

            // --format: tokens are now classified — append this module's own file section
            // (deps + extend files appended their own during parse). this is additive; the
            // normal build below still runs (same pipeline, map is just an extra output).
            if (a->format && len(a->format)) {
                silver_write_fmt(a, (array)a->tokens);
                // extension files (Editor.ag, …) were parsed earlier but their bodies only
                // got keyword/type-stamped during build_record_parse above — write them now.
                if (a->fmt_ext)
                    each(a->fmt_ext, array, et)
                        silver_write_fmt(a, et);
            }

            // print all expected defs not used
            if (len(a->defs_expect))
                pairs(a->defs_expect, i) {
                    bool   f = get(a->defs_used, i->key) != null;
                    verify(f, "expected def not provided: %o", i->key);
                }

            // print unused defs from an import
            if (len(a->defs) != len(a->defs_used)) {
                string unused = string(alloc, 64);
                pairs(a->defs, i) {
                    string k = (string)i->key;
                    if (!get(a->defs_used, (Au)k)) {
                        if (len(unused))
                            append(unused, ", ");
                        concat(unused, k);
                    }
                }
                fault("defs not found in %o: %o", a->name, unused);
            }

            // a real build, always — products + types + the syntax-map byproduct. no --format
            // special-casing: an unchanged module already cache-hit above (no relink), so the
            // running app isn't needlessly relinked and the watcher isn't disturbed; only an
            // actually-changed module rebuilds (which the host would rebuild anyway).
            if (a->build_none) {
                // its imports are built: the record is the proof
                imports_record(a);
                // its exports (extensions, run, icon) still register
                exporter(a);
            } else {
                build_product(a);

                if (!a->internal_owner) {
                    // Export functions can add to the registry.
                    exporter(a);
                    if (target_is_mobile(a) && !a->is_external &&
                            ((aether)a)->is_live)
                        silver_mobile_bundle(a);
                    silver_run_exports(a, false);
                    silver_run_tests(a);
                    silver_package(a);
                }
            }

        }
        on_error() {
            aether_emit_recover();
            mtime = current_time();
            a->error = true;
            // an import builds on its own thread; unwinding past the locks
            // it held leaves the importer waiting on them forever. a failed
            // one-shot build ends the process instead of hanging it
            if (a->is_external && is_once) {
                progress_clear_line();
                fprintf(stderr, "[%s] build failed\n",
                    a->name ? a->name->chars : "?");
                fflush(stderr); fflush(stdout);
                _exit(1);
            }
        }
        finally()
        // --format: cap THIS build's map (header→sections→end) so the reader can frame each
        // emit and detect a partial write. written per iteration — in --watch it runs after
        // every rebuild, giving a fresh complete map each time the watched source changes.
        if (a->format && len(a->format) && !a->is_external)
            silver_fmt_end(a);
        // --watch: loop after EVERY build (success or error), blocking in silver_watch at the
        // top until the next change. one-shot (no --watch) leaves retry false and exits.
        retry = !is_once;
    } while (!a->is_external && retry); // externals do not watch (your watcher must invoke everything)
                                        // they handle their own exceptions

    unload_libs(a);
    if (!a->internal_owner) module_erase(a->autype, null);
    au_space_end((void*)a);

    // a live app build+runs by default when invoked directly; --run passes extra
    // args to it. libraries and imported sub-modules never auto-run.
    // --export is a task: bake and stop, never launch
    if (!a->internal_owner && !a->export && !a->build_none)
        silver_live_run(a);
}


static string op_lang_token(string name) {
    pairs(operators, i) {
        string token = (string)i->key;
        string value = (string)i->value;
        if (eq(name, value->chars))
            return token;
    }
    fault("invalid operator name: %o", name);
    return null;
}

// for statement will never call casts per iteration; we would be sure to do this manually
// implicit conversion is sometimes not known -- for fors, we do not want a performance penalty tripwire
// silver is about being extremely noticable, and easy on the brain.  
// operations do conversion, not baked in assignment stages.. it takes extra work to make it worse here

static void silver_module() {
    keywords = hold(array_of_cstr(
        "class",    "struct",   "scalar",   "expect",   "fault",    "abstract", "public",   "intern",
        "import",   "export",   "typeid",   
        "is",       "inherits", "ref",      "@",    "in",   "lambda",
        "const",    "no-op",    "<>",
        "return",   "->",       "::",       "...",  
        "asm",      "if",       "switch",   "any",
        "enum",     "ifdef",    "ifndef",   "el",       "while",
        "cast",     "try",      "throw",    "catch",
        "finally",  "for",      "func", 
        "operator", "construct", "alias",   "getter", "setter",
        "vec",      "new",      "local",    "elaborate",
        null));

    assign = hold(array_of_cstr(
        ":", "=", "+=", "-=", "*=", "/=",
        "|=", "&=", "^=", "%=", ">>=", "<<=",
        null));

    compare = hold(array_of_cstr(
        "==", "!=", "<=>", ">=", "<=", ">", "<",
        null));

    operators = hold(map_of( // aether needs some operator bindings
        "+", string("add"),
        "-", string("sub"),
        "*", string("mul"),
        "/", string("div"),
        "%",  string("mod"),
        "||", string("or"),
        "&&", string("and"),
        "|", string("bitwise_or"),
        "&", string("bitwise_and"),
        "^", string("xor"),
        ">>", string("right"),
        "<<", string("left"),
        ">=", string("greater_eq"),
        ">", string("greater"),
        "<=", string("less_eq"),
        "<", string("less"),
        "??", string("value_default"),
        //"?:", string("cond_value"),
        ":", string("bind"), // dynamic behavior on this, turns into "equal" outside of parse-assignment
        "=", string("assign"),
        "%=", string("assign_mod"),
        "+=", string("assign_add"),
        "-=", string("assign_sub"),
        "*=", string("assign_mul"),
        "/=", string("assign_div"),
        "|=", string("assign_or"),
        "&=", string("assign_and"),
        "^=", string("assign_xor"),
        ">>=", string("assign_right"),
        "<<=", string("assign_left"),
        "->", string("resolve_member"),
        "<=>", string("compare"),
        "==", string("equal"), // placeholder impossible match, just so we have the enum ordering
        "!=", string("not_equal"),
        "is", string("is"),
        "inherits", string("inherits"),
        "...", string("range_exclusive"),
        "..<", string("range_inclusive"),
        null));

    for (int i = 0; i < sizeof(levels) / sizeof(precedence); i++) {
        precedence *level = &levels[i];
        for (int j = 0; j < 3; j++) {
            OPType op = level->ops[j];
            if (!op) continue;
            string e_name = e_str(OPType, op);
            string op_name = mid(e_name, 1, len(e_name) - 1);
            string op_token = op_lang_token(op_name);
            level->method[j] = hold(op_name); // replace the placeholder; assignment is outside of precedence; the camel has spoken
            level->token[j] = eq(op_name, "equal") ? hold(string("==")) : hold(op_token);
        }
    }
}

typedef struct {
    symbol lib_prefix;
    symbol exe_ext, static_ext, shared_ext;
} exts;

exts get_exts() {
    return (exts)
#ifdef _WIN32
        {"", "exe", "lib", "dll"}
#elif defined(__APPLE__)
        {"", "", "a", "dylib"}
#else
        {"", "", "a", "so"}
#endif
    ;
}

token silver_element(silver a, num rel) {
    if (!a->tokens || !len(a->tokens))
        return null;
    int r = a->cursor + rel;
    if (r < 0 || r > a->tokens->count - 1)
        return null;
    token t = (token)a->tokens->origin[r];
    return t;
}

bool silver_next_indent(silver a) {
    token p = a->statement_origin ? a->statement_origin : element(a, -1);
    token n = element(a, 0);
    return p && n->indent > p->indent;
}

static bool silver_next_is_eq(silver a, symbol first, ...) {
    va_list args;
    va_start(args, first);
    int i = 0;
    symbol cs = first;
    while (cs) {
        token n = element(a, i);
        if (!n || strcmp(n->chars, cs) != 0) {
            va_end(args);
            return false;
        }
        cs = va_arg(args, symbol);
        i++;
    }
    va_end(args);
    return true;
}

static bool next_neighbor(silver a) {
    token t0 = element(a, 0);
    token t1 = element(a, 1);
    if (t0 && t1 && t0->line == t1->line)
        return true;
    return false;
}

bool dbg_addr_to_line(void *addr,
        const char **file,
        int *line,
        const char **func);


// `syn` flags the syntax role of the token being consumed (Syntax__none = leave the
// lexer's lexical classification intact). callers pass the role they're parsing —
// function / member(property) / type / keyword / constant — which is the meaning the
// lexer can't infer. critical distinction: a name consumed as a call target is function,
// as a field access is property, as a declared/used type is type.
token silver_next(silver a, Syntax syn) {
    if (a->cursor >= len(a->tokens))
        return null;
    token res = element(a, 0);
    if (!a->clipping && res && res->annotation && strcmp(res->annotation->chars, "#break") == 0) {
        breakpoint(res, "breaking at %o", res);
    }
    if (syn != Syntax__none && res)
        res->syntax = syn;
    a->cursor++;
    return res;
}

token silver_consume(silver a, Syntax syn) {
    return next(a, syn);
}

static array read_within(silver a) {
    //return read_expression(a, null, null);

    array body = array(32);
    token n = element(a, 0);
    bool proceed = a->expr_level == 0 ? true : eq(n, "[");
    if (!proceed)
        return null;

    bool bracket = eq(n, "[");
    consume(a, Syntax__none);
    int depth = bracket == true; // inner expr signals depth 1, and a bracket does too.  we need both togaether sometimes, as in inner expression that has parens
    for (;;) {
        token inner = next(a, Syntax__none);
        if (!inner)
            break;
        if (eq(inner, "]"))
            depth--;
        if (eq(inner, "["))
            depth++;
        if (depth > 0) {
            push(body, (Au)inner);
            continue;
        }
        break;
    }
    return body;
}

// read compacted keyword tokens inside { ... } — returns tokens literal.
// an expected non-tokens type with a string ctr receives the literal as a
// space-joined string through that ctr (area: Region { l0 t0 r0 b0 })
// a { } block given to a type made from text: its text, as
// read_keywords builds it for that type (lines and indents kept)
static string keyword_default(etype rtype, array raw) {
    int n = (int)len(raw);
    if (n < 2) return null;
    token open = (token)raw->origin[0];
    if (!eq(open, "{") || !eq((token)raw->origin[n - 1], "}")) return null;
    Au_t target = rtype->autype ? au_arg_type((Au)rtype->autype) : null;
    if (!target || target == typeid(tokens) || inherits(target, typeid(string)))
        return null;
    if (!constructs_with(target, typeid(string)) &&
        !constructs_with(target, typeid(cstr)) &&
        !constructs_with(target, typeid(symbol)))
        return null;
    string joined = string(alloc, 64);
    num prev_line = open->line;
    for (int i = 1; i < n - 1; i++) {
        token ft = (token)raw->origin[i];
        string compacted = string(ft->chars);
        // neighbors on one line are one chunk, as the reader joins them
        while (i + 2 < n) {
            token b = (token)raw->origin[i];
            token c = (token)raw->origin[i + 1];
            if (b->line != c->line || b->column + b->count != c->column
                || eq(c, "}")) break;
            concat(compacted, (string)c);
            i++;
        }
        if (ft->line != prev_line) {
            push(joined, '\n');
            for (num k = 0; k < ft->indent; k++) push(joined, ' ');
        } else if (i > 1)
            push(joined, ' ');
        prev_line = ft->line;
        concat(joined, compacted);
    }
    return joined;
}

static enode read_keywords(silver a, etype mdl_expect) {
    if (!next_is(a, "{"))
        return null;
    consume(a, Syntax__none); // consume {
    token open = element(a, -1);
    array toks   = array(16);
    array chunks = array(16); // first token of each chunk (line/indent)
    int depth = 1;
    for (;;) {
        token t = peek(a);
        if (!t) break;
        if (eq(t, "}")) {
            depth--;
            if (depth == 0) { consume(a, Syntax__none); break; }
        }
        if (eq(t, "{")) { depth++; }
        // compact neighboring tokens on the same line (like commit-id parsing). these are
        // the user/meta tokens inside the { } block (GLSL symbol/token descriptors) →
        // tag them `usertoken`. the { } brackets themselves stay punctuation (none above).
        string compacted = string(t->chars);
        consume(a, Syntax__usertoken);
        while (next_is_neighbor(a) && !next_is(a, "}")) {
            token nb = peek(a);
            if (eq(nb, "{")) depth++;
            concat(compacted, (string)nb);
            consume(a, Syntax__usertoken);
        }
        push(toks,   (Au)compacted);
        push(chunks, (Au)t);
    }
    Au_t target = (mdl_expect && mdl_expect->autype) ?
        au_arg_type((Au)mdl_expect->autype) : null;
    // a string type interpolates its {expr}, as '...' does
    if (target && target != typeid(tokens) && inherits(target, typeid(string))) {
        string joined = string(alloc, 64);
        num prev_line = open ? open->line : 0;
        // a command's lines are one line to the shell
        bool one_line = inherits(target, typeid(command));
        // the indent its lines share is the source's, not the text's
        num shared = -1, at_line = prev_line;
        for (int i = 0; i < len(toks); i++) {
            token ft = (token)chunks->origin[i];
            if (ft->line != at_line && (shared < 0 || ft->indent < shared))
                shared = ft->indent;
            at_line = ft->line;
        }
        if (shared < 0) shared = 0;
        for (int i = 0; i < len(toks); i++) {
            token ft = (token)chunks->origin[i];
            if (ft->line != prev_line && !one_line) {
                push(joined, '\n');
                for (num k = shared; k < ft->indent; k++)
                    push(joined, ' ');
            } else if (i && (!ft->neighbor || ft->line != prev_line))
                push(joined, ' ');
            prev_line = ft->line;
            concat(joined, (string)toks->origin[i]);
        }
        return (enode)e_create((aether)a, (etype)mdl_expect,
            (Au)e_operand((aether)a, (Au)joined, etypeid(string)), false);
    }
    if (target && target != typeid(tokens)) {
        if (constructs_with(target, typeid(string)) ||
            constructs_with(target, typeid(cstr))   ||
            constructs_with(target, typeid(symbol))) {
            // rebuild line/indent structure (css/glsl bodies are line-based)
            string joined = string(alloc, 64);
            num prev_line = open ? open->line : 0;
            for (int i = 0; i < len(toks); i++) {
                token ft = (token)chunks->origin[i];
                if (ft->line != prev_line) {
                    push(joined, '\n');
                    for (num k = 0; k < ft->indent; k++)
                        push(joined, ' ');
                } else if (i)
                    push(joined, ' ');
                prev_line = ft->line;
                concat(joined, (string)toks->origin[i]);
            }
            // keyword text is literal: its braces never interpolate
            return (enode)e_create((aether)a, (etype)mdl_expect,
                (Au)e_operand((aether)a, (Au)const_string(chars, joined->chars), etypeid(string)), false);
        }
    }
    // build tokens object at runtime: alloc + push each string
    efunc f_alloc = (efunc)u(efunc, find_member(etypeid(Au)->autype, "alloc_new", AU_MEMBER_FUNC, 0, false));
    // bind array's push (tokens extends array) — collective's is the fault stub
    efunc f_push  = (efunc)u(efunc, find_member(etypeid(array)->autype, "push", AU_MEMBER_FUNC, 0, true));
    enode n_src; Au n_line, n_seq;
    alloc_origin_args((aether)a, &n_src, &n_line, &n_seq);
    enode res = e_fn_call(a, f_alloc, a(
        e_typeid(a, etypeid(tokens)), _i32(0), e_null(a, etypeid(shape)),
        e_null(a, etypeid(Au_t)), e_null(a, etypeid(Au)),
        (Au)n_src, n_line, n_seq), false, false);
    res->autype = etypeid(tokens)->autype;
    // tokens is meta'd to token elements: construct a real token per compacted
    // string via runtime __convert (e_create shortcuts subclass conversions)
    efunc f_convert = (efunc)u(efunc, find_member(etypeid(Au)->autype, "__convert", AU_MEMBER_FUNC, 0, false));
    for (int i = 0; i < len(toks); i++) {
        string s = (string)toks->origin[i];
        enode str_const = e_operand(a, (Au)const_string(chars, s->chars), etypeid(string));
        enode type_node = e_typeid(a, etypeid(token));
        enode tok_const = e_fn_call(a, f_convert, a(type_node, str_const), false, false);
        e_fn_call(a, f_push, a(res, tok_const), false, false);
    }
    return res;
}

token silver_peek(silver a) {
    if (a->cursor == len(a->tokens))
        return null;
    return element(a, 0);
}

static array read_body(silver a) {
    a->clipping = true;
    array body = array(32);
    token n = element(a, 0);
    if (!n)
        return null;
    token p = a->statement_origin ? a->statement_origin : element(a, -1);
    bool mult = n->line > p->line;
    while (1) {
        token k = peek(a);
        if (!k)
            break;
        if (!mult && k->line > n->line)
            break;
        if (mult && k->indent <= p->indent)
            break;
        if (mult && k->indent == 0 && k->line > p->line)
            break;
        push(body, (Au)k);
        consume(a, Syntax__none);
    }
    a->clipping = false;
    return body;
}

  
static array read_body_br(silver a, int bracket_depth);

/*
static array read_body(silver a) { return read_body_br(a, 0); }

static array read_body_br(silver a, int bracket_depth) {
    a->clipping = true;
    array body = array(32);
    token n = element(a, 0);
    if (!n)
        return null;
    token p = a->statement_origin ? a->statement_origin : element(a, -1);
    bool mult = n->line > p->line;
    int tokens_depth = 0;
    while (1) {
        token k = peek(a);
        if (!k)
            break;
        if (eq(k, "{")) tokens_depth++;
        if (eq(k, "}")) tokens_depth--;
        if (tokens_depth <= 0) {
            if (eq(k, "[")) bracket_depth++;
            if (eq(k, "]")) {
                if (bracket_depth <= 0)
                    break; // hit ] without matching [ — belongs to outer scope
                bracket_depth--;
            }
        }
        if (bracket_depth <= 0 && tokens_depth <= 0) {
            if (!mult && k->line > n->line)
                break;
            if (mult && k->indent <= p->indent)
                break;
        }
        push(body, (Au)k);
        consume(a, Syntax__none);
    }
    a->clipping = false;
    return body;
}
*/

// a { ... } group with its braces, across lines
static array read_prompt_group(silver a) {
    array body  = array(32);
    int   depth = 0;
    for (token k = peek(a); k; k = peek(a)) {
        if (eq(k, "{")) depth++;
        if (eq(k, "}")) depth--;
        push(body, (Au)k);
        consume(a, Syntax__none);
        if (depth == 0) break;
    }
    return body;
}

static array peek_body(silver a) {
    push_current(a);
    array body = read_body(a);
    pop_tokens(a, false);
    return len(body) ? body : null;
}

evar read_evar(silver a) {
    string name = read_alpha(a);
    if   (!name) return null;
    etype  mem  = elookup(name->chars);
    Au_t info = isa(mem);
    evar   node = instanceof(mem, evar);
    return node;
}

/// check if a platform define is truthy (used by asm conditional and ifdef)
static bool eval_define(silver a, string name) {
    // module defines first: class members must not shadow them
    Au_t  mem  = find_member(a->autype, cstring(name), AU_MEMBER_VAR, 0, false);
    if (!mem) mem = lexical(a->lexical, cstring(name));
    enode node = mem ? (enode)get(a->registry, (Au)mem) : null;
    Au    val  = node ? node->literal : null;
    return val && cast(bool, val);
}

enode aether_e_memop(aether, enode, enode, enode, bool);

/// parse memcpy/memset — emit LLVM intrinsics directly, bypassing C macro resolution
static enode parse_memop(silver a) { sequencer
    bool is_memcpy = read_if(a, "memcpy") != null;
    if (!is_memcpy) verify(read_if(a, "memset"), "expected memcpy or memset");

    bool read_br = read_if(a, "[") != null;
    a->expr_level++;
    enode dst  = parse_expression(a, null, true, true);
    validate(read_if(a, ","), "expected , after dst");
    enode arg2 = parse_expression(a, null, true, true);
    validate(read_if(a, ","), "expected , after %s", is_memcpy ? "src" : "val");
    enode size = parse_expression(a, null, true, true);
    a->expr_level--;
    if (read_br) validate(read_if(a, "]"), "expected ] after %s", is_memcpy ? "memcpy" : "memset");

    return aether_e_memop((aether)a, dst, arg2, size, is_memcpy);
}

enode parse_asm(silver a, etype rtype) {
    //validate(read_if(a, "asm") != null, "expected asm");

    // conditional asm: asm <define>  — skip block if define is falsy
    // the define must be on the same line as 'asm'
    token asm_tok = element(a, -1);
    token pk = peek(a);
    if (pk && pk->line == asm_tok->line && isalpha(pk->chars[0]) && !next_is(a, "[")) {
        string cond_name = read_alpha(a);
        if (!eval_define(a, cond_name)) {
            read_body(a); // consume and discard the body
            return enode(mod, (aether)a, autype, null);
        }
    }

    array input_nodes  = array(alloc, 8);
    array input_tokens = next_is(a, "[") ? read_within(a) : null;
    if (input_tokens) {
        push_tokens(a, (tokens)input_tokens, 0);
        bool expect_comma = false;
        while (peek(a)) {
            validate (!expect_comma || read_if(a, ","), "expected comma");
            evar node = read_evar(a);
            validate (node, "expected input var, found %o", peek(a));
            push     (input_nodes, (Au)node);
            expect_comma = true;
        }
        pop_tokens(a, false);
    }

    array body = read_body(a);
    verify(body, "expected asm body");

    // auto-gather: if no [ inputs ] given, scan body for in-scope variables
    if (!input_tokens) {
        for (int i = 0; i < len(body); i++) {
            token t = (token)get(body, i);
            if (!t->chars[0] || !isalpha(t->chars[0]))
                continue;
            Au_t m = lexical(a->lexical, t->chars);
            if (!m) continue;
            evar node = instanceof(u(etype, m), evar);
            if (!node) continue;
            // check if already added
            bool found = false;
            for (int j = 0; j < len(input_nodes); j++)
                if (get(input_nodes, j) == (Au)node)
                    { found = true; break; }
            if (!found)
                push(input_nodes, (Au)node);
        }
    }

    string return_name = null;
    for (int i = len(body) - 1; i >= 0; i--) {
        token t = (token)get(body, i);
        if (eq(t, "return") && i + 1 < len(body)) {
            return_name = string(((token)get(body, i + 1))->chars);
            remove(body, i + 1);
            remove(body, i);
            break;
        }
    }
    validate(!rtype || return_name,
        "asm with output requires return <name>");

    return e_asm(a, body, input_nodes, rtype, return_name);
}

static array gen_resource(silver a, array body, token ty);

static array read_initializer(silver a) { sequencer
    array body = array(32);
    token n    = element(a,  0);
    if  (!n || eq(n, "asm")) return null;
    token prev = element(a, -1);
    token p    = a->statement_origin ? a->statement_origin : prev;
    bool member_meta = false;
    if (eq(n, "[") && n->line > p->line &&
        n->indent == p->indent && is_rec(top_scope(a))) {
        int depth = 0;
        for (int i = 0; ; i++) {
            token t = element(a, i);
            if (!t) break;
            if (eq(t, "[")) depth++;
            if (eq(t, "]") && --depth == 0) {
                token tail = element(a, i + 1);
                member_meta = tail && tail->line == n->line;
                break;
            }
        }
    }

    // when [ follows a token on the same line, it's always a bracket expr
    // (use prev, not statement_origin, to detect inline [ after type/func names)
    if (!member_meta && eq(n, "[") && ((prev && n->line == prev->line) || n->line == p->line || (n->line > p->line && n->indent == p->indent))) {
        consume(a, Syntax__none);
        int depth = 1; // inner expr signals depth 1, and a bracket does too.  we need both together sometimes, as in inner expression that has parens
        push(body, (Au)token("["));
        for (;;) {
            token inner = next(a, Syntax__none);
            if (!inner)
                break;
            if (eq(inner, "]"))
                depth--;
            if (eq(inner, "["))
                depth++;
            if (depth > 0) {
                push(body, (Au)inner);
                continue;
            }
            break;
        }
        push(body, (Au)token("]"));
        // `using <agent>` after it: made at design time, in gen/
        if (next_is(a, "using")) return gen_resource(a, body, prev);
        return body;
    }

    else if (n->indent > p->indent && n->line > p->line) {
        // an indented block of `name: value` pairs is a multi-line initializer.
        // anything else under a member is its change block, which
        // parse_statement reads after the declaration
        token second = element(a, 1);
        if (!second || !eq(second, ":")) return null;
        // count open brackets from the line preceding the continuation
        int pre_brackets = 0;
        token prev_tok = (a->cursor > 0) ? (token)a->tokens->origin[a->cursor - 1] : null;
        int prev_line = prev_tok ? prev_tok->line : -1;
        for (int i = a->cursor - 1; i >= 0; i--) {
            token t = (token)a->tokens->origin[i];
            if (t->line != prev_line) break;
            if (eq(t, "[")) pre_brackets++;
            if (eq(t, "]")) pre_brackets--;
        }
        // if there's an unclosed [ on the preceding line, this is expression
        // continuation, not a body block — don't wrap in brackets
        if (pre_brackets > 0)
            return null;
        array res = read_body(a);
        array r = array(alloc, res->count + 2);
        push(r, (Au)token(chars, "["));
        concat(r, res);
        push(r, (Au)token(chars, "]"));
        return r;
    }

    return n->line == p->line ? read_enode_tokens(a) : null;
}

array peek_initializer(silver a) {
    push_current(a);
    array result = read_initializer(a);
    pop_tokens(a, false);
    return result;
}

num silver_current_line(silver a) {
    token t = element(a, 0);
    return t->line;
}

string silver_location(silver a) {
    token t = element(a, 0);
    return t ? (string)location(t) : (string)form(string, "n/a");
}

token silver_navigate(silver a, int count) {
    if (a->cursor <= 0)
        return null;
    a->cursor += count;
    token res = element(a, 0);
    return res;
}

token silver_prev(silver a) {
    if (a->cursor <= 0)
        return null;
    a->cursor--;
    token res = element(a, 0);
    return res;
}

static bool is_keyword(Au any) {
    Au_t type = isa(any);
    string s;
    if (type == typeid(string))
        s = (string)any;
    else if (type == typeid(token))
        s = string(((token)any)->chars);

    return index_of_cstr((Au)keywords, cstring(s)) >= 0;
}

string silver_read_keyword(silver a) {
    token n = element(a, 0);
    if (n && is_keyword((Au)n)) {
        next(a, Syntax__none);
        return string(n->chars);
    }
    return null;
}

string silver_peek_keyword(silver a) {
    token n = element(a, 0);
    return (n && is_keyword((Au)n)) ? string(n->chars) : null;
}

bool silver_next_is_alpha(silver a) {
    if (peek_keyword(a))
        return false;
    token n = silver_element(a, 0);
    return is_alpha(n) ? true : false;
}

static int sfn(string a, string b) {
    int diff = len(a) - len(b);
    return diff;
}

static string scan_map(map m, string source, int index) {
    string s = string(alloc, 32);
    string last_match = null;
    int i = index;
    while (1) {
        if (i >= len(source))
            break;
        string a = mid(source, i, 1);
        append(s, a->chars);
        string f = (string)get(m, (Au)s);
        if (f) {
            last_match = f;
            i++;
        } else
            break;
    }
    return last_match;
}

static shape parse_shape(string str, string* str_res, i64* index) {
    int ln = len(str);
    bool single = false;
    int index_stop = *index;
    bool explicit = false;
    // 0x 0b 0o prefixes are numeric literals, never a shape
    int h = *index + (idx(str, *index) == '-' ? 1 : 0);
    if (idx(str, h) == '0' && h + 2 < ln) {
        i32 p = idx(str, h + 1), d = idx(str, h + 2);
        if ((p == 'x' && isxdigit(d)) || (p == 'b' && (d == '0' || d == '1')) ||
            (p == 'o' && d >= '0' && d <= '7'))
            return null;
    }
    // a leading zero with digits after it is C's octal: a literal, never a shape
    if (idx(str, h) == '0' && h + 1 < ln && isdigit(idx(str, h + 1)))
        return null;
    for (int i = *index; i < ln; i++) {
        i32 chr = idx(str, i);
        bool start = (i == *index);
        if ((chr == '-' && start) || ((chr == 'x' && !start) || (chr >= '0' && chr <= '9'))) {
            single |= (chr >= '0' && chr <= '9');
            explicit |= chr == 'x';
            index_stop = i;
            continue;
        }
        if (chr == '.' || chr == 'e' || chr == 'E')
            return null;
        break;
    }
    if (single) {
        int ln = index_stop - *index + 1;
        string sh = mid(str, *index, ln);
        array dims = split(sh, "x");
        shape res = shape(explicit, explicit);
        *index += ln;
        each(dims, string, s) {
            string tr = trim(s);
            i64 idim = integer_value(tr);
            shape_push(res, idim);
        }
        *str_res = sh;
        return res;
    }
    return null;
}

// returns null if not a numeric literal
// handles: 0xFF, 0b1010, 0o77, 123, -45, 3.14, 3.14f, 1.0e-7
static Au parse_numeric(string str, string* str_res, i64* index) {
    int ln  = len(str);
    int i   = *index;
    i32 chr = idx(str, i);
    int start = i;
    
    // optional leading minus
    if (chr == '-') {
        if (i + 1 >= ln || !isdigit(idx(str, i + 1)))
            return null;
        i++;
        chr = idx(str, i);
    }
    
    if (!isdigit(chr))
        return null;
    
    // hex: 0x[0-9a-fA-F]+
    // hex: 0x[0-9a-fA-F]+ or hex float:0x[0-9a-fA-F]*.[0-9a-fA-F]*p[+-]?[0-9]+
    if (chr == '0' && i + 1 < ln && idx(str, i + 1) == 'x') {
        i += 2;
        if (i >= ln || !isxdigit(idx(str, i)))
            return _i64(0);
        while (i < ln && isxdigit(idx(str, i)))
            i++;
        // hex float: 0x1.0p-24 style
        if (i < ln && idx(str, i) == '.') {
            i++;
            while (i < ln && isxdigit(idx(str, i)))
                i++;
            if (i < ln && (idx(str, i) == 'p' || idx(str, i) == 'P')) {
                i++;
                if (i < ln && (idx(str, i) == '+' || idx(str, i) == '-'))
                    i++;
                while (i < ln && isdigit(idx(str, i)))
                    i++;
            }
            string crop = mid(str, start, i - start);
            *str_res = crop;
            *index = i;
            return _f64(strtod(crop->chars, NULL));
        }
        string crop = mid(str, start, i - start);
        *str_res = crop;
        *index = i;
        return _i64((i64)strtoull(crop->chars, NULL, 16));
    }

    
    // binary: 0b[01]+
    if (chr == '0' && i + 1 < ln && idx(str, i + 1) == 'b') {
        i += 2;
        if (i >= ln || (idx(str, i) != '0' && idx(str, i) != '1'))
            return _i64(0);
        while (i < ln && (idx(str, i) == '0' || idx(str, i) == '1'))
            i++;
        string crop = mid(str, start, i - start);
        *str_res = crop;
        *index = i;
        return _i64(strtoll(crop->chars + 2, NULL, 2));
    }
    
    // octal: 0o[0-7]+
    if (chr == '0' && i + 1 < ln && idx(str, i + 1) == 'o') {
        i += 2;
        if (i >= ln || idx(str, i) < '0' || idx(str, i) > '7')
            return _i64(0);
        while (i < ln && idx(str, i) >= '0' && idx(str, i) <= '7')
            i++;
        string crop = mid(str, start, i - start);
        *str_res = crop;
        *index = i;
        return _i64(strtoll(crop->chars + 2, NULL, 8));
    }
    
    // decimal integer or float with optional scientific notation: 123, 3.14, 1e20, 1.5e-7
    while (i < ln && isdigit(idx(str, i)))
        i++;
    bool is_float = false;
    if (i < ln && idx(str, i) == '.') {
        is_float = true;
        i++;
        while (i < ln && isdigit(idx(str, i)))
            i++;
    }
    if (i < ln && (idx(str, i) == 'e' || idx(str, i) == 'E')) {
        is_float = true;
        i++;
        if (i < ln && (idx(str, i) == '+' || idx(str, i) == '-'))
            i++;
        while (i < ln && isdigit(idx(str, i)))
            i++;
    }
    // strip C suffix — but only when the literal ENDS there. otherwise
    // a scalar unit starting with one of these letters loses it, and
    // 2.0ft reads as 2.0f followed by a stray t
    int sfx = i;
    while (sfx < ln && (idx(str, sfx) == 'f' || idx(str, sfx) == 'F' ||
                        idx(str, sfx) == 'l' || idx(str, sfx) == 'L' ||
                        idx(str, sfx) == 'u' || idx(str, sfx) == 'U'))
        sfx++;
    if (sfx > i && (sfx >= ln || !isalnum(idx(str, sfx))))
        i = sfx;
    if (i > start) {
        string crop = mid(str, start, i - start);
        *str_res = crop;
        *index = i;
        if (is_float) return _f64(strtod(crop->chars, NULL));
        // a leading zero is C's octal (O_CREAT is 0100 in fcntl.h); the headers
        // we import mean it that way, so a plain 0-prefixed literal reads as base 8
        cstr digits = crop->chars + (crop->chars[0] == '-');
        bool octal  = digits[0] == '0' && isdigit(digits[1]);
        for (cstr p = digits; octal && *p && isdigit(*p); p++)
            if (*p > '7') octal = false;
        return _i64(strtoll(crop->chars, NULL, octal ? 8 : 10));
    }
    return null;
}

string trim_annotation(string input) {
    string annotation = trim(input);
    int i = index_of(annotation, " ");
    if (i >= 0)
        annotation = mid(annotation, 0, i);
    return annotation;
}

string unicode_char(i32);

static bool is_char_uni(string crop, i64* out) {
    if (crop->chars[0] != '\'') return false;
    // 'a' — single character
    if (crop->count == 3) {
        *out = (i64)(u8)crop->chars[1];
        return true;
    }
    // '\n' '\t' '\r' '\0' '\\' '\''
    if (crop->count == 4 && crop->chars[1] == '\\') {
        switch (crop->chars[2]) {
            case 'n':  *out = '\n'; return true;
            case 'r':  *out = '\r'; return true;
            case 't':  *out = '\t'; return true;
            case '0':  *out = '\0'; return true;
            case '\\': *out = '\\'; return true;
            case '\'': *out = '\''; return true;
            default:   *out = (i64)(u8)crop->chars[2]; return true;
        }
    }
    // '\xN' through '\xFFFFFFFF'
    if (crop->count >= 5 && crop->count <= 12 &&
        crop->chars[1] == '\\' && crop->chars[2] == 'x') {
        int hlen = crop->count - 4;
        char hex[9] = {0};
        memcpy(hex, &crop->chars[3], hlen);
        *out = strtol(hex, NULL, 16);
        return true;
    }
    return false;
}

// {expr} keeps its escapes: it is tokenized again later
static string unescape_interp(string s) {
    string out = string(alloc, len(s) + 1);
    num    n   = len(s), i = 0, run = 0;
    while (i < n) {
        char c = s->chars[i];
        if (c == '{' && i + 1 < n && s->chars[i + 1] == '{') { i += 2; continue; }
        if (c != '{') { i++; continue; }
        concat(out, unescape(mid(s, run, i - run)));
        num  j = i + 1;
        int  depth = 1;
        char q = 0;
        while (j < n && depth) {
            char d = s->chars[j];
            if (q) {
                if (d == '\\') j++;
                else if (d == q) q = 0;
            } else if (d == '"' || d == '\'') q = d;
            else if (d == '{') depth++;
            else if (d == '}') depth--;
            j++;
        }
        concat(out, mid(s, i, j - i));
        i = run = j;
    }
    concat(out, unescape(mid(s, run, n - run)));
    return out;
}

static array parse_tokens(silver a, Au input, array output) { sequencer
    string input_string;
    Au_t type = isa(input);
    path src = null;
    if (type == typeid(path)) {
        src = (path)input;
        input_string = (string)load(src, typeid(string), null); // this was read before, but we 'load' files; way less conflict wit posix
    } else if (type == typeid(string))
        input_string = (string)input;
    else
        assert(false, "can only parse from path");

    a->source_raw = (string)hold(input_string);

    string special = string(".{}$,<>()![]/+*:=#~@|&^?`");

    // the symbol table is the same for every parse; build it once. modules
    // parse on their own threads, so the map must be fully built before the
    // pointer that reveals it becomes visible
    static map             _mapping;
    static pthread_mutex_t mapping_lock = PTHREAD_MUTEX_INITIALIZER;
    map mapping = __atomic_load_n(&_mapping, __ATOMIC_ACQUIRE);
    if (!mapping) {
        pthread_mutex_lock(&mapping_lock);
        mapping = __atomic_load_n(&_mapping, __ATOMIC_ACQUIRE);
        if (!mapping) {
            list symbols = list();
            i32 special_ln = len(special);
            for (int i = 0; i < special_ln; i++)
                push(symbols, (Au)unicode_char((i32)special->chars[i]));
            push(symbols, (Au)string(".."));
            each(keywords, string, kw) push(symbols, (Au)kw);
            each(assign, string, a) push(symbols, (Au)a);
            each(compare, string, a) push(symbols, (Au)a);
            pairs(operators, i) push(symbols, i->key);
            sort(symbols, (ARef)sfn);
            map m = map(hsize, 32);
            for (item i = symbols->first; i; i = i->next) {
                string sym = (string)i->value;
                set(m, (Au)sym, (Au)sym);
            }
            mapping = (map)hold(m);
            __atomic_store_n(&_mapping, mapping, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&mapping_lock);
    }

    array tokens = output;
    verify(tokens, "no output set");

    num     line_num    = 1;
    num     length      = len(input_string);
    num     index       = 0;
    num     line_start  = 0;
    num     indent      = 0;
    num     curly_depth = 0;
    bool    num_start   = 0;
    bool    cmode       = a->cmode || (len(a->tokens) && is_cmode(a));
    i32     chr0        = idx(input_string, index);
    validate(!isspace(chr0) || chr0 == '\n', "initial statement off indentation");

    while (index < length) {
        i32 chr = idx(input_string, index);

        
        if (isspace(chr)) {
            if (chr == '\n') {
                line_num += 1;
                line_start = index + 1;
                indent = 0;
            label: /// so we may use break and continue
                chr = idx(input_string, ++index);
                if (!isspace(chr))
                    continue;
                else if (chr == '\n')
                    continue;
                else if (chr == ' ')
                    indent += 1;
                else if (chr == '\t')
                    indent += 4;
                else
                    continue;
                goto label;
            } else {
                index += 1;
                continue;
            }
        }

        num_start = isdigit(chr) > 0;


        // comments; inside { } bodies '#' is data (css colors)
        if (!a->cmode && chr == '#' && curly_depth == 0) {
            if (index + 1 < length && idx(input_string, index + 1) == '#') {
                // multi-line
                index += 2;
                while (index < length && !(idx(input_string, index) == '#' && index + 1 < length && idx(input_string, index + 1) == '#')) {
                    if (idx(input_string, index) == '\n')
                        line_num += 1;
                    index += 1;
                }
                index += 2;
            } else {
                // single-line / #annotations [ this is why hash-tag comments are brilliant; its not just for looks ]
                string annotation = null;
                int    start = index;
                while (index < length && idx(input_string, index) != '\n') {
                    index += 1;
                }
                annotation = trim_annotation(mid(input_string, start, index - start));
                token last = (token)last_element(tokens);
                if (last) {
                    if (!eq(annotation, "#break-last")) { // break will break on first-token, and break-last breaks on the last
                        int line_ref = last->line;
                        int offset = 1;
                        while (offset < len(tokens)) {
                            token t = (token)tokens->origin[len(tokens) - offset];
                            if (t->line != line_ref)
                                break;
                            last = t;
                            offset++;
                        }
                        annotation = trim_annotation(annotation);
                    }
                    last->annotation = hold(new(string, chars, annotation->chars));
                }
            }
            continue;
        }

        string name = scan_map(mapping, input_string, index);
        if (name && len(name) == 1 && name->chars[0] == '-' && index + 1 < length && isdigit(idx(input_string, index + 1))) {
            token prev = (token)last_element(tokens);
            if (!prev || (prev->column + len(prev) < index - line_start) || 
                    eq(prev, "[") || eq(prev, "(") || eq(prev, ","))
                name = null; // gap before '-', treat as negative literal
        }
        if (name) {
            // we could merge these more generically
            if (a->cmode && len(name) == 1 && strncmp(&input_string->chars[index], "##", 2) == 0) {
                name = string("##");
            }
            if (len(name) == 1) {
                if      (name->chars[0] == '{')                curly_depth++;
                else if (name->chars[0] == '}' && curly_depth) curly_depth--;
            }
            // lexical syntax: brackets/delimiters are punctuation, the rest are operators.
            i32    nc0 = name->chars[0];
            Syntax nsk = (nc0=='['||nc0==']'||nc0=='('||nc0==')'||nc0=='{'||nc0=='}'||
                          nc0==','||nc0==':'||nc0==';'||nc0=='.') ? Syntax__punctuation : Syntax__op;
            token t = token(
                chars, (cstr)name->chars,
                indent, indent,
                source, src,
                line, line_num,
                syntax, nsk,
                neighbor, index > 0 && !isspace(idx(input_string, index - 1)),
                column, index - line_start);
            push(tokens, (Au)t);
            index += len(name);
            continue;
        }

        // an apostrophe right after an interpolation ({name}'s) is
        // text, not a quote: it reads with its word
        bool apos = chr == '\'' && index > 0 &&
            idx(input_string, index - 1) == '}' && index + 1 < length &&
            isalpha(idx(input_string, index + 1));
        if ((chr == '"' || chr == '\'') && !apos) {
            i32 quote_char = chr;
            num start = index;
            index += 1;

            // work on sub strings at depth

            int brace_depth = 0;
            while (index < length) {
                i32 c = idx(input_string, index);
                if (c == '\\' && index + 1 < length) {
                    index += 2; // skip any escape sequence: \\, \', \", \n, etc.
                    continue;
                }
                // only '...' interpolates: a "..." C string's braces are
                // plain text ("{sa{sv}}" left its quote unseen)
                if (quote_char != '\'' && (c == '{' || c == '}')) {
                    index += 1;
                    continue;
                }
                if (c == '{') {
                    if (index + 1 < length && idx(input_string, index + 1) == '{') {
                        index += 2; // {{ escape -> literal brace
                        continue;
                    }
                    // a '{' sitting right before the closing quote (e.g. the char
                    // literal '{') can't be an interpolation — leave it literal so
                    // single-char brace literals still tokenize.
                    if (index + 1 < length && idx(input_string, index + 1) == quote_char) {
                        index += 1;
                        continue;
                    }
                    brace_depth++;
                    index += 1;
                    continue;
                }
                if (c == '}') {
                    if (index + 1 < length && idx(input_string, index + 1) == '}') {
                        index += 2;
                        continue;
                    }
                    if (brace_depth > 0)
                        brace_depth--;
                    index += 1;
                    continue;
                }
                if (brace_depth > 0 && (c == '"' || c == '\'')) {
                    i32 inner_quote = c;
                    index += 1;
                    while (index < length) {
                        i32 ic = idx(input_string, index);
                        if (ic == '\\' && index + 1 < length &&
                            idx(input_string, index + 1) == inner_quote) {
                            index += 2;
                            continue;
                        }
                        if (ic == inner_quote)
                            break;
                        index += 1;
                    }
                    index += 1;
                    continue;
                }
                if (c == quote_char && brace_depth == 0)
                    break;
                index += 1;
            }

            index += 1;
            string crop = mid(input_string, start, index - start);
            // single character in quotes → uchar (unicode codepoint) literal
            i64 char_val;
            if (is_char_uni(crop, &char_val)) {
                unichar uc = (unichar)char_val;
                push(tokens, (Au)token(
                    chars, crop->chars,
                    indent, indent,
                    source, src,
                    line, line_num,
                    literal, primitive(typeid(unichar), &uc),
                    syntax, Syntax__character,
                    neighbor, start > 0 && !isspace(idx(input_string, start - 1)),
                    column, start - line_start));
                continue;
            }
            if (crop->chars[0] == '-') {
                char ch[2] = {crop->chars[0], 0};
                push(tokens, (Au)token(
                                 chars, ch,
                                 indent, indent,
                                 source, src,
                                 line, line_num,
                                 column, start - line_start));
                crop = string(&crop->chars[1]);
                line_start++;
            }

            // combine literal strings in c
            token l = (token)last_element(tokens);
            if (cmode && l && chr == '\"' && isa(l->literal) == typeid(const_string)) {
                string s  = string(((string)l->literal)->chars);
                string s2 = unescape(mid(crop, 1, len(crop) - 2));
                concat(s, s2);
                drop(l->literal);
                l->literal = hold((Au)const_string(chars, cstring(s)));
            } else {
                string content = mid(crop, 1, len(crop) - 2);
                content = (quote_char == '\'' && !cmode) ?
                    unescape_interp(content) : unescape(content);
                Au     lit = (Au)hold((quote_char == '\'') ? (Au)content : (Au)const_string(chars, cstring(content)));
                push(tokens, (Au)token(
                                chars, crop->chars,
                                indent, indent,
                                source, src,
                                line, line_num,
                                literal, lit,
                                syntax, Syntax__str,
                                neighbor, start > 0 && !isspace(idx(input_string, start - 1)),
                                column, start - line_start));
            }
            // a quoted string over several lines: its newlines
            // counted, so the tokens after it keep their lines
            for (num q = start; q < index; q++)
                if (idx(input_string, q) == '\n') {
                    line_num  += 1;
                    line_start = q + 1;
                }
            continue;
        }

        num     start           = index;
        bool    last_dash       = false;
        i32     st_char         = idx(input_string, start);
        bool    start_numeric   = st_char == '-' || (st_char >= '0' && st_char <= '9');
        string  shape_str       = null;
        bool    is_b16          = start_numeric && st_char == '0' && 
                    index + 1 < length && idx(input_string, index + 1) == 'x' &&
                    index + 2 < length && isxdigit(idx(input_string, index + 2));
        Au      literal         = (start_numeric && !is_b16) ? (Au)parse_shape(input_string, &shape_str, &index) : null;

        if (start_numeric && !literal) {
            literal = parse_numeric(input_string, &shape_str, &index);
        }
        if (literal) {
            push(tokens, (Au)token(
                    chars,   shape_str->chars,
                    indent,  indent,
                    source,  src,
                    line,    line_num,
                    literal, literal,
                    syntax,  Syntax__number,
                    neighbor, start > 0 && !isspace(idx(input_string, start - 1)),
                    column,  start - line_start));
            continue;
        }

        int seps = 0;
        while (index < length) {
            i32     v               = idx(input_string, index);
            bool    is_sep          = v == '.';  if (is_sep) seps++;
            bool    cont_numeric    = (is_sep && seps <= 1) || (v >= '0' && v <= '9');
            char    sval[2]         = {v, 0};
            bool    is_dash         = v == '-';
            // a quote glued to a word is its apostrophe (Euclid's,
            // the fins' tops) before a letter, a space or the line's
            // end; before anything else (-F': *') it opens a string
            if (v == '\'' || v == '"') {
                char nx = (index + 1 < length) ? idx(input_string, index + 1) : 0;
                if (!(nx == 0 || isalnum(nx) || isspace(nx))) break;
            }
            // R-hand types, L is for members only
            int imatch = index_of(special, sval);
            if (!start_numeric || !cont_numeric)
                if (isspace(v) || index_of(special, sval) >= 0) {
                    if (last_dash && (index - start) > 1) {
                        i32 vb = idx(input_string, index - 2); // allow the -- sequence, disallow - at end of tokens
                        index -= vb != '-';
                    }
                    break;
                }
            index += 1;
            last_dash = is_dash;
        }

        string crop = mid(input_string, start, index - start);
        // strip C integer suffixes (U, u, L, l, UL, LL, etc.) — not floats
        if (num_start && len(crop) > 1 && !strchr(crop->chars, '.')) {
            int end = len(crop);
            while (end > 1) {
                char c = crop->chars[end - 1];
                if (c == 'U' || c == 'u' || c == 'L' || c == 'l')
                    end--;
                else
                    break;
            }
            if (end < len(crop))
                crop = mid(crop, 0, end);
        }
        // a name has one spelling: the same letters, the same bytes
        char* one = au_nfc(crop->chars);
        if (one) {
            crop = string(one);
            free(one);
        }
        push(tokens, (Au)token(
                         chars, crop->chars,
                         indent, indent,
                         source, src,
                         line, line_num,
                         syntax, Syntax__ident,
                         neighbor, start > 0 && !isspace(idx(input_string, start - 1)),
                         column, start - line_start));
    }
    return tokens;
}

token silver_read_if(silver a, symbol cs) {
    token n = element(a, 0);
    if (n && strcmp(n->chars, cs) == 0) {
        // infer syntax from the matched literal: read_if matching a word is matching a
        // keyword (func/class/if/return/…); a symbol stays as the lexer tagged it
        // (op/punctuation). this classifies all 271 read_if sites with no call-site churn.
        if (isalpha(cs[0]) || cs[0] == '_')
            n->syntax = Syntax__keyword;
        next(a, Syntax__none);
        return n;
    }
    return null;
}

Au silver_read_literal(silver a, Au_t of_type) {
    token n = element(a, 0);
    if (!n) return null;
    Au res = get_literal(n, of_type);
    if (res) {
        next(a, Syntax__none);
        return res;
    }
    return null;
}

string silver_read_string(silver a) {
    token n = element(a, 0);
    if (n && instanceof(n->literal, string)) {
        string token_s = string(n->chars);
        string result = mid(token_s, 1, token_s->count - 2);
        next(a, Syntax__none);
        return result;
    }
    return null;
}

Au silver_read_numeric(silver a) {
    token n = element(a, 0);
    Au_t au = n ? isa(n->literal) : null;
    if (au == typeid(f64) || au == typeid(i64) || au == typeid(shape)) {
        shape sh = instanceof(n->literal, shape);
        Au res = n->literal;
        if (sh && sh->count == 1) {
            res = _i64(sh->data[0]);
        }
        next(a, Syntax__none);
        return res;
    }
    return null;
}

static etype next_is_class(silver a, bool read_token) {
    token t = peek(a);
    if (!t)
        return null;
    if (eq(t, "class")) {
        if (read_token)
            consume(a, Syntax__none);
        return etypeid(Au);
    }

    // a keyword is never a base-class name (lambda name [] is a definition)
    if (is_keyword((Au)t))
        return null;

    etype f = elookup(t->chars);
    if (is_class(f)) {
        if (read_token)
            consume(a, Syntax__none);
        return f;
    }
    return null;
}

string silver_peek_def(silver a) {
    token n = element(a, 0);
    Au_t top = top_scope(a);
    etype t = u(etype, top);
    etype rec = is_rec(t) ? t : null;
    if (!rec && next_is_class(a, false))
        return string(n->chars);

    
    if (n && is_keyword((Au)n))
        if (eq(n, "import") || eq(n, "export") || eq(n, "func") ||
            eq(n, "class") || eq(n, "enum") || eq(n, "struct") ||
            eq(n, "scalar") || eq(n, "alias"))
            return string(n->chars);
    
    return null;
}

Au silver_read_bool(silver a) {
    token n = element(a, 0);
    if (!n)
        return null;
    bool is_true = strcmp(n->chars, "true") == 0;
    bool is_bool = strcmp(n->chars, "false") == 0 || is_true;
    if (is_bool)
        next(a, Syntax__none);
    return is_bool ? _bool(is_true) : null;
}

OPType silver_read_operator(silver a, ARef fname) {
    token n = element(a, 0);
    if (!n)
        return OPType__undefined;
    string found = (string)get(operators, (Au)n);
    if (found) {
        consume(a, Syntax__none);
        char uname[64];
        snprintf(uname, sizeof(uname), "_%s", found->chars);
        *(string*)fname = string(uname);
        return evalue(typeid(OPType), uname);
    }
    return OPType__undefined;
}

string silver_read_alpha_any(silver a) {
    token n = element(a, 0);
    if (n && au_name_start(n->chars)) {
        next(a, Syntax__none);
        return string(n->chars);
    }
    return null;
}

string silver_peek_alpha(silver a) {
    token n = element(a, 0);
    if (is_alpha(n)) {
        return string(n->chars);
    }
    return null;
}

bool in_context(Au_t au, Au_t ctx) {
    if (ctx->is_pointer)
        ctx = ctx->src;
    while (ctx && au) {
        if (au->context == ctx) return true;
        if (ctx == ctx->context) break;
        ctx = ctx->context;
    }
    return false;
}

string read_alpha_macrofilter(silver a, bool is_decl) {
    push_current(a);
    string n = read_alpha(a);
    if (!n) {
        pop_tokens(a, false);
        return null;
    }

    Au_t mem = lexical(a->lexical, cstring(n));
    if (mem && mem->member_type == AU_MEMBER_MACRO) {
        macro mac = u(macro, mem);
        verify(mac, "unresolved macro: %o", mem);
        cstr open = is_cmode(a) ? "(" : "[";
        if (mac->params && !next_is(a, open))
            mem = null;
    }

    bool use_name = is_decl || mem || next_is(a, ":");
    pop_tokens(a, use_name);
    return use_name ? n : null;
}

enode enode_super(etype, enode);


etype etype_create(silver, Au_t);

// single shared context: nodes carry their value directly
static enode worker_view(silver a, enode mem) {
    return mem;
}

Au_t alloc_arg(Au_t context, symbol ident, Au_t arg);

// inline-lambda gather: first use of an enclosing local becomes a
// context member, captured by value at the instance site
static none gather_capture(silver a, string alpha, enode mem) { static int seq = 0; seq++;
    Au_t m = mem->autype;
    if (!m || m->member_type != AU_MEMBER_VAR) return;
    if (m->is_static || m->is_const) return;
    // internal to the lambda: an arg, a body local, or a prior capture
    for (int i = len(a->lexical) - 1; i >= a->gather_base; i--) {
        Au_t s = (Au_t)a->lexical->origin[i];
        for (int j = 0; j < s->args.count; j++)
            if ((Au_t)s->args.origin[j] == m) return;
        for (int j = 0; j < s->members.count; j++)
            if ((Au_t)s->members.origin[j] == m) return;
    }
    if (find_member(a->autype, cstring(alpha), AU_MEMBER_VAR, 0, false) == m)
        return; // module globals stay direct
    validate(!mem->target,
        "cannot capture member '%o' — copy it to a local first", alpha);
    if (find_member(a->gather_fn, cstring(alpha), AU_MEMBER_VAR, 0, false))
        return;
    Au_t cap = alloc_arg(a->gather_fn, cstring(alpha), (Au_t)au_arg((Au)m));
    cap->meta = m->meta;
    micro_push((micro_*)&a->gather_fn->members, (Au)cap);
}

// the element type of a vector-typed slot (vec T), or null
static Au_t vec_elem_of(etype t) {
    if (!t) return null;
    Au_t au = t->autype;
    while (au && au->member_type == AU_MEMBER_VAR) au = au->src;
    while (au && au->is_alias && au->src && !au_is_vector(au)) au = au->src;
    if (!au || !au_is_vector(au)) return null;
    // the slot's declared element type first: a value's carried
    // meta (all[ 1 ] of a vec of aliases) can be the bare vector's
    Au_t m = t->autype->meta.a ? t->autype->meta.a : (Au_t)t->meta_a;
    // through vars and aliases (alias names : vec string) to the
    // type that says what its elements are
    for (Au_t w = t->autype->src; !m && w && w != t->autype; w = w->src) {
        m = w->meta.a;
        if (w->src == w) break;
    }
    return m ? m : typeid(Au);
}

// an element type for vec T: canonical, but an alias that says what
// its own elements are (alias names : vec string) stays itself
static etype vec_elem_keep(etype t) {
    if (!t) return null;
    Au_t ea = t->autype;
    while (ea && ea->member_type == AU_MEMBER_VAR) ea = ea->src;
    if (ea && ea->is_alias && ea->meta.a) return t;
    etype c = canonical(t);
    return c ? c : t;
}

// the vector type carrying T as its meta
static etype vector_etype(silver a, Au_t elem) {
    etype vt = etype_prep((aether)a, typeid(vector));
    return etype(mod, (aether)a, autype, vt->autype, meta_a, (Au)elem);
}

// [ v1, v2, ... ] against a vector-typed slot: construct, then push
// each element through the vector's own += (the cursor sits after [)
static enode vector_literal(silver a, Au_t elem) {
    etype vm   = vector_etype(a, elem);
    enode vecn = e_create((aether)a, vm, null, false);
    vecn->meta_a = (Au)elem;
    etype el = u(etype, elem);
    if (!el) el = etype_prep((aether)a, elem);
    while (peek(a) && !next_is(a, "]")) {
        enode e = parse_expression(a, el, false, true);
        e_assign((aether)a, vecn, (Au)e, OPType__assign_add);
        read_if(a, ",");
    }
    validate(read_if(a, "]"), "expected ] after vec literal");
    return vecn;
}

enode silver_parse_member(silver a, ARef assign_type, Au_t in_decl, etype scope_mdl, bool in_ref) { static int seq = 0; seq++;
    token pk1 = peek(a);
    OPType assign_enum = OPType__undefined;
    Au_t   top     = top_scope(a);
    etype  rec_top = context_record(a);
    silver module  =  !is_cmode(a) && (top->is_namespace) ? a : null;
    efunc  f       =  !is_cmode(a) ? context_func(a) : null;
    bool   in_rec  = rec_top && rec_top->autype == top;
    token t1 = element(a, 1);
    bool new_bind = t1 && eq(t1, ":");

    if (assign_type) *(OPType*)assign_type = OPType__undefined;
    push_current(a);

    enode  mem                = null;
    string alpha              = null;
    int    depth              = 0;
    // the object a dotted store lands on (`obj.member = v`): its change
    // block runs on obj, not on the function's own self
    enode  chain_obj          = null;
    a->assign_obj = null;
    bool   skip_member_check  = false;

    if (module) {
        string alpha = peek_alpha(a);
        if (alpha) {
            enode m = (enode)elookup(alpha->chars);
            etype mdl = m ? resolve(m) : null;
            if (mdl && (m->autype->member_type != AU_MEMBER_VAR && (mdl->autype->member_type == AU_MEMBER_TYPE || mdl->autype->member_type == AU_MEMBER_MODULE)))
                skip_member_check = true;
        }
    }

    bool is_super = false;
    bool qualified = false;
    bool null_guard = false;
    string first_alpha = null;
    for (;!skip_member_check;) {
        bool first = !mem;

        token pkzip = peek(a);
        bool new_name = in_decl != null || in_rec;
        alpha = read_alpha_macrofilter(a, new_name);
        if (!alpha && mem)
            alpha = read_alpha_any(a);

        if (!alpha && first && next_is(a, "super"))
            alpha = read_alpha(a);
        if (!alpha && first && scope_mdl) {
            string bare = peek_alpha(a);
            if (bare && find_member(scope_mdl->autype, bare->chars, 0, 0, true))
                alpha = read_alpha(a);
        }

        if (!first_alpha) first_alpha = alpha;

        // a::b<T> — sampled C++ registers flat (std::clamp<i32>): join the
        // path and args into that key and resolve it as one name
        if (first && alpha && next_is(a, "::")) {
            push_current(a);
            string key = f(string, "%o", alpha);
            bool   ok  = true;
            while (read_if(a, "::")) {
                string seg = read_alpha(a);
                if (!seg) { ok = false; break; }
                concat(key, string("::"));
                concat(key, seg);
            }
            if (ok && read_if(a, "<")) {
                concat(key, string("<"));
                for (;;) {
                    string targ = read_alpha(a);
                    if (targ) {
                        Au_t targ_au = lexical(a->lexical, cstring(targ));
                        if (!targ_au || targ_au->member_type != AU_MEMBER_TYPE) { ok = false; break; }
                        concat(key, string(targ_au->ident));
                    } else {
                        i64* n = (i64*)read_literal(a, typeid(i64));
                        if (!n) { ok = false; break; }
                        concat(key, f(string, "%i", (i32)*n));
                    }
                    if (!read_if(a, ",")) break;
                    concat(key, string(","));
                }
                if (ok) ok = read_if(a, ">") != null;
                if (ok) concat(key, string(">"));
            }
            Au_t fa = ok ? lexical(a->lexical, cstring(key)) : null;
            if (fa && is_func((Au)fa)) {
                pop_tokens(a, true);
                mem       = (enode)u(etype, fa);
                alpha     = key;
                qualified = true;
            } else
                pop_tokens(a, false);
        }

        validate(!first || alpha || new_name,
            "[%i] expected member, found %o ", seq, peek(a) ? peek(a) : (token)string("[empty]"));

        if (!alpha) {
            validate(mem == null, "expected alpha-ident after .");
            break;
        }

        /// Namespace resolution (only on first iteration)
        bool ns_found = false;
        if (first) {
            members (a->autype, im) {
                if (!im->is_namespace || im->is_nameless) continue;
                if (im->ident && eq(alpha, im->ident)) {
                    // a nearer lexical member (local, arg, field) overrides the
                    // import alias, and `name :` declares one — the namespace
                    // path applies only when the alias is the nearest resolution
                    Au_t nearest = lexical(a->lexical, cstring(alpha));
                    if ((nearest && nearest != im) ||
                        (next_is(a, ":") && a->expr_level == 0))
                        break;
                    string module_name = alpha;
                    validate(read_if(a, "."), "expected . after module-name: %o", alpha);
                    alpha = read_alpha(a);
                    validate(alpha, "expected alpha-ident after module-name: %o", module_name);
                    mem = (enode)elookup(alpha->chars);
                    if (mem && mem->autype->is_namespace) {
                        validate(mem, "%o not found in module-name: %o", alpha, module_name);
                        ns_found = true;
                    } else {
                        // lexically overridden
                        mem = null;
                        break;
                    }
                }
            }
        }

        /// Lookup or resolve member
        if (!ns_found) {
            // we may only define our own members within our own space
            if (first && !qualified) {

                if (eq(alpha, "super")) { // take care now
                    validate(rec_top, "super only valid in class context");
                    mem = enode_super(rec_top, f->target);
                    is_super = true;
                }
                else if (eq(alpha, "sequence")) {
                    // debug: read the per-statement-block __seq local (coverage_seq_local)
                    extern enode aether_sequence_enode(aether a);
                    mem = aether_sequence_enode((aether)a);
                    break;
                }
                else if (!in_rec) {
                    // try implicit 'this' access in instance methods
                    if (!mem && f && f->target) {
                        mem = (enode)rlookup((aether)a, alpha);
                        //mem = (enode)elookup(alpha->chars);
                        // stamp at the RESOLUTION: this branch is where a
                        // free/C function lands, and it never reaches the
                        // classification below
                        if (mem && mem->autype) {
                            token rt9 = element(a, -1);
                            if (rt9 && rt9->chars && strcmp(rt9->chars, alpha->chars) == 0)
                                rt9->decl = mem->autype;
                        }

                        if (mem && !mem->autype->is_static && mem->autype->member_type != AU_MEMBER_TYPE) {
                            etype ftarg = etype_resolve((etype)f->target);
                            if (ftarg && in_context(mem->autype, ftarg->autype)) {
                                mem = access(f->target, alpha);
                            }
                        }

                    } else if (!f || !f->target) {
                        mem = (enode)rlookup((aether)a, alpha);
                    }
                } else if (in_rec && !in_decl) {
                    Au_t m = find_member(rec_top->autype, alpha->chars, 0, 0, false);
                    if (m) mem = (enode)u(etype, m);
                    else   mem = (enode)rlookup((aether)a, alpha);
                }

                // an expected enum's member wins over a function of the same
                // name (macOS stdlib declares random(); Initializer.random)
                if (scope_mdl && (!mem || (scope_mdl->autype->is_enum && is_func((Au)mem)))) {
                    Au_t sm = mem ? find_member(scope_mdl->autype, alpha->chars, AU_MEMBER_ENUMV, 0, false)
                                  : find_member(scope_mdl->autype, alpha->chars, 0, 0, true);
                    if (sm)
                        mem = access((enode)scope_mdl, alpha);
                }
                mem = worker_view(a, mem);

                if (a->gather_fn && mem && instanceof(mem, enode))
                    gather_capture(a, alpha, (enode)mem);

                // first token + : means new declaration — but only at expression level 0
                // a local may share a member's name: the nearest wins,
                // as in any scope (a.name still reaches the member)
                if (first && mem && next_is(a, ":") && a->expr_level == 0)
                    mem = null;

                if (!mem) {
                    token tm1 = element(a, -2); // sorry for the mess (coin-flip)

                    // compound assignment on unknown identifier = clear "undefined variable" error
                    token pk_next = peek(a);
                    if (pk_next && index_of(assign, (Au)pk_next) > 0) // >0 skips plain "="
                        validate(false, "undefined variable '%o' (used with %o)", alpha, pk_next);

                    validate(next_is(a, ":") || (tm1 && index_of(keywords, (Au)tm1) >= 0), "unknown identifier %o", alpha);
                    {   Au_t existing = find_member(top, alpha->chars, 0, 0, false);
                        validate(!existing || existing->member_type == AU_MEMBER_DECL, "duplicate member: %o", alpha);
                    }
                    Au_t m = def_member(top, alpha->chars, null, AU_MEMBER_DECL, 0); // this is promoted to different sorts of members based on syntax
                    // alpha is the NAME, not the token. only stamp when the
                    // cursor's last token really is that identifier
                    token a_tok = element(a, -1);
                    if (a_tok && a_tok->chars && strcmp(a_tok->chars, alpha->chars) == 0)
                        stamp_source(m, a_tok);
                    mem = (enode)edecl(mod, (aether)a, autype, m);
                    break;
                }
                    
            } else if (instanceof(mem, enode) && !is_loaded((Au)mem)) {
                // Subsequent iterations - access from previous member
                verify(mem && mem->autype, "cannot resolve from null member");

                // Load previous member to traverse into it
                enode prop = !is_struct(canonical(mem)) ? e_load(a, mem, null) : mem;
                if (null_guard && is_ptr(prop)) {
                    // emit null check: if null, short-circuit to default —
                    // primitives get their zero value; objects are NULL,
                    // never a constructed instance
                    enode cond = e_not(a, prop);
                    mem = access(prop, alpha);
                    etype ct  = canonical(mem);
                    enode def = is_prim((Au)ct) ? e_default_value(a, ct)
                                                : e_null(a, ct);
                    mem = e_ternary(a, cond, def, mem);
                } else {
                    mem = access(prop, alpha);
                }
            } else {
                Au info = head(mem);
                if (null_guard && is_ptr(mem)) {
                    enode cond = e_not(a, mem);
                    enode accessed = access(mem, alpha);
                    etype ct  = canonical(accessed);
                    enode def = is_prim((Au)ct) ? e_default_value(a, ct)
                                                : e_null(a, ct);
                    mem = e_ternary(a, cond, def, accessed);
                } else if (!qualified) {
                    mem = access(mem, alpha);
                }
            }

            Au_t mem_type = isa(mem);
            bool b0, b1, b2, b3, b4;

            // syntax: classify this segment's name token from the member it resolved to,
            // BEFORE any call-expr is applied (so is_func still detects a method/function).
            //   function  — a method or free function (call target)
            //   type      — a type name used here
            //   property  — a field accessed off a parent (a.field); the FIRST segment that
            //               is a plain var stays `ident` (it's a variable reference).
            if (pkzip && mem && mem->autype) {
                Au_t   mt = mem->autype;
                Syntax sk = Syntax__none;
                if      (is_func((Au)mem) || instanceof(mem, macro))   sk = Syntax__function;
                else if (mt->member_type == AU_MEMBER_TYPE)            sk = Syntax__type;
                else if (!first && mt->member_type == AU_MEMBER_VAR)   sk = Syntax__property;
                // the identifier's OWN token, not the one peeked before it
                // was consumed -- pkzip trails the cursor on a chain
                token idt = element(a, -1);
                if (!idt || !idt->chars || !alpha ||
                    strcmp(idt->chars, alpha->chars) != 0) idt = pkzip;
                if (sk != Syntax__none) { idt->syntax = sk; idt->decl = mt; }
            }

            // setter intercept
            if (next_is(a, "[") && in_decl != typeid(efunc) && in_decl != typeid(macro)) {
                Au_t au_rec = is_rec((Au)mem);
                etype r = au_rec ? u(etype, au_rec) : null;
                Au_t setter = r ? find_member(r->autype, "setter", AU_MEMBER_SETTER, 0, true) : null;
                // a vector of packed elements writes its origin in place;
                // class elements are held refs and go through the setter
                Au_t vel9 = (au_rec && au_is_vector(au_rec)) ? vec_elem_of((etype)mem) : null;
                if (setter && !(vel9 && !vel9->is_class)) {
                    push_current(a);
                    array index_keys = read_within(a);
                    token k = element(a, 0);
                    num assign_index = k ? index_of(assign, (Au)k) : -1;
                    bool use_setter = assign_index > 0; // skip ':' (bind) — could be ternary
                    pop_tokens(a, use_setter);
                    if (use_setter) {
                        a->setter_key_tokens = hold(index_keys);
                        a->setter_fn  = setter;
                        break;
                    }
                }
            }
            if (in_decl != typeid(efunc) &&
                in_decl != typeid(macro) &&
                (next_is(a, "[") || instanceof(mem, macro) || (b0=is_func((Au)mem)) || inherits(mem->autype->src, typeid(lambda)))) {
                
                token p0 = peek(a);
                // pointers to functions require a ref for actual func's, where as func-ptr do not (thats a reference to the memory for it)
                if (a->expr_level > 0 && !next_is(a, "[") && ((in_ref && is_func((Au)mem)) || (!in_ref && is_func_ptr((Au)mem)))) {
                    // we are returning the function-pointer, the mem->value direct
                    mem = enode_value(mem, false);
                } else {
                    array prev = array(alloc, 32);
                    for (int i = 0; i < depth; i++) {
                        etype mm = u(etype, top_scope(a));
                        push(prev, (Au)mm);
                        pop_scope(a);
                    }
                    prev = reverse(prev);
                    mem = parse_member_expr(a, mem, in_ref);

                    for (int i = 0; i < depth; i++) {
                        etype mm = (etype)get(prev, i);
                        push_scope(a, (Au)mm, 19);
                    }
                }
            }
        }

        // check if there's more chaining (. or -> for null-guard)
        null_guard = read_if(a, "->") != null;
        bool br = !null_guard && read_if(a, ".") == null;
        if (br) {
            //if (in_ref)
                break;

            // final load if needed [ assign_type, when set, indicates a L-hand side parse ]
            if (instanceof(mem, enode) && !is_loaded((Au)mem) && !assign_type) {
                mem = enode_value(mem, false); // validate the LLVMValueRef we have for these; it should be the memory location (so in effect we have a struct* used as target)
            }
            break;
        }

        // C-style format postfix: x.4f, n.08x, s.20s — the value formats to
        // a string enode and the chain goes on from that string. the lexer
        // may hand the digits and the conversion letter as two tokens
        {
            token spec = peek(a);
            token spec2 = element(a, 1);
            cstr  sc   = spec ? spec->chars : null;
            size_t sl  = sc ? strlen(sc) : 0;
            char  fmt[64] = { 0 };
            int   take = 0;
            if (spec && spec->neighbor && !null_guard && sl && isdigit(sc[0]) &&
                    instanceof(mem, enode)) {
                bool digits = true;
                for (size_t k = 0; k < sl; k++) if (!isdigit(sc[k])) digits = false;
                if (!digits && strchr("dixXofeEgGsc", sc[sl - 1])) {
                    snprintf(fmt, sizeof(fmt), "%s", sc);
                    take = 1;
                } else if (digits && spec2 && spec2->neighbor && spec2->chars &&
                           strchr("dixXofeEgGsc", spec2->chars[strlen(spec2->chars) - 1])) {
                    snprintf(fmt, sizeof(fmt), "%s%s", sc, spec2->chars);
                    take = 2;
                }
            }
            if (take) {
                for (int k = 0; k < take; k++) consume(a, Syntax__number);
                enode v = (enode)mem;
                if (!is_loaded((Au)v)) v = enode_value(v, false);
                etype ct = canonical(v);
                // a scalar formats its value and keeps its unit: 4.9213ft
                Au_t scalar = (ct && ct->autype->is_scalar) ? ct->autype : null;
                if (scalar) {
                    ct = u(etype, scalar->src);
                    v  = e_create(a, ct, (Au)v, false);
                }
                cstr helper = is_realistic((Au)ct) ? "format_f64" :
                              is_integral ((Au)ct) ? "format_i64" : "format_cstr";
                Au_t fm = find_member(typeid(Au), helper, AU_MEMBER_FUNC, 0, false);
                validate(fm, "format helper %s not found", helper);
                mem = e_fn_call(a, u(efunc, fm),
                    a(v, const_string(chars, fmt)), false, false);
                if (scalar)
                    mem = e_add(a, (Au)mem, (Au)e_create(a, etypeid(string),
                        (Au)const_string(chars, scalar->ident), false));
                null_guard = read_if(a, "->") != null;
                if (!null_guard && !read_if(a, ".")) break;
            }
        }

        // More chaining - push context for next iteration
        validate(!is_func((Au)mem), "cannot resolve into function");
        if (mem->autype && !module) {
            chain_obj = mem;
            push_scope(a, (Au)mem, 20);
            depth++;
        }
    }

    /// restore namespace after resolving emember
    for (int i = 0; i < depth; i++)
        pop_scope(a);

    bool save_tokens = true;
    if (isa(mem) == typeid(etype)) {
        mem = null;
        save_tokens = false;
    }
    pop_tokens(a, save_tokens);

    if (assign_type && mem) {
        a->assign_obj = chain_obj;
        token k = element(a, 0);
        if  (!k) return mem;
        num assign_index = index_of(assign, (Au)k);
        if (assign_index >= 0) {
            next(a, Syntax__none);
            *(OPType*)assign_type = eq(k, ":") ? OPType__bind : (OPType__bind + assign_index);
        }
    }
    return mem;
}

etype pointer(aether, Au);

enode block_builder(silver, array, Au);
enode catch_block_builder(silver, array, Au);

etype shape_pointer(silver, Au, enode);

// scalar suffix: 200px, 1.5em, 90deg — number immediately followed by type name
static enode scalar_suffix(silver a, enode res) {
    if (is_cmode(a) || !next_is_neighbor(a) || !peek(a)) return null;
    string suffix = peek_alpha(a);
    if (!suffix) return null;
    etype scalar_type = rlookup((aether)a, suffix);
    if (!scalar_type || !scalar_type->autype->is_struct || !scalar_type->autype->src)
        return null;
    Au_t storage = scalar_type->autype->src;
    bool lit_is_float = res->literal && isa(res->literal)->is_realistic;
    validate(!lit_is_float || storage->is_realistic,
        "scalar %o requires %s value, got float literal",
        scalar_type, storage->ident);
    consume(a, Syntax__none); // consume the suffix token
    return e_create(a, scalar_type, (Au)res, false);
}
// a builtin is only its call form: a bare name is an identifier (a member
// or local may be named abs, min, max, clamp)
static bool read_builtin(silver a, cstr name) {
    token nm = element(a, 0);
    token br = element(a, 1);
    if (!nm || !br || strcmp(nm->chars, name) != 0 || strcmp(br->chars, "[") != 0)
        return false;
    read_if(a, name);
    return true;
}


enode silver_read_enode(silver a, etype mdl_expect, bool from_ref, bool load) { sequencer

    // consume type_given immediately — acts like a parameter scoped to this depth only
    bool      type_given = a->type_given;
    a->type_given = false;

    // this is more useful than anyone realizes, being in the center of the stack here in read_enode
    // likely needs implementation in read_etype since thats a very common place
    if (!a->no_build && read_if(a, "`"))
        raise(SIGTRAP);

    bool      cmode     = is_cmode(a);
    array     expr      = null;
    token     peek      = peek(a);
    bool      is_expr0  = !cmode && a->expr_level == 0;
    bool      is_static = is_expr0 && read_if(a, "static") != null;
    string    kw        = is_expr0 ? peek_keyword(a) : null;
    etype     rec_ctx   = context_class(a); if (!rec_ctx) rec_ctx = context_struct(a);
    Au_t      top       = top_scope(a);
    etype     rec_top   = (!cmode && is_rec(top)) ? u(etype, top) : null;
    efunc     f         = !cmode ? context_func(a) : null;
    silver    module    = !cmode && (top->is_namespace) ? a : null;
    enode     mem       = null;

    if (!cmode && read_if(a, "[")) {
        // C fixed-size array: read N elements of the element type
        // a typedef names the array: its size is on the target
        Au_t fx9 = mdl_expect ? au_arg_type((Au)mdl_expect->autype) : null;
        if (fx9 && fx9->elements > 0 && fx9->src) {
            etype elem_type = u(etype, fx9->src);
            if (!elem_type) elem_type = (etype)etype_prep((aether)a, fx9->src);
            array elems = array(alloc, fx9->elements);
            while (!next_is(a, "]")) {
                enode elem = parse_expression(a, elem_type, true, true);
                push(elems, (Au)elem);
                if (!read_if(a, ",")) break;
            }
            validate(read_if(a, "]"), "expected ] after array elements");
            return e_create(a, mdl_expect, (Au)elems, false);
        }
        // shorthand struct init: [ field: val, ... ] when type is known
        if (mdl_expect && is_rec(mdl_expect) && peek_fields(a)) {
            enode res = parse_object(a, mdl_expect, true);
            validate(read_if(a, "]"), "expected ] after struct init");
            return res;
        }
        // [ v1, v2 ] literal against a vec-typed slot (alias) seeds
        Au_t vex9 = vec_elem_of(mdl_expect);
        if (vex9)
            return vector_literal(a, vex9);
        enode n = parse_expression(a, mdl_expect, false, true);
        validate(n, "could not read expression");
        validate(read_if(a, "]"),
            "expected ] after %o expression %i", u(etype, n->autype->src), seq);
        // [expr].member — continue member chain on expression result
        while (next_is(a, ".") || next_is(a, "->")) {
            bool null_guard = read_if(a, "->") != null;
            if (!null_guard) read_if(a, ".");
            string field = read_alpha(a);
            validate(field, "expected member name after .");
            etype t = canonical(n);
            enode accessed = (enode)access(n, field);
            validate(accessed, "failed to find member %o on %o", field, t);
            n = accessed;
            if (next_is(a, "[") || instanceof(n, macro) || is_func((Au)n) ||
                inherits(n->autype->src, typeid(lambda)))
                n = parse_member_expr(a, n, from_ref);
        }
        if (load && !is_loaded((Au)n) && (!is_struct(n) || is_ptr(n)))
            n = enode_value(n, false);
        return n;
    }

    // construct [ arg ] — constructor chaining, must be inside a constructor
    if (!cmode && next_is(a, "construct")) {
        consume(a, Syntax__none);
        efunc fn = context_func(a);
        validate(fn && fn->autype->member_type == AU_MEMBER_CONSTRUCT,
            "construct can only be called inside a constructor");
        etype rec = context_record(a);
        validate(rec, "construct requires class context");
        validate(read_if(a, "["), "expected [ after construct");
        enode arg = parse_expression(a, null, false, true);
        validate(arg, "expected argument for construct");
        validate(read_if(a, "]"), "expected ] after construct argument");
        // find matching constructor by arg type
        Au_t arg_type = au_arg_type((Au)arg);
        Au_t ctr = null;
        members(rec->autype, m) {
            if (m->member_type == AU_MEMBER_CONSTRUCT && m->args.count >= 2) {
                Au_t first_arg = au_arg_type(m->args.origin[1]);
                if (first_arg == arg_type || inherits(arg_type, first_arg)) {
                    ctr = m;
                    break;
                }
            }
        }
        validate(ctr, "no matching constructor for type %s", arg_type->ident);
        efunc ctr_fn = (efunc)u(efunc, ctr);
        validate(ctr_fn, "constructor not registered");
        // call on self — no allocation
        enode self_node = fn->target ? (enode)fn->target : null;
        validate(self_node, "no self in constructor context");
        return e_fn_call(a, ctr_fn, a(self_node, arg), false, false);
    }

    // cast To [ from ] — explicit downcast expression
    if (!cmode && read_if(a, "cast")) {
        etype target = read_etype(a, null);
        validate(target, "expected type after cast");
        validate(read_if(a, "["), "expected [ after cast type");
        enode expr = parse_expression(a, null, false, true);
        validate(expr, "expected expression in cast [ ]");
        validate(read_if(a, "]"), "expected ] after cast expression");
        return e_direct_cast(a, expr, target);
    }

    // handle typed operations, converting to our expected model (if no difference, it passes through)
    if (a->expr_level > 0 && peek && (is_alpha(peek) || eq(peek, "struct"))) {
        // a variable named like a type reads as the variable
        Au_t  var       = is_alpha(peek) ?
            lexical(a->lexical, peek->chars) : null;
        bool  shadowed  = var && var->member_type == AU_MEMBER_VAR;
        // a declaration's type follows its name's colon; else a cast
        token before    = element(a, -1);
        bool  declared  = before && eq(before, ":");
        etype mdl_found = shadowed ? null : read_etype(a, null);
        // we need to address definition of ordered members within collections of all sort
        validate (!type_given || !mdl_found || (mdl_found != mdl_expect),
            "redundant type expression");
        
        if (mdl_found) {
            // here we must 'peek' at a body; which if not available we go default
            array b = peek_initializer(a);
            enode res0 = null;
            token cast_open  = null;
            token cast_close = null;
            i32   cast_n     = 0;
            bool  cast_lit   = false;
            if (from_ref) mdl_found = pointer((aether)a, (Au)mdl_found);
            // T asm [ inputs ]: the asm body is the value
            if (read_if(a, "asm")) {
                res0 = e_create(a, mdl_expect, (Au)parse_asm(a, mdl_found), false);
            } else if (b) {
                token open0 = element(a, 0);
                array expr = read_initializer(a);
                token close0 = element(a, -1);
                if (expr && !declared && !a->no_build && is_prim(mdl_found) &&
                        open0 && close0 && eq(open0, "[") &&
                        eq(close0, "]") && len(expr) > 2) {
                    cast_open  = open0;
                    cast_close = close0;
                    // parentheses only for an operator outside brackets
                    // (a + b), never a name chain or a call (a.b[ c ])
                    cast_n     = 1;
                    int depth  = 0;
                    for (int k = 1; k < len(expr) - 1; k++) {
                        token q = (token)expr->origin[k];
                        if (eq(q, "[") || eq(q, "(")) depth++;
                        else if (eq(q, "]") || eq(q, ")")) depth--;
                        else if (!depth && q->syntax == Syntax__op &&
                                 !eq(q, ".") && !eq(q, "->"))
                            cast_n = 2;
                    }
                    // the value's own type, read without building
                    array inner = array(alloc, len(expr));
                    for (int k = 1; k < len(expr) - 1; k++)
                        push(inner, expr->origin[k]);
                    // its one token, read before the tokens are let go
                    token one = len(inner) == 1 ? (token)inner->origin[0] : null;
                    push_tokens(a, (tokens)inner, 0);
                    bool  nb = a->no_build;
                    token so = a->statement_origin;
                    a->no_build = true;
                    a->statement_origin = element(a, 0);
                    enode nat = parse_expression(a, null, false, true);
                    a->statement_origin = so;
                    a->no_build = nb;
                    bool whole = !element(a, 0);
                    pop_tokens(a, false);
                    // a dry read gives the value's type, not a node
                    enode nn  = instanceof(nat, enode);
                    bool  lit = (nn && nn->literal) ||
                                (one && one->literal);
                    cast_lit = lit;
                    if (whole && nat && !lit &&
                            canonical(nat) == canonical(mdl_found))
                        cast_redundant(a, peek, cast_open, cast_close,
                                       cast_n, mdl_found);
                }
                if (expr) {
                    push_tokens(a, (tokens)expr, 0);
                    if (next_is(a, "[") && is_rec(mdl_found))
                        res0 = parse_object(a, mdl_found, false);
                    else {
                        res0 = read_enode(a, mdl_found, false, load);
                    }
                    pop_tokens(a, false);
                } else {
                    res0 = null; // use default
                    if (!mdl_expect) {
                        mdl_expect = mdl_found; // not expecting anything, no conversion
                    } else if (mdl_expect != mdl_found) {
                        res0 = e_create(a, mdl_found, (Au)null, false); // required conversion
                    }
                }
                    
            } else if (a->assign_type == OPType__bind &&
                    (from_ref || is_class(mdl_found) || is_ptr(mdl_found))) {
                res0 = e_null(a, mdl_found);
            } else {
                res0 = e_create(a, mdl_found, null, false);
            }
            // a declaration whose whole value is a cast to its type
            array cm = a->cast_marks;
            for (int k = 0; declared && res0 && cm && k + 4 < len(cm); k += 5)
                if (cm->origin[k] == (Au)res0 &&
                        canonical(res0) == canonical(mdl_found)) {
                    // the whole value: no parentheses needed
                    cast_redundant(a, (token)cm->origin[k + 1],
                        (token)cm->origin[k + 2], (token)cm->origin[k + 3],
                        1, mdl_found);
                    break;
                }
            enode conv = e_create(a, mdl_expect, (Au)res0, false);
            // kept: a declaration of this type whose whole value it is
            // finds it redundant too
            if (cast_open && !cast_lit) {
                if (!a->cast_marks) a->cast_marks = hold(array(alloc, 64));
                push(a->cast_marks, (Au)conv);
                push(a->cast_marks, (Au)peek);
                push(a->cast_marks, (Au)cast_open);
                push(a->cast_marks, (Au)cast_close);
                push(a->cast_marks, (Au)_i64(cast_n));
            }
            return conv;
        }
    }

    shape sh = (shape)read_literal(a, typeid(shape));
    if (sh && (sh->count == 1 || sh->explicit || mdl_expect == etypeid(shape))) {
        enode op;
        if (sh->explicit || mdl_expect == etypeid(shape))
            op = e_create(a, etypeid(shape), (Au)sh, false);
        else {
            op = e_operand(a, _i64(sh->data[0]), mdl_expect ? mdl_expect : etypeid(i64));
            enode sc = scalar_suffix(a, op);
            if (sc) return sc;
        }

        return op; // otherwise interpreted as an i64
    }

    Au lit = read_literal(a, null);
    if (lit) {
        Au info = header(lit);
        if (isa(lit) == typeid(i64) && mdl_expect &&
           (mdl_expect->autype == typeid(string) || mdl_expect->autype == typeid(symbol) || mdl_expect->autype == typeid(const_string)))
            lit = (Au)unicode_char(*(i64*)lit);
        else if (isa(lit) == typeid(unichar) && mdl_expect &&
           (mdl_expect->autype == typeid(string) || mdl_expect->autype == typeid(symbol) ||
            mdl_expect->autype == typeid(const_string) || mdl_expect->autype == typeid(cstr) ||
            (mdl_expect->autype->is_pointer && mdl_expect->autype->src == typeid(i8))))
            lit = (Au)unicode_char(*(unichar*)lit);
        // 'text {x}'.chars: a string literal's members, as any value's;
        // it stays a string until they are read
        token dt = element(a, 0);
        bool  is_text = isa(lit) == typeid(string) ||
                        isa(lit) == typeid(const_string);
        bool  members = is_text && dt && dt->neighbor &&
                        (eq(dt, ".") || eq(dt, "->"));
        a->expr_level++;
        enode res = e_operand(a, lit, members ? null : mdl_expect);
        a->expr_level--;

        enode sc = scalar_suffix(a, res);
        if (sc) return sc;

        if (members) {
            enode n = res;
            while (next_is(a, ".") || next_is(a, "->")) {
                if (!read_if(a, "->")) read_if(a, ".");
                string field = read_alpha(a);
                validate(field, "expected member name after .");
                enode accessed = (enode)access(n, field);
                validate(accessed, "failed to find member %o on %o", field,
                    canonical(n));
                n = accessed;
                if (next_is(a, "[") || instanceof(n, macro) || is_func((Au)n) ||
                    inherits(n->autype->src, typeid(lambda)))
                    n = parse_member_expr(a, n, false);
            }
            if (!is_loaded((Au)n) && (!is_struct(n) || is_ptr(n)))
                n = enode_value(n, false);
            return n;
        }

        return e_create(a, mdl_expect, (Au)res, false);
    }

    // shell script at design and runtime, for a silver 1.0
    if (!cmode && next_is(a, "$", "(")) {
        consume(a, Syntax__none);
        consume(a, Syntax__none);
        fault("shell syntax not implemented for 88");
    }

    if (read_if(a, "sizeof")) {
        bool read_br = (cmode && read_if(a, "(")) || (!cmode && read_if(a, "["));
        push_current(a);
        etype mdl = read_etype(a, null);
        if (!mdl) {
            pop_tokens(a, false);
            enode expr = parse_expression(a, null, false, true);
            verify(expr, "expected type or expression for sizeof");
            mdl = canonical(expr);
        } else {
            pop_tokens(a, true);
        }
        if (read_br)
            verify((cmode && read_if(a, ")")) || (!cmode && read_if(a, "]")), "expected closing-bracket");

        return e_operand(a, _i64(mdl->autype->typesize), mdl_expect);
    }

    // functional macros are only useful for these few built-in's outside of vtable stuff
    // theres no reason to implement actual macro keyword in silver until its simply a 'better solution in general'
    if (read_builtin(a, "min")) {
        verify(read_if(a, "["), "expected [ after min");
        enode val_a = parse_expression(a, null, false, false);
        read_if(a, ",");
        enode val_b = parse_expression(a, null, false, false);
        verify(read_if(a, "]"), "expected ]");
        return e_min(a, val_a, val_b);
    }

    if (read_builtin(a, "max")) {
        verify(read_if(a, "["), "expected [ after max");
        enode val_a = parse_expression(a, null, false, false);
        read_if(a, ",");
        enode val_b = parse_expression(a, null, false, false);
        verify(read_if(a, "]"), "expected ]");
        return e_max(a, val_a, val_b);
    }

    // math builtins: sqrt, sin, cos, tan, asin, acos, atan, exp, log, floor, ceil, round
    {
        static struct { cstr name; int op; } math_ops[] = {
            {"sqrt", 0}, {"sin", 1}, {"cos", 2}, {"tan", 3},
            {"asin", 4}, {"acos", 5}, {"atan", 6}, {"exp", 7},
            {"log", 8}, {"floor", 9}, {"ceil", 10}, {"round", 11}, {"atan2", 12}, {"pow", 13},
            {null, 0}
        };
        for (int i = 0; math_ops[i].name; i++) {
            token nm = element(a, 0);
            if (!nm || !nm->chars || strcmp(nm->chars, math_ops[i].name) != 0)
                continue;
            // only a call (name followed by '[') is the math builtin; a bare name is a
            // plain identifier (e.g. a member named `log`), so leave it for lookup.
            token after = element(a, 1);
            if (!after || !after->chars || strcmp(after->chars, "[") != 0)
                continue;
            {
                read_if(a, math_ops[i].name);
                verify(read_if(a, "["), "expected [ after %s", math_ops[i].name);
                enode val = parse_expression(a, null, false, false);
                if (math_ops[i].op == 12 || math_ops[i].op == 13) { // atan2, pow are two-arg
                    read_if(a, ",");
                    enode val2 = parse_expression(a, null, false, false);
                    verify(read_if(a, "]"), "expected ] after %s", math_ops[i].name);
                    return e_math2(a, math_ops[i].op, val, val2);
                }
                verify(read_if(a, "]"), "expected ] after %s", math_ops[i].name);
                return e_math(a, math_ops[i].op, val);
            }
        }
    }

    // mingw's setjmp macro expands to this; C spells the call with parens
    if (read_if(a, "__builtin_frame_address")) {
        bool br = read_if(a, "[") != null;
        if (!br) verify(read_if(a, "("), "expected ( after __builtin_frame_address");
        enode lvl = parse_expression(a, null, false, false);
        verify(read_if(a, br ? "]" : ")"), "expected close of __builtin_frame_address");
        return aether_e_frameaddress((aether)a, lvl);
    }

    if (read_builtin(a, "abs")) {
        verify(read_if(a, "["), "expected [ after abs");
        enode val = parse_expression(a, null, false, true);
        verify(read_if(a, "]"), "expected ] after abs");
        enode neg = e_op(a, OPType__sub, string("-"), (Au)e_operand(a, _i64(0), canonical(val)), (Au)val);
        enode cmp = e_op(a, OPType__less, string("<"), (Au)val, (Au)e_operand(a, _i64(0), canonical(val)));
        return e_ternary(a, cmp, neg, val);
    }

    if (read_builtin(a, "clamp")) {
        verify(read_if(a, "["), "expected [ after clamp");
        enode val = parse_expression(a, null, false, false);
        read_if(a, ",");
        enode lo  = parse_expression(a, null, false, false);
        read_if(a, ",");
        enode hi  = parse_expression(a, null, false, false);
        verify(read_if(a, "]"), "expected ]");
        return e_clamp(a, val, lo, hi);
    }

    if (read_if(a, "mix")) {
        verify(read_if(a, "["), "expected [ after mix");
        enode from = parse_expression(a, null, false, false);
        read_if(a, ",");
        enode to   = parse_expression(a, null, false, false);
        read_if(a, ",");
        enode t    = parse_expression(a, null, false, false);
        verify(read_if(a, "]"), "expected ] after mix");
        // for typed operands, inline: from * (1 - t) + to * t.
        // only requires * (scalar) and + on the target type; subtraction
        // would force every interpolable type (rgba, vec4f, ...) to also
        // define operator-, which is uncommon on color/vector aggregates.
        if (is_rec(from) || is_prim(from)) {
            enode one      = e_operand(a, (Au)_f64(1.0), etypeid(f64));
            enode one_mt   = e_op(a, OPType__sub, string("-"), (Au)one, (Au)t);
            enode la       = e_op(a, OPType__mul, string("*"), (Au)from, (Au)one_mt);
            enode lb       = e_op(a, OPType__mul, string("*"), (Au)to,   (Au)t);
            return e_op(a, OPType__add, string("+"), (Au)la, (Au)lb);
        }
        // for generic Au, dispatch through Au.mix (polymorphic runtime)
        Au_t f_mix = find_member(typeid(Au), "mix", AU_MEMBER_FUNC, 0, false);
        verify(f_mix, "Au.mix not found");
        return e_fn_call(a, u(efunc, f_mix), a(from, to, t), false, true);
    }

    // moduleid[ name ] — the module's runtime Au_t. a bare known module
    // name resolves at design time; a string expression looks up at runtime
    if (!cmode && read_if(a, "moduleid")) {
        validate(read_if(a, "["), "expected [ after moduleid");
        Au_t f_mod = find_member(typeid(Au), "module_lookup", AU_MEMBER_FUNC, 0, false);
        verify(f_mod, "Au.module_lookup not found");
        enode marg = null;
        string mname = peek_alpha(a);
        token  mt1   = mname ? element(a, 1) : null;
        bool   known = false;
        if (mname && mt1 && eq(mt1, "]")) {
            if (a->name && eq(mname, a->name->chars))
                known = true;
            else
                members (a->autype, im) {
                    if (im->is_namespace && im->ident && eq(mname, im->ident)) {
                        known = true;
                        break;
                    }
                }
        }
        if (known) {
            consume(a, Syntax__none);
            marg = e_operand(a, (Au)mname, etypeid(symbol));
        } else
            marg = parse_expression(a, null, false, true);
        validate(read_if(a, "]"), "expected ] after moduleid");
        return e_fn_call(a, (efunc)u(efunc, f_mod), a(marg), false, false);
    }

    if (!cmode && read_if(a, "typeid")) {
        bool read_br = read_if(a, "[") != null;
        push_current(a);
        etype mdl = read_etype(a, null);
        if (mdl) {
            pop_tokens(a, true);
            if (read_br)
                verify(read_if(a, "]"), "expected closing-bracket after typeid");
            return e_create(a, (etype)mdl_expect, (Au)e_typeid(a, mdl), false);
        }
        pop_tokens(a, false);
        enode expr = parse_expression(a, null, false, true);
        if (read_br)
            verify(read_if(a, "]"), "expected closing-bracket after typeid");
        Au_t f_typeid = find_member(typeid(Au), "__typeid", AU_MEMBER_FUNC, 0, false);
        return e_fn_call(a, u(efunc, f_typeid), a(expr), false, false);
    }

    // `vec` is the keyword; `new` parses as an alias until the sweep ends
    if (!cmode && (read_if(a, "vec") || read_if(a, "new"))) {
        etype mdl = read_etype(a, null);
        validate(mdl, "expected element type after %o", element(a, -1));
        etype mdl_c = vec_elem_keep(mdl);
        enode esize = null;
        shape sh  = null;
        array seeds = null;
        // vec T = null slot; vec T [] = made growable; a shape allocates fixed
        bool  made   = false;
        bool  shaped = false;
        if (read_if(a, "[")) {
            made = read_if(a, "]") != null;
            if (!made) {
                esize = parse_expression(a, null, false, true);
                sh = instanceof(esize->literal, shape);
                validate(read_if(a, "]"), "expected closing-bracket after vec Type [");
                shaped = true;
                // a vector given is a value: copied, or converted per element
                Au_t vt = esize->autype ? au_arg_type((Au)esize->autype) : null;
                if (!sh && vt && au_is_vector(vt)) {
                    Au_t  elem = (mdl_c ? mdl_c : mdl)->autype;
                    efunc f_cv = (efunc)u(efunc, find_member(typeid(vector),
                        "vector_convert", AU_MEMBER_FUNC, 0, false));
                    etype target = etype_prep((aether)a, elem);
                    enode r = e_fn_call(a, f_cv,
                        a(esize, e_typeid(a, target)), false, false);
                    r = e_create(a, vector_etype(a, elem), (Au)r, false);
                    r->meta_a = (Au)elem;
                    return r;
                }
            }
            // vec T [] [ v1, v2 ] — seed values into the made growable
            if (made && read_if(a, "[")) {
                seeds = array(32);
                while (peek(a) && !next_is(a, "]")) {
                    // a seed takes the element type (3.0 into vec f32)
                    enode sd = parse_expression(a, mdl, false, true);
                    push(seeds, (Au)e_create(a, mdl, (Au)sd, false));
                    read_if(a, ",");
                }
                validate(read_if(a, "]"), "expected ] after vec seed data");
            }
        }
        if (!shaped) {
            Au_t  elem = (mdl_c ? mdl_c : mdl)->autype;
            etype pt   = vector_etype(a, elem);
            if (!made) {
                // vec T <expr> on the same line: the expr is the value
                token  tt = element(a, -1);
                token  nx = peek(a);
                if (nx && tt && nx->line == tt->line && !eq(nx, "]") &&
                        !eq(nx, ",") && !eq(nx, ")")) {
                    enode r = parse_expression(a, pt, false, load);
                    r = e_create(a, pt, (Au)r, false);
                    r->meta_a = (Au)elem;
                    return r;
                }
                enode nul = e_null((aether)a, pt);
                nul->meta_a = (Au)elem;
                return nul;
            }
            enode vec = e_create(a, pt, null, false);
            vec->meta_a = (Au)elem;
            // a seed that is itself a vector is ONE element (pushed);
            // += would add its elements one by one
            Au_t eau = au_arg_type((Au)elem);
            efunc f_push = (eau && au_is_vector(eau)) ?
                (efunc)u(efunc, find_member(typeid(vector), "push",
                    AU_MEMBER_FUNC, 0, true)) : null;
            if (seeds)
                each(seeds, enode, s) {
                    if (f_push) e_fn_call(a, f_push, a(vec, s), false, false);
                    else e_assign((aether)a, vec, (Au)s, OPType__assign_add);
                }
            return vec;
        }
        // a shaped vec is the vector class sized to the shape: count is
        // its element count and origin is the raw memory C code takes
        Au_t  selem = (mdl_c ? mdl_c : mdl)->autype;
        etype spt   = vector_etype(a, selem);
        enode total;
        if (sh)
            total = e_operand(a, _i64(shape_total(sh)), etypeid(i64));
        else if (canonical(esize) && canonical(esize)->autype == typeid(shape)) {
            efunc f_tot = (efunc)u(efunc, find_member(typeid(shape), "total",
                AU_MEMBER_FUNC, 0, false));
            total = e_fn_call(a, f_tot, a(esize), false, false);
        } else
            total = e_create(a, etypeid(i64), (Au)esize, false);
        // the count rides into alloc_new: elements sit inline, one allocation
        if (!a->no_build) ((aether)a)->alloc_count = (Au)total;
        // the shape rides too: multi-index reads it from the header
        if (!a->no_build && canonical(esize) && canonical(esize)->autype == typeid(shape))
            ((aether)a)->alloc_shape = esize;
        enode vec   = e_create(a, spt, null, false);
        vec->meta_a = (Au)selem;
        efunc f_rs  = (efunc)u(efunc, find_member(typeid(vector), "resize",
            AU_MEMBER_FUNC, 0, true));
        e_fn_call(a, f_rs, a(vec, total), false, false);

        /// parse optional constant data: vec i32[4x4] [ 1 2 3 4, 1 1 1 1, ... ]
        if (read_if(a, "[")) {
            int   top_stride = (sh && sh->count > 1) ? sh->data[sh->count - 1] : 0;
            int   num_index  = 0;
            array nodes      = array(64);

            while (peek(a) && !next_is(a, "]")) {
                enode e = read_enode(a, mdl, false, true);
                e = e_create(a, mdl, (Au)e, false);
                push(nodes, (Au)e);
                num_index++;
                if (top_stride && (num_index % top_stride == 0)) {
                    validate(read_if(a, ",") || next_is(a, "]"),
                        "expected ',' between rows (stride: %i)", top_stride);
                }
                if (!top_stride)
                    read_if(a, ",");
            }
            validate(read_if(a, "]"), "expected ] after constant data");

            /// copy constant data into the vector's origin
            if (len(nodes) > 0) {
                enode origin9 = e_convert_or_cast(
                    (aether)a, pointer((aether)a, (Au)selem), vec);
                e_vector_init(a, mdl, origin9, nodes);
            }
        }
        return vec;
    }

    if (!cmode && read_if(a, "local")) {
        etype mdl = read_etype(a, null);
        validate(read_if(a, "["), "expected [ after local Type");
        shape sh = (shape)read_literal(a, typeid(shape));
        i64   count = 0;
        enode esize = null;
        if (sh) {
            count = shape_total(sh);
        } else {
            esize = parse_expression(a, etypeid(i64), true, true);
            if (esize->literal)
                count = *(i64*)esize->literal;
        }
        validate(read_if(a, "]"), "expected ] after local Type [");
        enode arr = (count > 0) ?
            e_stack_array(a, mdl, count) :
            e_stack_array_dynamic(a, mdl, esize);
        if (read_if(a, "[")) {
            array nodes = array(64);
            while (peek(a) && !next_is(a, "]")) {
                a->type_given = true;
                enode e = read_enode(a, mdl, false, true);
                e = e_create(a, mdl, (Au)e, false);
                push(nodes, (Au)e);
                read_if(a, ",");
            }
            validate(read_if(a, "]"), "expected ] after local initializer");
            if (len(nodes) > 0)
                e_vector_init(a, mdl, arr, nodes);
        }
        return arr;
    }

    // cast syntax: (expr) to Type — handled in parse_ternary after (expr)

    if (!cmode && read_if(a, "null"))
        return e_null(a, mdl_expect);

    if (cmode && read_if(a, "*")) {
        enode n = read_enode(a, null, false, true);
        return deref(n);
    }

    // parenthesized expressions
    if (next_is(a, "(")) {
        consume(a, Syntax__none);
        // support C-style cast here, only in cmode (macro definitions)
        if (cmode) {
            push_current(a);
            array meta = null;
            etype inner = read_etype(a, null);
            if (inner) {
                if (next_is(a, ")")) {
                    consume(a, Syntax__none);
                    pop_tokens(a, true);
                    enode res = e_create(a, inner, (Au)parse_expression(a, inner, false, true), false);
                    return e_create(a, mdl_expect, (Au)res, false);
                } else {
                    pop_tokens(a, false);
                    a->expr_level = 0;
                    return null;
                }
            }
            pop_tokens(a, false);
        }
        a->parens_depth++;
        enode expr = parse_expression(a, null, false, true); // Parse the expression
        validate(read_if(a, ")"), "expected ) after expression, found %o", peek(a));
        a->parens_depth--;
        // C binds ?: to the whole expression, not to this parenthesis
        enode n = (enode)e_create(a, mdl_expect, (Au)(a->cmode ? (enode)expr :
            parse_ternary(a, (enode)expr, (etype)mdl_expect, load)), false);
        // (expr).member — continue member chain on parenthesized result
        while (next_is(a, ".") || next_is(a, "->")) {
            bool null_guard = read_if(a, "->") != null;
            if (!null_guard) read_if(a, ".");
            string field = read_alpha(a);
            validate(field, "expected member name after .");
            enode accessed = (enode)access(n, field);
            validate(accessed, "failed to find member %o on %o", field, n);
            n = accessed;
            if (next_is(a, "[") || instanceof(n, macro) || is_func((Au)n) ||
                inherits(n->autype->src, typeid(lambda)))
                n = parse_member_expr(a, n, from_ref);
        }
        if (load && !is_loaded((Au)n) && (!is_struct(n) || is_ptr(n)))
            n = enode_value(n, false);
        return n;
    }

    // { keyword tokens } — compacted token literals
    if (!cmode && next_is(a, "{")) {
        return read_keywords(a, (etype)mdl_expect);
    }

    if (!cmode && next_is(a, "[")) {
        validate(mdl_expect, "expected model name before [");
        array expr = read_within(a);
        // we need to get mdl from argument
        enode r = typed_expr(a, (enode)mdl_expect, (array)expr);
        return r;
    }

    // expect: inline verify with debug break on failure
    else if (!cmode && read_if(a, "expect")) {
        enode cond = read_enode(a, etypeid(bool), false, true);
        return e_expect(a, cond, null);
    }

    // fault: unconditional abort with message
    else if (!cmode && read_if(a, "fault")) {
        enode msg = read_enode(a, etypeid(string), false, true);
        return e_fault(a, msg);
    }

    // handle the logical NOT operator (e.g., '!')
    else if (read_if(a, "!") || (!cmode && read_if(a, "not"))) {
        validate(!from_ref, "unexpected not after ref");
        token t = peek(a);
        enode expr = read_enode(a, null, false, true); // Parse the following expression
        return e_create(a,
            mdl_expect, (Au)e_not(a, expr), false);
    }

    // bitwise NOT operator
    else if (read_if(a, "~")) {
        validate(!from_ref, "unexpected ~ after ref");
        enode expr = read_enode(a, null, false, true);
        return e_create(a,
            mdl_expect, (Au)e_bitwise_not(a, expr), false);
    }

    // unary negation
    else if (read_if(a, "-")) {
        enode expr = read_enode(a, null, false, true);
        validate(a->no_build || canonical(expr)->autype->is_integral || canonical(expr)->autype->is_realistic,
            "negation requires numeric type");
        return e_create(a,
            mdl_expect, (Au)e_neg(a, expr), false);
    }

    // 'ref' operator (reference)
    // we only allow one reference depth, for multiple we would resort to using defined types
    // this is to make code cleaner, with more explicit definition
    // we must use in-ref state only at neighboring calls
    // silver doesnt really want to tell you how to code, 
    // it is reduced in nature, to define line by line rather than add horizontal inline features
    // its less surface area for complexity

    else if (!cmode && (read_if(a, "ref") || read_if(a, "@"))) {
        static int seq2;
        seq2++;
        validate(!from_ref, "unexpected double-ref (use type definitions)");

        // peek ahead: if next tokens form a type, this is a cast (ref u8 vdata)
        // otherwise it's address-of (ref vdata)
        push_current(a);
        etype ref_cast_type = read_etype(a, null);
        token ref_last = element(a, -1);
        token ref_next = element(a,  0);
        bool  ref_has_expr  = ref_cast_type && ref_next &&
                              (ref_last->line == ref_next->line || next_is(a, "["));
        pop_tokens(a, false);

        if (ref_has_expr) {
            // ref type expr — cast expr to ref type
            etype cast_type = read_etype(a, null);
            etype ref_type = pointer((aether)a, (Au)cast_type);
            enode expr = read_enode(a, null, false, true);
            return e_create(a, ref_type, (Au)expr, false);
        }

        if (ref_cast_type) {
            // ref Type with no expr — null pointer
            etype cast_type = read_etype(a, null);
            return e_null(a, pointer((aether)a, (Au)cast_type));
        }

        // ref expr — take address of expr
        enode expr = read_enode(a, null, true, false);

        if (next_is(a, "[")) //  || next_neighbor(a) <- breaks with comma of course; we have to form syntax differently here and use Multiple Lines.
            expr = parse_member_expr(a, expr, from_ref);

        etype ref_type = pointer((aether)a, (Au)expr->autype);

        // when expr is unloaded, its value is already the address (GEP) —
        // return it directly as a loaded pointer rather than going through
        // e_create which would load and inttoptr the dereferenced value
        validate(!expr->loaded || is_func((Au)expr->autype), "cannot take ref of loaded value");
        enode ref_node = enode_ref((aether)a, expr, ref_type);
        return mdl_expect ? e_create(a, mdl_expect, (Au)ref_node, false) : ref_node;
    }

    //printf("seq = %i\n", seq);

    if (!cmode && (next_is(a, "__FILE__") || next_is(a, "__LINE__") || next_is(a, "__SEQUENCE__"))) {
        token tk = consume(a, Syntax__none);
        enode n_src; Au n_line, n_seq;
        alloc_origin_args((aether)a, &n_src, &n_line, &n_seq);
        if (eq(tk, "__FILE__"))     return n_src;
        if (eq(tk, "__LINE__"))     return e_operand(a, n_line, etypeid(i32));
        if (instanceof(n_seq, enode)) return (enode)n_seq;
        return e_operand(a, n_seq, etypeid(i64));
    }

    // lambda fname [ ctx… ] — the function's address, bound to context values
    if (!cmode && next_is(a, "lambda")) {
        push_current(a);
        consume(a, Syntax__none);
        // lambda [ args ] body — inline function; copies in what it uses
        if (next_is(a, "[")) {
            pop_tokens(a, true);
            return parse_inline_lambda(a);
        }
        string fname = peek_alpha(a);
        Au_t   fau   = fname ? lexical(a->lexical, cstring(fname)) : null;
        // lambda f[] on a plain function: its one static instance
        if (fau && fau->member_type == AU_MEMBER_FUNC &&
            !(fau->traits & AU_TRAIT_LAMBDA) && !fau->is_imethod &&
            !fau->is_smethod && element(a, 1) && eq(element(a, 1), "[") &&
            element(a, 2) && eq(element(a, 2), "]")) {
            efunc fe = (efunc)instanceof(rlookup((aether)a, fname), efunc);
            validate(fe, "lambda %o: function not found", fname);
            consume(a, Syntax__none);
            consume(a, Syntax__none);
            consume(a, Syntax__none);
            pop_tokens(a, true);
            return plain_lambda_static(a, fe);
        }
        // a func, or the head of a member chain (obj.method) — not a type name
        if (fau && fau->member_type != AU_MEMBER_TYPE)
            pop_tokens(a, true); // keep `lambda` consumed; member follows
        else
            pop_tokens(a, false);
    }

    mem = parse_member(a, null, null, mdl_expect, from_ref);

    verify(!next_is(a, "?") && !next_is(a, "??"),
        "ternaries require parenthesis: ( condition ) %o", peek(a));

    if (!mem && cmode) return null;
    if (!mem) {
        etype unexpected_type = read_etype(a, null);
        validate(!unexpected_type, "unexpected type %o", unexpected_type);
    }

    validate(!instanceof(mem, edecl), "'%s' parsed as declaration but expected expression (name conflicts with type?)", mem->autype->ident);
    validate(mem, "unexpected token '%o'", peek(a));
    if (load && !is_loaded((Au)mem) && (!is_struct(mem) || is_ptr(mem)))
        mem = enode_value(mem, false);
    Au info = head(mem);

    if (f && mdl_expect && !(mdl_expect->autype == typeid(bool) && !is_bool(mem)))
        return e_create(a, mdl_expect, (Au)mem, false);

    return (enode)mem;
}

enode parse_switch(silver a);


// this shouldnt change the read cursor, its for reading types from c macros
etype etype_infer(silver a) {
    push_current(a);
    etype t = read_etype(a, null);
    pop_tokens(a, false);
    if (!t) {
        push_current(a);
        a->no_build = true;
        enode n = parse_expression(a, null, false, true);
        a->no_build = false;
        if (n) t = (etype)n;
        pop_tokens(a, false);
    }
    return t;
}

static tokens map_initializer(silver a, string field, tokens def_tokens, interface access) {
    if (access == interface_intern || !a->defs || !contains(a->defs, (Au)field))
        return def_tokens;
    tokens value = (tokens)get(a->defs, (Au)field);
    if (value) {
        set(a->defs_used, (Au)field, _bool(true));
    }
    return value;
}

static void parse_extension(silver a, path module_source) {
    if (index_of(a->artifacts, (Au)module_source) < 0)
        push(a->artifacts, (Au)module_source);
    if (a->verbose)
        print("[%o] compiling %o", a->name, path_filename(module_source));
    array ext_toks = array(alloc, 64);
    parse_tokens(a, (Au)module_source, ext_toks);
    int   start = 0;
    token first = len(ext_toks) ? (token)ext_toks->origin[0] : null;
    if (first && !strcmp(first->chars, "extend")) {
        token name_tok = len(ext_toks) > 1 ? (token)ext_toks->origin[1] : null;
        validate(name_tok && !strcmp(name_tok->chars, a->name->chars),
            "extend declares '%s' but compiled into module '%o'",
            name_tok ? name_tok->chars : "?", a->name);
        first->syntax = Syntax__keyword;
        if (name_tok) name_tok->syntax = Syntax__type;
        start = 2;
    }
    // Each extension can bring its own headers.
    a->processed_imports = false;
    path saved_module_file = hold(a->module_file);
    a->module_file = hold(module_source);
    push_tokens(a, (tokens)ext_toks, start);
    while (peek(a))
        validate(parse_statement(a), "unexpected extension statement: %o", peek(a));
    // defer the format write: bodies are stashed and parsed later in build_record_parse
    if (a->format && len(a->format)) {
        if (!a->fmt_ext) a->fmt_ext = hold(array(alloc, 8));
        push(a->fmt_ext, (Au)hold(ext_toks));
    }
    pop_tokens(a, false);
    drop(a->module_file);
    a->module_file = saved_module_file;
}

// --listen 'Class.method [ expr ]' — re-evaluate the query each statement,
// storing into the gate; listen prints emit only while the gate holds true
static void silver_listen_requery(silver a) {
    aether ae = (aether)a;
    if (!a->listen_query || a->no_build) return;
    array q = a->listen_query;
    for (int i = 0; i < len(q); i++) {
        token t = (token)q->origin[i];
        if (!au_name_start(t->chars)) continue;
        if (i > 0 && !strcmp(((token)q->origin[i - 1])->chars, ".")) continue;
        if (!strcmp(t->chars, "true") || !strcmp(t->chars, "false") ||
            !strcmp(t->chars, "null")) continue;
        if (!lexical(a->lexical, t->chars)) return; // out of scope: keep gate
    }
    aether_listen_gate_create(ae);
    ae->listen_emitting = true;
    push_tokens(a, (tokens)q, 0);
    enode cond = parse_expression(a, etypeid(bool), false, true);
    pop_tokens(a, false);
    ae->listen_emitting = false;
    aether_listen_gate_store(ae, cond);
}

static void validate_try_block(silver a, array body) {
    for (int i = 0; body && i < len(body); i++) {
        token t = (token)body->origin[i];
        if (eq(t, "return") || eq(t, "break") ||
                eq(t, "continue"))
            validate(false,
                "%s is not supported inside try/catch/finally yet",
                t->chars);
    }
}

enode parse_try(silver a) { sequencer
    validate(read_if(a, "try"), "expected try");
    array try_tokens = read_body(a);
    validate(try_tokens && len(try_tokens), "expected try body");
    validate_try_block(a, try_tokens);

    array catch_tokens = null;
    array finally_tokens = null;
    string catch_name = null;
    if (read_if(a, "catch")) {
        if (next_is(a, "[")) {
            array spec = read_within(a);
            push_tokens(a, (tokens)spec, 0);
            catch_name = read_alpha(a);
            validate(catch_name, "expected catch binding name");
            validate(read_if(a, ":"),
                "expected : after catch binding");
            etype catch_type = read_etype(a, null);
            validate(catch_type &&
                canonical(catch_type)->autype == typeid(string),
                "catch binding must be string");
            validate(!peek(a), "unexpected catch binding token: %o",
                peek(a));
            pop_tokens(a, false);
        }
        catch_tokens = read_body(a);
        validate(catch_tokens && len(catch_tokens),
            "expected catch body");
        validate_try_block(a, catch_tokens);
    }
    if (read_if(a, "finally")) {
        finally_tokens = read_body(a);
        validate(finally_tokens && len(finally_tokens),
            "expected finally body");
        validate_try_block(a, finally_tokens);
    }
    validate(catch_tokens || finally_tokens,
        "try requires catch or finally");

    evar catch_var = null;
    statements catch_scope = null;
    if (catch_name) {
        catch_scope = new(statements, mod, (aether)a,
            autype, def(top_scope(a), null,
                AU_MEMBER_NAMESPACE, 0));
        Au_t member = def_member(catch_scope->autype,
            cstring(catch_name), typeid(string), AU_MEMBER_VAR, 0);
        catch_var = evar(mod, (aether)a, autype, member,
            loaded, false, is_local, true);
        etype_register((aether)a, (Au)member,
            (Au)catch_var, true);
        etype_implement((etype)catch_var, false);
    }

    array catch_context = null;
    if (catch_scope) {
        catch_context = array(1);
        push(catch_context, (Au)catch_scope);
    }
    subprocedure build_try = subproc(a, block_builder, null);
    subprocedure build_catch = catch_scope ?
        subproc(a, catch_block_builder, catch_context) :
        subproc(a, block_builder, null);
    subprocedure build_finally = subproc(a, block_builder, null);
    return aether_e_try((aether)a, try_tokens, catch_tokens,
        finally_tokens, catch_var, build_try, build_catch,
        build_finally);
}

// C++ specializations exist only if the sampled TU instantiates them. scan
// the raw token stream for Name<args> requests before include finalization
// so the import TU can carry explicit instantiations for them — aclang
// filters: the name must be a class template in that unit, and the
// specialization must not already exist
static void scan_template_requests(silver a) {
    // the module's own stream: inside an extension or import parse the
    // live tokens are the pushed file, the root sits at the stack bottom
    aether e  = (aether)a;
    array  ts = (e->stack && e->stack->count)
              ? (array)((tokens_data)e->stack->origin[0])->tokens_list
              : (array)a->tokens;
    for (int i = 1; ts && i + 2 < ts->count; i++) {
        token id = (token)ts->origin[i];
        token lt = (token)ts->origin[i + 1];
        if (!au_name_start(id->chars) || !eq(lt, "<") || !lt->neighbor ||
            id->literal || is_keyword((Au)id))
            continue;
        // qualified base: A::B<...> — fold in neighboring :: segments
        string base = string(id->chars);
        for (int b = i; b >= 2; b -= 2) {
            token qs = (token)ts->origin[b - 1];
            token qn = (token)ts->origin[b - 2];
            if (!eq(qs, "::") || !qs->neighbor || !((token)ts->origin[b])->neighbor ||
                !au_name_start(qn->chars))
                break;
            base = f(string, "%s::%o", qn->chars, base);
        }
        // args: idents or integer literals, comma separated — the key
        // format matches spec_name (Name<a,b>) so registration lines up
        string key = f(string, "%o<", base);
        bool   ok  = false;
        bool   arg = true;
        for (int j = i + 2; j < ts->count; j++) {
            token t = (token)ts->origin[j];
            if (arg) {
                if (isdigit(t->chars[0]))
                    // decimal-normalize so the key matches spec_name output
                    concat(key, f(string, "%i", (i32)strtoll(t->chars, null, 0)));
                else if (au_name_start(t->chars))
                    concat(key, (string)t);
                else break;
                arg = false;
            } else if (eq(t, ",")) {
                concat(key, string(","));
                arg = true;
            } else {
                ok = eq(t, ">");
                break;
            }
        }
        if (!ok) continue;
        concat(key, string(">"));
        if (!e->template_requests)
            e->template_requests = (array)hold((Au)array(alloc, 8));
        bool dup = false;
        each (e->template_requests, string, s)
            if (eq(s, key->chars)) { dup = true; break; }
        if (!dup) push(e->template_requests, (Au)key);
    }
}

enode parse_statement(silver a)
{
    sequencer
#ifndef NDEBUG
    if (a->verbose) {
        token tk = peek(a);
        if (tk) {
            num line = tk->line;
            path src = tk->source;
            string f = filename(src);
            fprintf(stderr, "[%s:%-4lld] ", f->chars, line);
            for (int s = 0; s < tk->indent; s++) fputc(' ', stderr);
            for (int i = a->cursor; i < len(a->tokens); i++) {
                token t = (token)a->tokens->origin[i];
                if (t->line != line) break;
                fprintf(stderr, "%s ", t->chars);
            }
            fprintf(stderr, "\n");
        }
    }
#endif
    efunc f = context_func(a);
    //catcher cat = context_catcher(a);
    //if (cat) cat->last_return = false;
    verify(!f || !f->autype->is_mod_init, "unexpected init function");
    a->last_return      = null;
    a->expr_level       = 0;
    a->assign_type      = OPType__undefined;
    a->setter_key_tokens = null;
    a->setter_fn        = null;
    a->statement_origin = hold(peek(a));
    Au_t top = top_scope(a);
    // An active ifdef shares the enclosing statement block.
    if (f && top && top->member_type == AU_MEMBER_NAMESPACE &&
            top->has_return)
        validate(next_is(a, "ifdef") || next_is(a, "ifndef"),
            "unreachable statement after return, break or continue");
    if (f && a->statement_origin && !a->no_build)
        emit_debug_loc((aether)a,
            a->statement_origin->source->chars,
            a->statement_origin->line, a->statement_origin->column);
#ifndef NDEBUG
    if (f && aether_has_listen((aether)a) && a->statement_origin && !a->no_build) {
        silver_listen_requery(a);
        token tk = a->statement_origin;
        num   ln = tk->line;
        char  trace_msg[512];
        int   pos = 0;
        // build "[file:line] tokens..." prefix
        string fn = filename(tk->source);
        pos += snprintf(trace_msg, sizeof(trace_msg), "[%s:%-4lld] ", fn->chars, ln);
        for (int j = 0; j < tk->indent && pos < (int)sizeof(trace_msg) - 2; j++)
            trace_msg[pos++] = ' ';
        for (int i = a->cursor; i < len(a->tokens) && pos < (int)sizeof(trace_msg) - 2; i++) {
            token t = (token)a->tokens->origin[i];
            if (t->line != ln) break;
            int r = snprintf(trace_msg + pos, sizeof(trace_msg) - pos, "%s ", t->chars);
            if (r > 0) pos += r;
        }
        aether_emit_listen_line((aether)a, trace_msg);
    }
#endif
    silver    module    = is_module(top) ? a : null;
    etype     rec_top   = is_rec(top) ? u(etype, top) : null;

    if (!a->processed_imports && !next_is(a, "export") && !next_is(a, "import") && !next_is(a, "extend") && !next_is(a, "ifdef") && !next_is(a, "ifndef")) {
        a->processed_imports = true;
        if (a->uninstall && !a->is_external) uninstall_products(a);
        scan_template_requests(a);
        aether_import_includes((aether)a);
        // NOTE: no format-cache body-skip here. sub-modules / sibling extension
        // files are parsed inline as part of THIS compilation (not dlopen'd), so
        // skipping any body un-registers its classes (e.g. Navigate) and breaks
        // the build. always parse fully; the .f map is still written as a byproduct.
    }

    // standard statements first, only in context of functions
    if (f) {
        if (read_if(a, "no-op"))  return e_noop(a, null);
        if (next_is(a, "try"))   return parse_try(a);
        if (read_if(a, "throw")) {
            enode msg = parse_expression(a, etypeid(string),
                false, true);
            return e_fault(a, msg);
        }
        if (next_is(a, "return")) return parse_return (a);
        if (next_is(a, "break") || next_is(a, "continue")) {
            if (top && top->member_type == AU_MEMBER_NAMESPACE)
                top->has_return = true;
            return next_is(a, "break") ? parse_break(a) : parse_continue(a);
        }
        if (next_is(a, "expect")) {
            push_current(a);
            consume(a, Syntax__none);
            string pk = peek_alpha(a);
            token pk2 = pk ? element(a, 1) : null;
            bool is_bind = pk && pk2 && index_of(assign, (Au)pk2) >= 0;
            pop_tokens(a, true);
            if (is_bind) {
                read_if(a, "expect");
                a->expect_state = true;
            } else {
                read_if(a, "expect");
                enode cond = parse_expression(a, null, false, true);
                if (read_if(a, ",")) {
                    // message emits INSIDE the fail branch — a passing
                    // expect never builds its string
                    enode ctx = e_expect_begin(a, cond);
                    enode msg = parse_expression(a, etypeid(string), false, true);
                    return e_expect_end(a, ctx, msg);
                }
                return e_expect(a, cond, null);
            }
        }
        if (next_is(a, "for") || next_is(a, "while"))
                                  return parse_for    (a);
        if (next_is(a, "if"))     return parse_if_else(a);
        if (next_is(a, "switch")) return parse_switch (a);
        if (read_if(a, "asm"))    return parse_asm    (a, null);
        if (next_is(a, "memcpy") || next_is(a, "memset")) return parse_memop(a);
        if (next_is(a, "log")) {
            // log[ x ] stays the math builtin; log <expr> is the logger
            token t1 = element(a, 1);
            bool ident_use = t1 && (eq(t1, "[") || eq(t1, ".") || eq(t1, ":") ||
                index_of(assign, (Au)t1) >= 0);
            if (!ident_use) return parse_log(a);
        }
    }
    
    if (next_is(a, "ifdef"))  return parse_ifdef_else(a, false);
    if (next_is(a, "ifndef")) return parse_ifdef_else(a, true);

    if (next_is(a, "extend")) {
        consume(a, Syntax__keyword);
        string ext_module = read_alpha(a);
        token ext_tok = element(a, -1);
        if (ext_tok) ext_tok->syntax = Syntax__type;
        validate(ext_module && !strcmp(ext_module->chars, a->name->chars),
            "extend declares '%o' but current module is '%o'", ext_module, a->name);
        return e_noop(a, null);
    }

    //verify(!next_is(a, "undefined"), "undefined is invalid access-level");



    u64 traits = 0;
    interface access = interface_undefined;

    // export func: tagged to run under SILVER_EXPORT after module
    // init; every other export form parses in silver_read_def
    if (!rec_top && next_is(a, "export")) {
        token nx = element(a, 1);
        if (nx && nx->chars && strcmp(nx->chars, "func") == 0) {
            consume(a, Syntax__keyword);
            access = interface_export;
        }
    }
    if (access == interface_export) {
        // tagged above; skip the access chain
    } else if (rec_top && read_if(a, "mutable")) {
        access = interface_mutable;
        traits = AU_TRAIT_IS_FLUX;
    } else if (rec_top && read_if(a, "manual")) {
        access = interface_public;
        traits = AU_TRAIT_UNMANAGED;
    } else if (rec_top && read_if(a, "attrib")) {
        access = interface_public;
        traits = AU_TRAIT_STATIC | AU_TRAIT_IS_ATTRIB;
    } else if (rec_top && read_if(a, "context")) {
        access = interface_context;
        traits = AU_TRAIT_IS_CONTEXT;
    } else if (read_if(a, "persist")) {
        // a static slot the live reload hands to the next instance
        access = interface_public;
        traits = AU_TRAIT_STATIC | AU_TRAIT_IS_PERSIST;
    } else if (rec_top && next_is(a, "action") && element(a, 1)
               && element(a, 1)->chars
               && strcmp(element(a, 1)->chars, ":") != 0) {
        // action: a name with ':' after it, else the method a host
        // or an agent may call while the app runs (enumerable)
        token nx = element(a, 1);
        validate(strcmp(nx->chars, "func") == 0,
            "action is for a func (or a member named action: type)");
        consume(a, Syntax__none);
        access = interface_action;
    } else if (rec_top && read_if(a, "default")) {
        /// a public that also carries the default-argument bit: a bare argv
        /// value converts into it (Au_args -> find_member AU_TRAIT_IS_DEFAULT),
        /// and it is the separator — everything after belongs to the program.
        access = interface_public;
        traits = AU_TRAIT_IS_DEFAULT;
    } else if (!next_is(a, "export") && !next_is(a, "action"))
        // export and action are interface values only via their
        // func branches above; a member may be named action
        access = read_enum(a, interface_undefined, typeid(interface));
    // expect default: the default argument, required (the app asks)
    if (access == interface_expect && rec_top && read_if(a, "default"))
        traits = AU_TRAIT_IS_DEFAULT;
    bool has_access = access != interface_undefined;
    if (access == interface_intern && next_is(a, "")) {

    }
    validate(!(has_access && rec_top && is_struct(rec_top)),
        "access levels are not applicable to struct members");

    etype  member_meta   = null;
    etype  member_meta_b = null;   // `[ Launch, Slider [ 0.0, 1.0 ] ]`: a control class describes the member
    string meta_b_args   = null;   // its bracket arguments as text
    if (rec_top && read_if(a, "[")) {
        member_meta = read_etype(a, null);
        validate(member_meta && is_class(member_meta),
            "expected class type for member meta A");
        if (read_if(a, ",")) {
            // a bare class name: read_etype would take the bracket as type args
            string bname = read_alpha(a);
            member_meta_b = bname ? (etype)rlookup((aether)a, bname) : null;
            validate(member_meta_b && is_class(member_meta_b),
                "expected class type for member meta B");
            if (next_is(a, "[")) {
                array bt = read_initializer(a);
                meta_b_args = string(alloc, 64);
                if (bt) each(bt, token, t) {
                    if (eq(t, "[") || eq(t, "]")) continue;
                    concat(meta_b_args, string(t->chars));
                }
            }
        }
        validate(read_if(a, "]"),
            "expected ] after member meta");
    }

    bool is_static = read_if(a, "static") != null;
    if (read_if(a, "unmanaged"))
        traits |= AU_TRAIT_UNMANAGED;

    if (module && !next_is(a, "func") && element(a, 3) &&
            eq(element(a, 1), ".") && eq(element(a, 3), ":")) {
        token owner = consume(a, Syntax__type);
        validate(false, "declare field %o.%o inside its type", owner, element(a, 1));
    }

    if (module && !is_static && !(traits & AU_TRAIT_UNMANAGED) &&
            !next_is(a, "func") && peek_def(a)) {
        verify(!has_access || (access == interface_public || access == interface_intern || access == interface_abstract),
            "undefined is invalid access-level");
        {
            string def_name = peek_def(a);
            bool is_enum  = def_name && eq(def_name, "enum");
            bool is_type  = def_name && (eq(def_name, "class") || eq(def_name, "struct") ||
                eq(def_name, "alias") || next_is_class(a, false));
            if (is_type)
                a->has_module_type = true;
            if (a->strict && a->has_module_func && (is_type || is_enum))
                validate(false, "type definitions must appear before functions at module level");
            if (a->strict && a->has_module_type && is_enum)
                validate(false, "enum definitions must appear before class/struct/alias at module level");
        }

        return (enode)read_def(a, access);
    }


    validate(!is_struct(top) || (!access || access == interface_public),
        "unexpected access level found in struct");

    // elaborate keyword: narrow an inherited member's type without adding new storage
    /*
    
    redundant from property overrides
        its best not to add new keyword when the activity is merely specifying a member without a value
    
    if (rec_top && read_if(a, "elaborate")) {
        string name = read_alpha(a);
        validate(name, "expected member name after elaborate");
        validate(read_if(a, ":"), "expected ':' after elaborate %o", name);
        etype  rtype = read_etype(a, null);
        validate(rtype, "expected type after elaborate %o:", name);
        Au_t   base_m = find_member(rec_top->autype->context, cstring(name), AU_MEMBER_VAR, 0, true);
        validate(base_m, "elaborate: '%o' not found in base class", name);
        Au_t   m = def_member(top, cstring(name), canonical(rtype)->autype, AU_MEMBER_VAR, 0);
        m->is_elaborate = true;
        m->access_type  = base_m->access_type;
        etype_register((aether)a, (Au)m, null, true);
        enode e = (enode)evar(mod, (aether)a, autype, m, loaded, false);
        etype_register((aether)a, (Au)m, (Au)e, true);
        return e;
    }
    */

    // not yet sold on needing override; its less arguments but you can do that with func init, too
    // also override would need to require the cast and operator
    // no args would mean override.. thats not difficult to implement..

    //bool      is_override = !f ?
    //    read_if(a, "override")   != null : false;
    token entry = peek(a);
    bool      is_lambda = !f ?
        read_if(a, "lambda")     != null : false;
    bool      def_func  = !f && !is_lambda ?
        read_if(a, "func")       != null : false;
    if (def_func && module)
        a->has_module_func = true;

    // func Class.method -- the body of a method declared inside its class. the
    // header (args and return) and body are held by Class.method; parse_func
    // hands them to the declaration when phase 1 parses the class body
    if (def_func && module && element(a, 1) && eq(element(a, 1), ".")) {
        token  ctok  = peek(a);
        string cname = read_alpha(a);
        validate(cname, "expected class name before .");
        ctok->syntax = Syntax__type;
        consume(a, Syntax__none);   // .
        string mname = read_alpha(a);
        validate(mname, "expected method name after %o.", cname);
        token  mtok  = element(a, -1);
        validate(access != interface_expect,
            "expect func %o.%o: a test is a module function, never a class method", cname, mname);
        etype  crec  = (etype)elookup(cname->chars);
        validate(crec && (is_class(crec) || is_struct(crec)),
            "func %o.%o: %o is not a class or struct", cname, mname, cname);
        validate(crec->autype->module == a->autype,
            "func %o.%o: a method body is written only for a class of this module", cname, mname);
        validate(!crec->user_built,
            "func %o.%o: the class body was already parsed", cname, mname);

        // the header: the rest of its line, and on while a [ is open or
        // its last line goes on (a header over lines, as in its class);
        // then the indented body beneath it
        array header = hold(array(alloc, 16));
        int   depth  = 0;
        int   last   = mtok->line;
        while (peek(a) && (peek(a)->line == last || depth > 0)) {
            token t = peek(a);
            if (eq(t, "[")) depth++;
            else if (eq(t, "]")) depth--;
            last = t->line;
            push(header, (Au)t);
            consume(a, Syntax__none);
        }
        array mbody = read_body(a);
        validate(mbody && len(mbody), "func %o.%o needs a body", cname, mname);
        validate(!traits, "put modifiers on the declaration of %o.%o", cname, mname);
        array def = hold(array(alloc, 4));
        push(def, (Au)header);
        push(def, (Au)hold(mbody));
        push(def, (Au)_i32(access));
        push(def, (Au)_bool(is_static));

        if (!a->out_defs) a->out_defs = hold(map(hsize, 16));
        string key = f(string, "%o.%o", cname, mname);
        validate(!get(a->out_defs, (Au)key), "%o is defined twice", key);
        set(a->out_defs, (Au)hold(key), (Au)def);
        return e_noop(a, null);
    }
    bool      is_cast   = !f && !is_static && !(def_func|is_lambda) ?
        read_if(a, "cast")       != null : false;
    bool      is_oper   = !f && !is_static && !(def_func|is_lambda) && !is_cast ?
        read_if(a, "operator")   != null : false;
    bool      is_left   = is_oper ? read_if(a, "left") != null : false;
    bool      is_post_ctr = !f && !is_static && !(def_func|is_lambda) && !is_cast && !is_oper ?
        (read_if(a, "post") && read_if(a, "construct")) : false;
    bool      is_ctr    = !f && !is_static && !(def_func|is_lambda) && !is_cast && !is_oper && !is_post_ctr ?
        read_if(a, "construct")  != null : false;
    if (is_post_ctr) is_ctr = true; // post construct parses like construct, flagged differently
    bool      is_getter = !f && !is_static && !(def_func|is_lambda) && !is_cast && !is_oper && !is_ctr ?
        read_if(a, "getter")     != null : false;
    bool      is_setter = !f && !is_static && !(def_func|is_lambda) && !is_cast && !is_oper && !is_ctr && !is_getter ?
        read_if(a, "setter")     != null : false;

    validate(!module || !(is_cast || is_oper || is_ctr || is_getter ||
        is_setter || next_is(a, "attrib")), "declare %o inside its type", entry);

    OPType assign_enum = OPType__undefined;
    enode mem = (!is_cast && !is_oper && !is_getter && !is_setter && !is_ctr) ?
        parse_member(a, (ARef)&assign_enum,
            (def_func || is_lambda) ? typeid(efunc) : ((access || f || (!!module)) ? typeid(evar) : null), null, false) : null;
    Au_t mem_info = isa(mem);


    validate(!mem || (!def_func || !instanceof(mem, efunc) || mem->autype->context != top),
        "redefinition of %o", mem);

    if (module && mem &&
            mem->autype->member_type == AU_MEMBER_VAR &&
            mem->autype->access_type == interface_expect) {
        set(a->defs_expect, string(mem->autype->ident), true);
    }

    validate(!(is_lambda|def_func) || mem,
        "expected member identifier to follow function or lambda");

    // entry is the first token of this definition -- funcs, constructs,
    // casts, operators and accessors all come through here.
    // context == top means it is DECLARED here; a mere reference to an
    // imported type must never claim to be its origin
    if (mem && mem->autype && mem->autype->context == top)
        stamp_source(mem->autype, entry);

    validate(!is_static || mem,
        "expected member identifier to follow static");

    validate(mem || (!mem || access == interface_undefined),
        "expected member-name after access '%o'", estring(typeid(interface), access));

    if (access && mem && mem->autype) {
        if (access == interface_abstract) {
            mem->autype->is_abstract = true;
            mem->autype->access_type = interface_public;
        } else {
            mem->autype->access_type = (u8)access;
        }
        if (access == interface_expect || access == interface_export ||
            !!(traits & AU_TRAIT_IS_CONTEXT))
            mem->autype->is_required = true;
        mem->autype->is_context = access == interface_context;
    }

    if (mem)
        mem->autype->traits |= traits;

    //if (is_default && mem && mem->autype) {
    //    mem->autype->is_default  = true;
    //    mem->autype->is_required = true;
    //}

    // if no access then full access
    if (!access) access = interface_public;

    push_current(a);

    string op_name = null;
    OPType op_type = is_oper ? read_operator(a, (ARef)&op_name) : OPType__undefined;
    enode  e       = null;

    // reverse slots need their own symbol, or they collide with the forward one
    if (is_oper && is_left && op_type == OPType__mul)
        { op_type = OPType__lmul;   op_name = string("_lmul");   }
    if (is_oper && is_left && op_type == OPType__div)
        { op_type = OPType__ldiv;   op_name = string("_ldiv");   }
    if (is_oper && is_left && op_type == OPType__left)
        { op_type = OPType__lleft;  op_name = string("_lleft");  }
    if (is_oper && is_left && op_type == OPType__right)
        { op_type = OPType__lright; op_name = string("_lright"); }

    if (mem!=null || is_ctr || is_getter || is_setter || is_oper || is_lambda || def_func || is_cast)
    {
        validate(!is_oper || op_type != OPType__undefined, "operator required");
        
        // check if this is a nested, static member (we need to back off and read_enode can handle this)
        Au_t top_type = isa(u(etype, top));

        
        statements in_code    = context_code(a);
        bool       is_const   = mem && mem->autype->is_const;

        if (def_func|is_lambda|is_ctr|is_getter|is_setter|is_cast|is_oper) {
            if (module || rec_top) {
                u64 traits = (is_static ? AU_TRAIT_STATIC :
                             (is_lambda ? 0 : (rec_top ? AU_TRAIT_IMETHOD : 0))) |
                             (is_lambda ? AU_TRAIT_LAMBDA : 0);
                Au_t au = mem ? mem->autype : null;
                enum AU_MEMBER ftype = is_lambda ? AU_MEMBER_FUNC      :
                    is_ctr    ? AU_MEMBER_CONSTRUCT : is_cast ?
                                AU_MEMBER_CAST      : is_getter ?
                                AU_MEMBER_GETTER    : is_setter ?
                                AU_MEMBER_SETTER    : AU_MEMBER_FUNC;

                Au_t top = top_scope(a);
                aether top_user;

                if (!au)
                     au = def(top_scope(a), null, AU_MEMBER_DECL, 0);
                
                etype_register((aether)a, (Au)au, (Au)null, true);
                e = (enode)parse_func(a, au, // for cast, we read the rtype first; for others, its parsed after ->
                    ftype,
                    traits, op_type, op_name);
                ((efunc)e)->origin_token = entry;
                if (entry && entry->source)
                    ((efunc)e)->source_file = hold((path)entry->source);
                if (is_post_ctr) e->autype->is_default = true; // flag post construct (reuse is_default)
                e->autype->access_type = (u8)access;
                if (access != interface_intern) {
                    arg_list(e->autype, arg) {
                        Au_t src = arg->src;
                        if (!arg->is_explicit_ref && src && src->is_c &&
                            !src->is_primitive && !src->is_struct &&
                            !src->is_enum && !src->typesize)
                            validate(false,
                                "public func '%s' exposes C type '%s' in args — use intern func",
                                e->autype->ident, src->ident ? src->ident : "?");
                    }
                    Au_t rtype = e->autype->rtype;
                    if (rtype && rtype->is_c && !rtype->is_primitive && !rtype->is_struct && !rtype->is_enum && !rtype->typesize)
                        validate(false,
                            "public func '%s' returns C type '%s' — use intern func",
                            e->autype->ident, rtype->ident ? rtype->ident : "?");
                }
                efunc fn = (efunc)get(a->registry, (Au)au);
                verify(fn && fn == e && fn->autype == au, "unexpected registration state");
            }

        }
        else if (rec_top || module) {

            bool is_f = is_getter|is_ctr|is_lambda|def_func|is_cast;
            verify(assign_enum == OPType__bind || is_f, "invalid member syntax, expected member:type[ initializer ]");
            etype rtype = (mem && mem->autype->member_type == AU_MEMBER_DECL) && !is_f ?
                            read_etype(a, null) : null;
            bool  is_const = false;
            // `member : vec T [...]` — a managed buffer slot: assignment
            // auto-drops the old value and holds the new one (e_assign)
            bool  decl_new = !rtype && (next_is(a, "vec") || next_is(a, "new"));
            bool  typed    = rtype != null;
            a->expr_level++;
            array expr = rtype ? read_initializer(a) : read_expression(a, (etype*)&rtype, &is_const);
            a->expr_level--;

            validate(rtype, "could not infer type");
            // an untyped redeclaration of an inherited number keeps its
            // type (`fade : 24.0` on an f32 is the base's f32, not f64)
            if (!is_f && !typed && rec_top && rec_top->autype->context &&
                    mem->autype->member_type == AU_MEMBER_DECL &&
                    canonical(rtype)->autype->is_primitive) {
                Au_t inh = find_member(rec_top->autype->context,
                    (cstr)mem->autype->ident, AU_MEMBER_VAR, 0, true);
                if (inh && inh->context != typeid(Au) && inh->src &&
                        inh->src->is_primitive)
                    rtype = etype_prep((aether)a, inh->src);
            }

            if (a->debugmember && mem->autype->ident && eq(a->debugmember, mem->autype->ident)) {
                print("breaking for member registration: %o", a->debugmember);
                //raise(SIGTRAP);
            }

            mem->autype->access_type = (u8)access;
            mem->autype->member_type = AU_MEMBER_VAR;
            mem->autype->src         = canonical(rtype)->autype;
            // a keyword block's text is its default too (a class's style)
            string kt = (rtype && instanceof(expr, array)) ?
                keyword_default(rtype, (array)expr) : null;
            if (kt) mem->autype->dflt = cstr_copy((cstr)kt->chars);
            // a one-token literal initializer is the member's declared default
            else if (rtype && instanceof(expr, array) && len((array)expr) == 1) {
                token dt = (token)((array)expr)->origin[0];
                if (dt && dt->chars && (dt->literal || eq(dt, "true") || eq(dt, "false")))
                    mem->autype->dflt = cstr_copy((cstr)dt->chars);
            }
            // a persist slot is static; the keyword must not clear it
            mem->autype->is_static   = is_static || !!(traits & AU_TRAIT_IS_PERSIST);
            // its value outlives this module's image on a reload
            if (traits & AU_TRAIT_IS_PERSIST) {
                Au_t pts[2] = { mem->autype->src, mem->autype->meta.a };
                for (int pi = 0; pi < 2; pi++) {
                    Au_t pt = pts[pi];
                    validate(!pt || pt->module != a->autype,
                        "persist %s: its type %s is this module's, which the reload unloads",
                        mem->autype->ident, pt->ident);
                }
            }

            // inline fixed-size array member (e.g. `local i16 [4]`): canonical()
            // resolves the shaped stack-array type down to its element type, so
            // carry the element count onto the member itself. aether's struct
            // layout (etype_implement) then emits [N x T] inline rather than a
            // dangling pointer, and the member becomes indexable.
            if (rtype->autype->elements > 0 && !mem->autype->elements)
                mem->autype->elements = rtype->autype->elements;

            // a vector member is a class slot; only a raw buffer is shaped
            if (decl_new && !rtype->autype->is_class)
                mem->autype->is_shaped = true;

            if (mem->autype->src->is_pointer && rtype->is_explicit_ref) { // this is easier to register and maintain (membership will dictate the start of this ref model)
                mem->autype->is_explicit_ref = true;
                mem->autype->src = mem->autype->src->src;
                mem->is_explicit_ref = true;
            }

            // override: redeclaring an inherited member to change its default
            // initializer. the type must match the inherited slot; no new
            // storage is added — just a different initializer is emitted at
            // construction time for this subclass.
            // members from Au itself are not user-defined overrides — skip.
            if (rec_top && rec_top->autype->context) {
                Au_t inherited = find_member(rec_top->autype->context,
                    (cstr)mem->autype->ident, AU_MEMBER_VAR, 0, true);
                if (inherited && inherited->context != typeid(Au)) {
                    // default-override only when the type is an exact match.
                    // refinement (type differs) falls through as a shadow for
                    // now; proper refinement requires rebinding `a` to alloc
                    // during initializer parse.
                    bool exact_type = mem->autype->src == inherited->src &&
                        mem->autype->meta.a == inherited->meta.a;
                    if (exact_type) {
                        // overriding an intern is invalid: interns have no af-bit
                        // slot, so the override's default can't be marked to suppress
                        // the base default. error rather than silently shadow.
                        validate(inherited->access_type != interface_intern,
                            "cannot override intern member '%s' of '%s' — interns have no af-bit slot; make it public or rename",
                            (cstr)mem->autype->ident,
                            inherited->context && inherited->context->ident ? inherited->context->ident : "?");
                        mem->autype->is_override = true;
                    }
                }
            }
            // a class's member is declared with an access word; a bare
            // line only sets a base's member. a typo or a shadow is
            // never silent
            if (rec_top && !is_struct(rec_top) && !is_static &&
                    !(traits & AU_TRAIT_IS_PERSIST)) {
                Au_t base = rec_top->autype->context ? find_member(
                    rec_top->autype->context, (cstr)mem->autype->ident,
                    AU_MEMBER_VAR, 0, true) : null;
                bool in_base = base && base->context != typeid(Au);
                bool marked  = has_access || !!(traits & AU_TRAIT_UNMANAGED);
                validate(marked || in_base,
                    "'%s' is no member of a base of %s: declare it public or intern",
                    (cstr)mem->autype->ident, rec_top->autype->ident);
                validate(!marked || !in_base,
                    "'%s' is a member of %s already: set it without an access word",
                    (cstr)mem->autype->ident,
                    base->context && base->context->ident
                        ? base->context->ident : "?");
            }
            if (access == interface_public && rec_top) {
                Au_t src = mem->autype->src;
                if (src && src->is_c && !src->is_primitive && !src->is_struct && !src->is_enum && !src->typesize)
                    validate(false,
                        "public member '%s' exposes C type '%s' — use intern",
                        mem->autype->ident, src->ident ? src->ident : "?");
            }
            if (rtype->meta_a) {
                mem->autype->meta.a = (Au_t)rtype->meta_a;
            }
            if (rtype->meta_b) {
                mem->autype->meta.b = instanceof(rtype->meta_b, Au_t) ?
                    (Au)rtype->meta_b : (Au)hold(rtype->meta_b);
            }

            Au_t au = mem->autype;
            etype_register((aether)a, (Au)au, null, true);
            mem = (enode)evar(mod, (aether)a, autype, au, loaded, false,
                meta_a, rtype->meta_a, meta_b, rtype->meta_b,
                initializer, (tokens)map_initializer(a, string(au->ident), (tokens)expr, au->access_type));
            
            e = (enode)mem;
            etype_register((aether)a, (Au)au, (Au)mem, true);


            efunc fn = (efunc)get(a->registry, (Au)e->autype);
            verify(fn && fn == e && fn->autype == mem->autype, "unexpected registration state");

            //au_register(e->autype, (etype)e);
            if (is_static || mem->autype->is_static || module) {
                if (is_static && rec_top) {
                    verify(rec_top, "invalid use of static (must be a class member, not a global item -- use intern for module-interns)");
                    mem->autype->alt = (cstr)cstr_copy((cstr)((string)(f(string, "%o_%o", symbol_name((Au)rec_top), e))->chars));
                }
                etype_implement((etype)e, false);
            }

        } else if (a->setter_key_tokens && a->setter_fn) {
            validate(mem, "expected member for setter");
            a->expr_level++;
            a->assign_type = assign_enum;
            e = parse_assignment(a, (enode)mem, assign_enum, false);
            a->expr_level--;
            a->assign_type = OPType__undefined;

        } else if (assign_enum) {
            validate(mem, "expected member (%o)", peek(a));

            a->left_hand = false;
            a->expr_level++;
            a->assign_type = assign_enum;
            mem->autype->is_const = module != null;
            validate (!is_func(mem->autype->context) || mem->autype->is_explicit_ref || is_ptr(mem),
                "function arguments are read-only");

            e = parse_assignment(a, (enode)mem, assign_enum, mem->autype->is_const);
            a->expr_level--;
            a->assign_type = OPType__undefined;
            a->left_hand = true;

        } else {
            // default
            validate(!assign_enum, "unexpected assignment");
            //validate((!mem || mem->autype->member_type != AU_MEMBER_VAR) || !f,
            //    "orphaned member expression in function");
        }
        
    } else {
        validate(!is_cast, "expected type after cast keyword");
    }

    if (member_meta) {
        validate(mem && (def_func ||
            mem->autype->member_type == AU_MEMBER_VAR),
            "member meta A applies only to fields and functions");
        mem->autype->meta.m = member_meta->autype;
        if (member_meta_b) mem->autype->meta.member_b = member_meta_b->autype;
    }

    pop_tokens(a, e != null); // if its a type, we consume the tokens, otherwise we let read_enode handle it

    // a change block under a member: statements that run after every store to
    // it (never the constructor's fill). `-> expr` is the inline form. it is a
    // method named _changed_<member> taking only `a`; stores call it, and so
    // does set_property at runtime
    if (mem && e == (enode)mem && rec_top && !def_func && !is_ctr &&
        mem->autype->member_type == AU_MEMBER_VAR && mem->autype->ident) {
        read_if(a, "->");
        array blk = read_body(a);
        if (len(blk)) {
            string fname = f(string, "_changed_%s", mem->autype->ident);
            Au_t   fau   = def(top_scope(a), fname->chars, AU_MEMBER_DECL, 0);
            etype_register((aether)a, (Au)fau, (Au)null, true);
            // parse_func reads `[ args ]` then the body: hand it an empty arg list
            token first = (token)blk->origin[0];
            array synth = array(alloc, len(blk) + 2);
            cstr brs[2] = { "[", "]" };
            for (int bi = 0; bi < 2; bi++) {
                token br = token(brs[bi]);
                br->line   = first->line;
                br->indent = first->indent;
                br->source = first->source;
                push(synth, (Au)br);
            }
            each(blk, token, bt) push(synth, (Au)bt);
            push_tokens(a, (tokens)synth, 0);
            efunc cf = parse_func(a, fau, AU_MEMBER_FUNC, AU_TRAIT_IMETHOD, OPType__undefined, null);
            pop_tokens(a, false);
            cf->origin_token = entry;
            if (entry && entry->source)
                cf->source_file = hold((path)entry->source);
            // public: an intern function with no meta is never registered on the
            // type, and set_property finds the block by name at runtime
            cf->autype->access_type = interface_public;
        }
    }

    if (!mem && !e && peek(a)) {
        a->left_hand = true;
        e = parse_expression(a, null, false, true); /// at module level, supports keywords
        a->left_hand = false;
    }
    if (a->expect_state && e) {
        a->expect_state = false;
        enode msg = read_if(a, ",") ? read_enode(a, etypeid(string), false, true) : null;
        e_expect((aether)a, e, msg);
    }
    return e;
}

void aether_emit_block_probe(silver, i32);

enode parse_statements(silver a) { sequencer
    statements st = new(statements, mod, (aether)a, autype, def(top_scope(a), null, AU_MEMBER_NAMESPACE, 0));
    push_scope(a, (Au)st, 21);
    enode vr    = null;
    while (peek(a))
        vr = parse_statement(a);
    pop_scope(a);
    return vr;
}

void silver_incremental_resolve(silver a) {
    // type implementation and function building are deferred to after parsing
}


ARef lltype(Au a);

Au_t alloc_arg(Au_t context, symbol ident, Au_t arg);

static none next_function_index_update(Au_t mdl, int* index) {
    if (!mdl) return;
    if (mdl->context != mdl || !mdl->context)
        next_function_index_update(mdl->context, index);

    for (int i = 0; i < mdl->members.count; i++) {
        Au_t au = (Au_t)mdl->members.origin[i];
        if (au->is_smethod || au->is_static || au->is_override) continue;
        if (au->member_type == AU_MEMBER_FUNC       || 
            au->member_type == AU_MEMBER_OPERATOR   ||
            au->member_type == AU_MEMBER_GETTER      ||
            au->member_type == AU_MEMBER_SETTER     ||
            au->member_type == AU_MEMBER_CAST       ||
            au->member_type == AU_MEMBER_CONSTRUCT) { 
            (*index)++;
        }
    }
}

static int next_function_index(Au_t mdl) {
    if (!mdl) return 0;
    int index = 0;
    next_function_index_update(mdl, &index);
    return index;
}


#undef find_member

efunc parse_func(silver a, Au_t mem, enum AU_MEMBER member_type, u64 traits, OPType op_type, string op_name) {
    sequencer
    etype  rtype   = null;
    string name    = string(mem->ident);
    bool   is_cast = member_type == AU_MEMBER_CAST;
    //etype rec_ctx = context_class(a); if (!rec_ctx) rec_ctx = context_struct(a);
    etype rec_ctx = context_class(a);
    if (!rec_ctx) rec_ctx = context_struct(a);

    int hdr_start = a->cursor;   // the declared header, for a func Class.method body to match
    validate(member_type == AU_MEMBER_CAST || read_if(a, "["), "expected function args [");
    Au_t au = mem; //def(top_scope(a), ident ? ident->chars : null, AU_MEMBER_FUNC, traits);
    verify(mem->member_type == AU_MEMBER_DECL, "already defined: %o", mem); // since we allow for prop-style invocation of functions, the design must be no clashing with var names
    
    // `::` in the arg list makes this a lambda before any arg is read:
    // a lambda takes no implicit target — its context struct holds the object
    if (member_type == AU_MEMBER_FUNC) {
        int depth = 0;
        for (int i = 0; ; i++) {
            token t = element(a, i);
            if (!t) break;
            if (eq(t, "[")) depth++;
            else if (eq(t, "]")) { if (!depth) break; depth--; }
            else if (!depth && eq(t, "::")) {
                traits |=  AU_TRAIT_LAMBDA;
                traits &= ~AU_TRAIT_IMETHOD;
                break;
            }
        }
    }

    au->member_type = member_type;
    au->operator_type = op_type;
    au->traits = traits;
    if (au->module && au->module != a->autype) {
        fprintf(stderr, "MODULE OVERWRITE [silver_read_function]: %s (%p) module %p -> %p\n", au->ident, au, au->module, a->autype);
        exit(1);
    }
    au->module = a->autype;

    
    Au_t override = null;
    if (!rec_ctx)
        rec_ctx = context_struct(a);
    else {
        override = find_member(
            rec_ctx->autype->context, name->chars,
            member_type, 0, true);

        au->is_override = override != null;

        if (au->is_override) {
            au->member_index = override->member_index;
        } else {
            au->member_index = next_function_index(rec_ctx->autype);
        }
    }

    // fill out args in function model
    bool is_instance = (traits & AU_TRAIT_IMETHOD) != 0 ||
        (member_type == AU_MEMBER_CAST) ||
        (member_type == AU_MEMBER_GETTER) ||
        (member_type == AU_MEMBER_SETTER);
    if (is_instance) {
        Au_t top    = top_scope(a);
        Au_t rec    = is_rec(top);
        verify(rec, "cannot parse IMETHOD without record in scope");
        Au_t au_arg = alloc_arg(au, "a", rec);
        au_arg->is_target = true;
        micro_push(&au->args, (Au)au_arg);
    }

    bool is_lambda = (traits & AU_TRAIT_LAMBDA) != 0;
    bool in_context = false;

    // create model entries for the args (enodes created on func init)
    push_scope(a, (Au)mem, 22);
    bool first = true;
    Au_t target = null;

    // parse args (move to generic)
    for (; member_type != AU_MEMBER_CAST ;) {
        if (read_if(a, "]"))
            break;
        
        // `::` opens contextual args on ANY function — that makes it a lambda
        bool skip = false;
        if (read_if(a, "::")) {
            skip = true;
            in_context = true;
        }
        validate(skip || first || read_if(a, ","), "expected comma separator between arguments %i", seq);
        
        bool    is_inlay  = read_if(a, "inlay") != null;
        // a word then : is a name, even when a type has that name
        token   nt        = element(a, 1);
        bool    named     = peek_alpha(a) && nt && eq(nt, ":");
        etype   t         = null;
        if (!named) {
            push_current(a);
            t = read_etype(a, null);
            pop_tokens(a, t != null);
        }
        string  n         = t ? null : read_alpha(a); // optional
        micro*  ar        = in_context ? (micro*)&au->members : (micro*)&au->args;

        if (!t) {
            validate(n, "expected argument name (reserved word?) in argument %i", seq);
            if (!read_if(a, ":")) {
                // no colon: treat name as a type (C-style declaration)
                t = elookup(n->chars);
                validate(t, "unknown type or expected ':' after name '%o'", n);
                n = null;
            }
        } else
            validate(!read_if(a, ":"),
                "unexpected : after type provided first: %o", t);

        // verify arg name does not shadow a class member
        if (n) {
            etype rec = context_record(a);
            if (rec) {
                Au_t found = find_member(rec->autype, cstring(n), AU_MEMBER_VAR, 0, false);
                validate(!found, "argument '%o' shadows member of %s", n, rec->autype->ident);
            }
        }
        
        bool is_ref = read_if(a, "ref") != null || read_if(a, "@") != null;
        if (!t) t = read_etype(a, null); // we need to avoid the literal check in here!
        validate(t, "expected alpha-numeric identity for type or name, found %o", peek(a));
        Au_t arg = alloc_arg(au, n ? n->chars : null, t->autype);
        // propagate meta (e.g. PathPt for `array PathPt`) onto the arg Au_t so
        // the parameter retains its element type for indexing/copying
        if (t->meta_a) arg->meta.a = (Au_t)t->meta_a;
        if (t->meta_b) arg->meta.b = t->meta_b;
        arg->is_inlay = is_inlay;
        arg->is_explicit_ref = is_ref;

        if (member_type == AU_MEMBER_CONSTRUCT && !len(name))
            name = form(string, "with_%s%o", arg->is_explicit_ref ? "ref_" : "", t);
        else if (member_type == AU_MEMBER_CAST && !len(name))
            name = form(string, "cast_%o", t);
        
        if (is_inlay) {
            validate(is_struct(arg->src),
                "inlay applies only to struct members in arguments");
        }
        micro_push((micro_*)ar, (Au)arg);
        if (first)
            first = false;
    }
    pop_scope(a);

    if (op_name)
        name = op_name;
    
    bool arrow = read_if(a, "->") != null;
    rtype = arrow ? read_etype(a, null) : null;
    validate(!arrow || rtype, "unknown return type after -> (found %o)", peek(a));
    array inline_expr = null;
    array const_tokens = null;

    if (next_is(a, "[")) {
        inline_expr = read_body(a);
    } else if (next_is(a, "{")) {
        // capture { ... } as raw tokens, excluding outer { }
        array raw = array(32);
        consume(a, Syntax__none); // skip opening {
        int depth = 1;
        while (depth > 0 && peek(a)) {
            token t = peek(a);
            if (eq(t, "{")) depth++;
            if (eq(t, "}")) depth--;
            if (depth > 0) // skip closing }
                push(raw, (Au)t);
            consume(a, Syntax__none);
        }
        const_tokens = raw;
    }

    if (member_type == AU_MEMBER_CAST) {
        validate(rtype, "expected explicit type for cast");
        name = f(string, "cast_%o", rtype);
    } else if (member_type == AU_MEMBER_GETTER) {
        validate(rtype, "expected explicit type for index");
        name = f(string, "index_%o", rtype);
    } else if (member_type == AU_MEMBER_SETTER) {
        if (!rtype) rtype = etypeid(none);
        if (!name || !len(name))
            name = string("setter");
    } else if (!rtype)
        rtype = etypeid(none); // functional programmers would want to return target type

    validate(len(name), "could not bind name for function");

    string fname = rec_ctx ? f(string, "%o_%o", rec_ctx, name) : (string)name;
    au->alt     = rec_ctx ? cstr_copy(symbol_name((Au)fname)->chars) : null;
    au->ident   = cstr_copy(name->chars); // free other instance
    au->rtype   = rtype->autype;
    if (rtype->meta_a) au->meta.a = (Au_t)rtype->meta_a;
    if (rtype->meta_b) au->meta.b = rtype->meta_b;

    // cast/getter/setter get their canonical name (cast_bool, index_*, setter)
    // only here, after the return type is read — so the override probe above ran
    // against an empty ident and missed it. re-probe with the real name so an
    // override of e.g. Au.cast_bool collapses onto the inherited vtable slot
    // instead of emitting a duplicate method.
    if (rec_ctx && !override &&
        (member_type == AU_MEMBER_CAST || member_type == AU_MEMBER_GETTER ||
         member_type == AU_MEMBER_SETTER)) {
        override = find_member(rec_ctx->autype->context, name->chars, member_type, 0, true);
        if (override) {
            au->is_override  = true;
            au->member_index = override->member_index;
        }
    }

    // validate override return type matches base (resolve aliases on both sides)
    if (override && override->rtype && rtype->autype != override->rtype) {
        Au_t r_resolved = rtype->autype;
        while (r_resolved && r_resolved->is_alias && r_resolved->src)
            r_resolved = r_resolved->src;
        Au_t o_resolved = override->rtype;
        while (o_resolved && o_resolved->is_alias && o_resolved->src)
            o_resolved = o_resolved->src;
        validate(r_resolved == o_resolved || inherits(r_resolved, o_resolved),
            "override '%s' return type '%s' does not match base return type '%s'",
            au->ident, rtype->autype->ident, override->rtype->ident);
    }

    // validate override arg count and types match base
    if (override) {
        validate(au->args.count == override->args.count,
            "override '%s' has %i args, base has %i",
            au->ident, au->args.count, override->args.count);
        for (int oi = 0; oi < au->args.count && oi < override->args.count; oi++) {
            Au_t arg_au   = (Au_t)au->args.origin[oi];
            Au_t arg_base = (Au_t)override->args.origin[oi];
            Au_t a_src = arg_au->src;
            Au_t b_src = arg_base->src;
            while (a_src && a_src->is_alias && a_src->src) a_src = a_src->src;
            while (b_src && b_src->is_alias && b_src->src) b_src = b_src->src;
            validate(a_src == b_src || inherits(a_src, b_src),
                "override '%s' arg %i type '%s' does not match base type '%s'",
                au->ident, oi, arg_au->src->ident, arg_base->src->ident);
        }
    }

    bool is_using = read_if(a, "using") != null;
    codegen cgen = null;

    // check if using generative model
    if (is_using) {
        token codegen_name = (token)read_alpha(a);
        verify(codegen_name, "expected codegen-identifier after 'using'");
        cgen = (codegen)get(a->codegens, (Au)codegen_name);
        verify(cgen, "codegen identifier not found: %o", codegen_name);
    }

    bool is_init    = rec_ctx && eq(name, "init");
    bool is_dealloc = rec_ctx && eq(name, "dealloc");

    int   hdr_end = a->cursor;
    // a prompt opened on the func line runs to its matching }
    bool  open_prompt = cgen && !inline_expr && next_is(a, "{")
        && peek(a)->line == element(a, -1)->line;
    array b = inline_expr ? inline_expr : open_prompt ?
        read_prompt_group(a) : (array)read_body(a);

    // a method declared here with its body written outside: func Class.method
    string out_key = (rec_ctx && a->out_defs && member_type == AU_MEMBER_FUNC)
        ? f(string, "%s.%o", rec_ctx->autype->ident, name) : null;
    array  out_def = out_key ? (array)get(a->out_defs, (Au)out_key) : null;
    if (out_def && len(out_def)) {
        validate(!inline_expr && !len(b),
            "%o has a body in its class and outside it", out_key);
        interface access = *(i32*)out_def->origin[2];
        bool is_static = *(bool*)out_def->origin[3];
        interface declared = au->access_type ? au->access_type : interface_public;
        validate((!access || access == declared) && (!is_static || au->is_static),
            "%o: modifiers do not match the declaration in the class", out_key);
        array hdr = (array)out_def->origin[0];
        bool  same = (int)len(hdr) == hdr_end - hdr_start;
        for (int i = 0; same && i < (int)len(hdr); i++)
            same = eq((token)hdr->origin[i],
                ((token)a->tokens->origin[hdr_start + i])->chars);
        validate(same, "%o: its header does not match the declaration in the class", out_key);
        b = (array)out_def->origin[1];
        set(a->out_defs, (Au)out_key, (Au)hold(array(alloc, 1)));   // used
    }
    // all instances of func enode need special handling to bind the unique user space to it; or, we could make efunc

    efunc func = efunc(
        mod,    (aether)a,
        autype, au,
        body,   (tokens)b,
        const_tokens, const_tokens,
        inline_return, inline_expr,
        remote_code, !is_using && !len(b),
        has_code,    len(b) || is_init || is_dealloc || cgen || const_tokens,
        cgen,   cgen,
        used,   true,
        target, null);
    
    return func;
}

static etype model_adj(silver a, etype mdl) {
    while (a->cmode && read_if(a, "*"))
        mdl = pointer((aether)a, (Au)mdl);
    return mdl;
}

static etype read_named_model(silver a) {
    etype mdl = null;
    push_current(a);

    bool any = read_if(a, "any") != null; // this should be a primitive type, with a trait for any
    if (any) {
        pop_tokens(a, true);
        return etypeid(Au);
    }

    token  name_tok = element(a, 0);   // the candidate type-name token
    string alpha = read_alpha(a);
    if (alpha && !next_is(a, ".")) {
        Au_t found_au = lexical(a->lexical, cstring(alpha));
        if (found_au && found_au->member_type == AU_MEMBER_VAR) {
            pop_tokens(a, false);
            return null;
        }
        bool q_next = next_is(a, "::");
        Au_t plain_au = found_au; // `::` may be a lambda separator, not a scope
        if ((!found_au && next_is(a, "<")) || q_next) {
            // sampled C++ types register flat: geo::box, minmax<i32>
            if (q_next) found_au = null;
            push_current(a);
            string key = f(string, "%o", alpha);
            bool ok = true;
            while (read_if(a, "::")) {
                string seg = read_alpha(a);
                if (!seg) {
                    ok = false;
                    break;
                }
                concat(key, string("::"));
                concat(key, seg);
            }
            if (ok && read_if(a, "<")) {
                concat(key, string("<"));
                for (;;) {
                    string targ  = read_alpha(a);
                    if (targ) {
                        Au_t targ_au = lexical(a->lexical, cstring(targ));
                        if (!targ_au || targ_au->member_type != AU_MEMBER_TYPE) {
                            ok = false;
                            break;
                        }
                        concat(key, string(targ_au->ident));
                    } else {
                        i64* n = (i64*)read_literal(a, typeid(i64));
                        if (!n) {
                            ok = false;
                            break;
                        }
                        concat(key, f(string, "%i", (i32)*n));
                    }
                    if (!read_if(a, ","))
                        break;
                    concat(key, string(","));
                }
                if (ok) ok = read_if(a, ">") != null;
                if (ok) concat(key, string(">"));
            }
            if (ok) found_au = lexical(a->lexical, cstring(key));
            if (ok && !found_au) {
                // using-directive: Imf::X publishes Imf_3_4::X via src
                Au_t ns = lexical(a->lexical, cstring(alpha));
                num  al = (num)strlen(alpha->chars);
                while (!found_au && ns && ns->src && ns->src->ident) {
                    string key2 = f(string, "%s%o", ns->src->ident,
                        mid(key, al, len(key) - al));
                    found_au = lexical(a->lexical, cstring(key2));
                    ns = ns->src;
                }
            }
            pop_tokens(a, found_au != null);
            if (!found_au) found_au = plain_au;
        }
        mdl = found_au ? etype_prep((aether)a, found_au) : null;
        if (instanceof(mdl, evar)) {
            pop_tokens(a, false);
            return null;
        }
    }
    // it resolved to a model (not a var) → this name is a TYPE; color it as such. when read
    // at a nested etype_level (a meta/generic argument, e.g. the `string` in map element[string]),
    // give it the unique _meta kind instead of a plain type ref.
    if (mdl && name_tok) {
        name_tok->syntax = a->etype_level > 0 ? Syntax__meta : Syntax__type;
        name_tok->decl   = mdl->autype;
    }
    pop_tokens(a, mdl != null); /// save if we are returning a model
    return mdl;
}

static shape read_shape(silver a) {
    shape s = (shape)read_literal(a, typeid(shape));
    if (s) {
        // a dimensional shape (32x32x1) is a special type, not a plain number — re-stamp
        // the literal the lexer tagged `number`.
        token st = element(a, -1);
        if (st) st->syntax = Syntax__type;
    }
    if (!s) {
        i64* i = (i64*)read_literal(a, typeid(i64));
        if (i) {
            i64* cp = (i64*)calloc(1, sizeof(i64));
            *cp = *i;
            s = shape_from(1, cp);
        }
    }
    return s;
}

etype read_etype(silver a, array* p_expr) { sequencer
    etype mdl   = null;
    array expr  = null;

    token f = peek(a);
    if (!f || f->literal) return null;

    push_current(a);
    bool is_ref    = read_if(a, "ref") != null || read_if(a, "@") != null;
    bool is_struct = read_if(a, "struct") != null;
    // type position: `vec T` is Au's vector class with T as its meta.
    // a bracket after T is the VALUE form (vec T [] / vec T [ n ]) — bail
    // so the expression parser owns the whole thing
    if (!is_ref && !is_struct && read_if(a, "vec")) {
        etype elem = read_etype(a, null);
        if (!elem || next_is(a, "[")) {
            pop_tokens(a, false);
            return null;
        }
        etype ec = vec_elem_keep(elem);
        pop_tokens(a, true);
        etype vt = etype_prep((aether)a, typeid(vector));
        return etype(mod, (aether)a, autype, vt->autype,
            meta_a, (Au)(ec ? ec : elem)->autype);
    }
    bool  explicit_sign = !mdl && read_if(a, "signed") != null;
    bool  explicit_un   = !mdl && !explicit_sign && read_if(a, "unsigned") != null;
    etype prim_mdl      = null;

    if (!mdl && !explicit_un) {
        if      (read_if(a, "void"))  prim_mdl = etypeid(none);
        else if (read_if(a, "char"))  prim_mdl = etypeid(i8);
        else if (read_if(a, "short")) prim_mdl = etypeid(i16);
        else if (read_if(a, "int"))   prim_mdl = etypeid(i32);
        else if (read_if(a, "float")) prim_mdl = etypeid(f32);
        else if (read_if(a, "double")) prim_mdl = etypeid(f64);
        else if (read_if(a, "half"))  prim_mdl = etypeid(bf16);
        else if (read_if(a, "object")) prim_mdl = etypeid(Au);
        else if (read_if(a, "long"))  prim_mdl = read_if(a, "long")?
            etypeid(i64) : etypeid(i32);
        else if (explicit_sign)
            prim_mdl = etypeid(i32);
        
        if (prim_mdl) {
            // read_if stamped the primitive name as `keyword`; it's actually a TYPE
            // (int/char/float/void/…). re-stamp the just-consumed token.
            token pt = element(a, -1);
            if (pt) pt->syntax = Syntax__type;
            prim_mdl = model_adj(a, prim_mdl);
        }
        if (is_struct) {
            string alpha = read_alpha(a);
            if (alpha) {
                Au_t au = lexical_traits(a->lexical, cstring(alpha), AU_TRAIT_STRUCT, 0);
                if (au)
                    mdl = (etype)etype_prep((aether)a, au);
            }
        } else if (read_if(a, "lambda")) {
            // lambda [ name: type ] body — an inline literal, not a type
            if (next_is(a, "[")) {
                token t1 = element(a, 1);
                token t2 = element(a, 2);
                if ((t1 && eq(t1, "]")) ||
                    (t1 && au_name_start(t1->chars) && t2 && eq(t2, ":"))) {
                    pop_tokens(a, false);
                    return null;
                }
            }
            // `lambda fname [ ctx ]` instances one from a func — that is
            // an expression, not a type; leave it for read_enode
            string l_pk  = peek_alpha(a);
            Au_t   l_pau = l_pk ? lexical(a->lexical, cstring(l_pk)) : null;
            if (l_pau && l_pau->member_type != AU_MEMBER_TYPE) {
                pop_tokens(a, false);
                return null;
            }
            // lambda ReturnType [ ArgTypes ]
            etype rtype = read_etype(a, null);
            if (!rtype) rtype = etypeid(none);
            Au_t lambda_au = def(top_scope(a), null, AU_MEMBER_TYPE, AU_TRAIT_LAMBDA);
            lambda_au->src     = typeid(lambda);
            lambda_au->rtype   = rtype->autype;
            lambda_au->context = typeid(lambda);
            lambda_au->is_funcptr = true;
            // read arg types [ Type, Type, ... ]
            if (read_if(a, "[")) {
                if (!read_if(a, "]")) {
                    do {
                        etype arg_type = read_etype(a, null);
                        validate(arg_type, "expected type in lambda args");
                        def_arg(lambda_au, null, arg_type->autype, 0);
                    } while (read_if(a, ","));
                    validate(read_if(a, "]"), "expected ] after lambda arg types");
                }
            }
            lambda_au->is_pointer = true;
            mdl = etype(mod, (aether)a, autype, lambda_au);
        } else
            mdl = prim_mdl ? prim_mdl : read_named_model(a);

        if (mdl && mdl->autype->is_meta)
            mdl = pointer((aether)a, (Au)mdl->autype->src);
        
        if (mdl && mdl->autype->member_type != AU_MEMBER_TYPE && !mdl->autype->is_meta) {
            pop_tokens(a, false);
            validate(!is_ref, "expected valid type after ref");
            return null;
        }

        if (mdl) {
            bool has_depth_meta = read_if(a, "<") != null;
            bool already_has_meta = mdl->meta_a != null;
            bool read_meta = !already_has_meta && mdl->autype->meta.a && is_class(mdl) &&
                             (has_depth_meta || a->etype_level == 0);

            Au meta_a_val = null;
            Au meta_b_val = null;
            map meta_props = null;

            if (!is_cmode(a) && read_meta) {
                // meta_a: always a type
                a->etype_level++;
                etype t = read_etype(a, null);
                if (!t && !(mdl->autype->context && mdl->autype->context->meta.a) && mdl->autype != typeid(shape)) {
                    a->deferred_hit = true;
                }
                if (!t) t = etypeid(Au);
                meta_a_val = (Au)t->autype;
                a->etype_level--;

                // meta_b: shape or bracketed type, optional
                if (mdl->autype->meta.b) {
                    if (mdl->autype->meta.b == typeid(shape)) {
                        shape s = read_shape(a);
                        if (s) meta_b_val = (Au)s;
                    } else if (next_is(a, "[")) {
                        read_if(a, "[");
                        a->etype_level++;
                        etype imdl = read_etype(a, null);
                        a->etype_level--;
                        validate(imdl, "expected type for meta_b, found %o", peek(a));
                        meta_b_val = (Au)imdl->autype;
                        // after a comma, the collection's own settings
                        // (map string [ string, hsize: 2048 ]): set on
                        // each one made of this type, before its init
                        while (read_if(a, ",")) {
                            string pn = read_alpha(a);
                            validate(pn, "expected a setting name after ,");
                            validate(read_if(a, ":"), "expected : after %o", pn);
                            enode pv = parse_expression(a, null, false, true);
                            validate(pv, "expected a value for %o", pn);
                            if (!meta_props) meta_props = map(assorted, true);
                            set(meta_props, (Au)pn, (Au)pv);
                        }
                        validate(read_if(a, "]"), "expected ] after meta_b type");
                    }
                }
            }

            validate(!has_depth_meta || read_if(a, ">"), "expected > to close <meta>");

            mdl = meta_a_val ? etype(mod, (aether)a, autype, mdl->autype,
                is_explicit_ref, is_ref, meta_a, meta_a_val, meta_b, meta_b_val,
                meta_props, meta_props) : mdl;
        }

    } else if (!mdl && explicit_un) {
        if (read_if(a, "char"))  prim_mdl = etypeid(u8);
        if (read_if(a, "short")) prim_mdl = etypeid(u16);
        if (read_if(a, "int"))   prim_mdl = etypeid(u32);
        if (read_if(a, "long"))  prim_mdl = read_if(a, "long")? 
            etypeid(u64) : etypeid(u32);

        mdl = model_adj(a, prim_mdl ? prim_mdl : etypeid(u32));
    }

    if (mdl && mdl->autype->member_type != AU_MEMBER_TYPE && !mdl->autype->is_meta)
        mdl = null;

    bool is_any = false;
    if (!is_cmode(a) && mdl && is_class(mdl)) {
        is_any = read_if(a, "*") != null;
        if (is_any) {
            validate(mdl->autype->access_type != interface_intern, "polymorphic types cannot be defined internal");
        }
    }

    etype t = (mdl && (is_any || is_ref)) ?
        etype(mod, (aether)a, autype,
            is_ref ? pointer((aether)a, (Au)mdl->autype)->autype : mdl->autype,
            is_explicit_ref, is_ref, is_any, is_any) : mdl;

    pop_tokens(a, mdl != null); // if we read a model, we transfer token state
    return t;
}

// codegen_generate_fn is aether's: it owns the codegen class and the
// base implementation. a second definition here is a duplicate symbol.

// a `using` func's block: its prompt; the body lives in gen/
typedef struct {
    array  prompt;          // {path} groups collapsed to one token
    num    first;           // the block's first line in its file
} gen_block;

// one generation at a time
static pthread_mutex_t gen_lock = PTHREAD_MUTEX_INITIALIZER;

// index of the } that closes the { at i
static num gen_group_end(array b, num i) {
    int depth = 0;
    for (num j = i; j < len(b); j++) {
        token t = (token)b->origin[j];
        if (eq(t, "{")) depth++;
        else if (eq(t, "}") && --depth == 0) return j;
    }
    return -1;
}

// {images/x.png} inside a prompt becomes one token holding its path
static array gen_prompt(array b, num from, num to, path dir) {
    array res = array(alloc, 32);
    for (num i = from; i < to; i++) {
        token t = (token)b->origin[i];
        if (!eq(t, "{")) { push(res, (Au)t); continue; }
        num    j   = gen_group_end(b, i);
        string rel = string(alloc, 64);
        for (num k = i + 1; k < j; k++)
            concat(rel, string(((token)b->origin[k])->chars));
        path p = f(path, "%o/%o", dir, rel);
        push(res, (Au)token(chars, rel->chars, source, t->source,
            line, t->line, column, t->column, literal, (Au)p));
        i = j;
    }
    return res;
}

static gen_block gen_read(array b, path dir) {
    gen_block g = { 0 };
    g.first = ((token)b->origin[0])->line;
    if (eq((token)b->origin[0], "{")) {
        g.prompt = gen_prompt(b, 1, gen_group_end(b, 0), dir);
        return g;
    }
    if (len(b) > 2 && eq((token)b->origin[0], "prompt") &&
            eq((token)b->origin[2], "{"))
        g.prompt = gen_prompt(b, 3, gen_group_end(b, 2), dir);
    return g;
}

static string gen_signature(efunc fn) {
    Au_t   f    = fn->autype;
    string args = string(alloc, 64);
    for (int i = f->is_imethod ? 1 : 0; i < f->args.count; i++) {
        Au_t m = (Au_t)f->args.origin[i];
        if (len(args)) append(args, ", ");
        concat(args, f(string, "%s: %s", m->ident,
            m->src && m->src->ident ? m->src->ident : "?"));
    }
    Au_t ctx  = f->context;
    bool rec9 = ctx && ctx->ident && (ctx->is_class || ctx->is_struct);
    return f(string, "%sfunc %s%s%s %s%o%s -> %s",
        f->access_type == interface_export ? "export " :
        f->access_type == interface_expect ? "expect " : "",
        rec9 ? ctx->ident : "", rec9 ? "." : "", f->ident,
        len(args) ? "[ " : "[", args, len(args) ? " ]" : "]",
        f->rtype && f->rtype->ident ? f->rtype->ident : "none");
}

static Au gen_at(Au v, symbol key) {
    map m9 = instanceof(v, map);
    return m9 ? get(m9, (Au)string(key)) : null;
}

// an agent's program: on PATH, else where its installer puts it
static string gen_tool(symbol name) {
    cstr pathv = getenv("PATH");
    string all = string(pathv ? pathv : "");
    each(split(all, ":"), string, dir) {
        path p = f(path, "%o/%s", dir, name);
        if (len(dir) && (access)(p->chars, X_OK) == 0) return (string)p;
    }
    cstr   home = getenv("HOME");
    string alts[6] = {
        f(string, "%s/.local/bin/%s", home ? home : "", name),
        f(string, "%s/.claude/local/%s", home ? home : "", name),
        f(string, "/Applications/ChatGPT.app/Contents/Resources/%s", name),
        f(string, "/Applications/Codex.app/Contents/Resources/%s", name),
        f(string, "%s/Applications/Codex.app/Contents/Resources/%s", home ? home : "", name),
        // the chatgpt deb carries codex as the mac app does
        f(string, "/usr/lib/chatgpt/resources/%s", name) };
    for (int i = 0; i < 6; i++)
        if ((access)(alts[i]->chars, X_OK) == 0) return alts[i];
    return null;
}

// run an agent to its end in root, output to log; false on
// a failed start, a failed exit, or a run past limit seconds
static bool gen_run(cstr* args, path root, path log, int limit) {
    extern char** environ;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, log->chars, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    posix_spawn_file_actions_addchdir_np(&fa, root->chars);
    pid_t pid;
    int   rc = posix_spawn(&pid, args[0], &fa, null, (char**)args, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) return false;
    int st = 0;
    for (int s = 0; s < limit * 10; s++) {
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) return WIFEXITED(st) && WEXITSTATUS(st) == 0;
        usleep(100000);
    }
    kill(pid, SIGTERM);
    waitpid(pid, &st, 0);
    return false;
}

// codex's own sandbox needs user namespaces: probe it once
static bool gen_sandbox_works(cstr exe) {
    static int known = -1;
    if (known >= 0) return known;
    extern char** environ;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    cstr  args[] = { exe, "sandbox", "--", "true", null };
    pid_t pid;
    int   st = 0;
    int   rc = posix_spawn(&pid, exe, &fa, null, (char**)args, environ);
    posix_spawn_file_actions_destroy(&fa);
    known = rc == 0 && waitpid(pid, &st, 0) == pid &&
            WIFEXITED(st) && WEXITSTATUS(st) == 0;
    return known;
}

// one run of the user's agent, started clean
static bool gen_once(bool is_claude, path root, string model, string text,
        path log, int limit) {
    string exe = gen_tool(is_claude ? "claude" : "codex");
    if (!exe) return false;
    cstr args[20];
    int  n = 0;
    args[n++] = exe->chars;
    if (is_claude) {
        args[n++] = "-p"; args[n++] = text->chars;
        args[n++] = "--permission-mode"; args[n++] = "acceptEdits";
        args[n++] = "--no-session-persistence";
        // the language reference lives in silver's own folder
        args[n++] = "--add-dir"; args[n++] = SILVER;
        if (model && len(model)) { args[n++] = "--model"; args[n++] = model->chars; }
    } else {
        args[n++] = "exec";
        args[n++] = "-s";
        args[n++] = gen_sandbox_works(exe->chars) ?
            "workspace-write" : "danger-full-access";
        args[n++] = "-C"; args[n++] = root->chars;
        args[n++] = "--ephemeral";
        if (model && len(model)) { args[n++] = "-m"; args[n++] = model->chars; }
        args[n++] = "--";
        args[n++] = text->chars;
    }
    args[n] = null;
    return gen_run(args, root, log, limit);
}

// text without whitespace: a func line compared as written
static string gen_squash(string s) {
    string r = string(alloc, len(s) + 1);
    for (num i = 0; i < len(s); i++)
        if (!isspace((unsigned char)s->chars[i])) push(r, s->chars[i]);
    return r;
}

// a gen/ file as read: its hash line, func line and body
typedef struct {
    string hash;            // the value on its `# hash:` line
    string head;            // its func line, spaced as tokens
    string text;            // the body's lines, trailing spaces cut
    array  body;            // the body's tokens
} gen_file;

static bool gen_load(silver a, path gfile, gen_file* gf) {
    memset(gf, 0, sizeof(*gf));
    if (!file_exists("%o", gfile)) return false;
    string src = (string)load(gfile, typeid(string), null);
    if (!src) return false;
    array lines = split(src, "\n");
    num   fline = -1;
    for (num i = 0; i < len(lines); i++) {
        string ln = (string)lines->origin[i];
        num k = 0;
        while (k < len(ln) && isspace((unsigned char)ln->chars[k])) k++;
        string rest = mid(ln, k, len(ln) - k);
        if (starts_with(rest, "# hash:"))
            gf->hash = trim(mid(rest, 7, len(rest) - 7));
        else if (fline < 0 && (starts_with(rest, "func ") ||
                               starts_with(rest, "export func ") ||
                               starts_with(rest, "expect func ")))
            fline = i;
    }
    if (fline < 0) return false;
    gf->text = string(alloc, len(src));
    for (num i = fline + 1; i < len(lines); i++) {
        string ln = (string)lines->origin[i];
        num e = len(ln);
        while (e > 0 && isspace((unsigned char)ln->chars[e - 1])) e--;
        concat(gf->text, mid(ln, 0, e));
        append(gf->text, "\n");
    }
    while (len(gf->text) && gf->text->chars[len(gf->text) - 1] == '\n' &&
           (len(gf->text) == 1 || gf->text->chars[len(gf->text) - 2] == '\n'))
        gf->text = mid(gf->text, 0, len(gf->text) - 1);

    string keep = a->source_raw;
    array  toks = array(alloc, 256);
    parse_tokens(a, (Au)src, toks);
    a->source_raw = keep;
    num at = -1;
    for (num i = 0; i < len(toks) && at < 0; i++)
        if (eq((token)toks->origin[i], "func")) at = i;
    if (at < 0) return false;
    num fl   = ((token)toks->origin[at])->line;
    // an export or expect func's line starts at its keyword
    if (at > 0 && (eq((token)toks->origin[at - 1], "export") ||
                   eq((token)toks->origin[at - 1], "expect")) &&
        ((token)toks->origin[at - 1])->line == fl) at--;
    gf->head = string(alloc, 128);
    gf->body = array(alloc, 256);
    for (num i = at; i < len(toks); i++) {
        token t = (token)toks->origin[i];
        t->source = (path)hold(gfile);
        if (t->line == fl) {
            if (len(gf->head) && !t->neighbor) append(gf->head, " ");
            concat(gf->head, string(t->chars));
        } else
            push(gf->body, (Au)t);
    }
    return true;
}

// the cache key: the prompt's key and the body it produced
static string gen_key(string p, string body) {
    u64 h = 0xcbf29ce484222325ull;
    h = fnv1a_hash(p->chars, (size_t)len(p), h);
    h = fnv1a_hash(body->chars, (size_t)len(body), h);
    char hx[20];
    snprintf(hx, sizeof(hx), "%016llx", (unsigned long long)h);
    return string(hx);
}

// tokens for a `using` func's body: gen/ if current, else the agent's
static array gen_body(silver a, codegen cg, efunc fn, array b, bool is_claude) {
    verify(b && len(b), "%s: expected a { prompt } block under the func",
        fn->autype->ident);
    path      file = (path)((token)b->origin[0])->source;
    gen_block g    = gen_read(b, parent_dir(file));
    verify(g.prompt && len(g.prompt), "%s: expected prompt: { ... }", fn->autype->ident);

    // images go first, labeled; the prompt names them by label
    array  images = array(alloc, 4);
    string text   = string(alloc, 256);
    each(g.prompt, token, t) {
        path p = instanceof(t->literal, path);
        if (len(text) && !t->neighbor) append(text, " ");
        if (p) {
            verify(exists(p), "codegen image not found: %o", p);
            push(images, (Au)p);
            concat(text, f(string, "Image %i", (i32)len(images)));
        } else
            concat(text, string(t->chars));
    }

    string agent = string(is_claude ? "claude" : "chatgpt");
    string sig   = gen_signature(fn);
    u64    h     = 0xcbf29ce484222325ull;
    string parts[3] = { agent, sig, text };
    for (int i = 0; i < 3; i++)
        h = fnv1a_hash(parts[i]->chars, (size_t)len(parts[i]), h);
    each(images, path, p) {
        string b64 = path_base64(p);
        h = fnv1a_hash(b64->chars, (size_t)len(b64), h);
    }
    char   hx[20];
    snprintf(hx, sizeof(hx), "%016llx", (unsigned long long)h);
    string hex = string(hx);

    // gen/Class.method.ag, or gen/method.ag for a module function
    Au_t   ctx9  = fn->autype->context;
    bool   rec9  = ctx9 && ctx9->ident && (ctx9->is_class || ctx9->is_struct);
    path   gfile = f(path, "%o/gen/%s%s%s.ag", parent_dir(file),
        rec9 ? ctx9->ident : "", rec9 ? "." : "", fn->autype->ident);
    // a stamped key over this prompt and the file's body: cached
    gen_file gf;
    if (gen_load(a, gfile, &gf)) {
        if (gf.hash && compare(gen_squash(gf.head), gen_squash(sig)) == 0 &&
            compare(gf.hash, gen_key(hex, gf.text)) == 0 && len(gf.body))
            return gf.body;
        print("codegen: %o is out of date; regenerating", gfile);
    }
    unlink(gfile->chars);

    string model = is_claude ? ((claude)cg)->model : ((chatgpt)cg)->model;
    path   root  = a->project_path ? a->project_path : parent_dir(file);

    // the agent reads the prompt and its images at the location
    string req = f(string,
        "silver codegen: %o:%i\n"
        "Write %o as:\n"
        "extend %o\n"
        "# hash: %o\n"
        "%o\n"
        "    ...the body...\n"
        "the project: %o (its modules and the types this body uses)\n"
        "Write the file only: never build, test or run silver; "
        "the build that asked waits on this file.\n"
        "silver, the language: %s/LANGUAGE.md, %s/AGENTS.md, "
        "%s/features/features.ag",
        file, (i32)g.first, gfile, a->name, hex, sig, root,
        SILVER, SILVER, SILVER);

    cstr  tw    = getenv("SILVER_CODEGEN_TIMEOUT");
    int   limit = tw ? atoi(tw) : 600;
    path  log   = f(path, "%o/tmp/codegen-%s.log", a->install, fn->autype->ident);

    pthread_mutex_lock(&gen_lock);
    print("codegen: running %o for %o", agent, sig);
    bool ran = gen_once(is_claude, root, model, req, log, limit);
    bool got = gen_load(a, gfile, &gf) && gf.hash && compare(gf.hash, hex) == 0;
    if (got) {
        // accepted: stamp the key over this prompt and this body
        string src = (string)load(gfile, typeid(string), null);
        string old = f(string, "# hash: %o", hex);
        num    at  = index_of(src, cstring(old));
        string key = gen_key(hex, gf.text);
        save(gfile, (Au)f(string, "%o# hash: %o%o", mid(src, 0, at), key,
            mid(src, at + len(old), len(src) - at - len(old))), null);
    }
    pthread_mutex_unlock(&gen_lock);
    verify(got, "codegen: %o %s without writing %o (log %o)", agent,
        ran ? "finished" : "failed or was not found", gfile, log);
    verify(compare(gen_squash(gf.head), gen_squash(sig)) == 0 && len(gf.body),
        "codegen: %o wrote %o as %o, not %o", agent, gfile, gf.head, sig);
    return gf.body;
}

array claude_generate_fn(claude cg, efunc f, array query) {
    return gen_body((silver)f->mod, (codegen)cg, f, query, true);
}

array chatgpt_generate_fn(chatgpt cg, efunc f, array query) {
    return gen_body((silver)f->mod, (codegen)cg, f, query, false);
}

// a png's size from its header; false when it is not a png
static bool gen_png_size(path p, i64* w, i64* h) {
    unsigned char hd[24];
    FILE* fp = fopen(p->chars, "rb");
    if (!fp) return false;
    size_t n = fread(hd, 1, sizeof(hd), fp);
    fclose(fp);
    if (n < 24 || memcmp(hd, "\x89PNG", 4) != 0) return false;
    *w = ((i64)hd[16] << 24) | (hd[17] << 16) | (hd[18] << 8) | hd[19];
    *h = ((i64)hd[20] << 24) | (hd[21] << 16) | (hd[22] << 8) | hd[23];
    return true;
}

// the agent's image: the component checks the design instance
static bool gen_res_image(codegen cg, bool is_claude, Au design,
        path gfile, string prompt) {
    silver a     = (silver)cg->mod;
    string agent = string(is_claude ? "claude" : "chatgpt");
    Au_t   img   = find_type("Image", find_module("img"));
    Au_t   dt    = isa(design);
    verify(img && inherits(dt, img),
        "%o makes images at design time, not %s", agent, dt->ident);
    i64    w     = *(i32*)((cstr)design + find_member(dt, "width",
        AU_MEMBER_VAR, 0, true)->offset);
    i64    h     = *(i32*)((cstr)design + find_member(dt, "height",
        AU_MEMBER_VAR, 0, true)->offset);
    string size  = w && h ? f(string, ", exactly %lli x %lli pixels "
        "(resize after generating)", w, h) : string("");
    string req   = f(string,
        "silver design time: make the image %o%o, from this prompt:\n"
        "%o\n"
        "Use your image generation, then look at the finished file: "
        "it must show the prompt, opaque unless the prompt asks for "
        "transparency; a mostly clear or blank result is a failed "
        "generation, so make it again. "
        "Write the file only: never build, test or run silver; "
        "the build that asked waits on this file.",
        gfile, size, prompt);
    string model = is_claude ? ((claude)cg)->model : ((chatgpt)cg)->model;
    path   root  = a->project_path ? a->project_path : parent_dir(gfile);
    cstr   tw    = getenv("SILVER_CODEGEN_TIMEOUT");
    int    limit = tw ? atoi(tw) : 600;
    path   log   = f(path, "%o/tmp/codegen-%o.log", a->install, stem(gfile));

    print("codegen: running %o for %o", agent, stem(gfile));
    bool ran = gen_once(is_claude, root, model, req, log, limit);
    i64  gw = 0, gh = 0;
    bool png = file_exists("%o", gfile) && gen_png_size(gfile, &gw, &gh);
    verify(png, "codegen: %o %s without writing the png %o (log %o)",
        agent, ran ? "finished" : "failed or was not found", gfile, log);
    verify((!w || gw == w) && (!h || gh == h),
        "codegen: %o made %o at %lli x %lli, not %lli x %lli",
        agent, gfile, gw, gh, w, h);
    return true;
}

bool chatgpt_generate_res(chatgpt cg, Au design, path file, string prompt) {
    return gen_res_image((codegen)cg, false, design, file, prompt);
}

bool claude_generate_res(claude cg, Au design, path file, string prompt) {
    return gen_res_image((codegen)cg, true, design, file, prompt);
}

// `T [ name: 'f/x.png', .. ] using agent { .. }`: a design instance
// of T goes to the agent; the brackets become [ 'f/x.png' ]
static array gen_resource(silver a, array body, token ty) {
    token   end  = element(a, -1);
    path    file = (path)end->source;
    path    dir  = parent_dir(file);
    etype   t    = ty ? (etype)rlookup((aether)a, string(ty->chars)) : null;
    verify(t && t->autype && t->autype->is_class,
        "%o:%i: a design-time resource needs a class before its [ ]",
        file, (i32)end->line);
    Au_t    dt   = t->autype;
    // only an import's types are live while this module compiles
    Au_t    init = find_member(dt, "init", AU_MEMBER_FUNC, 0, true);
    verify(init && init->value,
        "%o:%i: %s is declared in this module: a design instance needs "
        "a type from an import", file, (i32)end->line, dt->ident);
    consume(a, Syntax__none);
    token   who  = (token)read_alpha(a);
    codegen cg   = who ? (codegen)get(a->codegens, (Au)who) : null;
    verify(cg, "codegen identifier not found: %o", who);
    verify(next_is(a, "{"), "expected { prompt } after using %o", who);
    array   grp    = read_prompt_group(a);
    array   prompt = gen_prompt(grp, 1, len(grp) - 1, dir);

    // its properties: one literal each; name is the gen/ file
    string name  = null;
    map    props = map(hsize, 8);
    string seen  = string(alloc, 64);
    num    last  = len(body) - 1;
    for (num i = 1; i < last; ) {
        token k = (token)body->origin[i];
        verify(i + 2 < last && eq((token)body->origin[i + 1], ":"),
            "%o:%i: expected name: value in a design-time resource",
            file, (i32)end->line);
        token v = (token)body->origin[i + 2];
        i += 3;
        verify(i == last || eq((token)body->origin[i], ","),
            "%o:%i: %s must be one literal at design time",
            file, (i32)end->line, k->chars);
        if (i < last) i++;
        Au val = eq(v, "true") ? _bool(true) : eq(v, "false") ?
            _bool(false) : v->literal ? v->literal : (Au)string(v->chars);
        // a number reads as a one-dimension shape
        shape sh = instanceof(val, shape);
        if (sh && sh->count == 1) val = _i64(sh->data[0]);
        if (len(seen)) append(seen, ", ");
        concat(seen, f(string, "%s: %s", k->chars, v->chars));
        if (eq(k, "name")) {
            name = (string)instanceof(val, string);
            continue;
        }
        verify(find_member(dt, k->chars, AU_MEMBER_VAR, 0, true),
            "%o:%i: %s has no member %s", file, (i32)end->line,
            dt->ident, k->chars);
        set(props, (Au)string(k->chars), val);
    }
    verify(name && len(name), "%o:%i: a design-time resource needs a name",
        file, (i32)end->line);
    // gen/'s folders are its resource folders: the name has one
    verify(strchr(name->chars, '/') && name->chars[0] != '/',
        "%o:%i: name %o needs a folder (images/%o): gen/<folder> is "
        "a resource folder", file, (i32)end->line, name, name);
    Au design = construct_with(dt, (Au)props, null);

    string text = string(alloc, 256);
    each(prompt, token, t) {
        path p = instanceof(t->literal, path);
        if (len(text) && !t->neighbor) append(text, " ");
        if (p) {
            verify(exists(p), "codegen image not found: %o", p);
            concat(text, f(string, "(the picture at %o)", p));
        } else
            concat(text, string(t->chars));
    }

    u64    hv    = 0xcbf29ce484222325ull;
    string parts[4] = { string(who->chars), string(dt->ident), seen, text };
    for (int i = 0; i < 4; i++)
        hv = fnv1a_hash(parts[i]->chars, (size_t)len(parts[i]), hv);
    each(prompt, token, t) {
        path p = instanceof(t->literal, path);
        if (!p) continue;
        string b64 = path_base64(p);
        hv = fnv1a_hash(b64->chars, (size_t)len(b64), hv);
    }
    char hx[20];
    snprintf(hx, sizeof(hx), "%016llx", (unsigned long long)hv);
    string hex = string(hx);

    // a stamp beside the file: the key over this ask and its bytes
    path gfile = f(path, "%o/gen/%o", dir, name);
    // a dot name: the resource deploy leaves it out of the share
    path stamp = f(path, "%o/.%o.hash", parent_dir(gfile), filename(gfile));
    make_dir(parent_dir(gfile));
    bool cur = file_exists("%o", gfile) && file_exists("%o", stamp) &&
        compare(trim((string)load(stamp, typeid(string), null)),
                gen_key(hex, path_base64(gfile))) == 0;
    if (!cur) {
        if (file_exists("%o", gfile))
            print("codegen: %o is out of date; regenerating", gfile);
        unlink(gfile->chars);
        unlink(stamp->chars);
        pthread_mutex_lock(&gen_lock);
        bool made = generate_res(cg, design, gfile, text);
        if (made)
            save(stamp, (Au)gen_key(hex, path_base64(gfile)), null);
        pthread_mutex_unlock(&gen_lock);
        verify(made, "codegen: %o did not make %o", who, gfile);
    }

    // the running app reads it from its share folder
    path share = f(path, "%o/share/%o", a->install,
        silver_install_name(a));
    path link = f(path, "%o/%o", share, name);
    path tmp  = f(path, "%o.link", link);
    make_dir(parent_dir(link));
    unlink(tmp->chars);
    if (symlink(((path)absolute(gfile))->chars, tmp->chars) == 0)
        rename(tmp->chars, link->chars);

    string uri = f(string, "'%o'", name);
    array  r   = array(alloc, 3);
    push(r, (Au)token("["));
    push(r, (Au)token(chars, uri->chars,
        source, file, line, end->line, column, end->column));
    push(r, (Au)token("]"));
    return r;
}

array gemini_generate_fn(gemini cg, efunc f, array query) {
    silver a = (silver)f->mod;
    error("gemini codegen is not implemented");
    return null;
}

static array import_build_commands(array input, symbol sym) {
    array res = array(alloc, 32);
    int token_line = -1;
    string cmd = null;

    each(input, token, t) {
        bool is_cmd = eq(t, sym);
        if (is_cmd || (t->line == token_line)) {
            if (!is_cmd) {
                if (!cmd)
                    cmd = string(alloc, 32);
                if (len(cmd))
                    append(cmd, " ");
                concat(cmd, (string)t);
            } else {
                // each > begins its OWN command: without this flush,
                // consecutive > lines ran glued into one shell line
                if (cmd) {
                    push(res, (Au)cmd);
                    cmd = null;
                }
                token_line = t->line;
            }
        } else if (cmd) {
            token_line = -1;
            push(res, (Au)cmd);
            cmd = null;
        }
    }
    if (cmd) {
        push(res, (Au)cmd);
        cmd = null;
    }
    return res;
}

// an import's lines under ifdef [ name ] / el: the branch that holds
// kept, its header and the others dropped (they are not statements)
static array import_ifdef(silver a, array input) {
    array out = array(alloc, len(input));
    int i = 0, n = (int)len(input);
    while (i < n) {
        token t = (token)input->origin[i];
        bool neg = eq(t, "ifndef");
        if (!(eq(t, "ifdef") || neg) || i + 3 >= n ||
            !eq((token)input->origin[i + 1], "[")) {
            push(out, (Au)t);
            i++;
            continue;
        }
        num  head = t->indent;
        bool done = false;
        while (i < n) {
            token h = (token)input->origin[i];
            bool  cond = !done;
            num   line = h->line;
            if (eq(h, "ifdef") || eq(h, "ifndef") ||
                (eq(h, "el") && i + 1 < n &&
                 eq((token)input->origin[i + 1], "["))) {
                token nm = (token)input->origin[i + 2];
                cond = !done && (eval_define(a, (string)nm) != neg);
                neg  = false;
                i += 4;
            } else if (eq(h, "el")) {
                i += 1;
            } else break;
            while (i < n) {
                token c = (token)input->origin[i];
                if (c->line == line || c->indent <= head) break;
                if (cond) push(out, (Au)c);
                i++;
            }
            while (i < n && ((token)input->origin[i])->line == line) i++;
            if (cond) done = true;
            if (i >= n || !eq((token)input->origin[i], "el")) break;
        }
    }
    return out;
}

string import_config(array input) {
    string config = string(alloc, 128);
    int token_line = -1;
    for (int i = 0; i < len(input); i++) {
        token t = (token)input->origin[i];
        if (starts_with(t, ">")) {
            token_line = t->line;
        } else if (token_line >= 0 && t->line != token_line) {
            token_line = -1;
        }
        if (starts_with(t, "+"))
            continue;
        // NAME=value lines are the build's env, never its arguments
        if (isalpha(t->chars[0]) && strchr(t->chars, '='))
            continue;
        if (starts_with(t, "-framework")) {
            i++; // skip the framework name that follows
            continue;
        }
        // bare -DNAME (no =) is a consumer define, never build config
        if (starts_with(t, "-D") && !strchr(t->chars, '='))
            continue;
        if (token_line == -1 && !starts_with(t, "-l") && !starts_with(t, "-I")) {
            if (len(config))
                append(config, " ");
            concat(config, (string)t);
        }
    }
    return config;
}

string import_env(array input) {
    string env = string(alloc, 128);
    int token_line = -1;
    each(input, token, t) {
        // words on a > line are its command, never the build's env
        if (starts_with(t, ">"))
            token_line = t->line;
        else if (token_line >= 0 && t->line != token_line)
            token_line = -1;
        if (token_line >= 0)
            continue;
        if (isalpha(t->chars[0]) && index_of(t, "=") >= 0) {
            if (len(env))
                append(env, " ");
            concat(env, (string)t);
        }
    }
    return env;
}

static path import_prefix(silver a) {
    return a->platform && len(a->platform) && cmp(a->platform, "native")
        ? f(path, "%s/platform/%o", SILVER, target_dir(a)) : a->install;
}

static string import_expand(silver a, string value) {
    path host = a->install;
    a->install = import_prefix(a);
    string result = interpolate(value, (Au)a);
    a->install = host;
    return result;
}

string import_libs(silver a, array input, map output, map fw_output) {
    string libs = string(alloc, 128);
    for (int i = 0; i < len(input); i++) {
        string t = (string)input->origin[i];
        if (starts_with(t, "-l")) {
            string n = mid(t, 2, len(t) - 2);
            if (strchr(n->chars, '{'))
                n = import_expand(a, n);
            set(output, n, _bool(true));
        } else if (starts_with(t, "-framework") && i + 1 < len(input)) {
            string fw = framework_name((string)input->origin[++i]);
            set(fw_output, fw, _bool(true));
        }
    }
    return libs;
}

// the -I flags of a pkg-config file's Cflags, its ${vars} expanded
static void pc_include_paths(silver a, string pc_file, array output) {
    FILE* f = fopen(pc_file->chars, "r");
    if (!f) return;
    char  names[16][64], vals[16][1024];
    int   nv = 0;
    char  line[2048];
    char  cflags[2048] = { 0 };
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char* eq = strchr(line, '=');
        char* co = strchr(line, ':');
        char  out[2048]; int o = 0;
        // expand ${name} from the variables read so far
        for (char* c = line; *c && o < (int)sizeof(out) - 1; ) {
            if (c[0] == '$' && c[1] == '{') {
                char* e = strchr(c, '}');
                if (e) {
                    int k = -1;
                    for (int i = 0; i < nv; i++)
                        if ((int)strlen(names[i]) == (int)(e - c - 2) && strncmp(names[i], c + 2, e - c - 2) == 0) k = i;
                    if (k >= 0) { int l = strlen(vals[k]); if (o + l < (int)sizeof(out) - 1) { memcpy(out + o, vals[k], l); o += l; } }
                    c = e + 1; continue;
                }
            }
            out[o++] = *c++;
        }
        out[o] = 0;
        if (eq && (!co || eq < co) && nv < 16) {
            int nl = eq - line;
            if (nl > 0 && nl < 64) {
                memcpy(names[nv], line, nl); names[nv][nl] = 0;
                char* v = strchr(out, '=');
                snprintf(vals[nv], sizeof(vals[nv]), "%s", v ? v + 1 : "");
                nv++;
            }
        } else if (strncmp(out, "Cflags:", 7) == 0)
            snprintf(cflags, sizeof(cflags), "%s", out + 7);
    }
    fclose(f);
    for (char* t = strtok(cflags, " \t"); t; t = strtok(null, " \t"))
        if (t[0] == '-' && t[1] == 'I' && t[2])
            push(output, (Au)f(path, "%s", t + 2));
}

void import_include_paths(silver a, array input, array output) {
    each(input, string, t) {
        if (starts_with(t, "-I")) {
            string expanded = import_expand(a, t);
            push(output, (Au)f(path, "%s", expanded->chars + 2));
        }
    }
}

// { (define) ?? tokens… } keeps the tokens when define is true;
// a single 'string' value token is unquoted to its literal
static array import_conditionals(silver a, array b) {
    int   ln  = len(b);
    array res = array(alloc, ln ? ln : 1);
    for (int i = 0; i < ln; i++) {
        token t = (token)b->origin[i];
        token o = (token)(i + 1 < ln ? b->origin[i + 1] : null);
        if (!eq(t, "{") || !o || !eq(o, "(")) {
            push(res, (Au)t);
            continue;
        }
        token name = (token)(i + 2 < ln ? b->origin[i + 2] : null);
        token cl   = (token)(i + 3 < ln ? b->origin[i + 3] : null);
        token op   = (token)(i + 4 < ln ? b->origin[i + 4] : null);
        verify(name && cl && eq(cl, ")") && op && eq(op, "??"),
            "line %i: expected { (define) ?? value } in import config",
            t ? t->line : 0);
        int depth = 1, end = -1;
        for (int j = i + 5; j < ln; j++) {
            token n = (token)b->origin[j];
            if (eq(n, "{")) depth++;
            else if (eq(n, "}") && --depth == 0) { end = j; break; }
        }
        verify(end > 0, "line %i: unterminated { (define) ?? value }",
            t->line);
        if (eval_define(a, string(name->chars)) && end > i + 5) {
            token val = (token)b->origin[i + 5];
            if (end == i + 6 && instanceof(val->literal, string)) {
                string v = (string)val->literal;
                push(res, (Au)token(chars, v->chars, source, val->source,
                    line, val->line, column, val->column));
            } else
                for (int k = i + 5; k < end; k++)
                    push(res, (Au)b->origin[k]);
        }
        i = end;
    }
    return res;
}

void import_defines(silver a, array input, map output) {
    for (int i = 0; i < len(input); i++) {
        token t = (token)input->origin[i];
        // marker + must start the flag; name must glue to it
        // (rules out the + tokens inside -lstdc++)
        if (eq(t, "+") && !t->neighbor && i + 1 < len(input) &&
            ((token)input->origin[i + 1])->neighbor) {
            string def = (string)input->origin[++i];
            // check for = in next token
            if (i + 1 < len(input) && eq((string)input->origin[i + 1], "=") && i + 2 < len(input)) {
                i += 2; // skip = and value
                set(output, (Au)def, (Au)input->origin[i]);
            } else {
                set(output, (Au)def, (Au)_bool(true));
            }
        }
    }
}

static bool command_exists(cstr cmd) {
    char buf[256];
#ifdef _WIN32
    // system() is cmd.exe here: no `command -v`, and /dev/null is not a path
    snprintf(buf, sizeof(buf), "where %s >nul 2>nul", cmd);
#else
    snprintf(buf, sizeof(buf), "command -v %s >/dev/null 2>&1", cmd);
#endif
    return system(buf) == 0;
}

static bool target_is_apple(silver a) {
    if (a->platform && len(a->platform) && cmp(a->platform, "native") != 0) {
        string p = a->platform;
        return strstr(p->chars, "apple")  != NULL ||
               strstr(p->chars, "ios")    != NULL ||
               strstr(p->chars, "darwin") != NULL ||
               strstr(p->chars, "macos")  != NULL ||
               strstr(p->chars, "osx")    != NULL;
    }
    return SILVER_IS_MAC;
}

static bool is_cpp_source_ext(silver a, string ext) {
    return ext && (
        eq(ext, "cc") || eq(ext, "cpp") || eq(ext, "cxx") ||
        (target_is_apple(a) && eq(ext, "mm"))
    );
}

static bool is_native_source_ext(silver a, string ext) {
    return ext && (eq(ext, "c") || eq(ext, "rs") || is_cpp_source_ext(a, ext));
}

static cstr source_lang_flag(silver a, string ext) {
    return ext && target_is_apple(a) && eq(ext, "mm") ? "-x objective-c++" : "";
}

static void collect_mm_frameworks(silver a, array sources) {
    if (!target_is_apple(a) || !sources)
        return;
    if (!a->frameworks)
        a->frameworks = hold(map(16));

    each(sources, path, src) {
        string sx = ext(src);
        if (!sx || !eq(sx, "mm"))
            continue;

        string content = (string)load(src, typeid(string), null);
        if (!content || !content->chars)
            continue;

        cstr line = content->chars;
        while (line && *line) {
            cstr line_end = strchr(line, '\n');
            if (!line_end)
                line_end = line + strlen(line);

            cstr scan = line;
            while (scan < line_end && isspace((unsigned char)*scan))
                scan++;

            if (!strncmp(scan, "#import <", 9) || !strncmp(scan, "#include <", 10)) {
                cstr open  = strchr(scan, '<');
                cstr slash = open ? strchr(open + 1, '/') : null;
                if (open && slash && slash < line_end && isupper((unsigned char)open[1])) {
                    string fw = string(chars, open + 1, ref_length, (sz)(slash - open - 1));
                    if (len(fw))
                        set(a->frameworks, fw, _bool(true));
                }
            }

            line = *line_end ? line_end + 1 : line_end;
        }
    }
}

static string framework_name(string fw) {
    if (fw && ends_with(fw, ".framework"))
        return mid(fw, 0, len(fw) - 10);
    return fw;
}

static string framework_import_name(array mpath, string single) {
    if (single && ends_with(single, ".framework"))
        return framework_name(single);
    if (!mpath || len(mpath) < 2)
        return null;
    string tail = (string)mpath->origin[len(mpath) - 1];
    if (!tail || strcmp(tail->chars, "framework") != 0)
        return null;
    string fw = string(alloc, 32);
    for (int i = 0; i < len(mpath) - 1; i++) {
        if (len(fw))
            append(fw, ".");
        concat(fw, (string)mpath->origin[i]);
    }
    return len(fw) ? fw : null;
}

static bool is_commit_hash(string n) {
    if (!n) return false;
    i32 ln = len(n);
    if (ln != 7 && ln != 40) return false;
    for (int i = 0; i < ln; i++) {
        char l = tolower(n->chars[i]);
        if ((l >= 'a' && l <= 'f') || (l >= '0' && l <= '9'))
            continue;
        return false;
    }
    return true;
}

string command_run(command cmd, bool verbose);

typedef struct checkout_progress_t {
    string label;
    symbol phase;
    string output;
    bool   verbose;
    char   line[4096];
    int    len;
    int    percent;
} checkout_progress_t;

static int checkout_line_percent(cstr s) {
    cstr pct = strrchr(s, '%');
    if (!pct) return -1;
    cstr p = pct;
    while (p > s && isspace((unsigned char)p[-1])) p--;
    cstr end = p;
    while (p > s && isdigit((unsigned char)p[-1])) p--;
    if (p == end) return -1;
    int res = atoi(p);
    if (res < 0) res = 0;
    if (res > 100) res = 100;
    return res;
}

static void checkout_progress_line(checkout_progress_t* p) {
    if (!p->len) return;
    p->line[p->len] = 0;
    int percent = checkout_line_percent(p->line);
    if (percent >= 0 && percent != p->percent) {
        p->percent = percent;
        // verbose: the output is on screen; the events still go out
        if (p->verbose)
            progress_event("step %s %s %d", p->label->chars, p->phase,
                percent);
        else
            progress_command((symbol)p->label->chars, p->phase,
                percent, null, false);
    }
}

static bool checkout_output(void* ctx, cstr buf, ssize_t bytes) {
    checkout_progress_t* p = (checkout_progress_t*)ctx;
    if (p->verbose) {
        fwrite(buf, 1, (size_t)bytes, stdout);
        fflush(stdout);
    } else
        append_count(p->output, buf, (int)bytes);
    for (ssize_t i = 0; i < bytes; i++) {
        char c = buf[i];
        if (c == '\r' || c == '\n') {
            checkout_progress_line(p);
            p->len = 0;
        } else if (p->len < (int)sizeof(p->line) - 1) {
            p->line[p->len++] = c;
        }
    }
    return true;
}

static int checkout_exec(silver a, string label,
                         symbol phase, command cmd) {
    stay_awake();
    checkout_progress_t p = {
        .label = label,
        .phase = phase,
        .output = string(alloc, 4096),
        .verbose = a->verbose,
        .len = 0,
        .percent = -1
    };
    if (!a->verbose)
        progress_command((symbol)label->chars, phase, -1, null, false);
    else
        progress_event("step %s %s -1", label->chars, phase);
    int rc = command_exec_hook(cmd, a->verbose, true, checkout_output, &p);
    checkout_progress_line(&p);
    if (!a->verbose)
        progress_command((symbol)label->chars, phase, 0, null, true);
    if (rc) {
        progress_clear_line();
        fputc('\n', stderr);
    }
    if (rc && !a->verbose && len(p.output)) {
        fwrite(p.output->chars, 1, (size_t)len(p.output), stderr);
        if (p.output->chars[len(p.output) - 1] != '\n') fputc('\n', stderr);
        fflush(stderr);
    }
    drop(p.output);
    return rc;
}

static none checkout_verify(silver a, string label,
                            symbol phase, symbol name, command cmd) {
    int rc = checkout_exec(a, label, phase, cmd);
    // the command itself, when it fails: a quoting fault in a path is
    // invisible otherwise, and these lines are long
    if (rc != 0) print("failed command: %o", cmd);
    verify(rc == 0, "shell command failed: %s", name);
}

// >> commands patch the INSTALLED tree, so they belong to every path that
// leaves the import satisfied — including the cached one, which returns
// before the build ever runs
static none run_import_commands(silver a, string label,
                                array cmds, path in_dir) {
    if (!cmds || !len(cmds)) return;
    path cw = path_cwd();
    cd(in_dir);
    each(cmds, string, cmd) {
        string icmd = import_expand(a, cmd);
        checkout_verify(a, label, "command", "command",
            (command)icmd);
    }
    cd(cw);
}

// the build and install steps of a configured import, in its build tree
static none import_build(silver a, string label, string cenv, path build_f, bool is_cmake, bool is_meson) {
    if (is_cmake) {
        checkout_verify(a, label, "build", "build",
            f(command, "%o cmake --build %o --config Release -j16", cenv, build_f));
        checkout_verify(a, label, "install", "install",
            f(command, "%o cmake --install %o --config Release", cenv, build_f));
    } else if (is_meson) {
        checkout_verify(a, label, "build", "compile",
            f(command, "%o meson compile -C %o", cenv, build_f));
        checkout_verify(a, label, "install", "install",
            f(command, "%o meson install -C %o", cenv, build_f));
    }
}

// an import's > lines, run in its checkout with its env lines
static none run_prebuild(silver a, string label, array prebuild,
        path project_f, string cenv) {
    path cw = path_cwd();
    cd(project_f);
    each(prebuild, string, cmd) {
        string icmd = import_expand(a, cmd);
        // the import's env lines reach its > commands too
        if (cenv && len(cenv))
            icmd = f(string, "export %o; %o", cenv, icmd);
        checkout_verify(a, label, "prebuild", "prebuild",
            (command)icmd);
    }
    cd(cw);
}

// an import's build stamp: its config, env, compiler and > lines
// a token holds a key per line: each config the installed build
// of this checkout has served (two modules may share one checkout)
static bool token_has(path token, string key) {
    if (!key || !file_exists("%o", token)) return false;
    string s = (string)load(token, typeid(string), null);
    if (!s) return false;
    if (!len(s)) return !len(key);
    cstr  t = s->chars;
    while (*t) {
        cstr e = strchr(t, '\n');
        size_t n = e ? (size_t)(e - t) : strlen(t);
        if (n == (size_t)len(key) && strncmp(t, key->chars, n) == 0)
            return true;
        if (!e) break;
        t = e + 1;
    }
    return false;
}

// the key written after a build, with the keys a wiped token held
static none token_add(path token, string key, string kept) {
    string out = key;
    if (kept && len(kept)) {
        string body = kept;
        if (body->chars[len(body) - 1] == '\n')
            body = f(string, "%.*s", (int)len(body) - 1, body->chars);
        bool had = false;
        cstr t = body->chars;
        while (*t) {
            cstr e = strchr(t, '\n');
            size_t n = e ? (size_t)(e - t) : strlen(t);
            if (n == (size_t)len(key) && strncmp(t, key->chars, n) == 0)
                had = true;
            if (!e) break;
            t = e + 1;
        }
        out = had ? body : f(string, "%o\n%o", body, key);
    }
    save(token, (Au)out, null);
}

static string import_key(string config, string env, bool our_cc,
                         string cxx_inc, array prebuild, string* legacy) {
    string key = (env && len(env)) ? f(string, "%o env:%o", config, env) : config;
    // built by gcc before: a new key, so it builds again with clang
    if (our_cc)
        key = f(string, "%o cc:clang-lld%o", key, cxx_inc);
    // > lines are the build too: a changed one builds it again
    if (legacy) *legacy = key;
    if (prebuild)
        each(prebuild, string, cmd)
            key = f(string, "%o pre:%o", key, cmd);
#ifdef __APPLE__
    if (our_cc) key = f(string, "%o objc", key);
#endif
    return key;
}

// where an import builds: install/build/<owner>/<name>, never inside
// the source. a module product owns install/build/<module> (the qemu
// launcher); a dep whose owner is that same name (qemu:qemu) would
// collide, so such a dep goes under .<owner>
static path import_build_dir(path install, string owner, string name,
                             string mod_name) {
    path build_f   = (owner && len(owner))
                   ? f(path, "%o/build/%o/%o", install, owner, name)
                   : f(path, "%o/build/%o", install, name);
    path build_top = (owner && len(owner)) ? parent_dir(build_f) : build_f;
    bool clash = owner && len(owner) && mod_name && eq(owner, mod_name->chars);
    if (clash || (file_exists("%o", build_top) && !dir_exists("%o", build_top)))
        build_f = (owner && len(owner))
                ? f(path, "%o/build/.%o/%o", install, owner, name)
                : f(path, "%o/build/.%o", install, name);
    return build_f;
}

static none checkout(silver a, path uri, string commit, array prebuild, array postbuild, string conf, string env, string mod_sel, string import_name, path *entry) {
    // a dependency built for a device belongs to THAT platform: sharing the
    // native prefix would install a windows glfw over the linux one. the
    // SOURCE checkout stays shared — only build and install are per-platform
    path    install     = import_prefix(a);
    string  s           = cast(string, uri);
    num     sl          = rindex_of(s, "/");
    validate(sl >= 0, "invalid uri");
    string  name        = mid(s, sl + 1, len(s) - sl - 1);
    // the owner IS the namespace: two owners may name a project the same,
    // so a checkout lives under its owner's directory
    string  head9       = mid(s, 0, sl);
    num     sl2         = rindex_of(head9, "/");
    string  owner       = sl2 >= 0 ? mid(head9, sl2 + 1, len(head9) - sl2 - 1) : null;
    string  label       = import_name ? import_name : name;
    num     version_at  = index_of(label, "/");
    if (version_at >= 0)
        label = mid(label, 0, version_at);
    // a source archive url unpacks as the checkout: no git
    cstr    us          = s->chars;
    size_t  ul          = strlen(us);
    bool    is_archive  = ul > 7 && (
        strcmp(us + ul - 7, ".tar.xz") == 0 || strcmp(us + ul - 7, ".tar.gz") == 0 ||
        (ul > 8 && strcmp(us + ul - 8, ".tar.bz2") == 0) || strcmp(us + ul - 4, ".tgz") == 0);
    // an archive's file name is not a project name: the import's is
    if (is_archive)
        name = label;
    // a repo's owner is its whole path after the host (subgroups)
    cstr    scheme      = strstr(us, "://");
    cstr    host_end    = scheme ? strchr(scheme + 3, '/') : null;
    if (!is_archive && host_end && host_end - us < sl)
        owner = mid(s, (num)(host_end - us) + 1,
                    sl - (num)(host_end - us) - 1);
    path    project_f   = (owner && len(owner)) ?
          f(path, "%o/checkout/%o/%o", a->root_path, owner, name)
        : f(path, "%o/checkout/%o",    a->root_path, name);
    make_dir(parent_dir(project_f));
    bool    debug       = false;
    string  config      = import_expand(a, conf);
    // a dependency may invoke windres or clang itself, with flags of its own
    // that our toolchain file never reaches. CPATH is how the target headers
    // still arrive, since clang reads it for every compile it runs
    env = env ? import_expand(a, env) : env; // {install} in env lines
    string  cenv        = (a->sysroot && platform_is_windows(a))
                        ? f(string, "CPATH=%o/include %o ", a->sysroot, env)
                        : env;
    // our clang finds the macOS sdk only through SDKROOT
    bool native_host = !a->platform || !len(a->platform) || cmp(a->platform, "native") == 0;
    if (a->isysroot && native_host)
        cenv = f(string, "SDKROOT=%o %o", a->isysroot, cenv);
    // macOS links the system libc++: its headers must be the sdk's
    string cxx_inc = string("");
#ifndef _WIN32
    // every import compiles with our clang and links with our lld
    bool our_cc = native_host && !a->sysroot;
#ifdef __APPLE__
    if (a->isysroot)
        cxx_inc = f(string, " -stdlib++-isystem %o/usr/include/c++/v1",
            a->isysroot);
#endif
    if (our_cc)
        // -Q: a compile-only step never uses the linker flag, and a
        // -Werror build (mbedtls) refuses an unused argument
        cenv = f(string, "CC='%o/bin/clang -fuse-ld=lld -Qunused-arguments' "
            "CXX='%o/bin/clang++ -fuse-ld=lld -Qunused-arguments%o' %o",
            a->install, a->install, cxx_inc, cenv);
#ifdef __APPLE__
    // cmake compiles .m and .mm by OBJC / OBJCXX, not CC / CXX
    if (our_cc)
        cenv = f(string, "OBJC='%o/bin/clang -fuse-ld=lld -Qunused-arguments' "
            "OBJCXX='%o/bin/clang++ -fuse-ld=lld -Qunused-arguments%o' %o",
            a->install, a->install, cxx_inc, cenv);
#endif
#else
    bool our_cc = false;
#endif
#ifdef _WIN32
    // autoconf probes the separator by asking sh, gets ':' and then
    // splits our ';' PATH on drive letters, so nothing is ever found.
    // it honours both of these from the environment; .exe is the other
    // half, since it searches PATH for a bare name
    // CPATH so a dependency's own compile finds our shims (pwd.h and
    // the rest of the posix surface); clang reads it for every compile
    // CPATH so a dependency's compile finds our shims. the posix.h
    // force-include is NOT here: it belongs to autotools alone, and
    // applied to every cmake build it broke them
    // PATH_SEPARATOR follows the SHELL. busybox's sh is native, so the
    // path configure sees is ';'-separated and autoconf's own probe
    // (which asks sh) would guess ':' and find nothing. .exe for the
    // same reason: it searches PATH for a bare name
    // llvm-rc preprocesses a .rc and wants the sdk's winresrc.h. it reads
    // INCLUDE, the way rc.exe does, and aether already located these
    string winc = string(alloc, 512);
    each(((aether)a)->sys_inc_paths, path, sp) {
        if (len(winc)) append(winc, ";");
        concat(winc, cast(string, sp));
    }
    // CPATH as well as INCLUDE: llvm-rc preprocesses with clang's own
    // preprocessor, and that reads CPATH rather than rc.exe's INCLUDE
    cenv = f(string, "PATH_SEPARATOR=';' ac_executable_extensions=.exe "
                     "INCLUDE='%o' CPATH='%o/include;%o' %o",
                     winc, a->install, winc, cenv);
#endif

    // serialize this dependency across concurrent silver builds. two processes both
    // entering checkout() for the same dep race on remove_dir(build_f)+cmake — one
    // wipes the build folder the other is mid-build in (missing .o.d, the spurious
    // "vulkan rebuild" failures) — and an interrupted build never writes silver-token,
    // so the next run rebuilds. an exclusive flock over the whole clone→build→install→
    // token means only one process touches a given checkout at a time; the rest block,
    // then read the fresh token and return cached. lock lives beside (not inside) the
    // build dir so remove_dir(build_f) can't delete it.
    make_dir(install);
    // a subgroup owner has slashes: the lock is one file
    string lock_owner = owner ? string(owner->chars) : null;
    if (lock_owner)
        for (char* c = (char*)lock_owner->chars; *c; c++)
            if (*c == '/') *c = '-';
    path lock_path = (owner && len(owner)) ?
          f(path, "%o/%o-%o.checkout-lock", install, lock_owner, name)
        : f(path, "%o/%o.checkout-lock",    install, name);
    // cloexec: an orphaned child must not keep the import locked
    int  lock_fd   = open(lock_path->chars, O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (lock_fd >= 0) flock(lock_fd, LOCK_EX);

    // checkout or symlink to src
    if (!dir_exists("%o", project_f)) {
        // built and installed elsewhere (the drive tree carries the
        // stamps, no checkouts): nothing to clone or build here
        if (!mod_sel) {
            path   stamp  = f(path, "%o/silver-token",
                import_build_dir(install, owner, name, a->name));
            string legacy = null;
            string key    = import_key(config, env, our_cc, cxx_inc,
                                       prebuild, &legacy);
            if (token_has(stamp, key) || token_has(stamp, legacy)) {
                if (lock_fd >= 0) { flock(lock_fd, LOCK_UN); (close)(lock_fd); }
                return;
            }
        }
        path src_path = f(path, "%o/%o", a->src_loc, name);
        path self_dir = a->module ? absolute(a->module) : null;
        // a module is never its own dependency (qemu imports qemu)
        bool is_self  = self_dir && strcmp(absolute(src_path)->chars, self_dir->chars) == 0;
        bool peer = mod_sel
            ? file_exists("%o/%o/%o.ag", src_path, mod_sel, mod_sel)
            : dir_exists("%o", src_path);
        if (peer && !is_self) {
            checkout_verify(a, label, "symlink", "symlink",
                f(command, "ln -s %o %o", src_path, project_f));
            project_f = src_path;
        } else {
            path diff_f = f(path, "%o/%o.diff", a->module_path, name);
            if (!is_archive || file_exists("%o", diff_f))
                validate(command_exists("git"), "git required for %o", name);
            if (is_archive) {
                cstr   sl   = strrchr(us, '/');
                path   idir = f(path, "%o/imports", install);
                make_dir(idir);
                path   arc  = f(path, "%o/%08llx-%s", idir,
                                (u64)(Au_hash((Au)uri) & 0xffffffff), sl ? sl + 1 : us);
                // no shell here, so the chain is ours: fetch beside the
                // name, rename on success, and make the dir in-process
                if (!file_exists("%o", arc)) {
                    path part = f(path, "%o.part", arc);
                    checkout_verify(a, label, "fetch", "fetch",
                        f(command, "curl -fL -o %o %o", part, uri));
                    verify(rename(part->chars, arc->chars) == 0,
                        "could not rename %o to %o", part, arc);
                }
                make_dir(project_f);
                checkout_verify(a, label, "unpack", "unpack",
                    f(command, "tar xf %o -C %o --strip-components=1 --no-same-owner",
                        arc, project_f));
            } else
            // shallow: only the pinned commit comes down, never the history
            if (!commit) {
                checkout_verify(a, label, "clone", "clone",
                    f(command, "git clone --progress --depth 1 %o %o",
                        uri, project_f));
            } else if (is_commit_hash(commit) && len(commit) == 40) {
                // one step per command: nothing interprets && here
                make_dir(project_f);
                checkout_verify(a, label, "clone", "init",
                    f(command, "git -C %o init -q", project_f));
                // origin stays (relative submodule urls resolve against
                // it); a re-run already has one, so add then fall to set
                if (checkout_exec(a, label, "clone",
                        f(command, "git -C %o remote add origin %o", project_f, uri)))
                    checkout_verify(a, label, "clone", "remote",
                        f(command, "git -C %o remote set-url origin %o", project_f, uri));
                checkout_verify(a, label, "clone", "fetch",
                    f(command, "git -C %o fetch --progress --depth 1 origin %o",
                        project_f, commit));
                checkout_verify(a, label, "checkout", "checkout",
                    f(command, "git -C %o checkout --detach FETCH_HEAD", project_f));
            } else if (is_commit_hash(commit)) {
                // a short hash cannot be fetched by want; take the history and check it out
                checkout_verify(a, label, "clone", "clone",
                    f(command, "git clone --progress %o %o", uri, project_f));
                checkout_verify(a, label, "checkout", "checkout",
                    f(command, "git -C %o checkout --detach %o", project_f, commit));
            } else {
                checkout_verify(a, label, "clone", "clone",
                    f(command,
                        "git clone --progress --depth 1 --branch %o --single-branch %o %o",
                        commit, uri, project_f));
            }

            // submodules before the diff and overlay: an overlay file
            // inside one (tls's tf-psa-crypto) blocks its clone
            if (dir_exists("%o/.git", project_f))
                checkout_verify(a, label, "submodule", "submodule",
                    f(command,
                      "git -C %o submodule update --init --recursive --depth 1 --progress",
                      project_f));

            // apply module-path diff if one exists (e.g. vulkan/MoltenVK.diff)
            if (file_exists("%o", diff_f))
                checkout_verify(a, label, "patch", "patch",
                    f(command, "git -C %o apply %o", project_f, diff_f));
        }
    }

    // A selected app owns its exports and its shared install.
    if (entry && mod_sel) {
        if (lock_fd >= 0) { flock(lock_fd, LOCK_UN); (close)(lock_fd); }
        path file = f(path, "%o/%o/%o.ag", project_f, mod_sel, mod_sel);
        validate(exists(file), "no Silver module at %o", file);
        *entry = hold(file);
        return;
    }

    // module-path overlay: <name>/ copies over, <name>.deleted goes.
    // every build: an overlay edit reaches a checkout made earlier
    struct stat link_st;
    bool linked_src = lstat(project_f->chars, &link_st) == 0 && S_ISLNK(link_st.st_mode);
    path local_src  = a->src_loc ? f(path, "%o/%o", a->src_loc, name) : null;
    bool own_tree   = !linked_src && !(local_src && strcmp(project_f->chars, local_src->chars) == 0);
    path overlay_f  = f(path, "%o/%o", a->module_path, name);
    bool has_overlay = own_tree && dir_exists("%o", overlay_f);
    if (own_tree) {
        if (has_overlay)
            checkout_verify(a, label, "overlay", "overlay",
                f(command, "cp -a %o/. %o/", overlay_f, project_f));
        path deleted_f = f(path, "%o/%o.deleted", a->module_path, name);
        if (file_exists("%o", deleted_f))
            checkout_verify(a, label, "overlay", "overlay",
                f(command, "cd %o && xargs -r rm -f < %o", project_f, deleted_f));
    }

    // we build to another folder, not inside the source, or checkout.
    // imports build ONCE to install/build — never per-config, never debug
    path build_f    = import_build_dir(install, owner, name, a->name);
    path rust_f     = f(path, "%o/Cargo.toml", project_f);
    path meson_f    = f(path, "%o/meson.build", project_f);
    // --uninstall: cmake's install_manifest.txt is the ledger of what this
    // dep put into install; walk it, then drop the build and the checkout
    if (a->uninstall) {
        path manifest = f(path, "%o/install_manifest.txt", build_f);
        int  removed  = 0;
        if (file_exists("%o", manifest)) {
            string txt = (string)load(manifest, typeid(string), null);
            char* ln = txt ? txt->chars : null;
            while (ln && *ln) {
                char* eol = strchr(ln, '\n');
                if (eol) *eol = 0;
                if (*ln && unlink(ln) == 0) removed++;
                ln = eol ? eol + 1 : null;
            }
        }
        struct stat lst;
        bool linked = lstat(project_f->chars, &lst) == 0 && S_ISLNK(lst.st_mode);
        exec(a->verbose, "rm -rf %o; rm -f %o", build_f, lock_path);
        if (linked) unlink(project_f->chars);
        else        exec(a->verbose, "rm -rf %o", project_f);
        print("[%o] uninstalled %o (%i installed files)", a->name, label, removed);
        if (lock_fd >= 0) close(lock_fd);
        return;
    }
    // an import may name its own source dir with -S: a project whose cmake
    // port is not at the root (mpg123 keeps one in ports/cmake) says so in
    // its config rather than silver guessing at layouts
    path cmake_src  = project_f;
    cstr s_flag     = strstr(config->chars, "-S ");
    if (s_flag && (s_flag == config->chars || s_flag[-1] == ' ')) {
        cstr v = s_flag + 3;
        while (*v == ' ') v++;
        cstr e = v;
        while (*e && *e != ' ') e++;
        if (e > v && (e - v) < 1024) {
            char buf[1024];
            memcpy(buf, v, (size_t)(e - v));
            buf[e - v] = 0;
            cmake_src = f(path, "%s", buf);
        }
    }
    path cmake_f    = f(path, "%o/CMakeLists.txt", cmake_src);
    string msel     = mod_sel ? mod_sel : name;
    path silver_f   = f(path, "%o/%o/%o.ag", project_f, msel, msel);
    path gn_f       = f(path, "%o/BUILD.gn", project_f);
    bool is_rust    = file_exists("%o", rust_f);
    // a checked-in configure is the entry (qemu wraps meson in one)
    bool is_meson   = file_exists("%o", meson_f) && !file_exists("%o/configure", project_f);
    bool is_cmake   = file_exists("%o", cmake_f);
    // > lines that run its own configure are its build (wolfssl's
    // cmake port lacks options its autotools have)
    bool own_conf   = false;
    if (prebuild)
        each(prebuild, string, cmd)
            if (strstr(cmd->chars, "./configure")
                    || strstr(cmd->chars, "./Configure")) own_conf = true;
    if (own_conf) { is_meson = false; is_cmake = false; }
    bool is_gn      = file_exists("%o", gn_f);
    bool is_silver  = file_exists("%o", silver_f);
    validate(!mod_sel || is_silver,
        "module selector %o: no silver module at %o", mod_sel, silver_f);
    // selector is part of the cache identity, not the checkout's
    if (mod_sel)
        config = f(string, "%o mod:%o", config, mod_sel);
    // env lines change the build too (LDFLAGS, PATH): part of the key
    string legacy_key = null;
    string cache_key  = import_key(config, env, our_cc, cxx_inc, prebuild,
                                   &legacy_key);
    path token = is_silver
        ? f(path, "%o/build/.%o-%o.silver-token", install,
            owner ? owner : string("git"), name)
        : f(path, "%o/silver-token", build_f);
    string product_key = is_silver && mod_sel
        ? ((owner && eq(owner, "ar-visions") && eq(name, "silver"))
            ? f(string, "silver-%o", mod_sel)
            : f(string, "%o-%o", owner, mod_sel))
        : null;
    path product_token = product_key
        ? f(path, "%o/build/%o.product", install, product_key)
        : null;
    bool product_current = !product_token ||
        (file_exists("%o", product_token) &&
         abi_current(install, product_token));

    // an overlay file newer than the token: build in place, no wipe
    bool overlay_fresh = false;
    if (has_overlay && file_exists("%o", token)) {
        i64   built = modified_time(token);
        array files = ls(overlay_f, null, true);
        each(files, path, p9)
            if (modified_time(p9) > built) { overlay_fresh = true; break; }
    }

    // the keys this checkout's build has served: kept past a wipe
    string old_keys = file_exists("%o", token)
                    ? (string)load(token, typeid(string), null) : null;
    if (file_exists("%o", token) &&
        product_current) {
        // a token from before > lines were keyed: taken, rewritten
        bool hit = token_has(token, cache_key);
        if (!hit && legacy_key != cache_key && token_has(token, legacy_key)) {
            token_add(token, cache_key, old_keys);
            hit = true;
        }
        if (hit) {
            if (overlay_fresh) {
                // > lines are the build of an import that has them
                if (prebuild && len(prebuild) && !is_cmake && !is_meson)
                    run_prebuild(a, label, prebuild, project_f, cenv);
                else
                    import_build(a, label, cenv, build_f, is_cmake, is_meson);
                token_add(token, cache_key, old_keys);
            }
            run_import_commands(a, label, postbuild,
                is_silver ? install : build_f);
            if (is_silver && mod_sel) {
                silver root = a;
                while (root->is_external)
                    root = (silver)root->is_external;
                path host = f(path, "%o/build/%o", install, mod_sel);
                if (file_exists("%o", host)) {
                    drop(root->url_product);
                    root->url_product = hold(host);
                }
            }
            if (lock_fd >= 0) { flock(lock_fd, LOCK_UN); (close)(lock_fd); }
            return; // cached / built / error, etc
        }
    }

    // the only reliable way of rebuilding on reconfig is to have a new
    // build-folder; a silver child manages its own build cache
    if (!is_silver) {
        remove_dir(build_f);
        make_dir(build_f);
    }

    // a clone stops at the top repo, so a dep that builds from its submodules
    // (mbedtls -> framework) configures against empty dirs. done here, not at
    // clone, so a checkout left incomplete by an earlier run repairs itself
    if (dir_exists("%o/.git", project_f) || file_exists("%o/.git", project_f))
        checkout_verify(a, label, "submodule", "submodule",
            f(command,
              "git -C %o submodule update --init --recursive --depth 1 --progress",
              project_f));

    // this is the only place we 'cd' anywhere, where there are serial shell commands
    // however we go right back to where we were after
    if (prebuild && len(prebuild))
        run_prebuild(a, label, prebuild, project_f, cenv);

    bool child_ok = true;
    if (is_cmake) { // build for cmake
        // externals always build Release — debug is for OUR code, not deps
        cstr build = "Release";
        // a device build names its own sdk; the host's would override the toolchain file
        bool   x_apple = a->sysroot && target_is_apple(a) && a->platform && cmp(a->platform, "native") != 0;
        string opt = x_apple ? f(string, "-DCMAKE_OSX_SYSROOT=%o", absolute(a->sysroot)) :
                     native_host && a->isysroot ?
                         f(string, "-DCMAKE_OSX_SYSROOT=%o", a->isysroot) : string("");

        // --config below is what picks Release under a multi-config generator
        // a device build hands cmake the target's toolchain; native is ""
        string x_cmake = device_cmake_toolchain(a);
        checkout_verify(a, label, "configure", "configure",
            f(command,
              "%o cmake -B %o -S %o %o%o -DCMAKE_INSTALL_PREFIX=%o -DCMAKE_BUILD_TYPE=%s %o",
              cenv, build_f, cmake_src, x_cmake, opt, install, build, config));

        import_build(a, label, cenv, build_f, true, false);
    } else if (is_meson) { // build for meson
        // externals always build release — debug is for OUR code
        cstr build = "release";

        string x_meson = device_meson_cross(a);
#ifdef _WIN32
        // we link with lld everywhere, and clang's lto path refuses
        // to run unless the linker is named outright
        cstr x_link = "-Dc_link_args=-fuse-ld=lld -Dcpp_link_args=-fuse-ld=lld ";
#else
        cstr x_link = "";
#endif
        checkout_verify(a, label, "setup", "setup",
            f(command, "%o meson setup %o %o --prefix=%o --libdir=lib --buildtype=%s %s%o%o",
              cenv, build_f, project_f, install, build, x_link, x_meson, config));

        import_build(a, label, cenv, build_f, false, true);
    } else if (is_gn) {
        // > lines are the build; gn only when there are none
        if (!(prebuild && len(prebuild))) {
            cstr is_debug = "false";
            checkout_verify(a, label, "configure", "gen",
                f(command, "gn gen %o --args='is_debug=%s is_official_build=true %o'",
                  build_f, is_debug, config));
            checkout_verify(a, label, "build", "ninja",
                f(command, "ninja -C %o -j8", build_f));
        }
    } else if (is_rust) {
        string x_rust = (a->platform && len(a->platform) && cmp(a->platform, "native") != 0) ?
            f(string, "--target %s ", platform_triple(a)) : string("");
        checkout_verify(a, label, "build", "rust",
            f(command,
              "cargo build --release %o--manifest-path %o/Cargo.toml --target-dir %o",
              x_rust, project_f, build_f));
        // cargo has no install step — stage artifacts into the prefix
        checkout_exec(a, label, "install",
            f(command, "cp -f %o/release/*.so %o/lib/ 2>/dev/null || true",
              build_f, install));
        checkout_exec(a, label, "install",
            f(command, "cp -f %o/release/*.a %o/lib/ 2>/dev/null || true",
              build_f, install));
        // emit the C header for the crate's extern "C" surface
        string cbg = f(string, "%o/bin/cbindgen", install);
        if (!file_exists("%o", cbg))
            cbg = command_exists("cbindgen") ? string("cbindgen") : null;
        if (cbg) {
            if (checkout_exec(a, label, "header",
                    f(command, "%o %o --output %o/include/%o.h",
                      cbg, project_f, install, name)) != 0)
                print("cbindgen failed for %o — rust import has no header", name);
        } else
            print("cbindgen not found — rust import %o builds without a header", name);
    } else if (is_silver) { // build for Au-type projects
        silver sf = silver(debug_type, a->debug_type, debugmember, a->debugmember, module, silver_f, breakpoint, a->breakpoint, release, a->release,
            clean, false, verbose, a->verbose, format, a->format, jobs, a->jobs, is_external, a->is_external ? a->is_external : a, is_child, a);
        validate(sf, "silver module compilation failed: %o", silver_f);
        // nest the imported module's node under THIS (its direct parent), keyed by the
        // child's source-file path → its node map; a->tree holds the reference so the
        // subtree survives the child's drop and the tree stays intact.
        if (sf->module_file && sf->tree) set(a->tree, (Au)sf->module_file, (Au)sf->tree);
        child_ok = !sf->error;
        // a CLI url run launches the selected module once the build lands
        if (mod_sel && child_ok) {
            silver root = a;
            while (root->is_external) root = (silver)root->is_external;
            drop(root->url_product);
            root->url_product = hold(f(path, "%o/build/%o", install, mod_sel));
        }
        drop(sf);
    } else {
        /// build for automake
        if (file_exists("%o/autogen.sh", project_f) ||
            file_exists("%o/configure.ac", project_f) ||
            file_exists("%o/configure", project_f) ||
            file_exists("%o/config", project_f)) {

            // a release archive ships configure ready; autogen is git's
            bool shipped = is_archive && file_exists("%o/configure", project_f);

            // fix common race condition with autotools. only when we are
            // the ones regenerating: a shipped configure needs no libtool
            // bootstrap, and asking for one fails where it is not installed
            if (!shipped && !file_exists("%o/ltmain.sh", project_f))
                checkout_verify(a, label, "configure", "libtoolize",
                    f(command, "libtoolize --install --copy --force"));
            // common preference on these repos
            if (!shipped && file_exists("%o/autogen.sh", project_f))
                checkout_verify(a, label, "configure", "autogen",
                    f(command, "(cd %o && bash autogen.sh)", project_f));

            // generate configuration scripts if available
            else if (!file_exists("%o/configure", project_f) && file_exists("%o/configure.ac", project_f)) {
                checkout_verify(a, label, "configure", "autoupdate",
                    f(command,
                      "autoupdate --verbose --force --output=%o/configure.ac %o/configure.ac",
                      project_f, project_f));
                checkout_verify(a, label, "configure", "autoreconf",
                    f(command, "autoreconf -i %o", project_f));
            }

            // prefer pre/generated script configure, fallback to config
            path configure = file_exists("%o/configure", project_f) ? f(path, "./configure") : f(path, "./config");

            // autotools names the target with --host, and takes the
            // compiler out of the environment
            string x_host = string("");
            if (a->platform && len(a->platform) && cmp(a->platform, "native") != 0) {
                symbol tri = platform_triple(a);
                path   tb  = f(path, "%s/platform/native/bin", SILVER);
                // a glibc board: its sysroot, our lld, its pkg-config
                bool   gnu = strstr(tri, "linux-gnu") && a->sysroot;
                path   pr  = f(path, "%s/platform/%o", SILVER, target_dir(a));
                bool   dro = target_is_android(a) && a->sysroot;
                // bionic's shared libc is in the api dir; name it first
                cstr   abi = strstr(tri, "x86_64") ? "x86_64-linux-android"
                                                   : "aarch64-linux-android";
                string xs  = gnu ? f(string,
                    " --sysroot=%o -fuse-ld=lld -Qunused-arguments", a->sysroot) :
                    dro ? f(string, " --sysroot=%o -fuse-ld=lld -Qunused-arguments"
                        " -L%o/usr/lib/%s/33", a->sysroot, a->sysroot, abi) :
                    target_is_apple(a) && a->sysroot ?
                        f(string, " -isysroot %o", a->sysroot) : string("");
                string xp  = gnu ? f(string,
                    "PKG_CONFIG_LIBDIR=%o/lib/pkgconfig:%o/usr/lib/%s/pkgconfig:"
                    "%o/usr/share/pkgconfig PKG_CONFIG_SYSROOT_DIR= ",
                    pr, a->sysroot, tri, a->sysroot) :
                    dro ? f(string, "LD=%o/ld.lld NM=%o/llvm-nm "
                        "STRIP=%o/llvm-strip ", tb, tb, tb) : string("");
                x_host = f(string, "--host=%s CC='%o/clang --target=%s%o' "
                                   "CXX='%o/clang++ --target=%s%o' AR=%o/llvm-ar "
                                   "RANLIB=%o/llvm-ranlib %o", tri, tb, tri, xs, tb, tri, xs,
                                   tb, tb, xp);
            }
#ifdef _WIN32
            // autoconf probes PATH for an extensionless name and finds
            // none of ours, so the toolchain is named outright here.
            // config.guess reads uname -s, gets Windows_NT and gives
            // up, so --build names it: plain windows, never mingw,
            // since that would switch packages onto mingw's flags
            if (!len(x_host)) {
                path tb = f(path, "%s/platform/native/bin", SILVER);
                // depmode comes out 'none' here, and automake's depfiles
                // step cannot bootstrap from that
                // mingw32, not a plain 'windows': every autotools project
                // selects its windows backend by matching *-mingw*, and
                // libusb silently took its POSIX one (poll.h) without it
                x_host  = f(string, "--build=x86_64-w64-mingw32 "
                                    "--disable-dependency-tracking "
                                    // MACROS are safe to hand over, where a
                                    // prototype is not: the crt's <time.h>
                                    // names no clock, and configure looks
                                    "CPPFLAGS='-DCLOCK_REALTIME=0 -DCLOCK_MONOTONIC=1' "
                                    // NO -include posix.h: autoconf probes a
                                    // function by declaring `char f();`, and
                                    // a real prototype in scope makes every
                                    // one of those fail to compile. the probe
                                    // only needs to LINK, which -lAu answers
                                    "LDFLAGS='-L%o/lib' LIBS='-lAu' "
                                    "CC=%o/clang.exe CXX=%o/clang++.exe "
                                    "AR=%o/llvm-ar.exe RANLIB=%o/llvm-ranlib.exe "
                                    // libtool configures its RC tag only when
                                    // it finds a resource compiler; without
                                    // one it reports 'unknown tag RC'
                                    "RC=%o/llvm-windres.exe "
                                    "LD=%o/lld-link.exe ",
                                    install, tb, tb, tb, tb, tb, tb);
            }
#endif
            if (!own_conf && file_exists("%o/%o", project_f, configure)) {
                checkout_verify(a, label, "configure", "configure",
                    f(command, "(cd %o && %o %o%s --prefix=%o %o%o)",
                      project_f, cenv, configure,
                      debug ? " --enable-debug" : "",
                      install, x_host, config));
            }
        }

        path Makefile = f(path, "%o/Makefile", project_f);
        // `>` lines are the whole build when given (linux: no make install)
        if (file_exists("%o", Makefile) && !(prebuild && len(prebuild)))
            checkout_verify(a, label, "build", "make",
                // in-tree objects from an older configure are stale
                f(command, "(cd %o && %o make clean >/dev/null; %o make PREFIX=%o -j16 install)",
                  project_f, cenv, cenv, install));
    }

    run_import_commands(a, label, postbuild,
        is_silver ? install : build_f);

    // a failed silver child must not cache as built
    if (!is_silver || child_ok)
        token_add(token, cache_key, old_keys);
    if (lock_fd >= 0) { flock(lock_fd, LOCK_UN); (close)(lock_fd); }
}

static bool is_core_module(symbol name) {
    return file_exists("%s/src/%s.c", SILVER, name);
}

// the project's own suppressions, the same set the native compile line uses
static symbol core_warn =
    "-Wno-write-strings -Wno-incompatible-function-pointer-types "
    "-Wno-compare-distinct-pointer-types -Wno-deprecated-declarations "
    "-Wno-shift-op-parentheses -Wno-covered-switch-default "
    "-Wno-nullability-completeness -Wno-expansion-to-defined";


// the target triple for a platform name. with the device's own sysroot in
// hand, llvm cross-compiles here — nothing is emulated and no image is built
// a sysroot and everything linked against it belong to the DEVICE, not to
// its architecture: two machines can share a triple and share nothing else.
// platform names only the triple, so it is the fallback when none is given
static string target_dir(silver a) {
    return (a->device && len(a->device)) ? a->device : a->platform;
}

// windows is a mingw sysroot, so it is shaped like every other target
static bool platform_is_windows(silver a) {
    cstr p = a->platform ? a->platform->chars : "";
    // an empty or 'native' platform means the HOST. testing only the
    // string left every native windows build on the elf branch: no
    // /IMPLIB, no crt names, and a soname flag that means nothing here
    if (!*p || strcmp(p, "native") == 0) {
#ifdef _WIN32
        return true;
#else
        return false;
#endif
    }
    return strstr(p, "windows") != NULL;
}

// bionic, not glibc: neither a linux nor an apple target, though it is ELF
static bool target_is_android(silver a) {
    cstr p = a->platform ? a->platform->chars : "";
    return strstr(p, "android") != NULL;
}

// a phone ships the app inside a signed package with its own host
static bool target_is_mobile(silver a) {
    cstr p = a->platform ? a->platform->chars : "";
    return strstr(p, "ios") != NULL || strstr(p, "android") != NULL;
}


string compile_implements(silver a, array files, string cflags) {
    path   install = a->install;
    string objs    = string();
#ifdef __APPLE__
    // _DARWIN_C_SOURCE: an import's _XOPEN_SOURCE would hide u_char
    cstr sysroot_flag = a->sysroot ? "-D_DARWIN_C_SOURCE" :
        ((string)f(string, "-isysroot \"%o\" -D_DARWIN_C_SOURCE", a->isysroot))->chars;
#else
    cstr   sysroot_flag = "";
#endif
#ifdef _WIN32
    // the dynamic crt every dependency here is built against. left to
    // itself a .cc object takes /MT, and /failifmismatch rejects it.
    // this names the crt for the headers AND the defaultlib directives
    // NONSTDC_NAMES=0: posix.h declares mkdir/getcwd/off_t with posix
    // signatures, and the crt's own differ. a .cc includes <import>
    // first, so the header's guard is too late -- it belongs here
    cstr   crt_flag = "-fms-runtime-lib=dll -D_CRT_DECLARE_NONSTDC_NAMES=0";
#else
    cstr   crt_flag = "";
#endif
    each(files, path, i) {
        string ext      = ext(i);
        if (eq(ext, "rs")) {
            // self-contained staticlib: no rust std linkage on our side
            string a_name = f(string, "%o/lib%o_rs.a", a->build_dir, stem(i));
            verify(exec(a->verbose, "rustc --crate-type=staticlib %s -O %o -o %o",
                a->debug ? "-g" : "", i, a_name) == 0,
                "failed to compile %o (rustc required)", i);
            if (len(objs)) append(objs, " ");
            concat(objs, a_name);
            continue;
        }
        // tagged like the module's own objects: a debug product's map points here
        string i_name   = f(string, "%o/%o%s.o", a->build_dir, filename(i), silver_build_tag(a));
        bool   is_cpp   = is_cpp_source_ext(a, ext);
        cstr   compiler = is_cpp ? "clang++" : "clang";
        cstr   std_flag = is_cpp ? "-std=c++17" : "-std=c11";
        cstr   lang_flag = source_lang_flag(a, ext);
        string st       = stem(i);
        // a module's own implementation source OWNS its symbols. without this
        // the header's default makes them dllimport and the module imports
        // what it defines itself -- lld warns LNK4217 on every one
#ifdef _WIN32
        string own_link = f(string, "-DAU_LINK_%o=__attribute__((dllexport))", st);
#else
        string own_link = string("");
#endif
        au_exec_prefix(cstring(a->name)); // this compile belongs to US
        path tool_root = a->base_install ? a->base_install : install;
        string base_inc = a->base_install ?
            f(string, " -I%o/include -I%o/include/Au", a->base_install, a->base_install) : string("");
        string cmd = f(string, "%o/bin/%s %s %s %s %s %o %o %s -w -c %o -o %o -I%o/include/%o -I%o/include -I%o/include/Au%o",
            tool_root, compiler, std_flag, lang_flag, sysroot_flag, crt_flag, own_link, cflags, a->debug ? "-g" : "-O2", i, i_name, install, st, install, install, base_inc);
        if (a->verbose) print("[%o] %o", a->name, cmd);
        verify(exec(a->verbose, "%o", cmd) == 0, "failed to compile %o", i);
        au_exec_prefix(null);
        if (len(objs)) append(objs, " ");
        concat(objs, i_name);
    }
    return objs;
}

static void deploy_resources(path src, path dst);

static void symlink_resources(path src, path dst) {
    DIR *dir = opendir(src->chars);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;
        path s = form(path, "%o/%s", src, entry->d_name);
        path d = form(path, "%o/%s", dst, entry->d_name);
        path abs_s = absolute(s);
        if (entry->d_type == DT_DIR) {
            make_dir(d);
            symlink_resources(s, d);
        } else {
            // a link already on this source is left alone
            char cur[4096];
            ssize_t cn = readlink(d->chars, cur, sizeof(cur) - 1);
            if (cn > 0 && (size_t)cn == strlen(abs_s->chars) &&
                memcmp(cur, abs_s->chars, (size_t)cn) == 0) continue;
            // a running app reads these: swap the link in place, no gap
            path tmp = form(path, "%o.link", d);
            unlink(tmp->chars);
            if (symlink(abs_s->chars, tmp->chars) == 0)
                rename(tmp->chars, d->chars);
        }
    }
    closedir(dir);
}


// build with optional bc path; if no bc path we use the project file system
// walk a module's dependency tree (key = source path, value = that source's node map)
// and collect every transitive source path into `out`, de-duped via `seen`. the tree is
// the authoritative structure; flattening it here yields a COMPLETE source list (unlike
// the old flat per-module shortcut, which missed transitive deps).
// a cached module's dependency tree, read back from its .source
static void silver_tree_from_source(silver a) {
    if (!a->tree || !a->source_path) return;
    if (!file_exists("%o", a->source_path)) return;
    FILE *sf = fopen(a->source_path->chars, "r");
    if (!sf) return;
    char buf[4096];
    while (fgets(buf, sizeof(buf), sf)) {
        buf[strcspn(buf, "\n")] = '\0';
        if (!*buf) continue;
        path p = path(buf);
        if (!get(a->tree, (Au)p)) set(a->tree, (Au)p, (Au)map(hsize, 8));
        if (!is_ag(buf)) continue;
        path dir = parent_dir(p);
        if (compare(stem(p), path_filename(dir)) != 0) continue;
        if (!internal_source(a, p)) {
            // A cached import skips its own imports' builds.
            if (compare(dir, a->module_path) != 0 &&
                    !module_folder(parent_dir(dir)))
                collect_resource_dirs(resource_owner(a)->resources, dir);
            continue;
        }
        array resources = array(4);
        collect_resource_dirs(resources, dir);
        path share = f(path, "%o/share/%o", a->install, internal_name(a, dir));
        link_resource_dirs(share, dir, resources);
    }
    fclose(sf);
}

static void silver_collect_tree(map tree, array out, map seen) {
    if (!tree || !len(tree)) return;
    pairs(tree, i) {
        path p = (path)i->key;
        if (p && !get(seen, (Au)p)) {
            set(seen, (Au)p, (Au)_bool(true));
            push(out, (Au)p);
        }
        if (i->value && instance_of((Au)i->value, typeid(map)))
            silver_collect_tree((map)i->value, out, seen);
    }
}

// the late entry's name: one per module, so a lookup through a
// library's dependencies never finds another module's
static string late_entry_name(silver a) {
    string n = f(string, "silver_late_entry_%o", a->name);
    for (char* c = (char*)n->chars; *c; c++)
        if (!isalnum((unsigned char)*c)) *c = '_';
    return n;
}

// a library's module ctor runs before the rest of its .so's
// ctors; this ctor object, linked last, runs its tests after
static string late_object(silver a, path install) {
    string sym = ((aether)a)->late_symbol;
    if (!a->is_library || !sym) return string("");
    path src = f(path, "%o/%o-late.c", a->build_dir, a->name);
    path obj = f(path, "%o/%o-late.o", a->build_dir, a->name);
    // a runner that dlopens it calls the entry after the load
    // returns: work in a ctor holds the loader lock, and a
    // thread that loads a library (getaddrinfo) waits forever
    save(src, (Au)f(string,
        "#include <stdlib.h>\n"
        "extern void %o(void);\n"
        "#ifdef _WIN32\n__declspec(dllexport)\n#endif\n"
        "void %o(void) { %o(); }\n"
        "__attribute__((constructor)) static void silver_late(void) {\n"
        "    if (!getenv(\"SILVER_LATE_DEFER\")) %o();\n"
        "}\n",
        sym, late_entry_name(a), sym, sym), null);
#ifdef __APPLE__
    // without the sdk the object names the running os and ld warns
    cstr sdk = ((string)f(string, "-isysroot \"%o\"", a->isysroot))->chars;
#else
    cstr sdk = "";
#endif
#ifdef _WIN32
    // pic has no meaning on PE, and clang rejects the flag there
    cstr pic = "";
#else
    cstr pic = "-fPIC";
#endif
    verify(exec(a->verbose, "%o/bin/clang %s %s -c %o -o %o", install, sdk, pic, src, obj) == 0,
        "late object failed for %o", a->name);
    return (string)obj;
}

// stem() cuts at the FIRST dot, and a module name can carry two of
// them -- silver-random.RandomExtra.dll -- so an import library named
// from it came out silver-random.lib. this drops only the LAST
static string drop_ext(path p) {
    string fn = cast(string, path_filename(p));
    string e  = ext(p);
    if (!e || !len(e)) return fn;
    return mid(fn, 0, len(fn) - len(e) - 1);
}

// a dll is never linked against directly: a consumer takes its import
// library, and looks for it beside the .product it was handed. that
// name needs the same link the product itself got, or a hashed build
// (silver-fcfg-6d9b52.dll) leaves silver-fcfg.lib missing
static void link_import_lib(silver a) {
#ifdef _WIN32
    if (!a->is_library || !a->product || !a->product_link) return;
    // absolute on BOTH: a->product is absolute(product_link), so the
    // two spell the SAME file differently -- comparing the raw strings
    // missed that and the unlink below ate the real import library
    path real_il = absolute(f(path, "%o/%o%s", parent_dir(a->product),
                     drop_ext(a->product), lib_static));
    path link_il = absolute(f(path, "%o/%o%s", parent_dir(a->product_link),
                     drop_ext(a->product_link), lib_static));
    if (!file_exists("%o", real_il)) return;
    // NEVER unlink here. absolute() normalizes separators, so these two
    // can name the same file in different spellings -- and the unlink
    // that used to stand here deleted the import library it was meant
    // to publish. only fill the name in when nothing holds it
    if (file_exists("%o", link_il)) return;
    create_symlink(real_il, link_il);
#else
    (void)a;
#endif
}

static bool has_cpp_sources(silver a) {
    if (a->import_objects && len(a->import_objects)) return true;
    each(a->implements, path, src)
        if (is_cpp_source_ext(a, ext(src))) return true;
    pairs(a->internal_modules, child)
        if (has_cpp_sources((silver)child->value)) return true;
    return false;
}

static void append_objects(silver a, string inputs) {
    each(a->import_objects, path, cpp)
        concat(inputs, f(string, " %o", cpp));
    pairs(a->internal_modules, child) {
        silver mod = (silver)child->value;
        concat(inputs, f(string, " %o", mod->internal_inputs));
    }
}

static void internal_objects(silver a, path obj, string cores,
        string native) {
    a->internal_inputs = hold(f(string, "%o%o %o", obj, cores, native));
    a->product = hold(obj);
    set(a->tree, (Au)a->module_file, (Au)map(hsize, 8));
    each(a->implements, path, p)
        set(a->tree, (Au)p, (Au)map(hsize, 8));
    each(a->artifacts, path, p) {
        if (!get(a->tree, (Au)p) && is_ag(p->chars))
            set(a->tree, (Au)p, (Au)map(hsize, 8));
    }
    deploy_module_resources(a);
}

none silver_build_product(silver a) {
    path ll = null, bc = null;
    bool emit_ok = emit(a, (ARef)&ll, (ARef)&bc);
    verify(emit_ok, "compilation failed");
    verify(bc != null, "compilation failed");

    //bool   is_debug   = a->debug;
    int    error_code = 0;
    path   install    = a->install;
    //string name       = stem(bc);
    path   cwd        = path_cwd();
    string libs       = string("");
    array  lib_paths  = array();

    // the extension names are in the product id (libsilver-random.RandomExtra)
    string ext_tag = silver_ext_tag(a);
    // a product is named for the machine it will RUN on, not for this one
    symbol t_pre = lib_pre, t_lib = lib_ext, t_app = app_ext;
    if (a->platform && len(a->platform)) {
        cstr pl = a->platform->chars;
        if (strstr(pl, "windows"))    { t_pre = "";    t_lib = ".dll";   t_app = ".exe"; }
        else if (strstr(pl, "macos") || strstr(pl, "ios"))
                                      { t_pre = "lib"; t_lib = ".dylib"; t_app = ""; }
        else if (cmp(a->platform, "native") != 0)
                                      { t_pre = "lib"; t_lib = ".so";    t_app = ""; }
    }
    string product_name = a->is_library
        ? silver_install_name(a) : a->name;
    path product    = f(path, "%o/%s%o%s%o%s%o%s%s",
        a->build_dir, a->is_library ? t_pre : "", product_name,
        "", ext_tag,
        len(a->defs_hash) ? "-" : "",
        a->defs_hash,
        silver_build_tag(a),
        a->is_library ? t_lib : t_app);
    
    if (a->product) drop(a->product);

    if (!a->internal_owner) a->product = hold(product);
    // a live app is a library with a host: it ships
    verify(!(a->release && a->is_library && !((aether)a)->is_live && !a->is_external),
        "--release is for apps: %o is a library", a->name);
    collect_mm_frameworks(a, a->implements);

    string cflags  = a->asan ? string("-fsanitize=address -shared-libasan") : string("");
    string ccflags = string(cflags->chars);
    if (a->internal_owner && len(a->implements)) {
        path inc = f(path, "%o/include", a->build_dir);
        make_dir(inc);
        concat(ccflags, f(string, " -I%o/%o -I%o", inc, a->name, inc));
    }
    if (a->include_paths) {
        each(a->include_paths, string, inc) {
            if (len(ccflags)) append(ccflags, " ");
            if (!starts_with(inc, "-I"))
                append(ccflags, "-I");
            concat(ccflags, inc);
        }
    }
    if (a->internal_owner && !platform_is_windows(a))
        append(ccflags, " -fvisibility=hidden");
    // consumer defines apply to native compiles, same as header parse
    each(a->imports, import, im) {
        for (item it = im->define_map ? im->define_map->first : null; it; it = it->next) {
            if (len(ccflags)) append(ccflags, " ");
            if (isa(it->value) == typeid(bool))
                concat(ccflags, f(string, "-D%o", it->key));
            else
                concat(ccflags, f(string, "-D%o=%o", it->key, it->value));
        }
    }

    // add imported Silver module source directories for C header resolution
    each(a->imports, import, im) {
        if (im->is_au_rt && im->module_source) {
            path dir = parent_dir(im->module_source);
            if (dir) {
                if (len(ccflags)) append(ccflags, " ");
                append(ccflags, "-I");
                string sdir = cast(string, dir);
                concat(ccflags, sdir);
            }
        }
    }

    if (len(a->implements))
        write_header(a);

    // compile implementation in c/cc, and select for linking
    // create libs, and describe in reverse order from import
    pairs(a->libs, i) {
        string name = (string)i->key;
        push(lib_paths, (Au)name);
    }

    array rlibs = reverse(lib_paths);
    each(rlibs, string, lib_name) {
        if (file_exists("%o", lib_name)) {
            string use = lib_name;
#ifdef _WIN32
            // a .product points at the module's dll, and a dll cannot be
            // linked against directly here -- its import lib is what we need
            path   lp   = path(lib_name->chars);
            string pext = ext(lp);
            if (pext && (cmp(pext, "product") == 0 || cmp(pext, "dll") == 0)) {
                path il = f(path, "%o/%o%s", parent_dir(lp), drop_ext(lp), lib_static);
                verify(file_exists("%o", il),
                    "no import library for %o (expected %o)", lib_name, il);
                use = cast(string, il);
            }
#endif
            if (len(libs)) append(libs, " ");
            concat(libs, use);
            continue;
        }
        string rl = resolve_versioned_lib(a, lib_name);
        if (!rl) continue;              // no counterpart on this platform
        if (len(libs)) append(libs, " ");
        concat(libs, f(string, "-l%o", rl));
    }
    // the link is far below; nothing in between may free this
    hold(libs);

    // platform dispatch: a device serves its own sysroot, and llvm is already
    // a cross compiler, so the whole lowering runs HERE
    if (a->platform && len(a->platform) && cmp(a->platform, "native") != 0) {
        verify(a->sysroot && is_dir(a->sysroot),
            "platform '%o' has no sysroot at %o — name a device with -d, or give "
            "it a fetch: line", a->platform, a->sysroot);
        symbol triple = platform_triple(a);
        string tools = f(string, "%s/platform/native/bin", SILVER);
        // -target/--sysroot for clang, -mtriple for llc
        // debian keeps arch headers at /usr/include/<triple>; clang does not
        // add that itself for a cross sysroot, and <linux/types.h> needs it.
        // mingw carries one flat include tree, so it names no such path
        bool   win      = platform_is_windows(a);
        bool   apple    = target_is_apple(a);
        bool   android  = target_is_android(a);
        string arch_inc = apple ? string("-D_DARWIN_C_SOURCE ") :
            android ? string("-fPIC ") : win ? string("") :
            f(string, "-isystem %o/usr/include/%s ", a->sysroot, triple);
        // an apple sysroot is an sdk, which clang takes as -isysroot
        string tgt   =
            f(string, "-target %s %s%o %o%s",
              triple, apple ? "-isysroot " : "--sysroot=", a->sysroot, arch_inc, platform_abi_clang(a));
        string mtri  = f(string, "-mtriple=%s %s", triple, platform_abi_llc(a));
        // our lld cross-links; the system ld only knows the host arch
        string ldld  =
            f(string, "-fuse-ld=lld -B%o %s", tools, platform_abi_link(a));
        print("[%o] cross-compiling %s against %o", a->name, triple, a->sysroot);

        // llc: .ll -> .o
        // aim codegen at the device HERE: this is the instance that emits,
        // and its modules and machines outlive whatever init did
        set_target((aether)a, triple);
        // every core emits its own object; an external llc sees only core 0
        path   x_obj = f(path, "%o/%o%s.o", a->build_dir, a->name, silver_build_tag(a));
        verify(emit_object(a, x_obj), ".o emission failed (platform: %o)", a->platform);
        string x_core = core_objects(a, x_obj);


        if (len(a->implements))
            write_header(a);

        // compile the module's own .c/.cc/.mm implementations
        string objs = string();
        each(a->implements, path, i) {
            string ext      = ext(i);
            if (eq(ext, "rs")) {
                string a_name = f(string, "%o/lib%o_rs.a", a->build_dir, stem(i));
                verify(exec(a->verbose, "rustc --crate-type=staticlib %s -O %o -o %o",
                    a->debug ? "-g" : "", i, a_name) == 0,
                    "failed to compile %o (rustc required; platform: %o)", i, a->platform);
                if (len(objs)) append(objs, " ");
                concat(objs, a_name);
                continue;
            }
            string i_name   = f(string, "%o/%o%s.o", a->build_dir, filename(i), silver_build_tag(a));
            bool   is_cpp   = is_cpp_source_ext(a, ext);
            cstr   compiler = is_cpp ? "clang++" : "clang";
            cstr   std_flag = is_cpp ? "-std=c++17" : "-std=c11";
            // the device sdk's libc++ headers match the libc++ it ships;
            // clang's newer ones name symbols the device lacks
            string cxx_abi  = !is_cpp ? string("") : (apple || android) ?
                f(string, "-nostdinc++ -isystem %o/usr/include/c++/v1 ", a->sysroot) :
                string(platform_abi_cxx(a));
            cstr   lang_flag = source_lang_flag(a, ext);
            string st       = stem(i);
            // same suppressions the native line uses: a device build compiles the
            // SAME sources, and without them vendored headers (vk_mem_alloc.h)
            // bury the output in -Wnullability-completeness
            verify(exec(a->verbose, "%o/%s %o%s %o%s %s %o %s -c %o -o %o -I%o/include/%o -I%o/include -I%o/include/Au -I%s/platform/%o/include",
                tools, compiler, tgt, std_flag, cxx_abi, lang_flag, core_warn, ccflags, a->debug ? "-g" : "-O2", i, i_name, install, st, install, install, SILVER, target_dir(a)) == 0,
                "failed to compile %o (platform: %o)", i, a->platform);
            if (len(objs)) append(objs, " ");
            concat(objs, i_name);
        }

        append_objects(a, objs);
        if (a->internal_owner) {
            internal_objects(a, x_obj, x_core, objs);
            return;
        }

        // windows resolves every symbol at link time, so the runtime must
        // exist for this device before the module can link against it
        // import libraries are named outright; no -L search has to find them
        string core_lib = string(alloc, 512);
        if (win && !ensure_core_runtime(a, install, triple, tgt, ldld, tools, core_lib)) {
            print("[%o] could not build the Au runtime for %s", a->name, triple);
            a->error = true;
            return;
        }
        // no device carries silver's runtime: build it beside the sysroot
        if (apple && !ensure_apple_runtime(a, triple, tgt, tools, core_lib)) {
            print("[%o] could not build the Au runtime for %s", a->name, triple);
            a->error = true;
            return;
        }
        if (android && !ensure_android_runtime(a, triple, tgt, ldld, tools, core_lib)) {
            print("[%o] could not build the Au runtime for %s", a->name, triple);
            a->error = true;
            return;
        }
        bool linux_x = !win && !apple && !android;
        if (linux_x && !ensure_linux_runtime(a, triple, tgt, ldld, tools, core_lib)) {
            print("[%o] could not build the Au runtime for %s", a->name, triple);
            a->error = true;
            return;
        }

        // use clang++ when C++ objects are present
        bool has_cpp_d = has_cpp_sources(a);
        cstr linker_d  = has_cpp_d ? "clang++" : "clang";
        // a glibc sysroot brings libstdc++, as its cmake imports use
        string cpp_libs_d = string(has_cpp_d && !linux_x ? "-stdlib=libc++" : "");
        // the device sdk is already named in tgt; the host's must not follow it
        string isysroot = (a->isysroot && !apple) ? f(string, "-isysroot %o ", a->isysroot) : string("");
        string fw_flags_d = string("");
        if (target_is_apple(a) && a->frameworks) {
            pairs(a->frameworks, fw_i) {
                if (len(fw_flags_d)) append(fw_flags_d, " ");
                concat(fw_flags_d, f(string, "-framework %o", (string)fw_i->key));
            }
        }
        // both are ELF-only: a PE resolves dlls by exe dir and PATH, and it
        // binds its own symbols first without being told to
        // $ORIGIN/../lib: a packaged /opt/<app>/bin finds its bundled lib/
        // android resolves sonames from the package's own lib dir: no rpath
        string rpaths = win || android ? string("") : apple ?
            f(string, "-Wl,-rpath,@loader_path -Wl,-rpath,@executable_path/Frameworks -Wl,-rpath,%s/platform/%o/lib ", SILVER, target_dir(a)) :
            linux_x ? string("-Wl,-rpath,'$ORIGIN' -Wl,-rpath,'$ORIGIN/../lib' ") :
            f(string, "-Wl,-rpath,%o -Wl,-rpath,%o/lib -Wl,-rpath,'$ORIGIN' -Wl,-rpath,'$ORIGIN/../lib' ", a->build_dir, install);
        // a library carries its leaf as soname: consumers record that, not
        // the absolute build path, and resolve by rpath
        // this path linked without /IMPLIB or the crt names, so an
        // extension module (silver-random.RandomExtra) produced a dll
        // its consumers had no import library for
        string win_lib = win ? f(string, "-shared -fms-runtime-lib=dll%s -Wl,/IMPLIB:%o/%o%s",
            crt_libs, parent_dir(a->product), drop_ext(a->product),
            lib_static) : string("");
        string shared_d = a->is_library
            ? (win ? win_lib : apple ? string("-dynamiclib") :
               f(string, "-shared -Wl,-soname,%o", path_filename(a->product)))
            : (win ? f(string, "-fms-runtime-lib=dll%s", crt_libs) : string(""));
        if (!win && !android && !linux_x && a->base_install)
            concat(rpaths, f(string, "-L%o/lib -Wl,-rpath,%o/lib ",
                a->base_install, a->base_install));
        cstr   bsym   = (a->is_library && !win && !apple) ? "-Wl,-Bsymbolic" : "";
        // the host's install/lib is the wrong platform for a phone
        // a linux board links its own prefix, where its imports went
        path   link_inst = apple || android ? (path)f(path, "%o/usr", a->sysroot) :
                           linux_x ? (path)f(path, "%s/platform/%o", SILVER, target_dir(a)) :
                           install;
        string x_link = f(string, "%o/%s %o%o%s %s %s %o %o/%o%s.o%o %o %o-o %o -L%o -L%o/lib %o%o %o %o %o",
            tools, linker_d, tgt, ldld,
            shared_d->chars, a->debug ? "-g" : "",
            bsym,
            isysroot, a->build_dir, a->name, silver_build_tag(a), x_core, objs, core_lib,
            a->product,
            a->build_dir,
            link_inst, rpaths, libs, cflags, fw_flags_d, cpp_libs_d);
        if (a->verbose) print("[%o] %o", a->name, x_link);
        verify(exec(a->verbose, "%o", x_link) == 0,
            "link failed (platform: %o)", a->platform);

        // --release --test artifacts are never recorded as the product:
        // the next plain --release must not inherit a test-carrying binary
        if (!(a->release && a->test)) {
            unlink(a->product_link->chars);
            verify(create_symlink(a->product, a->product_link),
                "could not create product symlink from %o -> %o", a->product_link, a->product);
            abi_write(a->install, a->product_link);
            deps_write(a);
            link_import_lib(a);
        }

    } else {

    // worker cores emit their own objects alongside core 0's. the build tag
    // keeps a debug build's objects apart from a release build's: a mach-o
    // debug map points lldb at these files, and a release build rewriting
    // them leaves the debug product with no line info at all
    path   obj_path  = f(path, "%o/%o%s.o", a->build_dir, a->name, silver_build_tag(a));
    verify(emit_object(a, obj_path), ".o emission failed");
    string core_objs = core_objects(a, obj_path);


    // build compile-only flags
    string objs = compile_implements(a, a->implements, ccflags);
    append_objects(a, objs);
    if (a->internal_owner) {
        internal_objects(a, obj_path, core_objs, objs);
        return;
    }

    bool has_cpp = has_cpp_sources(a);
    cstr linker   = has_cpp ? "clang++" : "clang";
#ifdef __APPLE__
    cstr cpp_pre = has_cpp ? ((string)f(string,
        "-nostdlib++ -L\"%o/usr/lib\" -lc++ -lc++abi", a->isysroot))->chars : "";
#else
    cstr cpp_pre   = "";
#ifdef _WIN32
    // mingw carries libc++, and clang will not reach for it unnamed
    cstr cpp_post  = has_cpp ? "-stdlib=libc++" : "";
#else
    cstr cpp_post  = has_cpp ? "-lstdc++" : "";
#endif
#endif
    string isysroot = a->isysroot ? f(string, "-isysroot %o ", a->isysroot) : string("");
    string fw_flags = string("");
    if (target_is_apple(a) && a->frameworks) {
        pairs(a->frameworks, fw_i) {
            if (len(fw_flags)) append(fw_flags, " ");
            concat(fw_flags, f(string, "-framework %o", (string)fw_i->key));
        }
    }
#ifndef __linux__
    if (a->is_library) unlink(a->product->chars);
#endif

    // windows: no rpath — a dll resolves by exe dir + PATH. link.rsp is the
    // system-lib set bootstrap wrote; mingw needs no crt named by hand
#ifdef _WIN32
    string plat_link = f(string,
        "@%o/link.rsp -fuse-ld=lld -rtlib=compiler-rt -unwindlib=libunwind",
        a->build_dir);
#else
    string plat_link = f(string, "-Wl,-rpath,%o -Wl,-rpath,%o/lib -Wl,-rpath,'$ORIGIN' -Wl,-rpath,'$ORIGIN/../lib'", a->build_dir, install);
    if (a->base_install)
        plat_link = f(string, "%o -L%o/lib -Wl,-rpath,%o/lib",
            plat_link, a->base_install, a->base_install);
#ifdef __linux__
    // our lld: orbiter-os carries no system ld
    plat_link = f(string, "-fuse-ld=lld %o", plat_link);
#endif
#endif

    // windows: link to a fresh temp, then atomically replace the product.
    // the linker deletes its output before writing it, and a scanner mid-scan
    // on the live dll makes that delete fail ("unable to remove file"). a temp
    // has nothing to remove, and au_replace_file rides out the scan window.
#ifdef _WIN32
    // a temp DIR, not a temp NAME: the import lib records the output's
    // basename as the dll to load, so `<product>.new<pid>` made every
    // consumer import a name that never exists after the rename
    // per PRODUCT, not just per process: concurrent module links shared
    // one directory, and the first to finish rmdir'd it mid-link
    path link_dir = f(path, "%o/.link%i-%o", parent_dir(a->product),
        (i32)getpid(), stem(a->product));
    make_dir(link_dir);
    path link_out = f(path, "%o/%o", link_dir, path_filename(a->product));
#elif defined(__linux__)
    // Live hosts must see a complete product while linking.
    path link_out = f(path, "%o.new%i", a->product, (i32)getpid());
#else
    path link_out = a->product;
#endif
    // install/lib BEFORE build_dir: linking an exe leaves an import library
    // beside it named for the exe, and silver.exe's shadows the silver
    // MODULE's -lsilver. module libs of our own are passed by full path, so
    // only the core modules resolve through -l, and those live in install/lib
    // a library carries its leaf as soname: consumers record that, not the
    // absolute build path, and resolve by rpath
#ifdef __linux__
    string shared_n = a->is_library ?
        f(string, "%s -Wl,-soname,%o", shared, path_filename(a->product)) : string("");
#elif defined(_WIN32)
    // lld names the import lib after the OUTPUT, and ours is a temp
    // (<product>.new<pid>), so it landed as <name>.dll.lib and the
    // rename only fixed the dll. name it for the product instead.
    // the crt must match what the objects were compiled against
    // the pdb follows the OUTPUT, and ours is a temp directory that is
    // removed after the move -- so every module linked without symbols.
    // name it for the product and it lands beside the dll, as expected
    string pdb_n = a->debug ? f(string, " -Wl,/PDB:%o/%o.pdb",
        parent_dir(a->product), path_filename(a->product)) : string("");
    string shared_n = a->is_library ?
        f(string, "%s -fms-runtime-lib=dll%s -Wl,/IMPLIB:%o/%o%s%o", shared,
            crt_libs, parent_dir(a->product), drop_ext(a->product),
            lib_static, pdb_n) :
        f(string, "-fms-runtime-lib=dll%s%o", crt_libs, pdb_n);
#else
    string shared_n = string(a->is_library ? shared : "");
#endif
    string late_o = late_object(a, a->base_install ? a->base_install : install);
    if (len(late_o)) libs = f(string, "%o %o", libs, late_o);
    build_status(a, "[%o] linking %o", a->name, path_filename(a->product));
    // obj_path carries the build tag: a debug link takes its own main object
    verify(exec(a->verbose, "%o/bin/%s %s %s %s %o %s %o%o %o -o %o -L%o/lib -L%o %o %o %o %o %s",
        a->base_install ? a->base_install : install, linker, shared_n->chars, a->debug ? "-g" : "",

#ifdef __linux__
        a->is_library ? "-Wl,-Bsymbolic" : "",
#else
        "",
#endif
        isysroot, cpp_pre, obj_path, core_objs, objs,
        link_out,
        install,
        a->build_dir, plat_link, libs, cflags, fw_flags,
#ifdef __APPLE__
        ""
#else
        cpp_post
#endif
        ) == 0,
        "link failed");
#ifdef _WIN32
    verify(au_replace_file(link_out->chars, a->product->chars) == 0,
        "could not replace %o: locked by another process", a->product);
    // clang appends an /IMPLIB of its own for the output path it was
    // handed, and lld takes the LAST one -- so the import library is
    // written into the staging directory no matter what we asked for.
    // move it beside the product before that directory is removed
    if (a->is_library) {
        path il_tmp = f(path, "%o/%o%s", link_dir, drop_ext(link_out),
                        lib_static);
        path il_dst = f(path, "%o/%o%s", parent_dir(a->product),
                        drop_ext(a->product), lib_static);
        if (file_exists("%o", il_tmp)) {
            unlink(il_dst->chars);
            au_replace_file(il_tmp->chars, il_dst->chars);
        }
        // the export table file rides along; it has no consumer here
        path ex_tmp = f(path, "%o/%o.exp", link_dir, drop_ext(link_out));
        if (file_exists("%o", ex_tmp)) unlink(ex_tmp->chars);
    }
    rmdir(link_dir->chars);
#elif defined(__linux__)
    verify(rename(link_out->chars, a->product->chars) == 0,
        "could not replace %o: %s", a->product, strerror(errno));
#endif

#ifdef __linux__
    path next = f(path, "%o.new%i", a->product_link, (i32)getpid());
    verify(create_symlink(a->product, next) &&
        rename(next->chars, a->product_link->chars) == 0,
        "could not replace %o: %s", a->product_link, strerror(errno));
#else
    unlink(a->product_link->chars);
    verify(create_symlink(a->product, a->product_link),
        "could not create product symlink from %o -> %o", a->product_link, a->product);
#endif
    abi_write(a->install, a->product_link);
    deps_write(a);
    link_import_lib(a);

    }

    // the file is on disk now — waiters may take it
    publish_product(a);
    build_status(a, "[%o] built %o", a->name, path_filename(a->product));

    // for live_app modules: compile the host launcher as the app binary (never cached)
    // a phone app got its host inside its bundle
    if (((aether)a)->is_live && !target_is_mobile(a)) {
        path host_dst = build_silver_host(a);
        a->live_binary = hold(host_dst);
        // symlink install/bin/<name> -> the built host binary, so the app runs
        // by name and dbg/lldb find it (the binary itself stays in build/)
        // a device's build is not this machine's program: no link
        bool native = !a->platform || !len(a->platform) ||
            cmp(a->platform, "native") == 0;
        path bin_link = f(path, "%o/bin/%o", a->install, a->name);
        if (native) {
            unlink(bin_link->chars);
            create_symlink(host_dst, bin_link);
        }
    }

    silver_user_link(a);

    // deploy resource files into share/{app-name}/ — ALWAYS symlink, both
    // configs. copying froze a snapshot that could desync from source (a
    // .gltf and its .bin drifting apart); one source of truth removes that
    // libraries deploy too: exported scenes/plugins carry their own assets
    deploy_module_resources(a);

    // record this module's OWN source files into its tree node (key = full source path,
    // value = an empty node map; imports already nested their own subtrees during parse).
    // .so/.a artifacts are NOT sources — they go to the flat .artifacts cache list.
    FILE *ar = fopen(a->artifacts_path->chars, "w");
    if (a->tree && a->module_file && !get(a->tree, (Au)a->module_file))
        set(a->tree, (Au)a->module_file, (Au)map(hsize, 8));
    each(a->artifacts, path, ark) {
        const char *dot = strrchr(ark->chars, '.');
        if (dot && (strcmp(dot, ".ag") == 0 || strcmp(dot, ".c") == 0 || strcmp(dot, ".cc") == 0)) {
            if (a->tree && !get(a->tree, (Au)ark)) set(a->tree, (Au)ark, (Au)map(hsize, 8));
        } else {
            if (ar) fprintf(ar, "%s\n", ark->chars);
        }
    }
    if (ar) fclose(ar);

    // .source = the FULL transitive source set, gathered by flattening the dependency
    // tree. the next build's cache check reads this: if ANY source in the tree is newer
    // than the product, the module re-parses (which re-processes its imports, letting
    // each changed inner module rebuild) — so an inner change no longer needs --clean.
    FILE *sr = fopen(a->source_path->chars, "w");
    if (sr) {
        array all  = array(64);
        map   seen = map(hsize, 64);
        // the module's own file first: readers find its folder there
        if (a->module_file) {
            set(seen, (Au)a->module_file, (Au)_bool(true));
            push(all, (Au)a->module_file);
        }
        silver_collect_tree(a->tree, all, seen);
        each(all, path, p) fprintf(sr, "%s\n", p->chars);
        // the module's own .c/.cc/.mm are sources too: an edit there rebuilds
        each(a->implements, path, i) fprintf(sr, "%s\n", i->chars);
        // generated bodies: a removed one is written again
        path gdir = f(path, "%o/gen", a->module_path);
        DIR* gd   = opendir(gdir->chars);
        if (gd) {
            struct dirent* e;
            while ((e = readdir(gd)) != NULL) {
                int nl = strlen(e->d_name);
                if (nl > 3 && strcmp(e->d_name + nl - 3, ".ag") == 0)
                    fprintf(sr, "%s/%s\n", gdir->chars, e->d_name);
            }
            closedir(gd);
        }
        fclose(sr);
    }
}

bool silver_next_is_neighbor(silver a) {
    token b = element(a, -1);
    token c = element(a, 0);
    // a line's end and the next line's start are never neighbors
    return c && b->line == c->line && (b->column + b->count == c->column);
}

string expect_alpha(silver a) {
    token t = next(a, Syntax__none);
    verify(t && au_name_start(t->chars), "expected alpha identifier");
    return string(t->chars);
}

// A linked peer can point back into the caller's checkout.
static path linked_import(silver a, path file) {
    if (!a->project_path || !a->is_child || !path_is_symlink(file))
        return null;
    char target[4096];
    ssize_t n = readlink(file->chars, target, sizeof(target));
    if (n <= 0 || n == sizeof(target) || target[0] == '/') return null;
    target[n] = 0;
    path dst = path_normalize(f(path, "%o/%s", parent_dir(file), target));
    path base = parent_dir(a->project_path);
    for (silver owner = a->is_child; owner; owner = owner->is_child) {
        path dir = owner->project_path;
        if (!dir) continue;
        string prefix = f(string, "%o/%o/", base, path_filename(dir));
        if (!starts_with((string)dst, prefix->chars)) continue;
        path src = f(path, "%o/%s", dir, dst->chars + len(prefix));
        if (file_exists("%o", src)) return absolute(src);
    }
    return null;
}

path module_exists(silver a, array idents, bool binary_finary, bool* is_bin) {
    verify(len(idents), "invalid module 'path");

    path to_path = cast(path, join(idents, "/"));

    path root = link_owner(a)->module_path;
    if (len(idents) == 1) {
        path dir = a->module_path;
        for (;;) {
            path child = f(path, "%o/%o", dir, to_path);
            if (module_folder(child)) {
                *is_bin = false;
                return f(path, "%o/%o.ag", child, to_path);
            }
            if (compare(dir, root) == 0) break;
            dir = parent_dir(dir);
        }
    }

    // Same-folder files extend the current module.
    path local = f(path, "%o/%o.ag", a->module, stem(to_path));
    path pf = file_exists("%o", local) ? absolute(local)
                                      : linked_import(a, local);
    if (pf) {
        *is_bin = false;
        return pf;
    }

    path sf = absolute(f(path, "%o/../%o/%o.ag", root, stem(to_path), stem(to_path)));
    if (file_exists("%o", sf)) {
        *is_bin = false;
        return sf;
    }

    // an app OUTSIDE the silver tree (~/src/orion) still imports silver's own
    // modules by name, and they live at <root>/<name>/<name>.ag. finding the
    // SOURCE is what lets a device build make its own device copy: the binary
    // fallback below only ever finds install/, which is this machine's build,
    // and linking that into an ios product gives "has platform macOS"
    if (a->root_path && len(idents) == 1) {
        path rf = absolute(f(path, "%o/%o/%o.ag",
            a->root_path, stem(to_path), stem(to_path)));
        if (file_exists("%o", rf)) {
            *is_bin = false;
            return rf;
        }
    }

    // it could be a sub module
    path c  = f(path, "%o/%o.c",  a->module, stem(to_path));
    path cc = f(path, "%o/%o.cc", a->module, stem(to_path));
    path mm = f(path, "%o/%o.mm", a->module, stem(to_path));
    path files[3] = {c, cc, mm};
    int file_count = target_is_apple(a) ? 3 : 2;
    for (int i = 0; i < file_count; i++) {
        path sfc = absolute(files[i]);
        if (file_exists("%o", sfc)) {
            *is_bin = false;
            return sfc;
        }
    }

    if (binary_finary && len(idents) == 1) {
        path installs[2] = {a->install, a->base_install};
        string local_prefix = is_silver_repo(a)
            ? string("silver") : a->git_owner;
        string names[3] = {
            local_prefix ? f(string, "%o-%o", local_prefix,
                idents->origin[0]) : null,
            f(string, "silver-%o", idents->origin[0]),
            (string)idents->origin[0]
        };
        for (int i = 0; i < 2 && installs[i]; i++) {
            for (int n = 0; n < 3; n++) {
                if (!names[n]) continue;
                path lib = f(path, "%o/lib/%s%o%s", installs[i],
                    lib_pre, names[n], lib_ext);
                path build = f(path, "%o/build/%s%o%s", installs[i],
                    lib_pre, names[n], lib_ext);
                if (file_exists("%o", lib)) {
                    *is_bin = true;
                    return lib;
                }
                if (file_exists("%o", build)) {
                    *is_bin = true;
                    return build;
                }
            }
        }
    }

    *is_bin = false;
    return null;
}

enode silver_parse_ternary(silver a, enode expr, etype mdl_expect, bool load) {
    if (!read_if(a, "?")) {
        if (!read_if(a, "??"))
            return expr;
        enode expr_true = parse_expression(a, mdl_expect, false, load);
        return e_ternary(a, expr, expr_true, null);
    }
    // ternary condition MUST be parenthesized: `(cond) ? a : b`. silver
    // does not parse a bare-condition `cond ? a : b` correctly — what looks
    // like a ternary without parens is something else syntactically (the
    // `?` ends up bound to a constructor-style cast or similar), and silently
    // produces null/garbage at runtime. Catch it here at parse time.
    {
        token prev = (token)silver_element(a, -2);
        bool  paren = prev && prev->chars && prev->chars[0] == ')' && prev->chars[1] == 0;
        validate(paren,
            "ternary condition must be parenthesized: write `(cond) ? a : b`, not `cond ? a : b`");
    }
    return ternary_tail(a, expr, mdl_expect);
}

// after the ?: the two branches, built when the condition is known
static enode ternary_tail(silver a, enode cond, etype mdl_expect) {
    bool is_const = false;
    etype mdl_true = mdl_expect;
    array true_tokens = read_expression(a, &mdl_true, &is_const);
    verify(read_if(a, ":"), "expected : after expression");
    etype mdl_false = mdl_expect;
    array false_tokens = read_expression(a, &mdl_false, &is_const);
    subprocedure build_expr = subproc(a, ternary_expr_builder, null);
    return e_ternary_deferred(a, cond, true_tokens, false_tokens, build_expr);
}

// these are for public, intern, etc; Au-Type enums, not someting the user defines in silver context
i32 read_enum(silver a, i32 def, Au_t etype) {
    for (int m = 1; m < etype->members.count; m++) {
        Au_t enum_v = (Au_t)etype->members.origin[m];
        if (read_if(a, enum_v->ident))
            return *(i32 *)enum_v->value; // should support typed enums; the ptr is a mere Au-object
    }
    return def;
}

static bool peek_fields(silver a);

static bool class_inherits(etype cl, etype of_cl);

enode parse_object(silver a, etype mdl_schema, bool in_expr);

etype evar_type(evar a);

int user_arg_count(efunc f) {
    aether a = au_active(f->mod);
    bool is_lambda_call = inherits(f->autype, typeid(lambda));

    if (is_lambda_call) {
        return user_arg_count(u(efunc, f->autype->src));
    }

    if (f->autype->member_type == AU_MEMBER_FUNC) {
        if (f->autype->is_imethod || f->autype->is_smethod) return f->autype->args.count - 1;
        return f->autype->args.count;
    }
    if (f->autype->member_type == AU_MEMBER_CAST) {
        return 0;
    }
    if (f->autype->member_type == AU_MEMBER_OPERATOR) {
        return f->autype->args.count - 1;
    }
    if (f->autype->member_type == AU_MEMBER_GETTER) {
        return 1;
    }
    if (is_func_ptr((Au)f)) {
        Au_t fn = au_arg_type((Au)f->autype);
        return fn->args.count;
    }
    return 0;
}


array read_arg(array tokens, int start, int *next_read);
array read_arg_br(array tokens, int start, int *next_read, cstr open, cstr close);

none copy_lambda_info(enode mem, enode lambda_fn);

enode eshape_from_indices(aether a, array indices);

enode enode_shape(enode);

// instance an inline lambda: context values re-resolve by capture name
// lambda f[]: a plain function has no context, so a thunk with an
// empty context calls it; one thunk per function per core, and ONE
// unmanaged instance of it (Au lambda_static), never counted or freed
static enode plain_lambda_static(silver a, efunc f) {
    Au_t fau = f->autype;
    if (!a->inline_lambdas)  a->inline_lambdas  = (map)hold((Au)map(hsize, 16));
    if (!a->pending_lambdas) a->pending_lambdas = (array)hold((Au)array(alloc, 8));
    Au key = (Au)_i64((i64)(size_t)fau * 64 + a->core);
    efunc fmem = (efunc)get(a->inline_lambdas, key);
    if (!fmem) {
        efunc encl = context_func(a);
        validate(encl, "lambda %s[] needs an enclosing function", fau->ident);
        string lname = a->core ? f(string, "%s_thunk%i", fau->ident, a->core)
                               : f(string, "%s_thunk", fau->ident);
        Au_t fn_au = def(null, cstring(lname), AU_MEMBER_FUNC, AU_TRAIT_LAMBDA);
        fn_au->context = a->autype;
        fn_au->module  = a->autype;
        fn_au->rtype   = fau->rtype ? fau->rtype : etypeid(none)->autype;
        bool returns   = fn_au->rtype != etypeid(none)->autype;
        token ref = element(a, -1);
        num   ln  = ref ? ref->line : 0;
        path  src = ref && ref->source ? ref->source : a->module_file;
        array body = array(alloc, 16);
        #define thunk_tok(s, kind) push(body, (Au)token(chars, (cstr)(s), \
            line, ln, indent, 1, source, src, syntax, kind))
        if (returns) thunk_tok("return", Syntax__keyword);
        thunk_tok(fau->ident, Syntax__function);
        thunk_tok("[", Syntax__punctuation);
        int n = 0;
        arg_list(fau, arg) {
            def_arg(fn_au, arg->ident, arg->src, 0);
            if (n++) thunk_tok(",", Syntax__punctuation);
            thunk_tok(arg->ident, Syntax__ident);
        }
        thunk_tok("]", Syntax__punctuation);
        #undef thunk_tok
        fmem = efunc(
            mod,    (aether)a,
            autype, fn_au,
            body,   (tokens)body,
            remote_code, false,
            has_code,    true,
            used,   true,
            target, null);
        implement(fmem, false);
        set(a->inline_lambdas, key, (Au)fmem);
        push(a->pending_lambdas, (Au)fmem);
    }
    efunc f_static = (efunc)u(efunc, find_member(etypeid(lambda)->autype,
        "lambda_static", AU_MEMBER_FUNC, 0, false));
    validate(f_static, "lambda_static not found on lambda");
    enode res = e_fn_call((aether)a, f_static,
        a(fmem->published_type, fmem), false, false);
    // typed as the thunk, as an instance with a context would be
    res->autype = fmem->autype;
    res->loaded = true;
    res->meta_a = hold((Au)fmem->autype->rtype);
    res->meta_b = hold((Au)fmem->autype);
    return res;
}

static enode inline_lambda_instance(silver a, efunc fmem) { static int seq = 0; seq++;
    array captures = array(alloc, 8);
    members(fmem->autype, m) {
        if (m->member_type != AU_MEMBER_VAR) continue;
        enode oe = (enode)rlookup((aether)a, string(m->ident));
        validate(oe, "lambda capture '%s' not in scope", m->ident);
        push(captures, (Au)oe);
    }
    return e_create((aether)a, (etype)fmem, (Au)captures, false);
}


// lambda [ args ] body — the body parses once (no_build) to gather its
// captures at resolve time; the fn is memoized by its bracket token so
// type-inference re-parses reuse it instead of defining twice
static enode parse_inline_lambda(silver a) { static int seq = 0; seq++;
    token key = peek(a);
    if (a->inline_lambdas) {
        efunc prior = (efunc)get(a->inline_lambdas, (Au)_i64((i64)(size_t)key));
        if (prior) {
            read_within(a);
            if (read_if(a, "->")) read_etype(a, null);
            read_body(a);
            return inline_lambda_instance(a, prior);
        }
    }
    efunc encl = context_func(a);
    validate(encl, "inline lambda requires an enclosing function");
    validate(!a->gather_fn, "inline lambda inside an inline lambda is not supported");

    a->lambda_ordinal++;
    string lname = f(string, "%s_lam%i", encl->autype->ident, a->lambda_ordinal);

    // the gather runs on a scratch fn: anything resolution registers
    // against it stays orphaned, so the real fn builds clean
    Au_t scratch = def(null, cstring(f(string, "%o_gather", lname)),
        AU_MEMBER_FUNC, AU_TRAIT_LAMBDA);
    scratch->context = encl->autype;
    scratch->module  = a->autype;

    validate(read_if(a, "["), "expected [ args ] after lambda");
    array arg_names = array(alloc, 8);
    array arg_types = array(alloc, 8);
    bool first_arg = true;
    while (!read_if(a, "]")) {
        validate(first_arg || read_if(a, ","), "expected , between lambda args");
        string n = read_alpha(a);
        validate(n, "expected arg name in lambda args");
        validate(read_if(a, ":"), "expected : after lambda arg %o", n);
        etype t = read_etype(a, null);
        validate(t, "expected type for lambda arg %o", n);
        def_arg(scratch, cstring(n), t->autype, 0);
        push(arg_names, (Au)n);
        push(arg_types, (Au)t);
        first_arg = false;
    }
    if (read_if(a, "->")) {
        etype rt = read_etype(a, null);
        validate(rt, "expected return type after ->");
        scratch->rtype = rt->autype;
    }
    array body = (array)hold(read_body(a));
    validate(body && len(body), "expected lambda body");

    push_scope(a, (Au)scratch, 40);
    // def-target buffer: keeps parse_statements' namespace out of the
    // fn members, which are exactly the context member list
    Au_t ns = def(null, null, AU_MEMBER_NAMESPACE, 0);
    ns->context = encl->autype;
    statements sblock = statements(mod, (aether)a, autype, ns);
    push_scope(a, (Au)sblock, 41);

    bool  nb  = a->no_build;         a->no_build        = true;
    i32   el  = a->expr_level;       a->expr_level      = 0;
    enode lr  = a->last_return;      a->last_return     = null;
    token so  = a->statement_origin;
    bool  ehr = encl->autype->has_return;
    a->gather_fn   = scratch;
    a->gather_base = len(a->lexical) - 2;
    push_tokens(a, (tokens)body, 0);
    parse_statements(a);
    pop_tokens(a, false);
    a->gather_fn        = null;
    a->no_build         = nb;
    a->expr_level       = el;
    a->last_return      = lr;
    a->statement_origin = so;
    encl->autype->has_return = ehr;
    pop_scope(a); // sblock
    pop_scope(a); // scratch

    // the real fn: fresh aus so no gather-time registration shadows it
    Au_t fn_au = def(null, cstring(lname), AU_MEMBER_FUNC, AU_TRAIT_LAMBDA);
    fn_au->context = encl->autype;  // names the context struct; no membership
    fn_au->module  = a->autype;
    fn_au->rtype   = scratch->rtype ? scratch->rtype : etypeid(none)->autype;
    for (int i = 0; i < len(arg_names); i++)
        def_arg(fn_au, cstring((string)get(arg_names, i)),
            ((etype)get(arg_types, i))->autype, 0);
    for (int i = 0; i < scratch->members.count; i++) {
        Au_t sm  = (Au_t)scratch->members.origin[i];
        Au_t cap = alloc_arg(fn_au, sm->ident, sm->src);
        cap->meta = sm->meta;
        micro_push((micro_*)&fn_au->members, (Au)cap);
    }

    efunc fmem = efunc(
        mod,    (aether)a,
        autype, fn_au,
        body,   (tokens)body,
        remote_code, false,
        has_code,    true,
        used,   true,
        target, null);
    implement(fmem, false);

    if (!a->inline_lambdas)  a->inline_lambdas  = (map)hold((Au)map(hsize, 16));
    if (!a->pending_lambdas) a->pending_lambdas = (array)hold((Au)array(alloc, 8));
    set(a->inline_lambdas, (Au)_i64((i64)(size_t)key), (Au)fmem);
    push(a->pending_lambdas, (Au)fmem);
    return inline_lambda_instance(a, fmem);
}

static enode parse_create_lambda(silver a, enode mem) {
    validate(read_if(a, "["), "expected [ context ] after lambda");

    // mem is the lambda function definition
    enode   lambda_f = (enode)evar_type((evar)mem);
    micro*  ctx_mem  = (micro*)&lambda_f->autype->members;  // context members after ::
    int     ctx_ln   = ctx_mem->count;
    array   ctx      = array(alloc, ctx_ln);
    
    Au_t lt = isa(lambda_f);

    // Parse context references - these become pointers in the context struct
    for (int i = 0; i < ctx_ln; i++) {
        Au_t  ctx_arg  = (Au_t)micro_get((micro_*)ctx_mem, i);
        enode ctx_expr = parse_expression(a, u(etype, ctx_arg->src), false, true);
        
        validate(ctx_expr, "expected context variable for %s", ctx_arg->ident);

        // Take address of the expression to store in context struct
        push(ctx, (Au)ctx_expr);
        
        if (i < ctx_ln - 1)
            validate(read_if(a, ","), "expected comma between context values");
    }
    
    validate(read_if(a, "]"), "expected ] after lambda context");
    
    // Create lambda instance: packages function pointer + context struct
    copy_lambda_info(mem, lambda_f);

    return e_create(a, (etype)mem, (Au)ctx, false);
}

static enode parse_lambda_call(silver a, efunc mem) {
    // get arg info from underlying func via src
    efunc  src_fn = u(efunc, mem->autype->src);
    // an inferred var holds the lambda class: the func rides in meta_b
    if (!src_fn && mem->meta_b)
        src_fn = u(efunc, (Au_t)mem->meta_b);
    // no bracket: the lambda is handed over, not called
    if (!next_is(a, "["))
        return (enode)mem;
    if (!src_fn) {
        // declared `lambda ReturnType [ Args ]` — a member or argument
        // keeps that signature on its TYPE, not on the slot itself
        Au_t lt = au_arg_type((Au)mem->autype);
        if (!lt || !lt->args.count) lt = mem->autype;
        int n_args = lt->args.count;
        // a zero-arg call still spells its [ ] — consume it
        bool br = read_if(a, "[") != null;
        validate(n_args == 0 || br || a->expr_level == 0,
            "expected bracket for lambda call");
        a->expr_level++;
        array call_values = array(alloc, 32);
        for (int i = 0; i < n_args; i++) {
            Au_t arg = (Au_t)lt->args.origin[i];
            etype arg_type = u(etype, arg);
            enode arg_expr = parse_expression(a, arg_type, false, true);
            verify(arg_expr, "invalid lambda argument");
            push(call_values, (Au)arg_expr);
            if (i < n_args - 1) read_if(a, ",");
        }
        if (br) validate(read_if(a, "]"), "expected ] after lambda args");
        a->expr_level--;
        return lambda_fcall(a, mem, call_values);
    }
    int    n_args = user_arg_count(src_fn);

    // Parse the bracket if needed; a zero-arg call still spells [ ]
    bool br = read_if(a, "[") != null;
    validate(n_args == 0 || br || a->expr_level == 0,
        "expected bracket for lambda call");

    a->expr_level++;

    // Build array of arg values: user args + context at end
    array call_values = array(alloc, 32);

    // Parse each user arg using src func's arg types
    int arg_offset = (src_fn->autype->is_imethod || src_fn->autype->is_smethod) ? 1 : 0;
    for (int i = 0; i < n_args; i++) {
        Au_t  arg_decl = (Au_t)src_fn->autype->args.origin[i + arg_offset];
        etype arg_type = u(etype, arg_decl->src);
        enode arg_expr = parse_expression(a, arg_type, false, true);
        verify(arg_expr, "invalid lambda argument");
        push(call_values, (Au)arg_expr);

        if (i < n_args - 1)
            read_if(a, ",");  // optional comma
    }

    if (br)
        validate(read_if(a, "]"), "expected ] after lambda args");

    a->expr_level--;

    return lambda_fcall(a, mem, call_values);
}

enode efunc_fptr(efunc f);

AU_EXPORT enode convertible(etype fr, etype to);

etype etype_ptr(aether a, Au_t au, enode eshape);

static enode parse_func_call(silver a, efunc f, bool poly) { sequencer
    push_current(a);
    validate(is_func((Au)f) || is_func_ptr((Au)f), "expected function got %o", f);
    bool read_br = false;
    bool cmode = false;
    bool user_explicit_target = false;
    bool empty_brackets = false;

    Au_t    fmdl   = au_arg_type((Au)f);
    efunc   fn     = (efunc)(is_func_ptr(f) ? (enode)f : u(enode, fmdl));
    micro*  m      = (micro*)&fmdl->args;
    int     ln     = m->count, i = 0;

    // C++ overload set: all same-ident is_c funcs on the record
    Au_t cands[32];
    int  n_cands = 0;
    if (fmdl->is_c && fmdl->is_imethod && fmdl->context && fmdl->ident) {
        Au_t rec = fmdl->context;
        for (int ci = 0; ci < rec->members.count && n_cands < 32; ci++) {
            Au_t mm = (Au_t)rec->members.origin[ci];
            if (mm->member_type == AU_MEMBER_FUNC && mm->ident &&
                strcmp(mm->ident, fmdl->ident) == 0)
                cands[n_cands++] = mm;
        }
        if (n_cands < 2) n_cands = 0;
    }

    if (is_cmode(a)) {
        cmode = true;
        read_br = read_if(a, "(") != null;
        if (!read_br) {
            pop_tokens(a, true);
            return efunc_fptr(f);
        }
    }
    else if (n_cands) {
        read_br = read_if(a, "[") != null;
        if (read_br && next_is(a, "]")) {
            read_if(a, "]");
            read_br = false;
            empty_brackets = true;
        }
    }
    else {
        if (user_arg_count(f) == 0 && next_is(a, "[")) {
            push_current(a);
            read_if(a, "[");
            if (next_is(a, "]")) {
                read_if(a, "]");
                pop_tokens(a, true);
                empty_brackets = true;
            } else {
                pop_tokens(a, false);
                read_br = read_if(a, "[") != null;
                user_explicit_target = true;
            }
        } else {
            read_br = read_if(a, "[") != null;
            validate(read_br || a->expr_level == 0,
                "expected [ for function call %o", f);
            if (read_br && next_is(a, "]")) {
                read_if(a, "]");
                read_br = false;
                empty_brackets = true;
            }
        }
    }
    
    a->expr_level++;

    array   values = array(alloc, 32, assorted, true);
    i32     offset = 0;

    enode push_target = f->target;
    if (!user_explicit_target && is_func((Au)f) && push_target &&
            (fmdl->is_imethod || (fmdl->is_smethod && push_target->loaded && empty_brackets && ln > 0))) {
        push(values, (Au)push_target);
        offset = 1;
    }

    // a vector's element parameter is a generic Au: a value read
    // against it would box as its own type (1.0 as a double, of
    // which a vec f32 copies 4 bytes); it is read as the element
    Au_t vel = null;
    if (push_target && push_target->autype) {
        Au_t tau = au_arg_type((Au)push_target->autype);
        if (tau && au_is_vector(tau)) {
            vel = push_target->autype->meta.a ? push_target->autype->meta.a
                                              : (Au_t)push_target->meta_a;
            if (!vel && push_target->autype->member_type == AU_MEMBER_VAR
                    && push_target->autype->src)
                vel = push_target->autype->src->meta.a;
        }
    }
    // numbers only: a pointer element (vec cstr) boxes as it is
    if (vel && (vel->is_pointer ||
                !(vel->is_integral || vel->is_realistic))) vel = null;

    bool* matched = calloc(ln, sizeof(bool));
    if (offset > 0) matched[0] = true;
    bool  comma_mode = (ln == 1 + (fmdl->is_imethod || fmdl->is_smethod)) || !read_br;

    // a top-level comma means positional syntax — switch out of commaless mode
    // before reading any args (avoids phantom arg count from type-match misplacement)
    if (read_br && !comma_mode) {
        int depth = 0;
        for (int k = a->cursor; k < len(a->tokens); k++) {
            token t = (token)a->tokens->origin[k];
            if (eq(t, "[") || eq(t, "(") || eq(t, "{")) depth++;
            else if (eq(t, "]") || eq(t, ")") || eq(t, "}")) {
                if (depth == 0) break;
                depth--;
            } else if (depth == 0 && eq(t, ",")) {
                comma_mode = true;
                break;
            }
        }
    }
    if (n_cands && read_br) {
        // overloads parse positional, hint-free; selection follows
        comma_mode = true;
        while (!next_is(a, "]")) {
            enode expr = parse_expression(a, null, true, true);
            verify(expr, "invalid expression");
            if (!is_loaded((Au)expr) && is_ptr(expr))
                expr = enode_value(expr, true);
            push(values, (Au)expr);
            if (!read_if(a, ","))
                break;
        }
    }
    else
    while (!empty_brackets && (i + offset < ln || fn->autype->is_vargs)) {
        Au_t   arg_decl = (Au_t)micro_get((micro_*)m, i + offset);
        Au_t   src  = (Au_t)au_arg_type((Au)arg_decl);
        etype  typ  = (arg_decl && arg_decl->is_formatter) ? null : u(etype, src);

        bool   ref_arg = arg_decl && arg_decl->is_explicit_ref;
        etype  expr_typ = ref_arg ? null : (comma_mode ? typ : null);
        if (vel && src == typeid(Au) && !ref_arg)
            expr_typ = etype_prep((aether)a, vel);
        enode  expr = parse_expression(a, expr_typ, !ref_arg, !ref_arg);
        verify(expr, "invalid expression");

        if (!comma_mode && !fn->autype->is_vargs) {
            // commaless: match expr type to best-fit unmatched parameter
            Au_t expr_type = au_arg_type((Au)expr);
            int  best = -1;
            for (int j = 0; j < ln; j++) {
                if (matched[j]) continue;
                Au_t ptype = au_arg_type((Au)micro_get((micro_*)m, j));
                if (expr_type == ptype || inherits(expr_type, ptype) ||
                    (expr_type->is_integral && ptype->is_integral) ||
                    (expr_type->is_realistic && ptype->is_realistic)) {
                    best = j;
                    break;
                }
            }
            if (best >= 0) {
                // convert to expected type and place at matched position
                Au_t best_decl = (Au_t)micro_get((micro_*)m, best);
                etype best_type = u(etype, au_arg_type((Au)best_decl));
                expr = e_create(a, best_type, (Au)expr, false);
                // ensure values array is big enough and place at correct index
                while (len(values) <= best)
                    push(values, (Au)null);
                values->origin[best] = (Au)expr;
                matched[best] = true;
            } else {
                push(values, (Au)expr);
            }
        } else {
            // load unloaded pointer values (e.g. opaque handle from new array offset)
            if (!ref_arg && !is_loaded((Au)expr) && is_ptr(expr))
                expr = enode_value(expr, true);
            // varargs: also load unloaded *primitive* indexer results so
            // printf %f / %i don't end up reading slot GEP pointer bytes
            // instead of the actual value at that slot. this is the
            // companion to the e_convert_or_cast bool-coercion fix.
            if (fn->autype->is_vargs && !ref_arg && !is_loaded((Au)expr))
                expr = enode_value(expr, true);
            push(values, (Au)expr);
        }
        i++;

        if (read_if(a, ",")) {
            comma_mode = true;
            continue;
        }

        if (comma_mode) {
            verify(len(values) >= ln, "expected %i args for function %o (%i)", ln, f, seq);
            break;
        }
        // commaless: nothing separates the args, so read to the bracket
        if (read_br && !next_is(a, "]")) continue;
        break;
    }

    if (n_cands) {
        // exact type 3 > numeric family 2 > convertible 1; unique max wins
        int  user_n = len(values) - offset;
        Au_t best = null;
        int  best_score = -1, ties = 0;
        for (int ci = 0; ci < n_cands; ci++) {
            Au_t cand = cands[ci];
            if ((int)cand->args.count - 1 != user_n) continue;
            int  score = 0;
            bool fit   = true;
            for (int k = 0; k < user_n; k++) {
                enode ex = (enode)values->origin[offset + k];
                Au_t  et = au_arg_type((Au)ex);
                Au_t  pt = au_arg_type((Au)micro_get((micro_*)&cand->args, k + 1));
                if (et == pt) score += 3;
                else if ((et->is_integral  && pt->is_integral) ||
                         (et->is_realistic && pt->is_realistic)) score += 2;
                else if (et->is_pointer && pt->is_pointer && ({
                    Au_t ea = et; while (ea->src && !ea->is_enum) ea = ea->src;
                    Au_t pa = pt; while (pa->src && !pa->is_enum) pa = pa->src;
                    ea == pa; })) score += 2;
                else {
                    etype ee = etype_prep((aether)a, et);
                    etype pp = etype_prep((aether)a, pt);
                    if (ee && pp && convertible(ee, pp)) score += 1;
                    else { fit = false; break; }
                }
            }
            if (!fit) continue;
            if (score > best_score) { best_score = score; best = cand; ties = 1; }
            else if (score == best_score) ties++;
        }
        validate(best, "no matching overload of %s for %i args", fmdl->ident, user_n);
        validate(ties == 1, "ambiguous call: %i overloads of %s match equally", ties, fmdl->ident);
        if (best != fmdl) {
            etype bt = etype_prep((aether)a, best);
            etype_implement(bt, false);
            fn   = efunc(mod, (aether)a, autype, best, loaded, true,
                is_super, ((enode)f)->is_super, target, f->target);
            fmdl = best;
        }
    }
    else if (!comma_mode) {
        while (len(values) < ln)
            push(values, (Au)null);
    }
    free(matched);
    a->expr_level--;
    validate(!read_br || read_if(a, cmode ? ")" : "]"),
        "%o: expected %i args, got %i", fn, ln, len(values));
    pop_tokens(a, true);
    bool saved_direct = a->direct;
    if (poly) a->direct = false;
    enode result = e_fn_call(a, fn, values, f->is_super, poly);
    a->direct = saved_direct;

    return result;
}

static enode typed_expr(silver a, enode f, array expr) {
    push_tokens(a, expr ? (tokens)expr : a->tokens, expr ? 0 : a->cursor);

    // EnumType['string'] — runtime enum lookup by name
    if (is_enum(f) && expr) {
        enode str_arg = parse_expression(a, etypeid(string), false, true);
        pop_tokens(a, expr ? false : true);
        if (str_arg) {
            Au_t fn_evalue = find_member(typeid(Au), "evalue", AU_MEMBER_FUNC, 0, false);
            verify(fn_evalue, "evalue function not found");
            efunc f_evalue = (efunc)u(efunc, fn_evalue);
            enode type_id  = e_typeid(a, (etype)f);
            return e_fn_call(a, f_evalue, a(type_id, str_arg), false, false);
        }
    }

    // function calls
    efunc f_decl = u(efunc, f->autype);
    if (f_decl) {
        micro*  m      = (micro*)&f_decl->autype->args;
        int     ln     = m->count, i = 0;
        array   values = array(alloc, 32, assorted, true);
        enode   target = null;
        i32     offset = 0;

        
        if (f->target) {
            verify(f->target, "expected target for method call");
            push(values, (Au)f->target);
            offset = 1;
            verify(f_decl->target, "no target specified on target %o", f_decl);
        }

        while (i + offset < ln || f_decl->autype->is_vargs) {
            Au_t   arg  = (Au_t)micro_get((micro_*)m, i + offset);
            etype  typ  = u(etype, arg);
            enode  expr = parse_expression(a, typ, true, true); // self contained for '{interp}' to cstr!
            verify(expr, "invalid expression");
            push(values, (Au)expr);
            
            if (read_if(a, ","))
                continue;
            
            verify(len(values) >= ln, "expected %i args for function %o", ln, f);
            break;
        }

        pop_tokens(a, expr ? false : true);
        return e_fn_call(a, f_decl, values, false, false);
    }
    
    // this is only suitable if reading a literal constitutes the token stack
    // for example:  i32 100
    Au  n = read_literal(a, null);
    if (n && a->cursor == len(a->tokens)) {
        pop_tokens(a, expr ? false : true);
        return e_operand(a, n, (etype)f);
    } else if (n) {
        // reset if we read something
        pop_tokens(a, expr ? false : true);
        push_tokens(a, expr ? (tokens)expr : a->tokens, expr ? 0 : a->cursor);
    }
    bool    has_content = !!expr && len(expr); //read_if(mod, "[") && !read(mod, "]");
    enode   r           = null;
    bool    conv        = false;

    a->expr_level++;
    Au_t vau9 = vec_elem_of((etype)f);
    if (!has_content) {
        if (vau9) {
            // empty [ ] initializer on a vec slot: an empty vector
            r = e_create(a, vector_etype(a, vau9), null, false);
            r->meta_a = (Au)vau9;
        } else
            r = e_create(a, (etype)f, null, false); // default
        conv = false;
    } else if (vau9) {
        // [ v1, v2, ... ] literal seeds a vector
        etype element_type = u(etype, vau9);
        if (!element_type) element_type = etype_prep((aether)a, vau9);
        enode vecn = e_create(a, vector_etype(a, vau9), null, false);
        vecn->meta_a = (Au)vau9;
        while (peek(a)) {
            enode e = parse_expression(a, element_type, false, true);
            e_assign((aether)a, vecn, (Au)e, OPType__assign_add);
            read_if(a, ",");
        }
        r = vecn;
        conv = false;
    } else if (class_inherits((etype)f, etypeid(array))) {
        array nodes         = array(64);
        etype element_type  = u(etype, f->autype->src);
        shape sh            = instanceof(f->autype->meta.b, shape);
        validate(sh, "expected shape on array");
        int   shape_len     = shape_total(sh);
        int   top_stride    = sh->count ? sh->data[sh->count - 1] : 0;
        validate((!top_stride && shape_len == 0) || (top_stride && shape_len),
            "unknown stride information");  
        int   num_index     = 0;

        while (peek(a)) {
            token n = peek(a);
            enode e = parse_expression(a, element_type, false, true);
            e = e_create(a, element_type, (Au)e, false);
            push(nodes, (Au)e);
            num_index++;
            if (top_stride && (num_index % top_stride == 0)) {
                validate(read_if(a, ",") || !peek(a),
                    "expected ',' when striding between dimensions (stride size: %o)",
                    top_stride);
            }
        }
        r = e_create(a, (etype)f, (Au)nodes, false);
    } else if (peek_fields(a) || class_inherits((etype)f, etypeid(map))) {
        conv = false; // parse map will attempt to go direct
        r    = (enode)parse_object(a, (etype)evar_type((evar)f), true);
    } else if (canonical((etype)f)->autype->is_scalar) {
        etype scalar_type = canonical((etype)f);
        etype value_type = u(etype, scalar_type->autype->src);
        r = parse_expression(a, value_type, false, true);
        r = e_create(a, scalar_type, (Au)r, false);
        conv = false;
    } else if (is_struct(f)) {
        // positional struct construction: Type [ val, val, val ]
        conv = false;
        r    = (enode)parse_object(a, (etype)f, true);
    } else {
        /// this is a conversion operation
        r = (enode)parse_expression(a, (etype)f, false, true);
        conv = canonical(r) != canonical(f);
    }
    a->expr_level--;
    if (conv)
        r = e_create(a, (etype)f, (Au)r, false);
    //if (expr && a->cursor != len(a->tokens) - 1) {
    //    validate(false, "unexpected %o after expression", peek(a));
    //}
    pop_tokens(a, expr ? false : true);
    return r;
}

// still have not decided if we want to allow instance override in construct; its certainly a viable caching mechanism
// its certainly a way to control for duplicates, etc
silver silver_with_path(silver a, path module_path) {
    string e = ext(module_path);
    a->module = hold(eq(e, "ag") ? parent_dir(module_path) : module_path);
    return a;
}

// a remote by short name, or a host as written
static string remote_host(cstr name) {
    if (strchr(name, '.')) return string(name);
    static cstr names[][2] = {
        { "github",    "github.com"    },
        { "gitlab",    "gitlab.com"    },
        { "codeberg",  "codeberg.org"  },
        { "bitbucket", "bitbucket.org" },
    };
    for (int i = 0; i < 4; i++)
        if (strcmp(name, names[i][0]) == 0) return string(names[i][1]);
    return null;
}

token read_compacted(silver a) {
    token  f = next(a, Syntax__none);
    if (!f) return null;
    string r = string(f->chars);
    int len = r->count;
    int start_col = f->column;

    for (;;) {
        token n = peek(a);
        if (!n || n->column != (start_col + len) || n->line != f->line)
            break;
        concat(r, (string)n);
        consume(a, Syntax__none);
        f = n;
        len += n->count;
    }
    return token(chars, r->chars, source, f->source, line, f->line, column, start_col + len);
}

Au parse_field(silver a, etype key_type) {
    Au k = null;
    if (read_if(a, "{")) {
        // todo: this must be const-controlled for import configuration
        // also, that config must effectively hash-id the builds (4 or 6 base-16 is fine)
        k = (Au)parse_expression(a, key_type, false, true);
        validate(read_if(a, "}"), "expected }");
    } else {
        string name = (string)read_alpha(a);
        validate(name, "expected member identifier (%o)", peek(a));
        k = (Au)const_string(chars, name->chars);
    }
    return k;
}

enode parse_export(silver a) {
    sequencer;
    validate(read_if(a, "export"), "expected export keyword");

    // export KEY: 'value' — environment variable export
    token t = peek(a);
    if (t && t->chars[0] >= 'A' && t->chars[0] <= 'Z') {
        string key = read_alpha(a);
        validate(key, "expected environment variable name");
        validate(read_if(a, ":"), "expected : after export key");
        string val = read_string(a);
        validate(val, "expected string value for export");
        val = interpolate(val, (Au)a);
        silver og = a->is_external ? a->is_external : a;
        exports exp = (exports)get(og->exports, (Au)string(a->name->chars));
        if (!exp) {
            exp = exports(module_path, a->module_path, module_file, a->module_file,
                          project_path, a->project_path,
                          install_name, silver_install_name(a));
            set(og->exports, (Au)string(a->name->chars), (Au)exp);
        }
        if (!exp->env_vars)
            exp->env_vars = map(hsize, 8);
        set(exp->env_vars, (Au)key, (Au)val);
        return e_noop(a, null);
    }

    // export area ['value', 'value'] — registry entry (export extensions ['.n64'])
    // export name: value      — a manifest flag the bundler reads (export
    //                           landscape: true). same areas map, one value
    if (t && t->chars[0] >= 'a' && t->chars[0] <= 'z') {
        string area = read_alpha(a);
        validate(area, "expected export area name");
        if (read_if(a, ":")) {
            string val = read_alpha(a);
            if (!val) val = read_string(a);
            validate(val, "expected value for export %o", area);
            silver og2 = a->is_external ? a->is_external : a;
            exports e2 = (exports)get(og2->exports, (Au)string(a->name->chars));
            if (!e2) {
                e2 = exports(module_path, a->module_path, module_file, a->module_file,
                             project_path, a->project_path,
                             install_name, silver_install_name(a));
                set(og2->exports, (Au)string(a->name->chars), (Au)e2);
            }
            if (!e2->areas)
                e2->areas = map(hsize, 8);
            set(e2->areas, (Au)area, (Au)a(interpolate(val, (Au)a)));
            return e_noop(a, null);
        }
        // export build none: the module is its imports, nothing to compile
        if (eq(area, "build") && read_if(a, "none")) {
            a->build_none = true;
            return e_noop(a, null);
        }
        validate(read_if(a, "["), "expected [ or : after export %o", area);
        silver og = a->is_external ? a->is_external : a;
        exports exp = (exports)get(og->exports, (Au)string(a->name->chars));
        if (!exp) {
            exp = exports(module_path, a->module_path, module_file, a->module_file,
                          project_path, a->project_path,
                          install_name, silver_install_name(a));
            set(og->exports, (Au)string(a->name->chars), (Au)exp);
        }
        if (!exp->areas)
            exp->areas = map(hsize, 8);
        array vals = (array)get(exp->areas, (Au)area);
        if (!vals) {
            vals = array(8);
            set(exp->areas, (Au)area, (Au)vals);
        }
        for (;;) {
            string val = read_string(a);
            validate(val, "expected string value for export %o", area);
            string entry = interpolate(val, (Au)a);
            // optional applicability tag: 'name': FileType.member
            if (read_if(a, ":")) {
                string ety = read_alpha(a);
                validate(ety && strcmp(ety->chars, "FileType") == 0,
                    "expected FileType enum for export %o", area);
                validate(read_if(a, "."), "expected . after FileType");
                string mem = read_alpha(a);
                validate(mem, "expected FileType member");
                Au_t ev = find_member(typeid(FileType), cstring(mem),
                    AU_MEMBER_ENUMV, 0, false);
                validate(ev, "unknown FileType member %o", mem);
                entry = f(string, "%o:%o", entry, mem);
            }
            push(vals, (Au)entry);
            if (!read_if(a, ","))
                break;
        }
        validate(read_if(a, "]"), "expected ] after export %o values", area);
        return e_noop(a, null);
    }

    a->exported_version = hold(read_compacted(a));
    verify(len(a->exported_version), "expected version");

    // Keep any areas the module already exported.
    silver og = a->is_external ? a->is_external : a;
    exports exp = (exports)get(og->exports, (Au)string(a->name->chars));
    if (!exp) {
        exp = exports(module_path, a->module_path, module_file, a->module_file,
                      project_path, a->project_path,
                      install_name, silver_install_name(a));
        set(og->exports, (Au)string(a->name->chars), (Au)exp);
    }
    exp->version = hold(a->exported_version);

    verify(a->project_path, "expected silver invocation into main project module");
    return e_noop(a, null);
}

// ── background module builds ────────────────────────────────────────────────
// the leading run of `import <name>` statements is known before parsing; the
// silver modules among them build on their own threads so the work overlaps
// the imports that follow. parse_import is unchanged in shape — it collects a
// finished module here instead of constructing one itself.
typedef struct bg_build {
    path      module;      // the module's .ag
    silver    a, og;       // importing instance and artifact keeper
    map       defs;
    silver    result;
    pthread_t th;
    bool      launched;
    struct bg_build* next;
} bg_build;

static bg_build*       bg_list = null;
static pthread_mutex_t bg_lock = PTHREAD_MUTEX_INITIALIZER;

extern void aether_overlay(path install, path base);

static void* bg_build_run(void* arg) {
    bg_build* b = (bg_build*)arg;
    // an overlay build's children stay inside the overlay
    if (b->a->base_install)
        aether_overlay(b->a->install, b->a->base_install);
    b->result = silver(module, b->module, breakpoint, b->a->breakpoint,
        verbose, b->a->verbose, is_external, b->og, is_child, b->a,
        release, b->a->release, clean, false, format, b->og->format,
        defs, b->defs, debug_type, b->a->debug_type, debugmember, b->a->debugmember);
    return null;
}

static void bg_build_start(silver a, silver og, path module, map defs) {
    bg_build* b = (bg_build*)calloc(1, sizeof(bg_build));
    b->module = (path)hold(module);
    b->a = a; b->og = og; b->defs = defs;
    pthread_mutex_lock(&bg_lock);
    b->next = bg_list; bg_list = b;
    pthread_mutex_unlock(&bg_lock);
    b->launched = pthread_create(&b->th, null, bg_build_run, b) == 0;
    if (!b->launched) bg_build_run(b);
}

// collect the module built for this path, waiting if it is still going
static silver bg_build_take(path module) {
    pthread_mutex_lock(&bg_lock);
    bg_build* b = bg_list;
    // match canonically: the prescan and the import can spell the same module
    // differently, and a miss here silently builds a second instance that
    // short-circuits on silver_compiled and yields an empty product
    path want = absolute(module);
    while (b && (!b->module || compare(absolute(b->module), want) != 0)) b = b->next;
    pthread_mutex_unlock(&bg_lock);
    if (!b) return null;
    if (b->launched) { pthread_join(b->th, null); b->launched = false; }
    silver r = b->result;
    b->result = null;
    drop(b->module);
    b->module = null;
    return r;
}

static void internal_interface(silver child) {
    Au_t module = child->autype;
    module->ident = cstr_copy(child->share_name->chars);
    module->ident_hash = au_hash_ident(module->ident);
    // The old index includes private compiler constants.
    module->member_map = null;
    i32 count = 0;
    members(module, mem) {
        if (mem->is_system || mem->is_schema || mem->is_c) continue;
        if (mem->access_type == interface_intern) continue;
        if (mem->member_type == AU_MEMBER_VAR && mem->is_const) continue;
        module->members.origin[count++] = (Au)mem;
    }
    module->members.count = count;
}

static silver internal_import(silver a, path src, map defs,
        array extensions) {
    silver owner = link_owner(a);
    if (!owner->internal_modules)
        owner->internal_modules = hold(map(hsize, 8));
    silver child = (silver)get(owner->internal_modules, (Au)src);
    if (!child) {
        for (silver p = a; p; p = p->is_child) {
            verify(compare(p->module_path, parent_dir(src)) != 0,
                "circular internal import of %o", src);
            if (p == owner) break;
        }
        if (a->base_install) aether_overlay(a->install, a->base_install);
        g_import_with = extensions;
        child = silver(module, src, breakpoint, a->breakpoint,
            verbose, a->verbose, is_external, owner, is_child, a,
            release, a->release, clean, false, format, owner->format,
            defs, defs, debug_type, a->debug_type,
            debugmember, a->debugmember);
        verify(child && !child->error && child->internal_owner == owner,
            "could not compile internal module %o", src);
        internal_interface(child);
        set(owner->internal_modules, (Au)src, (Au)hold(child));
        if (child->frameworks) {
            if (!owner->frameworks) owner->frameworks = hold(map(16));
            pairs(child->frameworks, fw)
                set(owner->frameworks, fw->key, (Au)_bool(true));
        }
    }
    set(a->tree, (Au)src, (Au)child->tree);
    pairs(child->tree, file) {
        path p = (path)file->key;
        if (starts_with((string)p, child->module_path->chars)
                && index_of(owner->artifacts, (Au)p) < 0)
            push(owner->artifacts, (Au)hold(p));
    }
    pairs(child->libs, li)
        set(a->libs, (Au)hold(li->key), (Au)_bool(true));
    return child;
}

enode parse_import(silver a) {
    return parse_import_target(a, null);
}

static enode parse_import_target(silver a, path *entry) {
    sequencer;

    validate(next_is(a, "import"), "expected import keyword");
    consume(a, Syntax__keyword);

    int     from         = a->cursor;
    codegen cg           = null;
    string  namespace    = null;
    path    lib_path     = null;
    path    module_source = null;
    bool    is_binary    = false;
    token   t            = peek(a);
    Au_t    is_codegen   = null;
    token   commit       = null;
    string  uri          = null;
    string  module_lib   = null;
    silver  embedded     = null;
    array   mpath        = null;
    string  single       = null;
    Au_t    mod          = null;
    string  aa           = null;
    string  bb           = read_if(a, ":") ? expect_alpha(a) : null;
    string  cc           = bb && read_if(a, ":") ? expect_alpha(a) : null;
    string  service      = null;
    string  user         = null;
    string  project      = null;
    string  name         = null;
    array   with_exts    = null;   // `import M with ext…` — ext.ag paths in THIS dir

    // a url import is a FILE, never a repo: nothing is cloned, configured
    // or built. it lands in install/imports as <hash>-<stem>, so two
    // images.zip from different urls cannot collide. the file existing IS
    // the cache. the path is published as {import_file} for the > lines.
    // the lexer splits on ':' so the peeked token is only "https" -- glue
    // the run back, then require the scheme SEPARATOR, since a bare
    // "http" prefix would also match an identifier like httpMaster
    token utok = null;
    bool  url_fetched = false;
    if (t && (eq(t, "https") || eq(t, "http"))) {
        push_current(a);
        utok = read_compacted(a);
        bool ok = utok && (strncmp(utok->chars, "https://", 8) == 0 ||
                           strncmp(utok->chars, "http://",  7) == 0);
        pop_tokens(a, ok);   // keep the read only if it really is a url
        if (!ok) utok = null;
    }
    if (utok) {
        string url  = string(utok->chars);
        cstr   sl   = strrchr(url->chars, '/');
        string stem = string(sl ? sl + 1 : url->chars);
        path   idir = f(path, "%o/imports", a->install);
        make_dir(idir);
        path   dest = f(path, "%o/%08llx-%o", idir,
                        (u64)(Au_hash((Au)url) & 0xffffffff), stem);
        if (!file_exists("%o", dest)) {
            // fetch beside it and move on success. curl writing the final
            // name directly leaves a partial file when it fails, and
            // 'file exists' is the cache signal -- it would never retry
            path part = f(path, "%o.part", dest);
            au_exec_prefix(cstring(stem));
            vexec(a->verbose, "import-url", "curl -fL -o %o %o", part, url);
            verify(file_exists("%o", part), "import: fetch failed %o", url);
            vexec(a->verbose, "import-url", "mv %o %o", part, dest);
            au_exec_prefix(null);
            url_fetched = true;
        }
        a->import_file = hold(dest);
    }

    if (!utok && t && au_name_start(t->chars)) {
        bool   cont     = false;
        service  = a->git_service;
        user     = a->git_owner;
        project  = null;
        aa       = expect_alpha(a); // value of t
        // the module name is a NAMESPACE, not a plain identifier; the
        // editor keys navigation off this kind
        token aa_tok = element(a, -1);
        if (aa_tok) aa_tok->syntax = Syntax__namespace;
        // a gitlab subgroup path as the owner: gnome/libs:glib. a /
        // is the version unless a : follows the next name
        for (;;) {
            token sl = element(a, 0), part = element(a, 1);
            token col = element(a, 2);
            if (!sl || !part || !col || !eq(sl, "/") || !eq(col, ":") ||
                !au_name_start(part->chars))
                break;
            consume(a, Syntax__punctuation);
            string sub = expect_alpha(a);
            token st = element(a, -1);
            if (st) st->syntax = Syntax__namespace;
            aa = f(string, "%o/%o", aa, sub);
        }
        bb       = read_if(a, ":") ? expect_alpha(a) : null;
        cc       = bb && read_if(a, ":") ? expect_alpha(a) : null;

        mod = find_module((cstr)aa->chars);
        // the module being compiled is never its own import (qemu:qemu)
        if (mod == a->autype) mod = null;
        Au_t f = mod ? f : find_type((cstr)aa->chars, null);

        if (mod) {
            if (!mpath) mpath = array(alloc, 32);
            push(mpath, (Au)string(mod->ident));
        }
        else if (f && inherits(f, typeid(codegen)))
            is_codegen = f;
        else if (next_is(a, ".")) {
            while (read_if(a, ".")) {
                if (!mpath) {
                    mpath = array(alloc, 32);
                    push(mpath, (Au)(cc ? cc : bb ? bb
                                      : aa   ? aa
                                             : (string)null));
                }
                string ident = read_alpha(a);
                push(mpath, (Au)ident);
            }
        } else {
            mpath = array(alloc, 32);
            string f = cc ? cc : bb ? bb
                             : aa   ? aa
                                    : (string)null;
            if (index_of(f, ".") >= 0) {
                array sp = split(f, ".");
                array sh = shift(sp);
                push(mpath, (Au)sh);
            } else if (f) {
                push(mpath, (Au)f);
                single = f;
            }
        }

        // read commit if given
        if (read_if(a, "/"))
            commit = read_compacted(a);
    }

    // `import <silver-module> with ext1 ext2 …` — each `ext` is an ext.ag file in
    // THIS module's dir, headed `extend <module>`, compiled into the imported
    // module's build. validated below as silver-module-only (errors for C headers,
    // git deps, codegen, and sub-module/extension imports).
    if (read_if(a, "with")) {
        token wt = element(a, -1);
        if (wt) wt->syntax = Syntax__keyword;
        path mdir = a->module_file ? parent_dir(a->module_file) : a->module;
        for (;;) {
            string en = read_alpha(a);
            validate(en, "import with: expected extension name");
            token et = element(a, -1);
            if (et) et->syntax = Syntax__type;
            path ep = f(path, "%o/%o.ag", mdir, en);
            validate(file_exists("%o", ep),
                "import with: extension '%o.ag' not found in %o", en, mdir);
            if (!with_exts) with_exts = array(8);
            push(with_exts, (Au)hold(ep));
            if (!read_if(a, ",")) break;
        }
    }

    array includes = array(32);
    array include_toks = array(32);   // each header's token: a miss names its line
    string first_include = null;

    // determine includes, uri, and config
    // includes for this import
    token lt = is_codegen ? null : read_if(a, "<");
    if (lt) {
        // the angle brackets are punctuation (same kind as '['); the header path inside is
        // colored like a string so `import <sys/wait.h>` reads as keyword + punct + path.
        lt->syntax = Syntax__punctuation;
        for (;;) {
            string f = read_alpha_any(a);
            validate(f, "expected include");
            token ft = element(a, -1);
            if (ft) ft->syntax = Syntax__str;

            if (!first_include)
                first_include = f;

            // we may read: something/is-a.cool\file.hh.h
            while (next_is_neighbor(a) && (!next_is(a, ",") && !next_is(a, ">")))
                concat(f, (string)next(a, Syntax__str));

            push(includes, (Au)f);
            push(include_toks, (Au)ft);

            if (!read_if(a, ",")) {
                token n = read_if(a, ">");
                validate(n, "expected '>' after include, list, of, headers");
                n->syntax = Syntax__punctuation;
                break;
            }
        }
    }

    // `from <url>` names the repo; it must be read before the body
    // read below swallows the rest of the line as config
    // `from <host>` (no scheme) is a change of remote: the names
    // resolve on that host, never on our own
    string from_host = null;
    if (read_if(a, "from")) {
        token ut = read_compacted(a); // the lexer split https://host/owner/project
        validate(ut, "expected uri");
        if (strstr(ut->chars, "://"))
            uri = hold(string(ut->chars));
        else {
            from_host = remote_host(ut->chars);
            validate(from_host, "from %s: unknown remote (a url, a host "
                "like gitlab.com, or github / gitlab / codeberg / "
                "bitbucket)", ut->chars);
            ut->syntax = Syntax__namespace;
        }
    }

    map define_map = null;
    bool import_cpp = false;
    // a C++ header by its extension: .hpp marks the unit
    if (includes) each(includes, string, inc) {
        cstr dot = strrchr(inc->chars, '.');
        if (dot && (strcmp(dot, ".hpp") == 0 || strcmp(dot, ".hh") == 0 ||
                    strcmp(dot, ".hxx") == 0))
            import_cpp = true;
    }
    array b = hold(import_conditionals(a, read_body(a)));
    if (len(b)) {
        array bt = compact_tokens(b);
        each(bt, string, tcx)
            if (starts_with(tcx, "-std=c++"))
                import_cpp = true;
        if (!a->frameworks)
            a->frameworks = hold(map(16));
        import_libs(a, bt, a->libs, a->frameworks);
        if (!a->include_paths)
            a->include_paths = hold(array(16));
        if (!define_map)
            define_map = map(hsize, 16);
        import_include_paths(a, bt, a->include_paths);
        import_defines(a, b, define_map);
        // bare -DNAME (no =) is a consumer define, not build config
        each(bt, string, t)
            if (starts_with(t, "-D") && !strchr(t->chars, '='))
                set(define_map, (Au)mid(t, 2, len(t) - 2), (Au)_bool(true));
    }

    map defs = len(b) ? map() : null;
    bool is_fields = false;
    if (defs) {
        push_tokens(a, (tokens)b, 0);
        // every `name: value` line is a config input; reading only the
        // first dropped the rest silently
        while (peek_fields(a)) {
            is_fields = true;
            Au k = parse_field(a, null);
            verify(read_if(a, ":"), "expected : after field");
            bool is_const = false;
            array tokens = read_expression(a, null, &is_const);
            validate(tokens, "expected expression");
            set(defs, (Au)k, (Au)tokens);
        }
        pop_tokens(a, false);
    }
    if (b && b->count) b = import_ifdef(a, b);
    array all_config = (is_fields || (!b || !b->count)) ? array() : compact_tokens(b);

    map props = map();

    // this invokes import by git; a local repo may be possible but not very usable
    // arguments / config not stored / used after this
    // run with these, or compile with these?
    // its obviously a major nightmare to control namespace for configuration of module
    // it would need to follow the same cache rules below
    // loading at runtime does seem a better idea
    if (next_is(a, "[")) {
        verify(!mod, "run-time module imported -- configuration cannot be applied");
        array b = read_body(a);
        int index = 0;
        while (index < len(b)) {
            verify(len(b) - index >= 3, "expected prop: value for codegen object");
            token prop_name  = (token)b->origin[index++];
            token col        = (token)b->origin[index++];
            token prop_value = (token)b->origin[index++];

            verify(eq(col, ":"), "expected prop: value for codegen object");
            set(props, (Au)string(prop_name->chars), (Au)string(prop_value->chars));
        }
    }
    
    string external_name = null;
    string import_address = null;
    path   external_product = null;
    // a cross build's loadable copy: built for THIS machine, never linked
    path   host_product = null;
    string framework = framework_import_name(mpath, single);
    bool   is_framework_import = !!framework;

    if (is_framework_import) {
        if (!a->frameworks)
            a->frameworks = hold(map(16));
        set(a->frameworks, framework_name(framework), _bool(true));
        if (!len(includes))
            push(includes, (Au)f(path, "%o/%o.h", framework, framework));
    }

    if (is_framework_import) {
    } else if (!is_codegen && aa && !bb && !commit && !from_host) {
        path m = module_exists(a, mpath, true, &is_binary); // useful to resolve in either case

        if (!is_binary && m) {
            module_source = hold(m);
        } else if (is_binary && m) {
            lib_path = hold(m);
            string built_name = stem(m);
            if (strlen(lib_pre) && starts_with(built_name, lib_pre))
                built_name = mid(built_name, strlen(lib_pre),
                    len(built_name) - strlen(lib_pre));
            string local_prefix = is_silver_repo(a)
                ? string("silver") : a->git_owner;
            string names[3] = {
                local_prefix ? f(string, "%o-%o", local_prefix, aa) : null,
                f(string, "silver-%o", aa), aa
            };
            string share_name = null;
            for (int n = 0; n < 3 && !share_name; n++) {
                if (!names[n]) continue;
                int nl = len(names[n]);
                if (starts_with(built_name, cstring(names[n])) &&
                    (len(built_name) == nl || built_name->chars[nl] == '-'))
                    share_name = names[n];
            }
            if (share_name) {
                silver og = a;
                while (og->is_external) og = (silver)og->is_external;
                path module_install = parent_dir(parent_dir(m));
                collect_resource_dirs(og->resources,
                    f(path, "%o/share/%o", module_install, share_name));
                external_name = hold(share_name);
            }
        }
        
        // if the module is built into our run-time already, we support this
        if (mod && !module_source) {
            set(a->libs, string(mod->ident), (Au)_bool(true));
            // silver's api is aether's types; a dynamiclib on macOS resolves
            // every symbol at link, so the module that calls them links it too
            if (eq(string(mod->ident), "silver"))
                set(a->libs, string("aether"), (Au)_bool(true));
            external_name = hold(string(mod->ident));
        } else if (!mod && !module_source && !lib_path) {
            prev(a);
            error("could not find module %o", mpath);
        }
        
    } else if (is_codegen) {
        // a codegen class: nothing to fetch or build
    } else if (aa && !bb) {
        project     = aa;
    } else {
        user        = aa;
        project     = bb;
    }

    // your own namespace IS this repository: owner:project naming the repo
    // we stand in resolves locally — no clone, no overlay, no extra syntax
    if (!entry && user && project && cc && !module_source && !lib_path &&
        a->git_owner && a->git_project &&
        cmp(user, a->git_owner->chars) == 0 &&
        cmp(project, a->git_project->chars) == 0) {
        path lm = f(path, "%s/%o/%o.ag", SILVER, cc, cc);
        if (file_exists("%o", lm)) {
            print("[silver] %o:%o is this repository — using local %o", user, project, cc);
            module_source = hold(lm);
        }
    }

    if (project && !lib_path && !module_source) {
        if (aa && bb && cc)
            import_address = commit
                ? f(string, "%o:%o:%o/%s", aa, bb, cc, commit->chars)
                : f(string, "%o:%o:%o", aa, bb, cc);
        else if (aa && bb)
            import_address = commit
                ? f(string, "%o:%o/%s", aa, bb, commit->chars)
                : f(string, "%o:%o", aa, bb);
        else if (aa)
            import_address = commit
                ? f(string, "%o/%s", aa, commit->chars)
                : aa;

        string path_str = string();
        // cc is the module selector, never a blob path
        if (len(mpath) && !cc) {
            string str_mpath = join(mpath, "/") ? cc : string("");
            path_str = len(str_mpath) ? f(string, "blob/%o/%o", commit, str_mpath) : string("");
        }
        if (!uri) // `from` named the repo already
            uri = f(string, "https://%o/%o/%o%s%o",
                    from_host ? from_host : service, user, project,
                    cast(bool, path_str) ? "/" : "", path_str);
    }

    validate(!with_exts || (module_source && !is_codegen),
        "import with: only valid for a silver module (not a C header, git dep, or codegen)");

    // a url import has no checkout: run only its `>` commands, read from
    // all_config exactly as a repo import reads them. a failing command
    // is an import error -- no hand-woven && chains in the .ag
    if (utok) {
        // the cache proves the fetch, not its artifacts: a --clean or a
        // wiped share bundle drops them, so the > lines always run
        {
            array cmds = import_build_commands(all_config, ">");
            each(cmds, string, cmd) {
                string icmd = import_expand(a, cmd);
                int    rc   = command_exec((command)icmd, a->verbose);
                verify(rc == 0, "import: command failed (%i): %o", rc, icmd);
            }
        }
        // null reads as parse failure in the statement loop
        return e_noop(a, null);
    }

    validate(!cc || uri,
        "module selector %o: only valid on a git import", cc);
    if (uri) {
        checkout(a, path(uri->chars), (string)commit,
                 import_build_commands(all_config, ">"),
                 import_build_commands(all_config, ">>"),
                 import_config(all_config),
                 import_env(all_config),
                 cc,
                 import_address ? import_address : external_name, entry);
        if (entry && *entry) return null;
        // an uninstall walks the imports for their ledgers only
        if (a->uninstall) return e_noop(a, null);
        // the project's .pc names where its headers went (a subfolder)
        if (project) {
            if (!a->include_paths) a->include_paths = hold(array(16));
            pc_include_paths(a, f(string, "%o/lib/pkgconfig/%o.pc", a->install, project), a->include_paths);
        }
        bool has_link = false;
        if (!a->frameworks)
            a->frameworks = hold(map(16));
        for (int fi = 0; fi < len(all_config); fi++) {
            string t = (string)all_config->origin[fi];
            if (starts_with(t, "-l")) {
                set(a->libs, (Au)mid(t, 2, len(t) - 2), (Au)_bool(true));
                has_link = true;
            } else if (starts_with(t, "-framework") && fi + 1 < len(all_config)) {
                string fw = framework_name((string)all_config->origin[++fi]);
                set(a->frameworks, fw, _bool(true));
            }
        }
        // auto-link: if no -l specified, use the project name (only if lib exists)
        if (!has_link && project) {
            string lib_check = f(string, "%o/lib/%s%o%s", a->install, lib_pre, project, lib_ext);
            if (file_exists("%o", lib_check))
                set(a->libs, (Au)project, (Au)_bool(true));
        }
        // rust checkout: cbindgen wrote include/<project>.h — import it
        // automatically when the user listed no headers
        if (project && !len(includes)) {
            path rust_checkout = user
                ? f(path, "%o/checkout/%o/%o", a->root_path, user, project)
                : f(path, "%o/checkout/%o", a->root_path, project);
            if (file_exists("%o/Cargo.toml", rust_checkout)) {
                path rust_h = f(path, "%o/include/%o.h", a->install, project);
                if (file_exists("%o", rust_h))
                    push(includes, (Au)rust_h);
            }
        }
    } else if (module_source) {
        path module = parent_dir(module_source);

        bool ag = eq(ext(module_source), "ag");
        bool c  = is_native_source_ext(a, ext(module_source));
        bool is_extension = ag && compare(parent_dir(module_source), absolute(a->module)) == 0;
        verify(!ag || is_extension || compare(stem(module_source), stem(module)) == 0, "silver expects identical module stem");
        validate(!with_exts || (ag && !c && !is_extension),
            "import with: only valid for a silver module, not a native source or sub-module");

        
        // we should turn on object tracking here, as to trace which objects are still in memory after we drop
        // the simple ternary statement allows us to give an og silver
        // og silver is keeper of artifacts
        if (c) {
            // handled after 'as' is read
        } else {
            if (is_extension) {
                parse_extension(a, module_source);
            } else if (ag && internal_source(a, module_source)) {
                embedded = internal_import(a, module_source, defs, with_exts);
                external_name = embedded->share_name;
            } else {
                // artifacts/resources scope to the nearest install owner,
                // so an overlay build stays inside its own install
                silver og = a;
                while (og->is_external &&
                       compare(((silver)og->is_external)->install, og->install) == 0)
                    og = (silver)og->is_external;

            {
                Au_t f = find_module("vulkan2");
                // hand the `with` extensions to the about-to-be-built external via a
                // transient static (silver_init reads it at the top) — the prop-pair
                // ctor is already at its 22-arg max, and the external builds in init.
                // a cross build still has to LOAD this import: the compiler
                // runs on THIS machine, so build a host copy first and keep
                // its product for the loader. the device copy links
                if (a->device && len(a->device)) {
                    g_host_build = true;
                    if (a->base_install) aether_overlay(a->install, a->base_install);
                    silver host  = silver(module, module, breakpoint, a->breakpoint,
                        verbose, a->verbose, is_external, og, is_child, a, release, a->release, clean, false,
                        format, og->format,
                        defs, defs, debug_type, a->debug_type, debugmember, a->debugmember);
                    g_host_build = false;
                    if (host && host->product) host_product = hold(host->product);
                }
                g_import_with = with_exts;
                // a prescanned import is already building: collect it
                // a silver module import is shared: an uninstall leaves it be
                if (a->uninstall) return e_noop(a, null);
                silver external = with_exts ? null : bg_build_take(module);
                if (!external) {
                    if (a->base_install) aether_overlay(a->install, a->base_install);
                    external = silver(module, module, breakpoint, a->breakpoint,
                        verbose, a->verbose, is_external, og, is_child, a, release, a->release, clean, false,
                        format, og->format,
                        defs, defs, debug_type, a->debug_type, debugmember, a->debugmember);
                }
                g_import_with = null;
                // its whole source tree, not its main file alone: an edit to
                // any file of it (trinity's vk.ag) rebuilds what imports it
                if (external && external->module_file && external->tree && a->tree)
                    set(a->tree, (Au)external->module_file, (Au)external->tree);
                // its own settings: the shape check (.deps) cannot build it
                if (with_exts || (defs && len(defs)) || (a->device && len(a->device))
                        || a->base_install)
                    a->deps_partial = true;
                Au_t f2 = find_module("vulkan2");
                // these should be the only two objects remaining.
                external_name    = silver_install_name(external);
                external_product = hold(external->product);

                // the artifact keeper can be an instance that never reached the
                // tail of silver_init (an out-of-tree app on a --clean build):
                // artifacts is null there, and index_of walks a null array
                if (!og->artifacts) og->artifacts = hold(array(32));
                if (!a->artifacts)  a->artifacts  = hold(array(32));

                // the artifact keeper can be an instance that never reached the
                // tail of silver_init (an out-of-tree app, --clean): artifacts
                // is null there and index_of walks a null array
                if (!og->artifacts) og->artifacts = hold(array(32));
                if (!a->artifacts)  a->artifacts  = hold(array(32));

                if (external_product) {
                    if (index_of(og->artifacts, (Au)external_product) < 0) {
                        push(og->artifacts, (Au)external_product);
                    }
                    // credit the importing module too — a module built as an
                    // external otherwise writes an EMPTY .artifacts and never
                    // notices its deps rebuilding (stale .so vs new trinity)
                    if (a != og && index_of(a->artifacts, (Au)external_product) < 0) {
                        push(a->artifacts, (Au)external_product);
                    }
                }

                if (external->module_file) {
                    if (index_of(og->artifacts, (Au)external->module_file) < 0) {
                        push(og->artifacts, (Au)external->module_file);
                    }
                }
                // propagate the external module's source files (its own extends,
                // e.g. trinity's Canvas.ag / element.ag) into the app's
                // artifacts so the host watch list (.source) covers them too.
                if (external->artifacts) {
                    each (external->artifacts, path, ext_src) {
                        const char *dot = strrchr(ext_src->chars, '.');
                        bool is_src = dot && (strcmp(dot, ".ag") == 0 ||
                                              strcmp(dot, ".c")  == 0 ||
                                              strcmp(dot, ".cc") == 0);
                        if (is_src && index_of(og->artifacts, (Au)ext_src) < 0)
                            push(og->artifacts, (Au)ext_src);
                    }
                }
                validate (!external->error, "error importing silver module %o", external);

                // propagate the external module's own external lib deps (e.g.
                // img -> -lpng -lz) into our link. its objects are merged into
                // this app and reference those symbols, which resolve only at
                // the final app link — copy before `external` is dropped.
                if (external->libs) {
                    pairs(external->libs, li) {
                        set(a->libs, (Au)hold(li->key), (Au)_bool(true));
                    }
                }

                drop(external);
                //drop(external); // this is to compensate for the initial hold in silver_init [ quirk for build in init ]
            }
                // a --format build skips build_product (no codegen/link), so an external
                // has no product → external_product is null. only link it when it exists;
                // --format doesn't link anyway, so skipping is correct (not a workaround).
                if (getenv("SILVER_DBG_PRODUCT"))
                    printf("[dbgprod] %s: host=%s external=%s\n",
                        external_name ? external_name->chars : "?",
                        host_product ? host_product->chars : "(null)",
                        external_product ? external_product->chars : "(null)");
                if (external_product)
                    set(a->libs, (Au)string(external_product->chars), (Au)_bool(true));
            } // end else (not frag)
        }

    }
    else if (is_codegen) {
        // model: 'x' lines under the import set the codegen's props
        if (defs) pairs(defs, di) {
            array vt = (array)di->value;
            token v0 = vt && len(vt) ? (token)vt->origin[0] : null;
            if (v0) set(props, (Au)string(((string)di->key)->chars),
                (Au)(instanceof(v0->literal, string) ? (string)v0->literal : string(v0->chars)));
        }
        cg = (codegen)construct_with(is_codegen, (Au)props, null);
        cg->mod = (aether)a;
    }

    if (next_is(a, "as")) {
        consume(a, Syntax__none);
        namespace = hold(read_alpha(a));
        validate(namespace, "expected alpha-numeric %s",
                 is_codegen ? "alias" : "namespace");
    } else if (is_codegen) {
        namespace = hold(string(is_codegen->ident));
    }

    // native sub-module: compile, and include .h if present
    string ext = module_source ? ext(module_source) : null;
    if (module_source && is_native_source_ext(a, ext)) {
        path   dir    = parent_dir(module_source);
        string name   = stem(module_source);
        path   header = f(path, "%o/%o.h", dir, name);
        if (file_exists("%o", header))
            push(includes, (Au)string(header->chars));
        else if (eq(ext, "rs")) {
            // no hand-written header: cbindgen emits the extern "C" surface
            path gen = f(path, "%o/%o.h", a->build_dir, name);
            string cbg = f(string, "%o/bin/cbindgen", a->base_install ? a->base_install : a->install);
            if (!file_exists("%o", cbg)) cbg = string("cbindgen");
            validate(exec(a->verbose, "%o --lang c -o %o %o", cbg, gen, module_source) == 0,
                "cbindgen failed for %o", module_source);
            push(includes, (Au)gen);
        }
        if (!a->implements)
            a->implements = hold(array(2));
        push(a->implements, (Au)module_source);
    }

    // hash. for cache.  keep cache warm
    int to = a->cursor;
    array tokens = array(alloc, to - from + 1);
    for (int i = from; i < to; i++) {
        token t = (token)a->tokens->origin[i];
        push(tokens, (Au)t);
    }

    bool import_Au = !!external_name;
    if (!external_name && !is_framework_import) {
        if (project)
            external_name = project;
        else if (aa)
            external_name = aa;
        else if (first_include)
            external_name = first_include;
        else {
            fault("no identity found for import");
        }
    }

    bool is_au_rt = !module_source || eq(ext(module_source), "ag");
    import mdl = import(
        mod,                (aether)a,
        codegen,            cg,
        external_name,      external_name,
        external_product,   external_product,
        host_product,       host_product,
        tokens,             tokens,
        define_map,         define_map,
        module_source,      module_source,
        is_au_rt,           is_au_rt);

    push(a->imports, (Au)mdl);
    mdl->is_cpp = import_cpp;

    mdl->autype->alt = namespace ? cstr_copy(symbol_name((Au)namespace)->chars) : null;
    
    if (len(includes)) {
        //push_scope(a, (Au)mdl);
        mdl->include_paths = hold(array());

        // include each, collecting the clang instance for which we will invoke macros through
        int inc_i = 0;
        each(includes, string, inc) {
            path ipath = (Au_t)isa(inc) == typeid(string) ?
                aether_lookup_include((aether)a, (string)inc) : (path)inc;
            token itok = inc_i < len(include_toks) ? (token)include_toks->origin[inc_i] : null;
            inc_i++;
            // a header named on the import line that no include path holds
            // is the import's error, at that line: everything after it
            // would only report its missing types
            if (!ipath && itok) {
                string s = (string)formatter(
                    (Au_t)null, false, stderr, (Au)true, seq,
                    (symbol)"\n%o:%i:%i (%s:%i)\nimport: header <%o> not found in any include path",
                    (itok->source ? (Au)itok->source : (Au)a->module_file),
                    itok->line, itok->column, src_file(__FILE__), __LINE__, inc);
                if (level_err >= fault_level) halt(s, itok);
            }
            if (ipath) {
                push(mdl->include_paths, (Au)ipath);
                if (a->internal_owner) {
                    string dir = f(string, "%o/", a->module_path);
                    if (starts_with((string)ipath, dir->chars))
                        set(a->tree, (Au)ipath, (Au)map(hsize, 8));
                }
            }
        }
    }


    // loads the actual library here -- DO NOT integrate external->autype module; we load it direct with our own
    // and let the runtime register itself
    // this is so we may be Au-centric, and language agnostic
    if (getenv("SILVER_DBG_PRODUCT"))
        printf("[dbgprod:mdl] %s host=%s external=%s codegen=%d\n",
            mdl->external_name ? mdl->external_name->chars : "?",
            mdl->host_product ? mdl->host_product->chars : "(null)",
            mdl->external_product ? mdl->external_product->chars : "(null)",
            is_codegen ? 1 : 0);
    if (embedded) {
        aether_import_internal((aether)a, external_name, embedded->autype);
        mdl->autype->is_closed = true;
    } else if (!is_codegen && (import_Au || mod || lib_path)) {
        // its tests run as it loads: from its own project's folder
        path   own = (module_source && eq(ext(module_source), "ag")) ?
            project_of(absolute(module_source)) : null;
        string was = getenv("SILVER_STARTUP") ?
            string(getenv("SILVER_STARTUP")) : null;
        if (own) setenv("SILVER_STARTUP", own->chars, 1);
        import_Au(a,
            mdl->external_name,
            // the loader runs HERE: prefer the host copy on a cross build
            mdl->host_product     ? (Au)mdl->host_product :
            mdl->external_product ? (Au)mdl->external_product : mod ? (Au)mod : (Au)lib_path);
        if (own && was) setenv("SILVER_STARTUP", was->chars, 1);
        else if (own)   unsetenv("SILVER_STARTUP");
        mdl->autype->is_closed = true;
        // the loader took the host copy; the link must take the device's
        if (mdl->host_product && mdl->external_product &&
            compare(mdl->host_product, mdl->external_product) != 0) {
            if (getenv("SILVER_DBG_PRODUCT"))
                printf("[dbgprod:swap] host=%s -> device=%s\n",
                    mdl->host_product->chars, mdl->external_product->chars);
            map_rm(a->libs, (Au)string(mdl->host_product->chars));
            set(a->libs, (Au)string(mdl->external_product->chars), (Au)_bool(true));
        }
    }

    //mdl->autype->is_closed = true;
    mdl->lib_path = hold(lib_path);
    mdl->module_source = hold(module_source);

    if (is_codegen) {
        string name = namespace ? (string)namespace : string(is_codegen->ident);
        set(a->codegens, (Au)name, (Au)mdl->codegen);
    }

    return (enode)mdl;
}

void assign_if_cond(aether a, enode targ, enode cond, subprocedure expr);
enode is_set(enode n, evar prop);

enode assign_builder(silver a, enode targ, array post_const) { sequencer
    int level = a->expr_level;
    a->expr_level++;
    push_tokens(a, (tokens)post_const, 0);
    // { tokens } defaults parse biased by the member's own type
    bool kw = next_is(a, "{");
    enode expr = parse_expression(a, targ ? (etype)evar_type((evar)targ) : null, kw, true);
    pop_tokens(a, false);
    a->expr_level = level;
    return expr;
}

// works for class and module init
void silver_build_user_initializer(silver a, enode prop) {
    if (prop && prop->autype && prop->autype->member_type == AU_MEMBER_VAR && prop->initializer) {
        // skip if this member was already set by constructor props
        if (a->init_props && prop->autype->ident) {
            bool in_props = false;
            pairs(a->init_props, p) {
                string k = (string)instanceof(p->key, string);
                if (k && strcmp(k->chars, prop->autype->ident) == 0) {
                    in_props = true; break;
                }
            }
            if (in_props) return;
        }

        verify (!instanceof(prop->initializer, enode), "unexpected enode");
        array initializer = (array)prop->initializer;
        array post_const = parse_const(a, (array)prop->initializer);
        subprocedure set_if = subproc(a, assign_builder, post_const);
        efunc  ctx = context_func(a);

        // establish statement_origin so deep aether allocations in this
        // init path can stamp source/line on every Au they create.
        token saved_origin = a->statement_origin;
        if (len(initializer))
            a->statement_origin = hold((token)initializer->origin[0]);
        else if (ctx && ctx->origin_token)
            a->statement_origin = hold(ctx->origin_token);

        if (is_class(prop->autype->context) && !prop->autype->is_static) {
            Au_t    f  = (Au_t)ctx->autype->args.origin[0];
            evar instance = (evar)u(enode, (Au_t)f);
            enode L = access(instance, string(prop->autype->ident));
            enode set = is_set((enode)instance, (evar)prop);
            // binding stamp: member defaults log as 'Class:member'
            a->bind_name   = prop->autype->ident;
            a->bind_holder = prop->autype->context;
            a->bind_au     = prop->autype->src;
            a->attrib_build = !!(prop->autype->traits & AU_TRAIT_IS_ATTRIB);
            assign_if_cond((aether)a, (enode)L, set, set_if);
            a->attrib_build = false;
            a->bind_name   = null;
            a->bind_holder = null;
            a->bind_au     = null;

        } else {

            bool   is_module_mem = prop->autype->context == a->autype;

            push_tokens(a, (tokens)initializer, 0);
            enode L = (enode)prop;

            etype mdl = canonical(prop);
            e_assign(a, L, (Au)parse_expression(a, mdl, false, true), OPType__assign);

            pop_tokens(a, false);
        }
        a->statement_origin = saved_origin;
    }
}

// emit an override-member's initializer at construction time. `alloc` is the
// instance being constructed; `override_member` is the derived-class member
// with is_override=true. the assignment targets the INHERITED slot so base
// class init code reads the overridden value.
void silver_emit_override_init(silver a, enode instance, Au_t override_member) {
    if (!override_member || !override_member->is_override) return;
    enode prop = u(enode, override_member);
    if (!prop || !prop->initializer) return;
    array initializer = (array)prop->initializer;
    if (!len(initializer)) return;
    a->statement_origin = hold((token)initializer->origin[0]);
    array post_const = parse_const(a, initializer);
    subprocedure set_if = subproc(a, assign_builder, post_const);
    enode L = e_inherited_access((aether)a, instance, override_member);
    // a prop passed at the call site outranks the override's default
    enode set = is_set(instance, (evar)prop);
    assign_if_cond((aether)a, L, set, set_if);
}

// emit all override initializers for alloc before the parent init chain runs.
// called from aether_apply_overrides via the emit_overrides callback.
void silver_emit_overrides_cb(silver a, enode alloc) {
    Au_t alloc_type = alloc->autype;
    if (!alloc_type) return;
    Au_t cur = alloc_type;
    while (cur && cur != typeid(Au)) {
        if (cur->context && cur->context != typeid(Au)) {
            for (int i = 0; i < cur->members.count; i++) {
                Au_t mb = (Au_t)cur->members.origin[i];
                if (mb->member_type == AU_MEMBER_VAR && mb->is_override)
                    silver_emit_override_init(a, alloc, mb);
            }
        }
        if (cur->context == cur) break;
        cur = cur->context;
    }
}

// build attrib initializer: parse tokens and return the constructed object
enode silver_build_attrib_value(silver a, evar var) {
    if (!var || !var->initializer) return null;
    array init_tokens = (array)var->initializer;
    if (!len(init_tokens)) return null;
    push_tokens((aether)a, (tokens)init_tokens, 0);
    etype attrib_type = etype_prep((aether)a, var->autype->src);
    enode constructed = parse_expression(a, attrib_type, false, true);
    pop_tokens((aether)a, false);
    return constructed;
}

i64 path_wait_for_change(path, i64, i64);

static string uccase(string s) {
    string u = ucase(s);
    do {
        int i = index_of(u, "-");
        if (i == -1)
            break;
        ((cstr)u->chars)[i] = '_';
    } while (1);
    return u;
}

// a silver identifier that is a C/C++/ObjC++ reserved word would be illegal as a
// C struct field or function name (e.g. `volatile : bool` -> `unsigned long
// volatile:1;`). emitted code is offset/index based at the aether level, so the
// C name is free to be mangled — append '_' to dodge the collision.
static bool is_c_reserved(symbol s) {
    // only keywords that never appear as a silver *type* reference — i.e.
    // declaration specifiers, statements and operators. primitive type names
    // (bool, int, char, float, void, ...) and ObjC type words (id) are left
    // alone because the schema emits them as real types.
    static symbol kw[] = {
        "auto","break","case","const","continue","default","do","else","extern",
        "for","goto","if","inline","register","restrict","return","sizeof",
        "static","switch","typedef","volatile","while","enum","struct","union",
        "class","new","delete","this","operator","namespace","template","typename",
        "virtual","friend","using","try","catch","throw","explicit","mutable",0 };
    for (int i = 0; kw[i]; i++)
        if (strcmp(s, kw[i]) == 0) return true;
    return false;
}

static string cname(string s) {
    string u = string(chars, s->chars);
    do {
        int i = index_of(u, "-");
        if (i == -1)
            break;
        ((cstr)u->chars)[i] = '_';
    } while (1);
    if (is_c_reserved(u->chars))
        u = f(string, "%o_", u);
    return u;
}

static string method_def(enode emem) {
    string name = cname(string(emem->autype->ident));
    return f(string,
             "#ifndef %o\n\t#define %o(I,...) ({{ __typeof__(I) _i_ = I; ftableI(_i_)->ft.%o(_i_, ## __VA_ARGS__); }})\n#endif\n",
             name, name, name);
}

static string type_name(Au a) {
    Au_t au = au_arg(a);
    if (au && au->member_type == AU_MEMBER_VAR) {
        au = au->src;
    }
    return au ? string(au->alt ? au->alt : au->ident) : null;
}

// anonymous pointer types (vec T, opaque handles) have no C typedef
// name; they are single pointer slots in a C signature: emit ARef
static string carg_name(etype t) {
    Au_t au = t ? au_arg_type((Au)t->autype) : null;
    if (au && au->is_pointer && !au->ident) return string("ARef");
    return cname(cast(string, t));
}

// whether an import contributes its own generated header to our import header.
// binary/C-wrapped modules (!is_au_rt) always do. silver .ag modules only do
// when they are standalone (their own header exists) — modules that `extend`
// us are inlined into our own header and built-ins like `vec` live in Au.
static bool import_emits_header(silver a, import im) {
    if (!im->external_name) return false;
    if (!im->is_au_rt)      return true;
    return file_exists("%o/include/%o/%o", a->install, im->external_name, im->external_name);
}

// emit `#define Name_schema(...)` + `declare_struct(Name)` for every struct.
// called before the class schemas so a class can use a struct by value.
static void write_struct_schemas(silver a, FILE* module_f) {
    #undef write
    #undef line
    #define write(f,s,...) fputs(fmt(s     __VA_OPT__(,) __VA_ARGS__)->chars, f)
    #define line(f,s,...)  fputs(fmt(s"\n" __VA_OPT__(,) __VA_ARGS__)->chars, f)
    members(a->autype, m) {
        if (m->is_struct && !m->is_system && !m->is_schema) {
            string n = cname(type_name((Au)m));
            string base = m->src ? cname(string(m->src->ident)) : null;

            // schema macro: #define Name_schema(O, Y, T, ...) ...
            if (base)
                write(module_f, "#define %o_schema(O, Y, T, ...)", n);
            else
                write(module_f, "#define %o_schema(O, Y, ...)", n);

            members(m, mi) {
                line(module_f, "\\");
                string mn = cname(string(mi->ident));

                if (mi->member_type == AU_MEMBER_CONSTRUCT) {
                    // only i_struct_ctr
                    Au_t arg = mi->args.count > 1 ? (Au_t)mi->args.origin[1] : null;
                    if (arg) {
                        string arg_type = cname(type_name((Au)arg));
                        write(module_f, "    i_struct_ctr(O, Y, %o)", arg_type);
                    }
                } else if (is_func((Au)mi)) {
                    enode f = u(enode, mi);
                    string args = string();
                    bool first = true;
                    int arg_count = 0;
                    arg_types(mi, arg) {
                        if (f->target && first) {
                            first = false;
                            continue;
                        }
                        first = false;
                        etype aa = u(etype, arg);
                        if (len(args))
                            append(args, ",");
                        concat(args, carg_name(aa));
                        arg_count++;
                    }
                    string rtype = carg_name(u(etype, f->autype->rtype));
                    // count consecutive leading struct args for suffix
                    int struct_count = 0;
                    bool first2 = true;
                    arg_types(mi, arg2) {
                        if (f->target && first2) { first2 = false; continue; }
                        first2 = false;
                        if (au_arg_type((Au)arg2)->is_struct)
                            struct_count++;
                        else
                            break;
                    }
                    string suffix = struct_count == 0 ? string("") :
                                    struct_count == 1 ? string("_1") :
                                    struct_count == 2 ? string("_2") :
                                                        string("_3");
                    bool show_comma = len(args) > 0;
                    if (mi->is_static) {
                        write(module_f, "    i_struct_static%o(O, Y, %o, %o%s%o)", suffix, rtype, mn, show_comma ? ", " : "", args);
                    } else {
                        write(module_f, "    i_struct_method%o(O, Y, %o, %o%s%o)", suffix, rtype, mn, show_comma ? ", " : "", args);
                    }
                } else {
                    // prop
                    if (base)
                        write(module_f, "    i_struct_prop(O, Y, T, %o)", mn);
                    else {
                        string prop_type = cname(type_name((Au)mi));
                        // opaque/anonymous pointer handles lose their typedef
                        // name (type_name empty); they are single pointer slots,
                        // so emit the generic pointer ARef to match layout.
                        if (!prop_type || !prop_type->count)
                            prop_type = string("ARef");
                        write(module_f, "    i_struct_prop(O, Y, %o, %o)", prop_type, mn);
                    }
                }
            }
            line(module_f, "\n");

            if (base)
                line(module_f, "declare_struct(%o, %o)\n", n, base);
            else
                line(module_f, "declare_struct(%o)\n", n);
        }
    }
    #undef write
    #undef line
}

static FILE *open_generated_header(path file) {
    FILE *out = fopen(cstring(file), "wb");
    verify(out, "cannot write header %o (%s)", file, strerror(errno));
    return out;
}

void silver_write_header(silver a) {
    string m           = string(a->autype->ident);
    string module_sym  = silver_symbol_prefix(a);
    path   inc_root    = a->internal_owner ? a->build_dir : a->install;
    path   inc_path    = f(path, "%o/include", inc_root);
    path   module_dir  = f(path, "%o/%o",         inc_path, m);
    path   module_path = f(path, "%o/%o/%o",      inc_path, m, m);
    path   import_path = f(path, "%o/%o/import",  inc_path, m);
    path   init_path   = f(path, "%o/%o/init",    inc_path, m);
    path   intern_path = f(path, "%o/%o/intern",  inc_path, m);
    path   public_path = f(path, "%o/%o/public",  inc_path, m);
    path   method_path = f(path, "%o/%o/methods", inc_path, m); // lets store in the install path
    string NAME        = uccase(m);

    verify(make_dir(module_dir), "could not make dir %o", module_dir);

    // we still need to parse aliases where we subclass
    // LA

    FILE *import_f = open_generated_header(import_path);
    FILE *module_f = open_generated_header(module_path);
    FILE *intern_f = open_generated_header(intern_path);
    FILE *init_f   = open_generated_header(init_path);
    FILE *public_f = open_generated_header(public_path);
    FILE *method_f = open_generated_header(method_path);

    #undef  line
    #undef  write
    #undef write
    #undef line
    #define write(f,s,...) fputs(fmt(s     __VA_OPT__(,) __VA_ARGS__)->chars, f)
    #define line(f,s,...)  fputs(fmt(s"\n" __VA_OPT__(,) __VA_ARGS__)->chars, f)
    

    // write intern header
    line(intern_f, "#ifndef _%o_INTERN_", NAME);
    line(intern_f, "#define _%o_INTERN_", NAME);
    members(a->autype, m) {
        if (is_class(m)) {
            string n = cname(string(m->ident));
            line(intern_f,
                "#undef %o_intern", n);
            line(intern_f,
                "#define %o_intern(A,B,...) A##_schema(A,B, __VA_ARGS__)", n);
            // Native companions use this module's type globals.
            fprintf(intern_f, "#define %s_module_ %s\n",
                n->chars, module_sym->chars);
        }
    }
    line(intern_f, "#include <%o/%o>", m, m);
    line(intern_f, "#endif");

    // write public header
    line(public_f, "#ifndef _%o_PUBLIC_", NAME);
    line(public_f, "#define _%o_PUBLIC_", NAME);
    members(a->autype, m) {
        etype mdl = u(etype, m);
        if (is_class(m)) {
            string n = type_name((Au)m);
            line(public_f, "#ifndef %o_intern", n);
            line(public_f, "#define %o_intern(A,B,...) A##_schema(A,B##_EXTERN, __VA_ARGS__)", n);
            line(public_f, "#endif");
        }
    }
    line(public_f, "#endif");

    // write init header
    line(init_f, "#ifndef _%o_INIT_", NAME);
    line(init_f, "#define _%o_INIT_", NAME);

    // generate constructor macros for each class
    members(a->autype, m) {
        if (is_class(m)) {
            string n = cname(string(m->ident));
            line(init_f, "#define TC_%o(MEMBER, VALUE) ({ AF_set((u64*)&instance->af_bits, FIELD_ID(%o, MEMBER)); VALUE; })", n, n);
            fprintf(init_f, "#define _ARG_COUNT_IMPL_%s(_0, _1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, _17, _18, _19, _20, _21, _22, N, ...) N\n", n->chars);
            fprintf(init_f, "#define _ARG_COUNT_I_%s(...) _ARG_COUNT_IMPL_%s(__VA_ARGS__, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)\n", n->chars, n->chars);
            fprintf(init_f, "#define _ARG_COUNT_%s(...)   _ARG_COUNT_I_%s(\"Au object model\", ## __VA_ARGS__)\n", n->chars, n->chars);
            fprintf(init_f, "#define _COMBINE_%s_(A, B)   A##B\n", n->chars);
            fprintf(init_f, "#define _COMBINE_%s(A, B)    _COMBINE_%s_(A, B)\n", n->chars, n->chars);
            fprintf(init_f, "#define _N_ARGS_%s_0( TYPE)\n", n->chars);
            fprintf(init_f, "#define _N_ARGS_%s_1( TYPE, a) _Generic((a), TYPE##_schema(TYPE, GENERICS, Au) Au_schema(TYPE, GENERICS, Au) const void *: (void)0)((TYPE)(instance), a)\n", n->chars);
            for (int i = 2; i <= 22; i += 2) {
                if (i == 2)
                    fprintf(init_f, "#define _N_ARGS_%s_2( TYPE, a,b) instance->a = TC_%s(a,b);\n", n->chars, n->chars);
                else {
                    string args = string();
                    string prev_args = string();
                    for (int j = 0; j < i; j += 2) {
                        char letter = 'a' + j;
                        char next   = 'a' + j + 1;
                        if (len(args)) append(args, ", ");
                        concat(args, f(string, "%c,%c", letter, next));
                        if (j < i - 2) {
                            if (len(prev_args)) append(prev_args, ", ");
                            concat(prev_args, f(string, "%c,%c", letter, next));
                        }
                    }
                    char new_var = 'a' + (i - 2);
                    char new_val = 'a' + (i - 1);
                    fprintf(init_f, "#define _N_ARGS_%s_%d( TYPE, %s) _N_ARGS_%s_%d(TYPE, %s) instance->%c = TC_%s(%c,%c);\n",
                        n->chars, i, args->chars, n->chars, i - 2, prev_args->chars, new_var, n->chars, new_var, new_val);
                }
            }
            fprintf(init_f, "#define _N_ARGS_HELPER2_%s(TYPE, N, ...)  _COMBINE_%s(_N_ARGS_%s_, N)(TYPE, ## __VA_ARGS__)\n", n->chars, n->chars, n->chars);
            fprintf(init_f, "#define _N_ARGS_%s(TYPE,...)    _N_ARGS_HELPER2_%s(TYPE, _ARG_COUNT_%s(__VA_ARGS__), ## __VA_ARGS__)\n", n->chars, n->chars, n->chars);
            line(init_f, "#define %o(...) ({ \\", n);
            line(init_f, "    %o instance = (%o)alloc_dbg(typeid(%o), 1, __FILE__, __LINE__, seq); \\", n, n, n);
            line(init_f, "    _N_ARGS_%o(%o, ## __VA_ARGS__); \\", n, n);
            line(init_f, "    Au_initialize((Au)instance); \\");
            line(init_f, "    instance; \\");
            line(init_f, "})");
        }
    }

    // generate struct constructors
    members(a->autype, m) {
        if (m->is_struct && !m->is_system && !m->is_schema) {
            string n = cname(type_name((Au)m));
            line(init_f, "#define %o(...) structure_of(%o __VA_OPT__(,) __VA_ARGS__)", n, n);
        }
    }

    line(init_f, "#endif");
    line(init_f, "");
    line(init_f, "");


    // write module-name header
    line(module_f, "#ifndef _%o_",     NAME);
    line(module_f, "#define _%o_\n",   NAME);

    // importers read this header, not intern: they need the per-type module
    // tag too, and a default linkage for the types this module owns
    fprintf(module_f, "#ifndef AU_LINK_%s\n", module_sym->chars);
    fprintf(module_f, "#ifdef _WIN32\n#define AU_LINK_%s __attribute__((dllimport))\n",
        module_sym->chars);
    fprintf(module_f, "#else\n#define AU_LINK_%s\n#endif\n#endif\n\n",
        module_sym->chars);
    members(a->autype, mt) {
        if (!(mt->traits & AU_TRAIT_ENUM) && !is_rec((Au)mt)) continue;
        string tn = cname(string(mt->ident));
        fprintf(module_f, "#ifndef %s_module_\n#define %s_module_ %s\n#endif\n",
            tn->chars, tn->chars, module_sym->chars);
    }
    fprintf(module_f, "\n");

    // write enum schemas
    members(a->autype, m) {
        if (m->traits & AU_TRAIT_ENUM) {
            string n = cname(string(m->ident));
            write(module_f, "#define %o_schema(E,T,Y,...)", n);
            members(m, mi) {
                if (mi->member_type != AU_MEMBER_ENUMV) continue;
                line(module_f, "\\");
                i32 val = *(i32*)mi->value;
                write(module_f, "    enum_value(E,T,Y, %s, %i)", mi->ident, val);
            }
            line(module_f, "\n");
            line(module_f, "declare_enum(%o)\n", n);
        }
    }

    // forward declare all classes. aliases-to-class (e.g. `alias Elements : map`)
    // still need the forward typedef so members typed by the alias name resolve
    // to an (incomplete) pointer; only their declare_class body is skipped below.
    members(a->autype, m) {
        if (is_class(m))
            line(module_f, "forward(%o)", cname(type_name((Au)m)));
    }

    // forward declare all structs (value types), then emit their full
    // definitions BEFORE the class schemas below. a class may use a struct by
    // value — as a method parameter or a field — and source order does not
    // guarantee the struct was defined first (e.g. SVGPathBuilder.cmd_quad
    // takes `affine`, but `struct affine` appears later in the same file).
    // by-value fields need the complete struct, so structs must be fully
    // declared ahead of classes.
    members(a->autype, m) {
        if (m->is_struct && !m->is_system && !m->is_schema) {
            string sn = cname(type_name((Au)m));
            line(module_f, "typedef struct _%o %o;", sn, sn);
        }
    }
    write_struct_schemas(a, module_f);

    // write class schemas
    members(a->autype, m) {
        if (is_class(m) && !m->is_alias) {
            string n   = cname(type_name((Au)m));
            array  acl = etype_class_list(u(etype, m));

            // silver user classes carry an `fbits` prefix at struct offset 0
            // (a {i64, i64} bitset tracking which props were set during
            // construction). It is added by aether.c as the leading struct
            // member when emitting the LLVM type, but ONLY for the first
            // silver class in the inheritance chain — subclasses inherit
            // the parent's fbits via the parent's section. The C struct
            // needs the same 16 bytes of space at the same place, otherwise
            // C-side `a->field` reads land at the wrong offset.
            bool is_silver_class = m->is_class && !m->is_system && !m->is_c &&
                m->module != typeid(Au)->module;
            bool parent_is_silver_class = m->context && m->context->is_class &&
                !m->context->is_system && !m->context->is_c &&
                m->context->module != typeid(Au)->module &&
                m->context != typeid(Au);
            write(module_f, "#define %o_schema(A,B,...)", n);
            members(m, mi) {
                // a member that re-declares one from a FLATTENED user-class base
                // (e.g. `ModelViewProject Basic` restating proj/model/view) reuses
                // the inherited slot in aether's layout, so emitting it again is a
                // duplicate C field. only user-class bases are flattened — Au's own
                // members live behind the `au` pointer and never collide, so the
                // walk stops before Au (otherwise Image.source would wrongly match
                // Au's `source`).
                bool inherited = false;
                for (Au_t b = m->context; b && b != m && b != typeid(Au) && is_class(b); b = b->context)
                    if (find_member(b, mi->ident, 0, 0, false)) { inherited = true; break; }
                if (inherited)
                    continue;
                line(module_f, "\\", n);
                string mn = cname(string(mi->ident));
                u8 header_access = mi->access_type ? mi->access_type : interface_public;
                // these access modifiers carry no i_prop_<access>_* macro family;
                // their extra semantics (required/read-only) are tracked on the
                // Au_t (is_required/is_context), so the C struct treats them as
                // plain public fields.
                if (header_access == interface_mutable || header_access == interface_manual ||
                    header_access == interface_context || header_access == interface_expect ||
                    header_access == interface_action)
                    header_access = interface_public;
                string access_type = estring(typeid(interface), header_access);

                if (is_func((Au)mi)) {
                    enode f = u(enode, mi);
                    string args = string();
                    string i = f->target ? string("i") : string("s");
                    bool first = true;
                    arg_types(mi, arg) {
                        if (eq(i, "i") && first) {
                            first = false;
                            continue;
                        }
                        first = false;
                        etype aa = u(etype, arg);
                        if (len(args))
                            append(args, ",");
                        concat(args, carg_name(aa));
                    }

                    string rtype = carg_name(u(etype, f->autype->rtype));
                    bool show_comma = f->target && mi->args.count > 1 ||
                                     !f->target && mi->args.count > 0;
                    if (mi->is_override)
                        write(module_f, "M(A,B, %o,override,method,%o)", i, mn);
                    else
                        write(module_f, "M(A,B, %o,method,%o,%o,%o%s%o)",
                            i, access_type, rtype, mn, show_comma ? "," : "", args);
                } else {
                    string i        = !mi->is_static ? string("i") : string("s");
                    string meta     = string();
                    arg_list(mi, m) {
                        string n = type_name((Au)m);
                        if (meta->count)
                            append(meta, ", ");
                        concat(meta, n);
                    }
                    bool   has_meta = mi->args.count > 0;
                    string prop_type   = cname(type_name((Au)mi));
                    // members typed as an opaque C handle (e.g. VkBuffer ->
                    // VkBuffer_T*, or `new VkRenderPass[2]`) carry an anonymous
                    // pointer type whose typedef name was elided, so type_name
                    // returns empty. they are single `ptr` slots in the LLVM
                    // struct, so emit the generic pointer ARef to keep the C
                    // struct layout in sync (8 bytes). these are always intern
                    // and never referenced by C name from hand-written glue.
                    if (!prop_type || !prop_type->count)
                        prop_type = string("ARef");
                    // is_explicit_ref members ARE pointers (8 bytes). i_ref_*
                    // expands `R* N;` so declare_class_N sees a pointer slot
                    // matching LLVM's ptr emit. plain prop would emit `R N;`
                    // and inline the struct — layout drift.
                    symbol kind = mi->is_explicit_ref ? "ref" : "prop";
                    write(module_f, "M(A,B, %o,%s,%o,%o,%o%s%o)",
                        i, kind, access_type, prop_type, mn, has_meta ? "," : "", meta);
                }
            }
            line(module_f, "\n");


            int count = len(acl) - 1;
            string extra = string("");
            if (count > 1)
                extra = fmt("_%i", count);
            string classes = string();
            etype Au_cl = etypeid(Au);
            acl = reverse(acl);
            each(acl, etype, c) {
                if (c == Au_cl) break;
                string s = cast(string, c);
                if (classes->count)
                    append(classes, ",");
                concat(classes, s);
            }
            line(module_f, "declare_class%o(%o)\n", extra, classes);
        }
    }
    line(module_f, "#endif");

    // write methods (guarded for C++ — Au macros clash with stdlib)
    line(method_f, "#ifndef _%o_METHODS_", NAME);
    line(method_f, "#define _%o_METHODS_", NAME);
    line(method_f, "#ifndef __cplusplus");
    members(a->autype, m) {
        if (is_class(m) && !m->is_alias) {
            members(m, mi) {
                efunc fn = u(efunc, mi);
                if   (fn)  line(method_f, "%o", method_def((enode)fn));
            }
        }
    }
    line(method_f, "#endif /* __cplusplus */");
    line(method_f, "#endif");
    fclose(method_f);


    // a system header is written bare so the target's own search path
    // resolves it: the file is shared by every platform's build
    #define IMPORT_INCLUDE(i) ({ \
        string _s = string(((path)(i))->chars); \
        string _sr = a->sysroot ? f(string, "%o/usr/include/", a->sysroot) : null; \
        if (_sr && starts_with(_s, _sr->chars)) _s = mid(_s, len(_sr), len(_s) - len(_sr)); \
        else if (starts_with(_s, "/usr/include/")) _s = mid(_s, 13, len(_s) - 13); \
        _s; })
    // write import header
    line(import_f, "#ifndef _%o_IMPORT_",   NAME);
    line(import_f, "#define _%o_IMPORT_\n", NAME);
    // C++ imports carry their own linkage; they cannot sit in extern "C"
    each(a->imports, import, im) {
        if (!im->is_cpp) continue;
        line(import_f, "#ifdef __cplusplus");
        each(im->include_paths, path, i)
            line(import_f, "#include <%o>", IMPORT_INCLUDE(i));
        line(import_f, "#endif");
    }
    line(import_f, "#ifdef __cplusplus");
    line(import_f, "extern \"C\" {");
    line(import_f, "#endif");

    each(a->imports, import, im) {
        if (im->is_cpp) continue;
        each(im->include_paths, path, i)
            line(import_f, "#include <%o>", IMPORT_INCLUDE(i));
    }

    line(import_f, "#include <Au/public>");
    each(a->imports, import, im) {
        if (import_emits_header(a, im))
            line(import_f, "#include <%o/public>", im->external_name);
    }
    line(import_f, "#include <Au/Au>");
    each(a->imports, import, im) {
        if (import_emits_header(a, im))
            line(import_f, "#include <%o/%o>", im->external_name, im->external_name);
    }
    line(import_f, "#include <%o/intern>",  a->name);
    line(import_f, "#include <%o/%o>",      a->name, a->name);
    line(import_f, "#include <%o/methods>", a->name);
    line(import_f, "#include <undefcpp.h>");
    //line(import_f, "#ifndef __cplusplus");
    line(import_f, "#include <Au/init>");
    each(a->imports, import, im) {
        if (import_emits_header(a, im))
            line(import_f, "#include <%o/init>", im->external_name);
    }
    line(import_f, "#include <Au/methods>");
    each(a->imports, import, im) {
        if (import_emits_header(a, im))
            line(import_f, "#include <%o/methods>", im->external_name);
    }
    // a module's own /init (the per-type X(...) prop-pair constructor macros) is
    // NOT emitted into its import: C++ TUs construct via new0(T, ...) (generic
    // _N_ARGS in macros.h), and C modules that want the X(...) form include
    // <module/init> directly. emitting it here triggers a preprocessor
    // "unterminated conditional" cascade (and the clang-22 large-macro bug).
    //line(import_f, "#include <%o/init>", a->name);
    line(import_f, "#ifdef __cplusplus");
    line(import_f, "#include <undefcpp.h>");
    // short names that only collide in a module mixing heavy c++ libraries
    line(import_f, "#undef M");
    line(import_f, "#undef str");
    line(import_f, "#undef typeid");
    line(import_f, "#undef print");
    line(import_f, "#undef a");
    line(import_f, "#undef m");
    line(import_f, "}");
    line(import_f, "#endif");
    line(import_f, "#endif");

    fclose(import_f);
    fclose(module_f);
    fclose(intern_f);
    fclose(public_f);
}

i32 read_enum(silver a, i32 def, Au_t etype);

static enode typed_expr(silver a, enode src, array expr);

none push_lambda_members(aether a, efunc f);

void build_fn(silver a, efunc f, callback preamble, callback postamble) { sequencer
    if (f->user_built)
        return;

    bool user_has_code = len(f->body) || f->cgen;
    f->user_built = true;

    // if there is no code, then this is an external c function; implement must do this
    implement(f, false);

    // a remote wrapper has no body of its own — it is the call to the user impl
    if (f->has_code && (f->const_tokens || f->inline_return || f->body || f->remote_func || preamble)) {
        // each body build starts at statement level; drift never carries over
        a->expr_level = 0;
        update_current_file((aether)a, f->source_file);

        if (f->target)
            push_scope(a, (Au)f->target, 23);

        // reasonable convention for silver's debugging facility
        // if this is a standard for IDE, then we can rely on this to improve productivity
        //Au_t au_calls = def(f->autype, "sequence", AU_MEMBER_VAR, AU_TRAIT_STATIC);
        //au_calls->src = etypeid(i64)->autype;
        //evar e_calls = evar(mod, (aether)a,
        //    au, au_calls);
        
        a->last_return = null;
        if (len(f->body))
            a->statement_origin = hold((token)f->body->origin[0]);
        push_scope(a, (Au)f, 24);

#ifndef NDEBUG
        {
            etype rec = context_record(a);
            const char* cname = (rec && rec->autype && rec->autype->ident) ? rec->autype->ident : null;
            const char* fname = f->autype->ident ? f->autype->ident : "?";
            char listen_key[256];
            if (cname)
                snprintf(listen_key, sizeof(listen_key), "%s.%s", cname, fname);
            else
                snprintf(listen_key, sizeof(listen_key), "%s", fname);
            aether_clear_listen((aether)a);
            // split '--listen "Class.method [ expr ]"' into key + query tokens, once
            if (a->listen && !a->listen_key) {
                cstr br = strchr(a->listen->chars, '[');
                if (br) {
                    cstr end = strrchr(a->listen->chars, ']');
                    string key = trim(mid(a->listen, 0, (num)(br - a->listen->chars)));
                    num    qat = (num)(br + 1 - a->listen->chars);
                    num    qln = (end && end > br) ? (num)(end - br - 1)
                                                   : (num)len(a->listen) - qat;
                    string qtx = trim(mid(a->listen, qat, qln));
                    a->listen_key = (string)hold(key);
                    if (len(qtx)) {
                        array q = array(alloc, 32);
                        parse_tokens(a, (Au)qtx, q);
                        a->listen_query = (array)hold(q);
                    }
                } else
                    a->listen_key = (string)hold(a->listen);
                // 'Class.name' also arms the member-write watch (aether checks
                // VAR idents only, so function listens are unaffected)
                cstr dot = strchr(a->listen_key->chars, '.');
                if (dot) {
                    aether ae2 = (aether)a;
                    ae2->watch_class  = (string)hold(mid(a->listen_key, 0, (num)(dot - a->listen_key->chars)));
                    ae2->watch_member = (string)hold(mid(a->listen_key, (num)(dot - a->listen_key->chars) + 1,
                        (num)len(a->listen_key) - (num)(dot - a->listen_key->chars) - 1));
                }
            }
            if (a->listen_key && (strcmp(a->listen_key->chars, "*") == 0 || strcmp(a->listen_key->chars, listen_key) == 0)) {
                ((aether)a)->listen_active = true;
                ((aether)a)->listen_values = true; // values everywhere, '*' included (heavy: full value trace)
            }
        }
#endif

        if (is_lambda((Au)f))
            push_lambda_members((aether)a, f);

        // we need to initialize the schemas first, then we can actually perform user-based inits
        if (f->autype->is_mod_init) {
            // exported env vars FIRST: the expect tests the initializer
            // tail runs (and any init code) must see them set
            silver og = a->is_external ? a->is_external : a;
            exports exp = (exports)get(og->exports, (Au)string(a->name->chars));
            if (exp && exp->env_vars) {
                pairs(exp->env_vars, ev) {
                    string key = (string)ev->key;
                    string val = (string)ev->value;
                    e_setenv((aether)a, key->chars, val->chars);
                }
            }
            build_module_initializer(a, (enode)f);
        }

        // before the preamble we handle guard
        if (preamble)
            preamble((Au)f, null);

        if (f->const_tokens) {
            // join all tokens into one string, preserving line breaks and indentation
            string joined = string();
            int last_line = -1;
            for (int i = 0; i < len(f->const_tokens); i++) {
                token t = (token)f->const_tokens->origin[i];
                if (last_line < 0 || t->line != last_line) {
                    if (last_line >= 0) append(joined, "\n");
                    for (int j = 0; j < t->indent; j++)
                        append(joined, " ");
                } else if (!t->neighbor) {
                    append(joined, " ");
                }
                concat(joined, string(t->chars));
                last_line = t->line;
            }
            // allocate GLSL and construct with symbol
            etype rtype = u(etype, f->autype->rtype);
            Au_t  rtype_au = rtype->autype;
            enode meta_a_node = f->autype->meta.a ?
                e_typeid(a, u(etype, f->autype->meta.a)) : e_null(a, etypeid(Au_t));
            efunc f_alloc = (efunc)u(efunc, find_member(etypeid(Au)->autype, "alloc_new", AU_MEMBER_FUNC, 0, false));
            enode gn_src; Au gn_line, gn_seq;
            alloc_origin_args((aether)a, &gn_src, &gn_line, &gn_seq);
            enode glsl = e_fn_call(a, f_alloc, a(
                e_typeid(a, rtype), _i32(1), e_null(a, etypeid(shape)),
                meta_a_node, e_null(a, etypeid(Au)),
                (Au)gn_src, gn_line, gn_seq), false, false);
            glsl->autype = rtype_au;
            // find symbol constructor and call via e_init
            Au_t ctr_au = find_member(rtype_au, "with_symbol", AU_MEMBER_CONSTRUCT, 0, true);
            efunc ctr = ctr_au ? u(efunc, ctr_au) : null;
            const_string jstr = const_string(chars, joined->chars);
            enode sym_node = e_operand(a, (Au)jstr, etypeid(symbol));
            glsl = e_init(a, glsl, null, ctr, sym_node);
            e_fn_return(a, (Au)glsl);
        } else if (f->remote_func) {
            // the user may implement their own init/dealloc inbetween pre-amble
            // we init our own too but its name is changed on init to facilitate
            array call_args = array(alloc, 32);
            push(call_args, (Au)f->target);
            e_fn_call(a, f->remote_func, call_args, false, false);
        } else if (f->cgen) {
            array gen = generate_fn(f->cgen, f, (array)f->body);
            push_tokens(a, (tokens)gen, 0);
            parse_statements(a);
            pop_tokens(a, false);
        } else if (!f->inline_return && f->body) {
            array source_tokens = parse_const(a, (array)f->body);
            push_tokens(a, (tokens)source_tokens, 0);
            parse_statements(a);
            pop_tokens(a, false);
        }

        if (postamble)
            postamble((Au)f, null);

        if (f->inline_return) {
            if (f->inline_return)
                a->statement_origin = hold((token)f->inline_return->origin[0]);
            push_tokens(a, (tokens)f->inline_return, 0);
            etype inline_type = u(etype, f->autype->rtype);
            etype target_type = f->target ?
                canonical((etype)f->target) : null;
            bool scalar_ctr = f->autype->member_type ==
                AU_MEMBER_CONSTRUCT && target_type &&
                target_type->autype->is_scalar;
            if (scalar_ctr) {
                etype value_type = u(etype,
                    target_type->autype->src);
                enode value = parse_expression(a, value_type,
                    false, true);
                enode wrapped = e_create(a, target_type,
                    (Au)value, false);
                e_assign(a, (enode)f->target, (Au)wrapped,
                    OPType__assign);
                e_fn_return(a, null);
            } else {
                etype inline_parse_type = inline_type &&
                    canonical(inline_type)->autype->is_scalar ?
                    u(etype, canonical(inline_type)->autype->src) :
                    inline_type;
                e_fn_return(a, len(f->inline_return) ?
                    (Au)parse_expression(a, inline_parse_type,
                        false, true) : null);
            }
            pop_tokens(a, false);
        }
        
        validate(f->autype->has_return || (!f->autype->rtype || is_void(u(etype, f->autype->rtype))),
            "expected return statement in %o", f);
        
        if (is_lambda((Au)f))
            pop_scope(a);

        if (!f->inline_return && !a->last_return) {
            // tag the implicit fall-through return with the function's LAST body token,
            // not the stale statement_origin (which can still point at the first body
            // statement after a nested block like a for-loop restores it). otherwise
            // the synthetic ret carries the top-of-function line and the debugger cursor
            // jumps to the top every time a void function falls off its end.
            if (len(f->body))
                a->statement_origin = hold((token)f->body->origin[len(f->body) - 1]);
            e_fn_return(a, null);
        }

        // int len2 = len(a->lexical);
        
        pop_scope(a);
        if (f->target)
            pop_scope(a);
        aether_clear_listen((aether)a);
    }

    // safety: ensure every function with code has a terminator on its last block
    if (f->has_code)
        aether_ensure_terminator((aether)a, (enode)f);

    // inline lambdas found in this body build once it completes
    while (a->pending_lambdas && len(a->pending_lambdas)) {
        efunc lf = (efunc)hold(get(a->pending_lambdas, 0));
        remove(a->pending_lambdas, 0);
        build_fn(a, lf, null, null);
        drop((Au)lf);
    }
}

/// phase 1: parse the record body so all members are registered
static void build_record_parse(silver a, etype mrec) {
    if (mrec->user_built) return;
    mrec->user_built = true;
    mrec->parsing = true;
    verify(mrec->autype->is_class || mrec->autype->is_struct, "not a record");
    array body = mrec->body ? (array)mrec->body : array();
    push_tokens(a, (tokens)body, 0);
    push_scope(a, (Au)mrec, 25);

    while (peek(a)) {
        parse_statement(a);
    }
    pop_tokens(a, false);
    mrec->parsing = false;
    pop_scope(a);
}

/// phase 2: implement LLVM types for a record (all records already parsed)
static void build_record_implement(silver a, etype mrec) {
    if (mrec->is_elsewhere) return;
    mrec->is_elsewhere = true;

    push_scope(a, (Au)mrec, 26);
    etype_implement(mrec, false);
    if (!mrec->type_id && mrec->autype->is_class)
        implement_type_id(mrec);
    create_type_members(a, a->autype);

    // if no init, create one (but don't build it yet)
    if (mrec->autype->is_class) {
        Au_t m_init = find_member(mrec->autype, "init", AU_MEMBER_FUNC, 0, false);
        if (!m_init) {
            efunc f = function(a, mrec,
                string("init"), etypeid(none), a(mrec), AU_MEMBER_FUNC,
                AU_TRAIT_IMETHOD | AU_TRAIT_OVERRIDE, 0);
            f->has_code = true;
            f->autype->alt = cstr_copy(((string)f(string, "%o_init", symbol_name((Au)mrec)))->chars);
            etype_implement((etype)f, false);
        }
    }

    // implement all member function etypes (so they have LLVM types before phase 3)
    members(mrec->autype, m) {
        efunc n = u(efunc, m);
        if (n) implement(n, false);
    }
    pop_scope(a);
}


/// phase 3: build init and member functions (all LLVM types now complete)
static void build_record_functions(silver a, etype mrec) {
    if (mrec->autype->is_class || mrec->autype->is_struct) {
        push_scope(a, (Au)mrec, 27);
        Au_t m_init = find_member(mrec->autype, "init", AU_MEMBER_FUNC, 0, false);
        if (m_init)
            build_fn(a, u(efunc, m_init), build_init_preamble, null);
        members(mrec->autype, m) {
            efunc n = u(efunc, m);
            if (n) build_fn(a, n, null, null);
        }
        pop_scope(a);
    }
}

static void build_record(silver a, etype mrec) {
    build_record_parse(a, mrec);
    build_record_implement(a, mrec);
    build_record_functions(a, mrec);
}

// we want to save const for a version 1.00, not 0.88
array silver_parse_const(silver a, array tt) {
    array res = array(32);
    push_tokens(a, (tokens)tt, 0);
    a->clipping = true;
    while (peek(a)) {
        token t = next(a, Syntax__none);
        if (eq(t, "const")) {
            validate(false, "implement const");
        } else {
            push(res, (Au)t);
        }
    }
    a->clipping = false;
    pop_tokens(a, false);
    return res;
}

// log <expr>: prints under the target object's binding stamp
enode parse_log(silver a) {
    consume(a, Syntax__keyword);
    a->expr_level++;
    enode msg = parse_expression(a, etypeid(string), false, true);
    a->expr_level--;
    efunc f    = context_func(a);
    enode self = (f && f->target) ? (enode)f->target : null;
    return e_log((aether)a, self, msg);
}

enode parse_return(silver a) {
    // inline-lambda gather: rtype comes from (or is set by) this return
    etype rtype = a->gather_fn ?
        (a->gather_fn->rtype ? u(etype, a->gather_fn->rtype) : null) :
        return_type(a);
    bool  is_v  = rtype ? is_void(rtype) : !a->gather_fn;
    etype parse_type = rtype && canonical(rtype)->autype->is_scalar ?
        u(etype, canonical(rtype)->autype->src) : rtype;
    efunc ctx   = context_func(a);
    token rt9   = consume(a, Syntax__keyword);
    // a function returning none takes no value: a word after its
    // return on the line would be read as a statement of its own
    token nx9   = peek(a);
    validate(!is_v || !nx9 || !rt9 || nx9->line != rt9->line ||
             eq(nx9, "]") || eq(nx9, ")") || eq(nx9, ","),
        "%o returns none: its return takes no value",
        ctx ? (Au)string(ctx->autype->ident) : (Au)string("this function"));
    a->expr_level++;
    enode expr  = is_v ? null : parse_expression(a,
        parse_type, false, true);
    a->expr_level--;
    if (a->gather_fn && !a->gather_fn->rtype && expr)
        a->gather_fn->rtype = canonical(expr)->autype;

    Au_t au_top = top_scope(a);
    //catcher cat = u(catcher, au_top);
    verify (!au_top->has_return, "return already built at statement level");

    e_fn_return(a, (Au)expr);
    au_top->has_return = true;
    if (a->gather_fn) a->gather_fn->has_return = true;
    else if (ctx) ctx->autype->has_return = true;
    a->last_return = hold(e_noop(a, (etype)expr));
    return a->last_return;
}

catcher context_catcher(silver);
catcher context_catcher_depth(silver, int);

enode parse_expect(silver a) {
    consume(a, Syntax__none); // consume 'expect'
    a->expr_level++;
    enode cond = read_enode(a, null, false, true);
    a->expr_level--;
    return e_expect(a, cond, null);
}

enode parse_break(silver a) {
    consume(a, Syntax__none);
    int depth = 0;
    array within = next_is(a, "[") ? read_within(a) : null;
    if (within) {
        push_tokens(a, (tokens)within, 0);
        Au extra = read_numeric(a);
        verify(isa(extra) == typeid(i64), "expected constant numeric argument");
        depth = *(int*)extra;
        pop_tokens(a, false);
    }
    catcher cat = context_catcher_depth(a, depth);
    verify(cat, "expected catcher at depth %i", depth);
    a->last_break = hold(e_break(a, cat));
    return a->last_break;
}

enode parse_continue(silver a) {
    consume(a, Syntax__none);
    int depth = 0;
    array within = next_is(a, "[") ? read_within(a) : null;
    if (within) {
        push_tokens(a, (tokens)within, 0);
        Au extra = read_numeric(a);
        depth = *(int*)extra;
        pop_tokens(a, false);
    }
    catcher cat = context_catcher_depth(a, depth);
    verify(cat, "continue: no loop at depth %i", depth);
    a->last_continue = hold(e_continue(a, cat));
    return a->last_continue;
}

// read-expression does not pass in 'expected' models, because 100% of the time we run conversion when they differ
// the idea is to know what model is returning from deeper calls
static array read_expression(silver a, etype *mdl_res, bool *is_const) {
    array exprs = array(32);
    int start = a->cursor;
    bool prev_no_build = a->no_build;
    a->no_build = true;
    a->is_const_op = true; // set this, and it can only &= to true with const ops; any build op sets to false
    bool use_hint = mdl_res && *mdl_res;
    // read as the builders replay it: the expression starts its own
    // statement, so a line-bound form (a bracketless cast) reads alike
    token prev_origin = a->statement_origin;
    a->statement_origin = peek(a);
    enode n = parse_expression(a, use_hint ? *mdl_res : null, use_hint, true);
    a->statement_origin = prev_origin;
    if (mdl_res)
        *mdl_res = (etype)n;
    a->no_build = prev_no_build;
    int e = a->cursor;
    for (int i = start; i < e; i++) {
        push(exprs, (Au)a->tokens->origin[i]);
    }
    *is_const = a->is_const_op;
    return exprs;
}

// a cast that changes nothing (the value already its type, or the
// whole of a declaration of it): --fix_casts takes it out of the
// source, else an error. a literal's cast is allowed
static bool cast_redundant(silver a, token t, token o, token c, i32 n,
                           etype mdl) { sequencer
    // the flag is the root build's: its imports take it too
    bool fix = false;
    for (silver p = a; p && !fix; p = p->is_child) fix = p->fix_casts;
    if (!fix)
        return validate(false, "%o:%i:%i: cast to '%o' changes nothing",
            t->source, t->line, t->column, mdl);
    if (!a->cast_edits) a->cast_edits = hold(array(alloc, 64));
    for (int k = 0; k + 3 < len(a->cast_edits); k += 4)
        if (a->cast_edits->origin[k + 1] == (Au)o) return true;
    push(a->cast_edits, (Au)t);
    push(a->cast_edits, (Au)o);
    push(a->cast_edits, (Au)c);
    push(a->cast_edits, (Au)_i64(n));
    return true;
}

// one change to a file: at line, column, the bytes cut out (cut)
// and the text put in their place
typedef struct { path src; i64 line; i64 col; i64 cut; cstr put; } cast_op;

static int cast_op_cmp(const void* x, const void* y) {
    const cast_op* p = x;
    const cast_op* q = y;
    int fs = strcmp(((string)p->src)->chars, ((string)q->src)->chars);
    if (fs) return fs;
    if (p->line != q->line) return p->line < q->line ? 1 : -1;
    return p->col < q->col ? 1 : (p->col > q->col ? -1 : 0);
}

// the casts --fix_casts found, taken out of their files: T[ x ] is
// x, T[ a + b ] is (a + b); each checked against the file's text
static void cast_fixes_apply(silver a) {
    array ed = a->cast_edits;
    if (!ed || !len(ed)) return;
    i64 ne = len(ed) / 4;
    cast_op* ops = calloc(ne * 2, sizeof(cast_op));
    i64 no = 0;
    for (i64 k = 0; k < ne; k++) {
        token t = (token)ed->origin[k * 4];
        token o = (token)ed->origin[k * 4 + 1];
        token c = (token)ed->origin[k * 4 + 2];
        i64   n = *(i64*)ed->origin[k * 4 + 3];
        if (!t->source || t->source != o->source || o->source != c->source)
            continue;
        if (t->line != o->line) continue;
        bool wrap = n > 1;
        ops[no++] = (cast_op){ t->source, t->line, t->column,
            o->column + 1 - t->column, wrap ? "(" : "" };
        ops[no++] = (cast_op){ c->source, c->line, c->column, 1,
            wrap ? ")" : "" };
    }
    qsort(ops, no, sizeof(cast_op), cast_op_cmp);
    i64 done = 0;
    for (i64 i = 0; i < no; ) {
        path src = ops[i].src;
        FILE* f = fopen(((string)src)->chars, "rb");
        if (!f) { i++; continue; }
        fseek(f, 0, SEEK_END);
        i64 sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        char* buf = malloc(sz + 1);
        sz = fread(buf, 1, sz, f);
        buf[sz] = 0;
        fclose(f);
        // each line's start
        i64 nl = 1;
        for (i64 b = 0; b < sz; b++) if (buf[b] == '\n') nl++;
        i64* ls = calloc(nl + 2, sizeof(i64));
        i64 li = 1;
        ls[1] = 0;
        for (i64 b = 0; b < sz; b++)
            if (buf[b] == '\n') ls[++li] = b + 1;
        for (; i < no && !strcmp(((string)ops[i].src)->chars,
                                  ((string)src)->chars); i++) {
            cast_op* op = &ops[i];
            if (op->line < 1 || op->line > nl) continue;
            i64 at  = ls[op->line] + op->col;
            i64 cut = op->cut;
            if (at + cut > sz) continue;
            bool open = cut > 1;
            if (open) {
                // its type's name, then [, then a space taken too
                if (buf[at + cut - 1] != '[') continue;
                if (at + cut < sz && buf[at + cut] == ' ') cut++;
            } else {
                if (buf[at] != ']') continue;
                // the space before the ] too
                if (at > 0 && buf[at - 1] == ' ') { at--; cut++; }
            }
            i64 pl = strlen(op->put);
            memmove(buf + at + pl, buf + at + cut, sz - at - cut + 1);
            memcpy(buf + at, op->put, pl);
            sz += pl - cut;
            done++;
        }
        free(ls);
        f = fopen(((string)src)->chars, "wb");
        if (f) { fwrite(buf, 1, sz, f); fclose(f); }
        free(buf);
    }
    free(ops);
    print("[%o] fix_casts: %li redundant casts taken out", a->name,
        (long)(done / 2));
}

static array read_enode_tokens(silver a) {
    array exprs = array(32);
    int s = a->cursor;
    bool prev_no_build = a->no_build;
    a->no_build = true;
    a->is_const_op = true; // set this, and it can only &= to true with const ops; any build op sets to false
    enode n = read_enode(a, null, false, true);
    a->no_build = prev_no_build;
    int e = a->cursor;
    for (int i = s; i < e; i++) {
        push(exprs, (Au)a->tokens->origin[i]);
    }
    return exprs;
}

static enode parse_func_call(silver, efunc, bool);

// this will have to adapt to parsing into a map, or parsing into a real type
// for real types, we cannot use the string as its redundant and can be reduced by the user
//

bool is_map(etype);

etype prop_value_at(etype aa, i64 index) {
    aether a = au_active(aa->mod);
    i64 prop = 0;
    members(aa->autype, m) {
        if (m->member_type == AU_MEMBER_VAR && !m->is_static) {
            if (index == prop) {
                return u(etype, m->src);
            }
            prop++;
        }
    }
    return null;
}

enode constructable(etype fr, etype to);
enode castable(etype fr, etype to);

enode parse_object(silver a, etype mdl, bool within_expr) { sequencer
    token pk4 = peek(a);
    validate(within_expr || read_if(a, "["), "expected [");
    token pk5 = peek(a);
    Au_t  mdl_au   = au_arg_type((Au)mdl->autype);
    bool is_fields = peek_fields(a) || inherits(mdl_au, typeid(map));
    token pk6 = peek(a);
    bool is_mdl_map = inherits(mdl_au, typeid(map));
    bool is_mdl_collective = inherits(mdl_au, typeid(collective));
    bool was_ptr = false;
    int  iter = 0;

    
    if (!is_fields && !is_mdl_map) {
        array args = array(alloc, 32);
        bool  first = true;
        do {
            if (first && ((!peek(a) && within_expr) || read_if(a, "]"))) {
                return e_create(a, mdl, (Au)null, false);
            }
            token pk3 = peek(a);
            enode expr     = parse_expression(a, null, false, true);
            bool  has_more = read_if(a, ",") != null;

            etype t0 = canonical(expr);
            etype t1 = canonical(mdl);

            if (t0 == t1) {
                if (first && !has_more) {
                    bool has_meta = mdl->autype->meta.a != null;
                    // the whole value a cast to the declared type
                    array cm = a->cast_marks;
                    for (int k = 0; cm && k + 4 < len(cm); k += 5)
                        if (cm->origin[k] == (Au)expr) {
                            cast_redundant(a, (token)cm->origin[k + 1],
                                (token)cm->origin[k + 2],
                                (token)cm->origin[k + 3], 1, mdl);
                            break;
                        }
                    validate(!expr->from_call || has_meta, "type '%o' is redundant; expression already returns this type", mdl);
                    return expr;
                }
            }
            else
            // check if we can perform copies or referenced construction, or convert from/to cast/ctr 
            if (first && !has_more) {
                enode mcast    = castable(t0, t1);
                enode mctr     = constructable(t0, t1);
                if (mcast || mctr) {
                    validate(!within_expr || read_if(a, "]"), "expected ]");
                    return e_create(a, mdl, (Au)expr, false);
                }
            }

            push(args, (Au)expr);

            if (mdl->autype->src == typeid(collective) && !has_more) {
                verify(within_expr || read_if(a, "]"), "expected ] after collection listing");
                return e_create(a, mdl, (Au)args, false);
            }

            // trivially construct with fields
            if (!has_more) {
                validate(within_expr || read_if(a, "]"), "expected ]");
                
                // for structs, assign positional args to fields
                // a scalar has no fields: e_create wraps its value
                if (is_struct(mdl) && !canonical(mdl)->autype->is_scalar &&
                        !inherits(mdl->autype, typeid(collective))) {
                    map props = map(assorted, true);
                    int idx = 0;
                    Au_t scan = mdl->autype;
                    while (scan && idx < len(args)) {
                        for (int mi = 0; mi < scan->members.count && idx < len(args); mi++) {
                            Au_t m = (Au_t)scan->members.origin[mi];
                            if (m->member_type == AU_MEMBER_VAR && !m->is_static) {
                                // a fixed array member takes the next n values as its elements
                                if (m->elements > 0 && len(args) - idx > 1) {
                                    Au_t el = m->src;
                                    while (el && el->elements > 0 && el->src) el = el->src;
                                    etype et   = etype_prep((aether)a, el);
                                    i64   n    = m->elements;
                                    verify(len(args) - idx >= n,
                                        "%o.%s takes %i values, %i given",
                                        mdl, m->ident, (i32)n, (i32)(len(args) - idx));
                                    array nodes = array((i32)n);
                                    for (i64 k = 0; k < n; k++)
                                        push(nodes, (Au)e_create(a, et, args->origin[idx + k], false));
                                    enode arr = e_stack_array(a, et, n);
                                    e_vector_init(a, et, arr, nodes);
                                    set(props, (Au)const_string(chars, m->ident), (Au)arr);
                                    idx += (int)n;
                                    continue;
                                }
                                set(props, (Au)const_string(chars, m->ident), args->origin[idx]);
                                idx++;
                            }
                        }
                        if (scan->context == scan) break;
                        scan = scan->context;
                    }
                    verify(idx == len(args), "%o takes %i values, %i given",
                        mdl, idx, (i32)len(args));
                    return e_create(a, mdl, (Au)props, false);
                }
                return aether_e_create((aether)a, mdl, (Au)args, false);
            }
            first = false;
        } while (1);
    }

    validate(!is_mdl_map || is_fields, "expected fields for map");

    if (is_ptr(mdl) && is_struct(mdl->autype->src)) {
        was_ptr = true;
        mdl = resolve(mdl);
    }

    etype key = is_mdl_map ? u(etype, mdl->meta_b) : null;
    etype val = is_mdl_map ? u(etype, mdl->meta_a) : null;

    if (!key) key = etypeid(string);
    if (!val) val = etypeid(Au);

    // Lazy-initialized containers
    map   imap   = null;
    map   inames = null;
    array iarray = null;
    shape s      = is_mdl_collective ? instanceof(mdl->meta_b, shape) : null;
    int shape_stride = (s && s->count > 1) ? s->data[s->count - 1] : 0;
    
    while (peek(a)) {
        if (!peek(a) || next_is(a, "]"))
            break;

        Au    k = null;
        token t = peek(a);
        bool  is_literal = instanceof(t->literal, string) != null;
        bool  is_enode_key = false;

        a->statement_origin = hold(peek(a));

        bool auto_bind = is_fields && read_if(a, ":");
        string name = null;
        // -- KEY --
        if (is_fields && next_is(a, "{")) {
            // parse_field reads the braces around the key expression
            k = (Au)parse_field(a, key);
            is_enode_key = true;
        } else if (!is_fields && is_mdl_collective) {
            // we are parsing individual scalar value f64 -> vec2f
            etype e = u(etype, mdl->meta_a);
            k = (Au)parse_expression(a, e, false, true);
        } else if (!is_fields && !is_mdl_map) {
            etype e = prop_value_at(mdl, iter);
            validate(e, "cannot find prop for %o at index %i", mdl, iter);
            k = (Au)parse_expression(a, e, false, true);
        } else if (!is_mdl_map) {
            //k = (Au)parse_field(a, key); 
            name = (string)read_alpha(a);
            validate(name, "expected member identifier (%o)", peek(a));
            k = (Au)const_string(chars, name->chars);
        } else if (key && key != etypeid(string)) {
            k = (Au)parse_expression(a, key, false, true);
            is_enode_key = true;
        } else if (is_mdl_map) {
            // map with string keys: read literal and convert to runtime string
            token t = peek(a);
            name = (string)read_literal(a, typeid(string));
            if (!name) {
                // a one-character literal tokenizes as unichar; a key spelled
                // 'a' is still a string key
                unichar* uc = (unichar*)read_literal(a, typeid(unichar));
                if (uc) name = unicode_char(*uc);
            }
            validate(name, "expected literal string key");
            k = (Au)e_create(a, key ? key : etypeid(string), (Au)name, false);
            is_enode_key = true;
        } else {
            token t = peek(a);
            name = (string)read_literal(a, typeid(string));
            validate(name, "expected literal string");
            k = (Au)const_string(chars, name->chars);
        }
        

        // -- Handle literal short case --
        if (iter == 0 && next_is(a, "]")) {
            // single element, return e_create(k, false)
            return e_create(a, mdl, k, false);
        }

        // -- VALUE --
        Au v = null;
        if (is_fields) {
            static int seq2 = 0;
            seq2++;
            validate(auto_bind || read_if(a, ":"), "expected : after key %o", t);
            if (auto_bind) prev(a);
            // look up the member type for this key if we know it at design time
            etype mdl_field = null;
            if (!is_mdl_map && k) {
                cstr key_name = isa(k) == typeid(const_string) ? 
                    ((const_string)k)->chars : null;
                if (key_name) {
                    Au_t mem = find_member(mdl->autype, key_name, AU_MEMBER_VAR, 0, true);
                    if (mem && mem->src) {
                        mdl_field = u(etype, mem->src);
                        if (!mdl_field)
                            mdl_field = (etype)etype_prep((aether)a, mem->src);
                        // a @T member holds a pointer: that is the target type
                        if (mem->is_explicit_ref && mdl_field && !mem->src->is_class)
                            mdl_field = (etype)pointer((aether)a, (Au)mem->src);
                        // propagate the member's meta so parse_expression sees
                        // the right element type (e.g. models: array Model → meta_a=Model).
                        // check both mem->meta_a (direct) and mem->autype->meta.a.
                        Au_t member_meta_a = mdl->meta_a ? (Au_t)mdl->meta_a : mem->meta.a;
                        Au   member_meta_b = mdl->meta_b ? (Au)  mdl->meta_b : mem->meta.b;
                        if (mdl_field && member_meta_a && !mdl_field->meta_a) {
                            mdl_field = etype(mod, (aether)a, autype, mdl_field->autype,
                                meta_a, (Au)member_meta_a, meta_b, member_meta_b);
                        }
                    }
                }
            } else if (is_mdl_map) {
                mdl_field = val; // the map's value type from meta
            }
            a->statement_origin = hold(peek(a));
            // a construction given for a prop pair stamps as 'Class:field'
            cstr sv_name   = a->bind_name;
            Au_t sv_holder = a->bind_holder;
            Au_t sv_au     = a->bind_au;
            if (!is_mdl_map && k && mdl_field && isa(k) == typeid(const_string)) {
                a->bind_name   = ((const_string)k)->chars;
                a->bind_holder = mdl->autype;
                a->bind_au     = mdl_field->autype;
            }
            v = (Au)parse_expression(a, mdl_field, true, true);
            a->bind_name   = sv_name;
            a->bind_holder = sv_holder;
            a->bind_au     = sv_au;
            // load unloaded pointer values (e.g. opaque handle from new array offset)
            if (v && instanceof(v, enode) && !is_loaded(v) && is_ptr(v))
                v = (Au)enode_value((enode)v, true);
        } else {
            a->statement_origin = hold(peek(a));
        }

        // -- Lazy allocate --
        if (!imap && is_fields)
            imap   = map(assorted, true);
        else if (!iarray && !is_fields)
            iarray = array(alloc, 32, assorted, true);
        
        // -- Insert --
        if (is_fields) {
            validate(v, "expected value after key %o", k);
            // enode keys hash alike; literal keys dedupe by text
            if (is_enode_key && name) {
                if (!inames) inames = map(assorted, true);
                validate(!get(inames, (Au)name), "duplicate key %o", name);
                set(inames, (Au)name, (Au)name);
            } else
                validate(!get(imap, k), "duplicate key %o", k);
            set(imap, k, v); // k's are both strings and enode -- this is so we can eval into both map, struct and class props
        } else {
            push(iarray, k);
        }

        token comma = read_if(a, ",");
        if (shape_stride != 0) {
            verify(( comma && ((iter + 1) % shape_stride == 0)) ||
                   (!comma || ((iter + 1) % shape_stride != 0)), "check array commas compared to stride");
        }

        iter++;
    }

    // Now create from intermediate container
    if (imap) {
        validate(within_expr || read_if(a, "]"), "expected ] after fields");
        return e_create(a, mdl, (Au)imap, false);
    }

    // validation check
    if (iarray && mdl->autype == typeid(array)) {
        shape dims = instanceof(mdl->meta_b, shape);
        int max_items = dims ? shape_total(dims) : -1;
        verify(max_items == -1 || len(iarray) <= max_items,
            "too many elements (total array size: %i, user provides %i)", max_items, len(iarray));
    }

    validate(within_expr || read_if(a, "]"), "expected ]");

    // a default is made if we give a []; if iarray is provided, e_create will iterate through members
    return e_create(a, mdl, (Au)iarray, false);
}


static bool class_inherits(etype cl, etype of_cl) {
    silver a = (silver)au_active(cl->mod);
    etype aa = canonical(of_cl);
    while (cl && cl != aa) {
        if (!cl->autype->context || cl->autype->context == cl->autype)
            break;
        cl = u(etype, cl->autype->context);
    }
    return cl && cl == aa;
}

static bool peek_fields(silver a) {
    token t0 = element(a, 0);
    token t1 = element(a, 1);
    if (t0 && eq(t0, ":")) return true; // auto-bind
    if (t0 && is_alpha((Au)t0) && t1 && eq(t1, ":"))
        return true;
    return false;
}

enode silver_parse_member_expr(silver a, enode mem, bool in_ref) { sequencer
    push_current(a);

    macro is_macro = instanceof(mem, macro);

    // an object-like macro whose body is one identifier is an alias, not an
    // invocation; windows spells setjmp that way (#define setjmp _setjmp).
    // resolving it here leaves any following [ ] to the normal call path
    if (is_macro && !is_macro->params && is_macro->def &&
        len((array)is_macro->def) == 1) {
        token id = (token)first_element((array)is_macro->def);
        Au_t  al = id ? lexical(a->lexical, id->chars) : null;
        if (al && is_func((Au)al)) {
            // the aliased function may have no etype yet; prep builds one
            etype alias = u(etype, al);
            if (!alias) alias = etype_prep((aether)a, al);
            if (alias) {
                mem      = (enode)alias;
                is_macro = null;
            }
        }
    }

    bool is_lambda_call = inherits(mem->autype, typeid(lambda));
    int indexable = !is_func((Au)mem) && !is_func_ptr((Au)mem) && !is_macro && !is_lambda_call;

    /// handle compatible indexing methods / lambda / and general pointer dereference @ index
    if (indexable && next_is(a, "[")) {
        // C arrays with elements > 0 are indexable like pointers
        bool is_indexable_ptr = is_ptr((Au)mem) || mem->autype->elements > 0 || mem->autype->is_explicit_ref;
        // a borrow of a ref member (`dst: obj.floats`) chains VAR->VAR; resolve deep
        if (!is_indexable_ptr) {
            Au_t deep = mem->autype;
            while (deep && (deep->member_type == AU_MEMBER_VAR || deep->is_alias))
                deep = deep->src;
            if (deep && (deep->is_pointer || deep->is_explicit_ref || deep->elements > 0))
                is_indexable_ptr = true;
        }
        Au_t au_rec = is_rec((Au)mem);
        etype r = au_rec ? u(etype, au_rec) : null;

        validate(is_indexable_ptr || r, "no indexing available for model %s",
                 mem->autype->ident);

        /// we must read the arguments given to the indexer
        consume(a, Syntax__none);
        array args = array(16);
        if (r && mem->target)
            push(args, (Au)mem->target);
        enode first_index = null;
        // an index is an expression, even on a statement's left side
        a->expr_level++;
        while (!next_is(a, "]")) {
            // if 2 args, the 1 is an indicator of index type 
            // (map types; collective reserves first for value)
            etype meta_key_shape = u(etype, mem->meta_b);
            enode expr = parse_expression(a, meta_key_shape, false, true);
            // coerce to string when map key type is string (e_create is identity if already string)
            if (expr && meta_key_shape == etypeid(string))
                expr = e_create(a, meta_key_shape, (Au)expr, false);
            if (!first_index && expr)
                first_index = expr;
            push(args, (Au)expr);
            validate(next_is(a, "]") || next_is(a, ","), "expected ] or , in index arguments");
            if (next_is(a, ","))
                consume(a, Syntax__none);
        }
        a->expr_level--;
        validate(next_is(a, "]"), "expected ] after index expression");
        consume(a, Syntax__none);

        enode index_expr = null;
        Au_t idx      = null;
        Au_t fallback = null;
        // Shaped allocations (`local T[N]`, `new T[N]`) are flagged with
        // AU_TRAIT_SHAPED on their au — those NEVER call the element type's
        // getter, even if T inherits one (e.g. `path` inherits `string`'s
        // `i32 getter(i32)`). Shaped operands always use raw pointer
        // arithmetic via the e_offset path.
        //
        // For non-shaped class instances (e.g. a `string` variable), the
        // class IS heap-allocated so is_indexable_ptr is true, but if the
        // class declares an indexer getter we want THAT — `text[i]` on a
        // string should produce a byte via the `i32 getter(i32)`, not a
        // ptr-sized GEP into text-as-array-of-pointers.
        // walk through to the underlying type — for a referenced variable,
        // mem->autype is the var (member_type=AU_MEMBER_VAR), not the type, so
        // the shape trait lives on mem->autype->src (or further down via
        // au_arg_type for aliases).
        Au_t mem_type  = au_arg_type((Au)mem);
        bool is_shaped = (mem_type && mem_type->is_shaped) || mem->autype->is_shaped;
        Au_t has_getter = (!is_shaped && au_rec) ?
            find_member(au_rec, null, AU_MEMBER_GETTER, 0, true) : null;
        // a vector of packed elements (non-class) indexes its origin
        // inline; class elements go through the getter/setter (held refs)
        Au_t velem = (au_rec && au_is_vector(au_rec)) ? vec_elem_of((etype)mem) : null;
        // an element alias (names : vec string) packs as what it names
        Au_t vreal = velem;
        while (vreal && vreal->is_alias && vreal->src && vreal->src != vreal)
            vreal = vreal->src;
        bool vec_packed = vreal && !vreal->is_class;
        if (vec_packed || (is_indexable_ptr && !inherits(au_rec, typeid(collective)) && !has_getter)) {
            r = null;
        } else if (r) {
            // select best indexer overload by matching argument type
            if (len(args) == 1) {
                enode inner      = (enode)args->origin[0];
                Au_t  inner_type = au_arg_type((Au)inner->autype);
                Au_t  scan       = r->autype;
                do {
                    for (int i = 0; i < scan->members.count; i++) {
                        Au_t m = (Au_t)scan->members.origin[i];
                        if (m->member_type != AU_MEMBER_GETTER || m->args.count < 2)
                            continue;
                        Au_t p = au_arg_type(m->args.origin[1]);
                        if (p == typeid(Au)) {
                            if (!fallback) fallback = m;
                        } else if (inner_type == p || inherits(inner_type, p) ||
                                   (inner_type->is_integral && p->is_integral)) {
                            idx = m;
                            break;
                        }
                    }
                    if (idx) break;
                    scan = scan->context;
                } while (scan && scan != scan->context);
                if (!idx) idx = fallback;
            }
            if (!idx) idx = find_member(r->autype, null, AU_MEMBER_GETTER, 0, true);

            if (!idx && is_indexable_ptr && !inherits(au_rec, typeid(collective))) {
                r = null;
            } else {
                validate(idx, "index method not found on %o", mem);
            }
        }
        if (r) {
            validate(idx->args.count >= 2, "expected target and index args");
            etype idx_type = u(etype, au_arg_type(idx->args.origin[1]));
            if (idx_type == etypeid(shape)) {
                enode eshape = eshape_from_indices((aether)a, args);
                index_expr = e_fn_call(a, (efunc)u(efunc, idx), a(mem, eshape), false, true);
            } else {
                validate(len(args) == 1, "index operators are single instance methods, unless a shape type is used");
                enode inner = (enode)args->origin[0];
                index_expr  = e_fn_call(a, (efunc)u(efunc, idx), a(mem, inner), false, true);
                etype rtype = u(etype, idx->rtype);

                Au info = header((Au)mem);
                // propagate design-time meta type for member access
                // convert Au -> meta_a (for collective types: array, map, etc.)
                Au_t meta_a = mem->autype->meta.a ? mem->autype->meta.a :
                    (mem->meta_a ? ((Au_t)mem->meta_a) :
                    (mem_type ? mem_type->meta.a : null));
                // a vector getter is already element-typed by e_fn_call
                if (rtype && rtype == etypeid(Au) && meta_a && index_expr->autype != meta_a) {
                    index_expr->autype = meta_a;
                    // the element's own meta (a vec T element keeps T)
                    index_expr->meta_a = (Au)meta_a->meta.a;
                    index_expr->meta_b = meta_a->meta.b;
                    // getter returns ptr-to-element for primitive types; load through
                    // the returned data pointer immediately so downstream sees a value.
                    // e_fn_call sets loaded=true for all non-struct returns, but the
                    // indexer result is inherently a pointer to the boxed value — treat
                    // it as unloaded so e_load emits the dereference.
                    if (meta_a->is_primitive && !meta_a->is_pointer) {
                        index_expr->loaded = false;
                        index_expr = e_load((aether)a, index_expr, null);
                    }
                } else if (meta_a && !index_expr->meta_a) {
                    // typed already (a vector's getter), the element's
                    // own element type still rides on it: a vec of
                    // vec string indexed twice reads strings
                    Au_t ma = meta_a;
                    while (ma && ma->is_alias && !ma->meta.a && ma->src)
                        ma = ma->src;
                    if (ma && ma->meta.a) {
                        index_expr->meta_a = (Au)ma->meta.a;
                        index_expr->meta_b = ma->meta.b;
                    }
                }
            }

        } else {
            if (len(args) > 1) {
                enode eref_shape = eshape_from_indices((aether)a, args);

                // data shape from the member's meta (this can be enode or literal)
                // we need to read this from the instance
                // enode edata_shape = (enode)u(etype, mem->autype->src)->meta->origin[0];
                enode edata_shape = enode_shape(mem);

                // call runtime: shape_flat_index(data_shape, idx_shape) -> i64
                Au_t flat_fn = find_member(typeid(shape), "flat_index", AU_MEMBER_FUNC, 0, false);
                enode flat_idx = e_fn_call(a, (efunc)u(efunc, flat_fn), a(edata_shape, eref_shape), false, false);

                index_expr = e_offset(a, mem, (Au)flat_idx, in_ref);
            } else
                index_expr = e_offset(a, mem, (Au)first_index, in_ref);

            if (in_ref) {
                //if (index_expr->autype->src)
                //    index_expr->autype = index_expr->autype->src;
                index_expr->loaded = false;
            }
        }
        pop_tokens(a, true);
        // a[ i ][ j ]: index what the index gave (same line), as a
        // call's result is
        token close8 = element(a, -1);
        token open8  = peek(a);
        if (index_expr && !is_cmode(a) && open8 && close8 &&
                open8->line == close8->line && eq(open8, "["))
            return parse_member_expr(a, index_expr, in_ref);
        return index_expr;
    } else if (is_macro) {

        // function-like macro without ( — not an invocation, skip expansion (allowing namespace for other members)
        // shouldnt be possible with our read-ahead on this:
        //if (is_macro->params && !next_is(a, "(")) {
        //    pop_tokens(a, true);
        //    return mem;
        //}

        bool mac_cmode = is_cmode(a);
        cstr open_br  = mac_cmode ? "(" : "[";
        cstr close_br = mac_cmode ? ")" : "]";
        verify(!is_macro->params || read_if(a, open_br), "expected %s for macro call", open_br);
        array args = is_macro->params ? array(alloc, 32) : null;
        macro mac  = (macro)mem;

        // read arguments
        if (is_macro->params) {
            while (peek(a) && !next_is(a, close_br)) {
                int next;
                array arg = read_arg_br((array)a->tokens, a->cursor, &next, open_br, close_br);
                validate(arg, "macro expansion failed");
                if (arg)
                    push(args, (Au)arg);
                a->cursor = next;
                token pk = peek(a);
                if (!read_if(a, ","))
                    break;
            }
            validate(read_if(a, close_br), "expected %s to end macro call", close_br);
        }

        // expand macro (guard against recursion, per parse thread)
        if (au_is_expanding(mac->autype)) {
            pop_tokens(a, true);
            return mem;
        }
        token f = (token)first_element((array)mac->def);
        array exp = macro_expand(mac, args);
        au_expanding_push(mac->autype);
        push_tokens(a, (tokens)exp, 0);
        bool cmode = a->cmode;
        a->cmode = true;
        mem = parse_expression(a, null, false, true);
        a->cmode = cmode;
        pop_tokens(a, false);
        au_expanding_pop();

    } else if (mem) {
        if (is_func((Au)mem) || is_func_ptr((Au)mem) || is_lambda_call) {
            bool is_poly = !is_cmode(a) && read_if(a, "*") != null;
            if (is_poly)
                validate(is_func((Au)mem) && !is_func_ptr((Au)mem) && !is_lambda_call,
                    "poly dispatch (*) only applies to method calls");

            if (!is_lambda_call && is_lambda((Au)mem))
                mem = parse_create_lambda(a, mem);
            else if (is_lambda_call)
                mem = parse_lambda_call( a, (efunc)mem);
            else {
                mem = parse_func_call(a, (efunc)mem, is_poly);
            }
            // f[ args ][ i ]: index what the call returned (same line)
            token close9 = element(a, -1);
            token open9  = peek(a);
            if (mem && !is_cmode(a) && open9 && close9 && open9->line == close9->line &&
                    eq(open9, "[") && !is_func((Au)mem) && !is_func_ptr((Au)mem))
                mem = parse_member_expr(a, mem, in_ref);

        } else if (is_type((Au)mem)) {
            array expr = read_within(a);
            inspect(mem);
            mem = typed_expr(a, mem, expr); // this, is the construct
        }
    }
    pop_tokens(a, mem != null);
    return mem;          
}

etype etype_of(enode mem) {
    aether a = au_active(mem->mod);
    return (mem->autype->member_type == AU_MEMBER_VAR) ?
                (etype)u(etype, mem->autype->src) :
           (mem->autype->member_type == AU_MEMBER_DECL) ?
                (etype)null : (etype)mem;
}


enode silver_parse_assignment(silver a, enode mem, OPType op_val, bool is_const) { sequencer
    // the store's object, taken before the right-hand parse can replace it
    enode assign_obj = a->assign_obj;
    a->assign_obj = null;

    // handle setter logic, state set by parse_member
    if (a->setter_key_tokens && a->setter_fn) {
        array  key_tokens    = a->setter_key_tokens;
        Au_t   setter        = a->setter_fn;
        a->setter_key_tokens = null;
        a->setter_fn         = null;

        push_tokens(a, (tokens)key_tokens, 0);
        // coerce to the key type, as the read path does — else they hash apart.
        // an alias (`byname : map i64 [string]`) carries meta on its type
        Au_t key_au = mem->meta_b ? (Au_t)mem->meta_b : (Au_t)mem->autype->meta.b;
        if (!key_au) {
            Au_t mt = au_arg_type((Au)mem->autype);
            if (mt) key_au = (Au_t)mt->meta.b;
        }
        enode key = parse_expression(a, u(etype, key_au), false, true);
        pop_tokens(a, false);
        enode R = parse_expression(a, null, false, true); 
        efunc fn = (efunc)u(efunc, setter);
        validate(fn, "setter function not found in registry");
        return e_fn_call(a, fn, a(mem, key, R, _i32(op_val)), false, true);
    }

    validate(isa(mem) == typeid(enode) || !mem->autype->is_const,
        "mem %s is a constant", mem->autype->ident);
    // public members are read-only outside init/construct (use mutable for writable)
    // structs are value types — always writable
    if (mem->autype->access_type == interface_public && mem->autype->context && !mem->autype->context->is_struct &&
        !(mem->autype->context->is_system || (mem->autype->context->module && mem->autype->context->module == typeid(Au)->module))) {
        efunc fn   = context_func(a);
        bool in_lifecycle = fn && (fn->autype->member_type == AU_MEMBER_CONSTRUCT ||
            (fn->autype->ident && (strcmp(fn->autype->ident, "init") == 0 ||
                               strcmp(fn->autype->ident, "dealloc") == 0 ||
                               strcmp(fn->autype->ident, "copy") == 0)));
        if (!in_lifecycle) {
            // inside any class method we allow writing to public members on
            // other objects. `mutable` is for outsiders that aren't inside a
            // method context (e.g. module-level code). `intern` remains strict.
            Au_t owner = mem->autype->context;
            bool in_method = fn != null;
            bool is_mutable = in_method || owner->is_au_native;
            validate(is_mutable,
                "cannot assign to public member '%s' outside of %s (use mutable)",
                mem->autype->ident, owner->ident);
        }
    }
    // context members were previously locked to init/construct, but bootstrapping
    // isn't always shaped that neatly — call sites need to wire owner pointers
    // back through context slots after the fact. The lifecycle gate in
    // e_assign already keeps these slots weak (no auto hold/drop), so the
    // restriction here was protecting the wrong thing.
    etype t = (etype)etype_of(mem);
    bool is_bind_ref = (op_val == OPType__bind) ? (next_is(a, "ref") || next_is(a, "@")) : false;

    // for : bind on DECL, peek at explicit type for meta propagation (don't consume)
    etype bind_type = null;
    if (op_val == OPType__bind && mem->autype->member_type == AU_MEMBER_DECL) {
        push_current(a);
        bind_type = read_etype(a, null);
        pop_tokens(a, false); // always revert — don't consume type tokens
        // an alias naming a pointer type binds as a ref, like a literal @T
        if (bind_type && (bind_type->is_explicit_ref ||
                (bind_type->autype && bind_type->autype->is_pointer)))
            is_bind_ref = true;
    }

    etype t_expect = t;
    if (next_is(a, "[") && t && mem->autype->meta.a) {
        t_expect = etype(mod, (aether)a, autype, t->autype,
            meta_a, (Au)mem->autype->meta.a, meta_b, mem->autype->meta.b);
    }



    bool is_explicit = is_explicit_ref(mem);
    bool is_compound = op_val > OPType__assign && op_val <= OPType__assign_left;

    // binding stamp: a class construction here logs as 'Holder:ident'
    bool stamp = false;
    if (op_val == OPType__bind && mem->autype->ident) {
        etype bt = bind_type ? bind_type : t;
        if (bt && is_class(bt)) {
            etype rec9     = context_record(a);
            a->bind_name   = mem->autype->ident;
            a->bind_holder = rec9 ? rec9->autype : a->autype;
            a->bind_au     = bt->autype;
            stamp = true;
        }
    }
    enode R = parse_expression(a, is_compound ? null :
        (is_explicit ? t : next_is(a, "[") ? t_expect : null),
        false, true);
    if (stamp) {
        a->bind_name   = null;
        a->bind_holder = null;
        a->bind_au     = null;
    }

    // Handle Promotion and Inference for AU_MEMBER_DECL
    if (mem->autype->member_type == AU_MEMBER_DECL) {
        // a name may shadow a type: name then : declared it
        // Promote the member to a variable
        Au_t ctx = top_scope(a);
        mem->autype->context = ctx;
        mem->autype->member_type = AU_MEMBER_VAR;
        Au_t rhs_type = au_arg_type((Au)R);
        // a borrow of a ref member (`dst: t.floats` where floats: ref f32) must
        // stay a ref — au_arg_type resolves to the bare element type and drops
        // the member's is_explicit_ref
        // loaded gate: an unloaded GEP (`grad: d_out_f[i]`) binds the ELEMENT,
        // not a ref — only a loaded ref value keeps ref-ness. an explicit bind
        // type (`sc : cstr p_sc` from a ref param) states a deref, not a ref
        bool rhs_ref = !bind_type &&
            ((R->is_explicit_ref && R->loaded) ||
             (R->autype && R->autype->member_type == AU_MEMBER_VAR && R->autype->is_explicit_ref));
        // decay fixed-size char arrays (char[N]) to cstr for variable inference
        // — only when the RHS is a string literal. An explicit `local u8[N]`
        // stack-array allocation should keep its array type.
        if (R->literal && rhs_type && rhs_type->elements > 0 && rhs_type->src &&
            (rhs_type->src == typeid(i8) || rhs_type->src == typeid(u8)))
            rhs_type = typeid(cstr);
        mem->autype->src = (is_bind_ref && bind_type) ? bind_type->autype :
            (bind_type && bind_type->autype->is_class && rhs_type && !rhs_type->is_class) ? bind_type->autype :
            (bind_type && rhs_type && rhs_type->elements > 0 && !bind_type->autype->elements) ? bind_type->autype :
            rhs_type;
        mem->autype->is_const = is_const;
        Au meta_a_src = bind_type && bind_type->meta_a ? bind_type->meta_a :
                        (t && t->meta_a ? t->meta_a : R->meta_a);
        Au meta_b_src = bind_type && bind_type->meta_b ? bind_type->meta_b :
                        (t && t->meta_b ? t->meta_b : R->meta_b);
        if (meta_a_src) mem->autype->meta.a = (Au_t)meta_a_src;
        if (meta_b_src) mem->autype->meta.b = meta_b_src;
        if (rhs_ref) mem->autype->is_explicit_ref = true;
        rm(a->registry, (Au)mem->autype);

        mem = (enode)evar(mod, (aether)a, autype, mem->autype,
            loaded, false, meta_a, R->meta_a, meta_b, R->meta_b,
            is_explicit_ref, is_bind_ref || rhs_ref);

        ((evar)mem)->is_local = context_func((aether)a) != null;

        // Register and allocate the variable in the backend
        etype_implement((etype)mem, false);
    }

    // callable sub: keep the stored body on the member for x[]
    if (R->body && !mem->body)
        mem->body = (tokens)hold((Au)R->body);

    enode result = e_assign(a, mem, (Au)R, op_val);
    mem->autype->is_assigned = true;
    // a change block on the member runs after the store, outside init/dealloc
    if (mem->autype->member_type == AU_MEMBER_VAR && mem->autype->context && mem->autype->ident) {
        string cname = f(string, "_changed_%s", mem->autype->ident);
        Au_t   cf    = find_member(mem->autype->context, cname->chars, AU_MEMBER_FUNC, 0, true);
        if (cf) {
            efunc cur = context_func(a);
            bool lifecycle = cur && (cur->autype->member_type == AU_MEMBER_CONSTRUCT ||
                (cur->autype->ident && (strcmp(cur->autype->ident, "init") == 0 ||
                                        strcmp(cur->autype->ident, "dealloc") == 0)));
            enode obj = assign_obj ? assign_obj :
                        (mem->target ? mem->target : (cur ? cur->target : null));
            if (!lifecycle && obj)
                e_fn_call(a, (efunc)u(efunc, cf), a(obj), false, true);
        }
    }
    return mem;
}

enode expr_builder(silver a, array cond_tokens, etype mdl_scope) {
    a->expr_level++; // make sure we are not at 0
    push_tokens(a, (tokens)cond_tokens, 0);
    a->statement_origin = hold(peek(a));
    bool use_scope = mdl_scope != null;
    enode cond_expr = parse_expression(a, mdl_scope, use_scope, true);
    validate(a->cursor == len(cond_tokens), "expected condition expression, found remaining: %o", peek(a));
    pop_tokens(a, false);
    a->expr_level--;
    return cond_expr;
}

enode ternary_expr_builder(silver a, array expr_tokens, Au unused) {
    a->expr_level++;
    push_tokens(a, (tokens)expr_tokens, 0);
    a->statement_origin = hold(peek(a));
    enode expr = parse_expression(a, null, false, true);
    validate(a->cursor == len(expr_tokens), "expected ternary expression, found remaining: %o", peek(a));
    pop_tokens(a, false);
    a->expr_level--;
    return expr;
}

enode cond_builder(silver a, array cond_tokens, Au unused) {
    a->expr_level++; // make sure we are not at 0
    push_tokens(a, (tokens)cond_tokens, 0);
    a->statement_origin = hold(peek(a));
    enode cond_expr = parse_expression(a, etypeid(bool), false, true);
    validate(a->cursor == len(cond_tokens), "expected condition expression, found remaining: %o", peek(a));
    pop_tokens(a, false);
    a->expr_level--;
    return cond_expr;
}

// singular statement (not used)
enode statement_builder(silver a, array expr_tokens, Au unused) {
    int level = a->expr_level;
    a->expr_level = 0;
    push_tokens(a, (tokens)expr_tokens, 0);
    a->statement_origin = hold(peek(a));
    enode expr = parse_statement(a);
    pop_tokens(a, false);
    a->expr_level = level;
    return expr;
}

enode block_builder(silver a, array block_tokens, Au unused) {
    int level = a->expr_level;
    a->expr_level = 0;
    enode last = null;
    push_tokens(a, (tokens)block_tokens, 0);
    a->statement_origin = hold(peek(a));
    last = parse_statements(a);
    pop_tokens(a, false);
    a->expr_level = level;
    return last;
}

enode catch_block_builder(silver a, array block_tokens, Au context) {
    array scopes = (array)context;
    statements scope = scopes && len(scopes) ?
        (statements)scopes->origin[0] : null;
    if (scope) push_scope(a, (Au)scope, 42);
    enode last = block_builder(a, block_tokens, null);
    if (scope) pop_scope(a);
    return last;
}

// we separate this, that:1, other:2 -- thats not an actual statements protocol generally, just used in for
enode statements_builder(silver a, array expr_tokens, Au unused) {
    int level = a->expr_level;
    a->expr_level = 0;
    enode last = null;
    push_tokens(a, (tokens)expr_tokens, 0);
    a->statement_origin = hold(peek(a));
    bool first = true;
    while (peek(a)) {
        validate(first || read_if(a, ","), "expected comma between statements");
        last = parse_statement(a);
        first = false;
    }
    a->expr_level = level;
    pop_tokens(a, false);
    return last;
}

enode exprs_builder(silver a, array expr_tokens, Au unused) {
    int level = a->expr_level;
    a->expr_level++;
    enode last = null;
    push_tokens(a, (tokens)expr_tokens, 0);
    a->statement_origin = hold(peek(a));
    bool first = true;
    while (peek(a)) {
        validate(first || read_if(a, ","), "expected comma between statements");
        last = parse_statement(a);
        first = false;
    }
    pop_tokens(a, false);
    a->expr_level = level;
    return last;
}

// negate is what separates ifndef from ifdef; the el chain is identical
enode parse_ifdef_else(silver a, bool negate) {
    bool one_truth = false;
    enode statements = null;

    verify(a->expr_level == 0, "unexpected expression level at ifdef");

    // first ifdef [cond] / ifndef [cond]
    validate(read_if(a, negate ? "ifndef" : "ifdef"), "expected ifdef or ifndef");
    validate(read_if(a, "["), "expected [ after ifdef");
    string def_name = read_alpha(a);
    validate(def_name, "expected identifier after ifdef [");
    bool cond = eval_define(a, def_name) != negate;
    validate(read_if(a, "]"), "expected ] after ifdef condition");
    array block = read_body(a);
    if (cond) {
        push_tokens(a, (tokens)block, 0);
        while (peek(a))
            statements = parse_statement(a);
        pop_tokens(a, false);
        one_truth = true;
    }

    // chain of el [cond] / el
    while (read_if(a, "el")) {
        bool has_cond = false;
        bool el_cond  = false;
        if (read_if(a, "[")) {
            string el_name = read_alpha(a);
            validate(el_name, "expected identifier after el [");
            el_cond  = eval_define(a, el_name);
            has_cond = true;
            validate(read_if(a, "]"), "expected ] after ifdef el condition");
        }
        array block = read_body(a);
        if (has_cond) {
            if (!one_truth && el_cond) {
                push_tokens(a, (tokens)block, 0);
                while (peek(a))
                    statements = parse_statement(a);
                pop_tokens(a, false);
                one_truth = true;
            }
        } else if (!one_truth) {
            push_tokens(a, (tokens)block, 0);
            while (peek(a))
                statements = parse_statement(a);
            pop_tokens(a, false);
            break; // bare el is terminal
        }
    }

    validate(a->expr_level == 0, "unexpected expression level after ifdef");
    return statements ? statements : enode(mod, (aether)a, autype, null);
}

/// parses entire chain of if, [else-if, ...] [else]
// if the cond is a constant evaluation then we do not build the condition in with LLVM build, but omit the blocks that are not used
// and only proceed
enode parse_if_else(silver a) {
    validate(read_if(a, "if") != null, "expected if");
    // anchor read_body's inline/multi-line decision to the `if` keyword's line, so a
    // same-line body (if [cond] stmt) is read as inline rather than mistaken for a block.
    a->statement_origin = hold(element(a, -1));

    array tokens_cond  = array(32);
    array tokens_block = array(32);

    // first if
    bool is_const = false;
    etype mdl_read = null;
    validate(next_is(a, "["), "expected [ after if");
    array cond  = read_within(a);
    verify(cond, "expected [condition] after if");
    array block = read_body(a);
    verify(block, "expected body");
    push(tokens_cond,  (Au)cond);
    push(tokens_block, (Au)block);

    // chain of el [cond] / el
    while (read_if(a, "el")) {
        // re-anchor to the `el` keyword's line — without this, an inline el body
        // (el stmt on the el's own line) is read against the `if` line above, wrongly
        // treated as a block, and clipped to empty by the indent check.
        a->statement_origin = hold(element(a, -1));
        bool is_const = false;
        etype mdl_read = null;
        array cond  = next_is(a, "[") ? read_within(a) : null; // null when no [...] → final else
        array block = read_body(a);
        verify(block, "expected body after el");
        push(tokens_cond,  (Au)(cond ? cond : array()));
        push(tokens_block, (Au)block);
        if (!cond)
            break; // bare el is terminal
    }

    subprocedure build_cond = subproc(a, cond_builder, null);
    subprocedure build_expr = subproc(a, block_builder, null);
    return e_if_else(a, tokens_cond, tokens_block, build_cond, build_expr);
}

enode parse_switch(silver a) {

    validate(read_if(a, "switch") != null, "expected switch");
    enode e_expr = parse_expression(a, null, false, true);
    map cases = map(hsize, 16);
    array expr_def = null;
    bool all_const = is_prim((Au)e_expr) || is_enum((Au)e_expr);
    etype hint_mdl = null;
    bool  first    = true;
    while (true) {

        if (read_if(a, "case")) {
            a->statement_origin = hold(element(a, -1));
            array body = null;
            array values = array(alloc, 4);

            // read comma-separated case values
            do {
                bool is_const = false;
                etype hint = canonical(e_expr);
                etype mdl_read = hint && hint->autype->is_enum ? hint : null;
                if (first) {
                    hint_mdl = mdl_read;
                    first = false;
                } else if (hint_mdl && hint_mdl->autype != mdl_read->autype)
                    hint_mdl = null;
                
                array value = read_expression(a, &mdl_read, &is_const);
                all_const &= is_const;
                push(values, (Au)value);
            } while (read_if(a, ","));

            body = read_body(a);
            
            // point each value at the same body
            each(values, array, value)
                set(cases, (Au)value, (Au)body);
            continue;
        } else if (read_if(a, "default")) {
            a->statement_origin = hold(element(a, -1));
            expr_def = read_body(a);
            continue;
        } else
            break;
    }

    subprocedure build_expr = subproc(a, expr_builder, hint_mdl);
    subprocedure build_body = subproc(a, block_builder, null);
    if (all_const)
        return e_native_switch(a, e_expr, cases, expr_def, build_expr, build_body);
    else
        return e_switch(a, e_expr, cases, expr_def, build_expr, build_body);
}

// we separate this, that:1, other:2 -- thats not an actual statements protocol generally, just used in for
enode statements_push_builder(silver a, array expr_tokens, Au unused) {
    int level = a->expr_level;
    a->expr_level = 0;
    enode last = null;
    statements s_members = statements(mod, (aether)a, autype, def(top_scope(a), null, AU_MEMBER_NAMESPACE, 0));
    push_tokens(a, (tokens)expr_tokens, 0);
    push_scope(a, (Au)s_members, 28);
    bool first = true;
    while (peek(a)) {
        validate(first || read_if(a, ","), "expected comma between init expressions");
        last = parse_statement(a);
        first = false;
    }
    pop_tokens(a, false);
    a->expr_level = level;
    return last;
}

enode parse_for(silver a) { sequencer
    token for_token = read_if(a, "for");
    if (!for_token) for_token = read_if(a, "while");
    validate(for_token != null, "expected for or while");
    a->statement_origin = hold(for_token);

    token after         = null;
    array all           = next_is(a, "[") ? read_within(a) : null; // no [...] = do-while
    bool  reverse       = read_if(a, "reverse") != null;
    enode in_expr       = read_if(a, "in") ? parse_expression(a, null, false, true) : null;
    validate(!reverse || in_expr, "reverse requires 'in' collection");
    array init_exprs    = array(alloc, 32);
    array cond_exprs    = array(alloc, 32);
    array step_exprs    = array(alloc, 32);
    evar  key_var       = null;
    evar  val_var       = null;
    bool  do_while      = false;

    statements st = new(statements, mod, (aether)a, autype, def(top_scope(a), null, AU_MEMBER_NAMESPACE, 0));
    push_scope(a, (Au)st, 29);

    // if we use in_expr, then we do not split by :: in a traditional for,
    // we will read statements within all; each of which should be an enode binding from a : operation
    // we will use value first, then key.
    
    if (in_expr) {
        // parse bindings from all tokens: [v: Value, k: Key]
        // first binding is value, second (optional) is key
        push_tokens(a, (tokens)all, 0);
        
        // read first binding: v: Type
        string val_name = read_alpha(a);
        validate(val_name, "expected variable name in for-in");
        validate(read_if(a, ":"), "expected : after variable name");
        etype val_type = read_etype(a, null);
        validate(val_type, "expected type after :");
        
        // check for second binding (key)
        if (read_if(a, ",")) {
            string key_name = read_alpha(a);
            validate(key_name, "expected key variable name");
            validate(read_if(a, ":"), "expected : after key name");
            etype key_type = read_etype(a, null);
            validate(key_type, "expected type after :");
            
            // create key variable in current scope
            Au_t key_mem = def_member(top_scope(a), key_name->chars, key_type->autype, AU_MEMBER_VAR, 0);
            key_var = evar(mod, (aether)a, autype, key_mem);
            etype_implement((etype)key_var, false);
        }
        
        // create value variable in current scope
        Au_t val_mem = def_member(top_scope(a), val_name->chars, val_type->autype, AU_MEMBER_VAR, 0);
        val_var = evar(mod, (aether)a, autype, val_mem);
        val_var->is_any = val_type->is_any;
        etype_implement((etype)val_var, false);
        pop_tokens(a, false);
    }
    else if (all) {
        // split on commas at bracket depth 0 into segments
        array segments = array(alloc, 8);
        array cur_seg  = array(alloc, 32);
        int depth = 0;
        each(all, token, t) {
            if (eq(t, "["))      depth++;
            else if (eq(t, "]")) depth--;
            else if (eq(t, ",") && depth == 0) {
                push(segments, (Au)cur_seg);
                cur_seg = array(alloc, 32);
                continue;
            }
            push(cur_seg, (Au)t);
        }
        push(segments, (Au)cur_seg);
        int n = len(segments);

        // 1: cond
        // 2: init, cond
        // 3: init, cond, step
        bool is_while = eq(for_token, "while");
        if (is_while)
            validate(n == 1, "while accepts only a condition");
        else
            validate(n <= 3, "for loop accepts at most 3 parts: init, condition, step");
        if (n == 1) {
            cond_exprs = (array)segments->origin[0];
        } else if (n == 2) {
            init_exprs = (array)segments->origin[0];
            cond_exprs = (array)segments->origin[1];
        } else {
            init_exprs = (array)segments->origin[0];
            cond_exprs = (array)segments->origin[1];
            step_exprs = (array)segments->origin[2];
        }
    }

    array body = read_body(a);
    verify(body, "expected for-body");

    if (!all) {
        // for \n body \n while [cond]  — do-while form
        validate(read_if(a, "while") != null,
            "for without [...] requires while [cond] after body");
        array while_tokens = read_within(a);
        verify(while_tokens, "expected [cond] after while");
        cond_exprs = while_tokens;
        do_while   = true;
    }

    subprocedure build_init = subproc(a, statements_push_builder, null);
    subprocedure build_cond = subproc(a, cond_builder, null);
    subprocedure build_step = subproc(a, exprs_builder, null);
    subprocedure build_body = subproc(a, block_builder, null);

    a->statement_origin = hold(for_token);
    enode res = e_for(a,
        init_exprs, cond_exprs, body, step_exprs,
        build_init, build_cond, build_body, build_step,
        do_while, in_expr, val_var, key_var, reverse);
    pop_scope(a);

    if (!in_expr && len(init_exprs)) // only pop init scope when init vars were declared
        pop_scope(a);

    return res;
}

bool is_model(silver a) {
    token k = peek(a);
    enode m = (enode)elookup(k->chars);
    return m && is_type((Au)m);
}

path module_path(silver a, string name) {
    cstr exts[] = {"sf", "sr"};
    path res = null;
    path cw = path_cwd();
    for (int i = 0; i < 2; i++) {
        path r = f(path, "%o/%o.%s", cw, name, exts[i]);
        if (file_exists("%o", res)) {
            res = r;
            break;
        }
    }
    return res;
}

Au_t next_is_keyword(silver a, Au_t *fn) {
    token t = peek(a);
    if (!t)
        return null;
    if (!au_name_start(t->chars))
        return null;
    Au_t f = find_type((cstr)t->chars, null);
    string kw = f(string, "parse_%o", t);
    if (f && inherits(f, typeid(etype)) && (*fn = find_member(f, kw->chars, AU_MEMBER_FUNC, 0, false)))
        return f;
    return null;
}

/// called after : or before, where the user has access
etype silver_read_def(silver a, interface access) {
    Au_t  parse_fn  = null;
    Au_t  kwd_type  = next_is_keyword(a, &parse_fn);
    etype is_class  = !kwd_type ? next_is_class(a, false) : null;
    bool  is_struct  = next_is(a, "struct");
    bool  is_scalar  = next_is(a, "scalar");
    bool  is_enum    = next_is(a, "enum");
    bool  is_export  = next_is(a, "export");
    bool  is_import  = next_is(a, "import");
    bool  is_alias   = next_is(a, "alias");

    if (!kwd_type && !is_import && !is_class && !is_struct && !is_scalar && !is_enum && !is_export && !is_alias)
        return null;

    if (kwd_type) {
        validate(!access, "unexpected access level");
        struct _etype* (*parser)(silver) = (void*)parse_fn->value;
        validate(parser, "expected parse fn on member");
        return parser(a);
    }

    if (is_export) {
        validate(!access, "unexpected access level");
        return (etype)parse_export(a);
    }

    if (is_import) {
        validate(!access, "unexpected access level");
        return (etype)parse_import(a);
    }

    token def_tok = peek(a);
    bool parent_named = is_class && !eq(def_tok, "class");
    consume(a, parent_named ? Syntax__parent : Syntax__keyword);
    string n = read_alpha(a);
    validate(n, "expected a type name, found %o", peek(a));
    token def_name_tok = element(a, -1);
    Au_t top = top_scope(a);
    validate(!find_member(top, n->chars, AU_MEMBER_TYPE, 0, false),
        "type '%o' already defined in %o", n, a->name);

    if (is_alias) {
        validate(read_if(a, ":"), "expected ':' after alias name");

        bool    is_ref = read_if(a, "ref") != null || read_if(a, "@") != null;

        Au_t    alias_au = def(top, n->chars, AU_MEMBER_TYPE, AU_TRAIT_ALIAS);
        stamp_source(alias_au, def_name_tok);
        alias_au->is_pointer = is_ref;

        // try immediate resolution — check all type tokens are consumed
        // and no unresolved alias dependencies were hit
        token   type_start = peek(a);
        a->deferred_hit = false;
        push_current(a);
        etype   target = read_etype(a, null);
        token   after  = peek(a);
        bool    fully_parsed = target && !a->deferred_hit &&
                               (!after || !type_start || after->line != type_start->line);
        a->deferred_hit = false;
        if (fully_parsed) {
            pop_tokens(a, true);
            // alias @T: the alias IS the pointer type, not bare T
            if (alias_au->is_pointer)
                target = pointer((aether)a, (Au)target);
            alias_au->src = target->autype;
            // a target that says what its elements are (vec string)
            // keeps that on the alias itself, as a deferred alias does:
            // a vec of the alias then still knows its strings
            if (!alias_au->is_pointer && target->meta_a) {
                alias_au->meta.a = (Au_t)target->meta_a;
                alias_au->meta.b = target->meta_b;
                etype ealias = etype(mod, (aether)a, autype, alias_au,
                    meta_a, (Au)alias_au->meta.a, meta_b, alias_au->meta.b);
                etype_register((aether)a, (Au)alias_au, (Au)hold(ealias), true);
                e_typeid((aether)a, u(etype, alias_au));
                return ealias;
            }
            etype_register((aether)a, (Au)alias_au, (Au)hold(target), false);
            return target;
        }

        // deferred: capture remaining type tokens for later resolution
        pop_tokens(a, false);
        array deferred_tokens = array(alloc, 16);
        token line_start = peek(a);
        while (peek(a)) {
            token t = peek(a);
            if (t->line != line_start->line) break;
            push(deferred_tokens, (Au)consume(a, Syntax__none));
        }
        if (!a->pending_aliases)
            a->pending_aliases = hold(array(alloc, 16));
        push(a->pending_aliases, (Au)alias_au);
        push(a->pending_aliases, (Au)deferred_tokens);
        return (etype)e_noop(a, null);
    }

    etype mtop = u(etype, top);
    enode mem  = null; // = emember(mod, (aether)a, name, n, context, mtop);
    etype mdl  = null;
    array meta = null;
    if (is_class || is_struct) {
        def_name_tok->syntax = Syntax__classname;
        validate(is_module(mtop),
            "expected record definition at module level");
        etype existing = elookup(n->chars);
        validate(!existing || !is_type((Au)existing),
            "type '%o' already defined%s%s", n,
            existing && existing->autype->module ? " in " : "",
            existing && existing->autype->module ? existing->autype->module->ident : "");

        mdl = record(a, (etype)a, is_class, n,
            is_struct ? AU_TRAIT_STRUCT : AU_TRAIT_CLASS);
        if (mdl) stamp_source(mdl->autype, def_name_tok);
        if (access == interface_abstract) {
            mdl->autype->is_abstract = true;
            mdl->autype->access_type = interface_public;
        } else {
            mdl->autype->access_type = access;
        }

        // meta via < > or :
        if (read_if(a, "<") || read_if(a, ":")) {
            etype meta_a = read_etype(a, null);
            validate(meta_a, "expected meta type");
            mdl->autype->meta.a = meta_a->autype;
            if (read_if(a, "[")) {
                etype meta_b = read_etype(a, null);
                validate(meta_b, "expected meta_b type");
                mdl->autype->meta.b = (Au)meta_b->autype;
                validate(read_if(a, "]"), "expected ] after meta_b type");
            }
            read_if(a, ">"); // consume > if present (from < > syntax)
        }

        if (inherits(mdl->autype, typeid(ielement)))
            mdl->autype->is_user_init = true;

        if (mdl->autype->meta.a && inherits(mdl->autype->meta.a, typeid(live_app)))
            mdl->autype->is_app = true;

        mdl->body = (tokens)read_body(a);

    } else if (is_scalar) {
        // scalar px : f32  — struct with single 'value' member, no body
        validate(is_module(mtop), "expected scalar definition at module level");
        validate(read_if(a, ":"), "expected ':' after scalar name %o", n);
        etype value_type = read_etype(a, null);
        validate(value_type, "expected type after scalar %o:", n);

        Au_t top2 = top_scope(a);
        mdl = record(a, (etype)a, null, n, AU_TRAIT_STRUCT);
        if (!mdl) {
            fault("failed to create scalar type %o", n);
            return null;
        }
        mdl->autype->is_scalar    = true;
        mdl->autype->access_type  = access;
        mdl->autype->src = value_type->autype;

        // read body (cast, funcs, etc.)
        mdl->body = (tokens)read_body(a);

        // every scalar prints as its value with the unit as suffix (4.9ft)
        // unless it defines its own string cast
        bool own_string = false;
        if (mdl->body) {
            array bt = (array)mdl->body;
            for (int i = 0; i + 2 < bt->count; i++)
                if (eq((token)bt->origin[i], "cast") && eq((token)bt->origin[i + 1], "->") &&
                    eq((token)bt->origin[i + 2], "string")) { own_string = true; break; }
        }
        if (!own_string) {
            string src = f(string,
                "\n    cast -> string\n        v : %s [ a ]\n        return '{v}%o'\n",
                value_type->autype->ident, n);
            string keep = a->source_raw;
            array  gen  = array(alloc, 32);
            parse_tokens(a, (Au)src, gen);
            a->source_raw = keep;
            if (!mdl->body) mdl->body = (tokens)array(alloc, 32);
            // generated tokens report at the scalar's own line
            token ref = element(a, -1);
            each(gen, token, t) {
                if (ref) {
                    t->source = (path)hold(ref->source);
                    t->line  += ref->line;   // keep the block's own line breaks
                }
                push((array)mdl->body, (Au)t);
            }
        }

    } else if (is_enum) {
        etype store = null;

        // storage type after :
        if (read_if(a, ":")) {
            store = instanceof(read_etype(a, null), etype);
            validate(store, "invalid storage type after :");
        } else
            store = etypeid(i32);

        // meta types in [ ]
        Au meta_a = null, meta_b = null;
        if (read_if(a, "[")) {
            a->etype_level++;
            etype mt = read_etype(a, null);
            if (mt) meta_a = (Au)mt->autype;
            if (read_if(a, ",")) {
                etype mt2 = read_etype(a, null);
                if (mt2) meta_b = (Au)mt2->autype;
            }
            a->etype_level--;
            validate(read_if(a, "]"), "expected ] after enum meta types");
        }

        array enum_body = read_body(a);
        validate(len(enum_body), "expected body for enum %o", n);

        Au_t enum_au = def(top_scope(a),
            n->chars, AU_MEMBER_TYPE, AU_TRAIT_ENUM);
        stamp_source(enum_au, def_name_tok);
        enum_au->access_type = access;
        enum_au->src = store->autype;
        if (meta_a) enum_au->meta.a = (Au_t)meta_a;
        if (meta_b) enum_au->meta.b = meta_b;
        mdl = etype(mod, (aether)a, autype, enum_au);

        push_tokens(a, (tokens)enum_body, 0);
        push_scope(a, (Au)mdl, 30);
        bool is_float_enum = enum_au->src->traits & AU_TRAIT_REALISTIC;
        validate(enum_au->src->is_integral || is_float_enum,
                 "enumeration must be based on integral or float types (i32 default)");
        i64 value = 0;
        f64 fvalue = 0.0;
        while (true) {
            token e = next(a, Syntax__none);
            if  (!e) break;
            Au    v = null;

            bool is_explicit = read_if(a, ":") != null;

            if (is_explicit) {
                enode n = parse_expression(a, store, false, true);
                Au lit = n ? literal_value(n,
                    isa(n->literal) == typeid(shape) ? typeid(i64) : isa(n->literal)) : null;
                if (is_float_enum) {
                    verify(n && lit, "expected float literal");
                    v = lit;
                    Au_t lt = isa(lit);
                    if (lt == typeid(f64))       fvalue = *(f64*)lit;
                    else if (lt == typeid(f32))  fvalue = *(f32*)lit;
                    else if (lt->is_integral) {
                        u8 sp[64];
                        memcpy(sp, lit, lt->abi_size / 8);
                        fvalue = (f64)*(i64*)sp;
                    }
                    if (enum_au->src == typeid(f32)) {
                        f32 fv = (f32)fvalue;
                        v = primitive(typeid(f32), &fv);
                    } else
                        v = primitive(typeid(f64), &fvalue);
                } else {
                    verify(n && ((Au_t)isa(lit))->is_integral,
                        "expected integral literal");
                    v = lit;
                    u8 sp[64];
                    memcpy(sp, lit, ((Au_t)isa(lit))->abi_size / 8);
                    value = *(i64*)sp;
                }
            } else {
                if (is_float_enum) {
                    if (enum_au->src == typeid(f32)) {
                        f32 fv = (f32)fvalue;
                        v = primitive(typeid(f32), &fv);
                    } else
                        v = primitive(typeid(f64), &fvalue);
                } else
                    v = primitive(store->autype, &value);
            }

            Au_t enum_v         = def_enum_value(enum_au, e->chars, v);
            enum_v->src         = enum_au;
            enum_v->value       = (object)hold(v);
            enum_v->member_type = AU_MEMBER_ENUMV;
            enum_v->is_const    = true;

            enode enum_node = enode(
                mod, (aether)a, autype, enum_v, literal, v);
            etype_register((aether)a, (Au)enum_v, (Au)hold(enum_node), false);
            implement(mdl, false);
            if (is_float_enum)
                fvalue += 1.0;
            else
                value += 1;
        }
        pop_scope(a);
        pop_tokens(a, false);

        etype_implement(mdl, false);
        create_type_members(a, a->autype);

    } else {
        error("unknown error");
    }

    validate(mdl && len(n),
             "name required for model: %s", isa(mdl)->ident);

    if (!get(a->registry, (Au)mdl->autype))
    etype_register((aether)a, (Au)mdl->autype, (Au)hold(mdl), false);
    return mdl;
}

#else

// orbiter could build silver in this way from .c
// importing
// main calls this too, so it is declared outside the guard
void silver_build_end(int rc);

// an exit from inside the build (a fault) ends its events too
static void silver_build_end_atexit(void) { silver_build_end(1); }

// export reload ['trust']: the build itself is the transaction, so a
// good build marks the module tested (<install>/tmp/<name>.tested)
// and its running app reloads after it
void silver_trust_mark(silver a);

#ifndef _WIN32
#include <signal.h>

// a compiler crash names its stack in the build output
static void silver_crash(int sig) {
    silver_build_end(128 + sig);
    void* fr[48]; int nf = backtrace(fr, 48);
    fprintf(stderr, "silver: signal %d\n", sig);
    backtrace_symbols_fd(fr, nf, 2);
    signal(sig, SIG_DFL); raise(sig);
}

// stopped (ctrl+C, kill): its build's events end too
static void silver_stopped(int sig) {
    silver_build_end(128 + sig);
    signal(sig, SIG_DFL); raise(sig);
}
#endif

static bool project_folder(cstr name) {
    if (mkdir(name, 0777) && errno != EEXIST) return false;
#ifdef _WIN32
    struct stat st;
    if (lstat(name, &st)) return false;
    if (!S_ISDIR(st.st_mode)) { errno = ENOTDIR; return false; }
    return chdir(name) == 0;
#else
    int fd = open(name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) return false;
    int rc = fchdir(fd);
    (close)(fd);
    return rc == 0;
#endif
}

static bool project_file(cstr file, string content) {
    // Exclusive creation also protects dangling symlinks.
    FILE *out = fopen(file, "wbx");
    if (!out) {
        struct stat st;
        if (errno == EEXIST && !lstat(file, &st) && S_ISREG(st.st_mode)) {
            printf("Kept existing %s\n", file);
            return true;
        }
        perror(file);
        return false;
    }
    bool ok = fwrite(content->chars, 1, len(content), out) == len(content);
    if (fclose(out) || !ok) {
        fprintf(stderr, "Could not finish writing %s\n", file);
        return false;
    }
    printf("Created %s\n", file);
    return true;
}

static int new_project(cstr name) {
    if (!name || !au_name_start(name)) goto usage;
    for (cstr p = name; *p;) {
        int n = au_name_len(p, p == name);
        if (!n && *p != '-') goto usage;
        p += n ? n : 1;
    }
    if (!strcmp(name, "silver") || !strcmp(name, "all") ||
        !strcmp(name, "Makefile")) {
        fprintf(stderr, "The Makefile reserves the name %s\n", name);
        return 1;
    }
    path mk = path(SILVER "/Makefile.template");
    path ag = path(SILVER "/support/app.ag.template");
    string rules = (string)load(mk, typeid(string), null);
    string body = (string)load(ag, typeid(string), null);
    if (!rules || !body || !len(rules) || !len(body)) {
        fprintf(stderr, "Cannot read the project templates in %s\n", SILVER);
        return 1;
    }
    if (!project_folder(name)) { perror(name); return 1; }
    string src = f(string, "%s.ag", name);
    string code = join(split(body, "myapp"), name);
    if (!project_folder(name)) { perror(name); return 1; }
    if (!project_file(src->chars, code)) return 1;
    if (chdir("..")) { perror(".."); return 1; }
    if (!project_file("Makefile", rules)) return 1;

    // A linked worktree has a file at .git.
    for (path dir = path_cwd(); dir; dir = parent_dir(dir)) {
        path marker = f(path, "%o/.git", dir);
        struct stat st;
        if (!lstat(marker->chars, &st)) {
            printf("Using the existing Git repository in %s\n", dir->chars);
            return 0;
        }
        if (errno != ENOENT) { perror(marker->chars); return 1; }
    }
    execlp("git", "git", "init", (char *)NULL);
    perror("Cannot start Git");
    return 1;
usage:
    fprintf(stderr, "Usage: silver --new <module-name>\n");
    return 1;
}

int main(int argc, cstrs argv) {
    setvbuf(stdout, NULL, _IONBF, 0);   // TEMP
#ifndef _WIN32
    signal(SIGSEGV, silver_crash);
    signal(SIGBUS,  silver_crash);
    signal(SIGABRT, silver_crash);
    signal(SIGILL,  silver_crash);
    signal(SIGFPE,  silver_crash);
    signal(SIGINT,  silver_stopped);
    signal(SIGTERM, silver_stopped);
    atexit(silver_build_end_atexit);
    // as root (the phone) an import's tar would keep its packer's uids
    setenv("TAR_OPTIONS", "--no-same-owner", 0);
    // a build run by an app is never that app's supervised child
    unsetenv("SILVER_ISOLATE_CHILD");
    unsetenv("SILVER_SUPERVISOR");
    unsetenv("SILVER_SHM_FD");
    // nor that app's slot: its exports would take the slot's view
    unsetenv("SILVER_APP_SLOT");
    unsetenv("SILVER_APP_NAME");
    // Resolve build arguments from the compiler's own cwd.
    unsetenv("SILVER_STARTUP");
#endif
#ifdef __APPLE__
    // exports and tests fork after Cocoa loads; objc kills the child
    setenv("OBJC_DISABLE_INITIALIZE_FORK_SAFETY", "YES", 0);
#endif
#ifdef _WIN32
    // there is no rpath here: a module we dlopen finds its own dependencies
    // (opencv, OpenEXR, ...) through PATH, so put our directories first
    {
        cstr prev = getenv("PATH");
        char buf[8192];
        snprintf(buf, sizeof(buf), "%s/install/bin;%s/install/build;%s",
            SILVER, SILVER, prev ? prev : "");
        setenv("PATH", buf, 1);
    }
#endif
    engage(argv);
    if (argc > 1 && !strcmp(argv[1], "--new"))
        return new_project(argc == 3 ? argv[2] : null);
#if defined(_WIN32) || defined(__APPLE__)
    // spawn_product's child: the late entry runs outside DllMain
    // (windows), in a process that never forked (apple: metal)
    if (argc == 4 && strcmp(argv[1], "--load-product") == 0) {
        void* h = dlopen(argv[2], RTLD_NOW);
        if (!h) fprintf(stderr, "cannot load %s: %s\n", argv[2], dlerror());
        void (*late)(void) = h ? (void(*)(void))dlsym(h, argv[3]) : null;
        if (late) late();
        _exit(late ? 0 : 1);
    }
#endif
    // silver [flags] module [app-args]: the app's flags are its own
    au_argv_launcher(true);
    au_main_args(argc, argv);
    silver a = silver(argv);
    if (a && !a->error) silver_trust_mark(a);
    silver_build_end((a && a->error) ? 1 : 0);
    // a successful live build execvp's the host and never returns here; if we DID
    // return, a->error tells us the build failed → exit non-zero so a caller (the
    // live-host's rebuild_blocking, or a shell) sees the failure instead of looping.
    return (a && a->error) ? 1 : 0;
}

#endif

#ifdef BUILD_LIBRARY
// devices, bundles, packaging, runtimes: kept apart
#include "parts/deploy.c"

define_class(chatgpt, codegen)
define_class(claude,  codegen)
define_class(gemini,  codegen)
define_class(silver, aether)
define_class(exports, Au)
define_class(Device,  Au)

initializer(silver_module)
#endif


AU_EXPORT void silver_module_anchor(void) { }

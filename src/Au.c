#define _GNU_SOURCE
#include <time.h>   // struct timespec; posix.h no longer leaks it
#include <import>
#ifndef _WIN32
#include <execinfo.h>
#include <dlfcn.h>
#endif

// pack(1) declares every field 1-aligned, so clang cannot see that
// these atomically accessed fields are naturally aligned; the asserts
// below are the real check.
#pragma clang diagnostic ignored "-Watomic-alignment"

_Static_assert(sizeof(struct _Au) % 8 == 0,
    "Au header size must keep the object body 8-aligned");
_Static_assert(offsetof(struct _item, next) % 8 == 0,
    "item.next must be 8-aligned for __atomic ops");
_Static_assert(offsetof(struct _Au_t, global_count) % 4 == 0,
    "Au_t.global_count must be 4-aligned for __atomic ops");

int seq;

const char* silver_listen;

#ifndef NDEBUG
// AU_SKIP_DROP=TypeName or AU_SKIP_DROP=TypeName.member_name
// comma-separated, parsed once at first use
#define AU_SKIP_DROP_MAX 64
static struct { char type[64]; char member[64]; } au_skip_drop[AU_SKIP_DROP_MAX];
static int  au_skip_drop_count = -1; // -1 = not yet parsed

static void au_skip_drop_init() {
    au_skip_drop_count = 0;
    const char *env = getenv("AU_SKIP_DROP");
    if (!env) return;
    char buf[1024];
    strncpy(buf, env, sizeof(buf) - 1);
    char *tok = strtok(buf, ",");
    while (tok && au_skip_drop_count < AU_SKIP_DROP_MAX) {
        char *dot = strchr(tok, '.');
        if (dot) {
            int tlen = dot - tok;
            strncpy(au_skip_drop[au_skip_drop_count].type,   tok,   tlen < 63 ? tlen : 63);
            au_skip_drop[au_skip_drop_count].type[tlen < 63 ? tlen : 63] = '\0';
            strncpy(au_skip_drop[au_skip_drop_count].member, dot+1, 63);
        } else {
            strncpy(au_skip_drop[au_skip_drop_count].type,   tok, 63);
            au_skip_drop[au_skip_drop_count].member[0] = '\0';
        }
        au_skip_drop_count++;
        tok = strtok(NULL, ",");
    }
}

static int au_skip_drop_check(const char *type, const char *member) {
    if (au_skip_drop_count < 0) au_skip_drop_init();
    for (int i = 0; i < au_skip_drop_count; i++) {
        if (strcmp(au_skip_drop[i].type, type) != 0) continue;
        if (au_skip_drop[i].member[0] == '\0') return 1; // whole type
        if (member && strcmp(au_skip_drop[i].member, member) == 0) return 1;
    }
    return 0;
}
#endif

//#undef realloc
#undef bool
#include <posix.h>
#include <math.h>
#include <errno.h>
#include <limits.h>
#ifdef _WIN32
#include <posix.h>   // ioctl/fcntl and the rest of the posix surface
#else
#include <sys/ioctl.h>
#include <unistd.h>
#include <fcntl.h>
#endif
#undef bool

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

// bionic keeps htole16/le16toh in <sys/endian.h> and does not pull it in
// transitively the way glibc's headers do
#ifdef __ANDROID__
#include <sys/endian.h>
#endif

#define Au_t_module_ Au
AU_EXPORT Au_t_info        Au_Au_t_i;

#ifndef line
#define line(...)       new(line, __VA_ARGS__)
#endif

AU_EXPORT i64 epoch_millis();


int seq;

#undef hold
#undef drop


// dir: +1 hold, -1 drop. accounting is NET PER CALL-SITE — refs carry
// no identity, but a site whose holds outnumber its drops IS the leak
typedef struct { Au obj; void* bt[6]; int n; int dir; } au_prov_t;
static au_prov_t* au_prov = NULL;
static int au_prov_count = 0, au_prov_alloc = 0;

AU_EXPORT bool inherits(Au_t src, Au_t check);

AU_EXPORT int  au_leaks(void);
AU_EXPORT none leak_site_push(Au, void*, void*);
AU_EXPORT none leak_site_pop (Au);
// hold()/drop() are thin wrappers, so their return address IS the real call
// site — stash it rather than unwinding a frame that may not exist
static __thread void* leak_caller = null;

// temporary --leaks accounting for objects born at orbiter.ag:181
static i32 dbg181[8];
static i32 dbg_add_since_drain;
#define DBG181(h, k) do { if (au_leaks() && (h)->line >= 690 && (h)->line <= 725 && \
    (h)->source && strstr((h)->source, "vk.ag")) \
    __atomic_fetch_add(&dbg181[k], 1, __ATOMIC_SEQ_CST); } while (0)

// TEMP-TRACE quarantine (AU_QUARANTINE=<seconds>): freed objects wait in a
// ring with their freeing stack; a touch of one aborts with both stacks
#define AU_QN (1 << 23)
typedef struct { Au h; void* fr[8]; int nf; } au_qent;
static au_qent*        au_qring = NULL;
static int             au_qix   = 0;
static int             au_quar  = -1;
static double          au_quar_t0 = 0, au_quar_after = 0;
static pthread_mutex_t au_qlock = PTHREAD_MUTEX_INITIALIZER;
static bool au_quarantine_on(void) {
    if (au_quar < 0) {
        cstr e = getenv("AU_QUARANTINE");
        au_quar = e ? 1 : 0;
        au_quar_after = e ? atof(e) : 0;
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        au_quar_t0 = ts.tv_sec + ts.tv_nsec * 1e-9;
    }
    if (au_quar != 1) return false;
    if (au_quar_after <= 0) return true;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (ts.tv_sec + ts.tv_nsec * 1e-9) - au_quar_t0 >= au_quar_after;
}
typedef struct { Au owner; cstr member; } au_dchain;
static __thread au_dchain au_dstack[64];
static __thread int       au_dtop = 0;
AU_EXPORT none au_dead_check(Au a, cstr where) {
    if (!a || !au_quarantine_on()) return;
    Au h = header(a);
    if (h->refs != -8888) return;
    for (int i = 0; i < au_dtop && i < 64; i++) {
        Au oh = header(au_dstack[i].owner);
        fprintf(stderr, " owner[%d] %p %s.%s (%s:%d refs=%d)\n", i, (void*)au_dstack[i].owner,
            oh->au ? ((Au_t)oh->au)->ident : "?", au_dstack[i].member,
            oh->source ? oh->source : "?", oh->line, oh->refs);
    }
    fprintf(stderr, "DEAD-USE in %s: %p type=%s at %s:%d managed=%d\n", where, (void*)a,
        h->au ? ((Au_t)h->au)->ident : "?", h->source ? h->source : "?", h->line, h->managed);
    pthread_mutex_lock(&au_qlock);
    for (int i = 0; au_qring && i < AU_QN; i++)
        if (au_qring[i].h == h) {
            fprintf(stderr, " freed by:\n");
            backtrace_symbols_fd(au_qring[i].fr, au_qring[i].nf, 2);
            break;
        }
    pthread_mutex_unlock(&au_qlock);
    fprintf(stderr, " used by:\n");
    void* fr[24]; int nf = backtrace(fr, 24); backtrace_symbols_fd(fr + 1, nf - 1, 2);
    fflush(stderr); abort();
}
static none au_quarantine_push(Au aa) {
    pthread_mutex_lock(&au_qlock);
    if (!au_qring) au_qring = calloc(AU_QN, sizeof(au_qent));
    au_qent* e = &au_qring[au_qix];
    au_qix = (au_qix + 1) % AU_QN;
    if (e->h) free(e->h);
    e->h = aa; e->nf = backtrace(e->fr, 8);
    pthread_mutex_unlock(&au_qlock);
}

AU_EXPORT Au Au_hold(Au a) {
    if (a) {
        Au f = header(a);
        au_dead_check(a, "hold"); // TEMP-TRACE
        if (f->managed == 0) { DBG181(f, 6); return a; } // refs of 0 is unmanaged memory (user managed)
        DBG181(f, 1);
        __atomic_fetch_add((i32*)__builtin_assume_aligned(&f->refs, 4), 1, __ATOMIC_SEQ_CST);
        // --leaks: remember WHERE this hold came from, so an unbalanced one
        // can name its own call site at exit
        if (au_leaks()) leak_site_push(f, __builtin_return_address(0), leak_caller);
    }
    return a;
}

AU_EXPORT none Au_drop(Au a);

Au   hold(Au a) {
    leak_caller = __builtin_return_address(0);
    Au r = Au_hold(a);
    leak_caller = null;
    return r;
}
AU_EXPORT none drop(Au a) {
    leak_caller = __builtin_return_address(0);
    Au_drop(a);
    leak_caller = null;
}

// member-store ownership: BEFORE the owner's hold_members ran (construction
// still open — iflags bit 1 clear) the slot is a raw store and hold_members
// takes ownership; AFTER it, the store owns the value (+1) and releases the
// one it replaces. this makes init-body stores, helper functions called from
// init, and lazily-initialized classes (elements) all balance to exactly ONE
// ownership per slot.
AU_EXPORT none Au_slot_replace(Au owner, Au nv, Au pv) {
    if (!owner) return;
    Au oh = header(owner);
    if (!(oh->iflags & 0x01)) return;
    if (nv) Au_hold(nv);
    if (pv) Au_drop(pv);
}
AU_EXPORT none slot_replace(Au o, Au n, Au p) { Au_slot_replace(o, n, p); }

#define hold(a) (__typeof__(a))hold((Au)(a))
#define drop(a)                drop((Au)(a))

typedef struct _ffi_method_t {
    micro*          atypes;
    Au_t            rtype;
    void*           address;
} ffi_method_t;

// with all this macro stuff, we can still safely see the type of our type, is here.  'that' is not to be in a macro, but it must exist.
// if the type is actually a Au_t, it will be this
_Pragma("pack(push, 1)")
#define Au_t_f_module_ Au
Au_t_f_info Au_Au_t_f_i;
_Pragma("pack(pop)")

AU_EXPORT Au_t au_arg(Au a) {
    verify(!a || isa(a), "unexpected isa result for Au object");
    if (isa(a) == typeid(Au_t_f) || a == (Au)isa(a)) return (Au_t)a;
    return ((Au_f*)a->au)->ft.cast_Au_t(a);
}


static void Au_module_initializer() {
    seq = 0;
    // this tells us that we 'need' a sequencer defined; 
    // this is because we want to log seq all the time -- extremely useful debug information to grab when initializing objects
    // if its defined as a static in a function, then it grabs the actual one.
    // this allows us to make all code compilable without having a seq overtly in each function.
}

AU_EXPORT cstr cstr_copy(cstr f) {
    if (!f) return null;
    int l = strlen(f);
    cstr res = (cstr)calloc(1, l + 1);
    memcpy(res, f, l);
    res[l] = 0;
    return res;
}

AU_EXPORT __error_t* au_error_top_get(void);
AU_EXPORT void       au_error_raise(string msg, token tok);

// false raises into an enclosing try; with none, it prints and returns
AU_EXPORT bool check(bool ch, string log) {
    if (!ch) {
        if (au_error_top_get()) au_error_raise(log, null);
        printf("%s\n", log->chars);
        return false;
    }
    return true;
}

AU_EXPORT Au_t au_arg_type(Au a) {
    if (!a) return null;
    Au_t au = au_arg(a);
    au = au->member_type == AU_MEMBER_VAR ? au->src : au;
    while (au && au->is_alias && !au->is_pointer && !au->is_funcptr)
        au = au->src;
    return au;
}

AU_EXPORT Au_t typeid_string(Au_t check) {
    Au_t expected = typeid(string);
    if (check != expected) {
        fprintf(stderr, "typeid_string mismatch: got %p (%s) expected %p (%s)\n",
            (void*)check, check ? check->ident : "(null)",
            (void*)expected, expected->ident);
    }
    verify(check == expected, "typeid_string: mismatch");
    return expected;
}

AU_EXPORT none validate_meta(Au_t actual, Au_t expected) {
    if (actual != expected) {
        fprintf(stderr, "meta mismatch: got %p (%s) expected %p (%s)\n",
            (void*)actual, actual ? actual->ident : "(null)",
            (void*)expected, expected ? expected->ident : "(null)");
        verify(false, "validate_meta: mismatch");
    }
}

AU_EXPORT Au_t Au_cast_Au_t(Au a) {
    return isa(a);
}

AU_EXPORT bool Au_is_au_type(Au a)       { return is_au_type(a); }
AU_EXPORT bool Au_is_imported_type(Au a) { return is_imported_type(a); }
AU_EXPORT bool Au_is_module(Au t)        { return is_module(t); }

//extern Au_info Au_Au_i;

//extern Au_info Au_Au_i;


#undef is_generic
#undef is_au_type
#undef is_imported_type
#undef is_integral
#undef is_void
#undef is_double
#undef is_float
#undef is_realistic
#undef is_class
#undef is_struct
#undef is_opaque
#undef is_system
#undef is_func
#undef is_var
#undef is_lambda
#undef is_func_ptr
#undef is_imethod
#undef is_rec
#undef is_module
#undef is_prim
#undef is_sign
#undef is_unsign
#undef is_ptr
#undef is_enum
#undef is_bool
#undef is_type

AU_EXPORT bool is_generic  (Au au) { return au && typeid(Au) == au_arg_type(au); }
AU_EXPORT bool is_integral (Au au) { return au && au_arg_type(au)->is_integral; }
AU_EXPORT bool is_void     (Au au) { return au && typeid(none) == au_arg_type(au); }
AU_EXPORT bool is_double   (Au au) { return au && typeid(f64) == au_arg_type(au); }
AU_EXPORT bool is_float    (Au au) { return au && typeid(f32) == au_arg_type(au); }
AU_EXPORT bool is_realistic(Au au) { return au && au_arg_type(au)->is_realistic; }
AU_EXPORT bool is_class(Au au) {
    Au_t t = au_arg_type(au);
    return t && t != typeid(Au_t) && t->is_class;
}
AU_EXPORT bool is_struct(Au au) {
    Au_t t = au_arg_type(au);
    if (!t || t->is_pointer) return false;
    return t->is_struct;
}
AU_EXPORT bool is_opaque(Au au) {
    Au_t t = au_arg(au);
    return t && t->is_struct && t->members.count == 0;
}
AU_EXPORT bool is_system(Au au) {
    Au_t t = au_arg(au);
    if (!t) return false;
    if (t->is_system) return true;
    t = au_arg_type((Au)t);
    return t && t->is_system;
}
AU_EXPORT bool is_func(Au au) {
    Au_t t = au_arg_type(au);
    return t && (t->member_type == AU_MEMBER_FUNC     ||
                 t->member_type == AU_MEMBER_CAST      ||
                 t->member_type == AU_MEMBER_GETTER    ||
                 t->member_type == AU_MEMBER_SETTER    ||
                 t->member_type == AU_MEMBER_OPERATOR  ||
                 t->member_type == AU_MEMBER_CONSTRUCT) && (t->ident || t->alt);
}
AU_EXPORT bool is_var(Au au) {
    Au_t t = au_arg(au);
    return t && (t->member_type == AU_MEMBER_VAR) && (t->ident || t->alt);
}
AU_EXPORT bool is_lambda(Au au) {
    Au_t t = au_arg_type(au);
    return t && is_func(au) && t->is_lambda;
}
AU_EXPORT bool is_func_ptr(Au au) {
    Au_t t = au_arg_type(au);
    return t && t->member_type == AU_MEMBER_TYPE && t->is_funcptr;
}
AU_EXPORT bool is_imethod(Au au) {
    Au_t t = au_arg(au);
    return t && t->member_type == AU_MEMBER_FUNC && t->is_imethod;
}
AU_EXPORT Au_t is_rec(Au au) {
    if (!au) return null;
    Au_t t = au_arg_type(au);
    if (!t || t == typeid(ARef) || is_func(au)) return null;
    if (t->src && t->src->is_class) return t->src;
    return (t->is_class || t->is_struct) ? t : null;
}
AU_EXPORT bool is_prim   (Au au) { Au_t t = au_arg_type(au); return t && t->is_primitive; }
AU_EXPORT bool is_sign   (Au au) { Au_t t = au_arg_type(au); return t && t->is_signed; }
AU_EXPORT bool is_unsign (Au au) { Au_t t = au_arg_type(au); return t && t->is_unsigned; }
AU_EXPORT bool is_ptr(Au au) {
    Au_t a = au_arg(au);
    if (!a) return false;
    if (a->is_explicit_ref) return true;
    Au_t walk = a;
    while (walk) {
        if (walk->is_pointer || walk->is_class || walk->is_shaped) return true;
        if (!walk->src || walk == walk->src) break;
        walk = walk->src;
    }
    return false;
}
AU_EXPORT bool is_enum(Au au) { Au_t t = au_arg_type(au); return t && t->is_enum; }
AU_EXPORT bool is_bool(Au au) { return typeid(bool) == au_arg_type(au); }
AU_EXPORT bool is_type(Au au) { Au_t t = au_arg_type(au); return t && t->member_type == AU_MEMBER_TYPE; }
AU_EXPORT bool is_module(Au au) {
    Au_t a = au_arg(au);
    return a && a->member_type == AU_MEMBER_MODULE;
}
AU_EXPORT bool is_au_type(Au au) {
    Au_t a = au_arg(au);
    if (a->ident && strlen(a->ident) && a->member_type != AU_MEMBER_TYPE)
        return false;
    return a->module && a->module->is_au;
}
AU_EXPORT bool is_imported_type(Au au) {
    Au_t a = au_arg(au);
    return a->module->is_imported;
}

AU_EXPORT bool Au_is_generic  (Au t) { return is_generic  (t); }
AU_EXPORT bool Au_is_integral (Au t) { return is_integral (t); }
AU_EXPORT bool Au_is_void     (Au t) { return is_void     (t); }
AU_EXPORT bool Au_is_double   (Au t) { return is_double   (t); }
AU_EXPORT bool Au_is_float    (Au t) { return is_float    (t); }
AU_EXPORT bool Au_is_realistic(Au t) { return is_realistic(t); }
AU_EXPORT bool Au_is_class    (Au t) { return is_class    (t); }
AU_EXPORT bool Au_is_struct   (Au t) { return is_struct   (t); }
AU_EXPORT bool Au_is_opaque   (Au t) { return is_opaque   (t); }
AU_EXPORT bool Au_is_system   (Au t) { return is_system   (t); }
AU_EXPORT bool Au_is_func     (Au t) { return is_func     (t); }
AU_EXPORT bool Au_is_var      (Au t) { return is_var      (t); }
AU_EXPORT bool Au_is_lambda   (Au t) { return is_lambda   (t); }
AU_EXPORT bool Au_is_func_ptr (Au t) { return is_func_ptr (t); }
AU_EXPORT bool Au_is_imethod  (Au t) { return is_imethod  (t); }
AU_EXPORT Au_t Au_is_rec      (Au t) { return is_rec      (t); }
AU_EXPORT bool Au_is_prim     (Au t) { return is_prim     (t); }
AU_EXPORT bool Au_is_sign     (Au t) { return is_sign     (t); }
AU_EXPORT bool Au_is_unsign   (Au t) { return is_unsign   (t); }
AU_EXPORT bool Au_is_ptr      (Au t) { return is_ptr      (t); }
AU_EXPORT bool Au_is_enum     (Au t) { return is_enum     (t); }
AU_EXPORT bool Au_is_bool     (Au t) { return is_bool     (t); }
AU_EXPORT bool Au_is_type     (Au t) { return is_type     (t); }


AU_EXPORT shape shape_with_array(shape a, array dims) {
    num count = len(dims);
    a->data = (i64*)calloc(sizeof(i64), len(dims) + 1);
    each (dims, Au, e) {
        i64* i = (i64*)Au_instance_of(e, typeid(i64));
        a->data[a->count++] = *i;
    }
    return a;
}

AU_EXPORT shape shape_operator__mul(shape a, i64 n) {
    shape res = shape_from(a->count, a->data);
    res->data[a->count - 1] *= n;
    return res;
}

AU_EXPORT shape shape_operator__lmul(shape a, i64 n) {
    shape res = shape_from(a->count, a->data);
    res->data[0] *= n;
    return res;
}

AU_EXPORT shape shape_operator__div(shape a, i64 n) {
    i64 reduce = a->data[a->count - 1];
    verify(reduce % n == 0, "shape not right-divisible by %i", n);
    shape res = shape_from(a->count, a->data);
    res->data[a->count - 1] = reduce / n;
    return res;
}

AU_EXPORT shape shape_operator__ldiv(shape a, i64 n) {
    i64 reduce = a->data[0];
    verify(reduce % n == 0, "shape not left-divisible by %i", n);
    shape res = shape_from(a->count, a->data);
    res->data[0] = reduce / n;
    return res;
}

AU_EXPORT shape shape_operator__left(shape a, i64 n) {
    shape res = shape_from(a->count + n, null);
    memcpy(res->data, a->data, sizeof(i64) * a->count);
    for (int i = 0; i < n; i++)
        res->data[a->count + i] = 1;
    return res;
}

AU_EXPORT shape shape_operator__right(shape a, i64 n) {
    verify((a->count - n) >= 1, "cannot reduce shape");
    return new(shape, count, a->count - n, data, a->data, is_global, false);
}

AU_EXPORT shape shape_operator__lright(shape a, i64 n) {
    shape res = shape_from(a->count + n, null);
    for (int i = 0; i < n; i++)
        res->data[i] = 1;
    memcpy(res->data + n, a->data, sizeof(i64) * a->count);
    return res;
}

AU_EXPORT shape shape_operator__lleft(shape a, i64 n) {
    verify((a->count - n) >= 1, "cannot reduce shape from left");
    return new(shape, count, a->count - n, data, a->data + n, is_global, false);
}

AU_EXPORT string shape_cast_string(shape a) {
    string r = string(alloc, 32);
    for (int i = 0; i < a->count; i++) {
        if (r->count)
            append(r, "x");
        concat(r, f(string, "%lli", a->data[i]));
    }
    return r;
}


AU_EXPORT i64 shape_total(shape a) {
    i64* data = a->data;
    i64 total = 1;
    for (int i = 0; i < a->count; i++)
        total *= data[i];
    return total;
}

AU_EXPORT i64 shape_getter_i64(shape a, i64 i) {
    return a->data[i];
}

AU_EXPORT i64 shape_compare(shape a, shape b) {
    if (a->count != b->count)
        return a->count - b->count;
    for (int i = 0; i < a->count; i++)
        if (a->data[i] != b->data[i])
            return a->data[i] - b->data[i];
    return 0;
}

AU_EXPORT shape shape_from(i64 count, ref_i64 values) {
    shape res = new(shape, count, count, data, values, is_global, false);
    res->count = count;
    if (values)
        memcpy(res->data, values, sizeof(i64) * count);
    return res;
}

AU_EXPORT shape shape_read(ARef ff) {
    FILE* f = (FILE*)ff;
    i32 n_dims;
    i64 data[256];
    verify(fread(&n_dims, sizeof(i32), 1, f) == 1, "n_dims");
    verify(n_dims < 256, "invalid");
    verify(fread(data, sizeof(i64), n_dims, f) == n_dims, "shape_read data");
    shape res = shape_from(n_dims, data);
    return res;
}

AU_EXPORT shape new_shape(i64 size, ...) {
    va_list args;
    va_start(args, size);
    i64 n_dims = 0;
    for (i64 arg = size; arg; arg = va_arg(args, i64))
        n_dims++;
    
    va_start(args, size);
    shape res = shape_from(n_dims, null);
    i64  index = 0;
    for (i64 arg = size; arg; arg = va_arg(args, i64))
        res->data[index++] = arg;
    return res;
}

AU_EXPORT array array_shift(array a) {
    int ln = len(a);
    array res = array(alloc, ln);
    bool skip = true;
    each(a, Au, i) {
        if (skip)
            skip = false;
        else
            push(res, i);
    }
    return res;
}

AU_EXPORT string array_join(array a, cstr str) {
    int ln = len(a);
    string res = string(alloc, ln * 32);
    bool first = true;
    each(a, Au, i) {
        if (!first && str) append(res, str);
        first = false;
        string s = cast(string, i);
        concat(res, s);
    }
    return res;
}

AU_EXPORT bool array_cast_bool(array a) { return a && a->count > 0; }

AU_EXPORT none array_alloc_sz(array a, sz alloc) {
    Au* elements = (Au*)calloc(alloc, sizeof(struct _Au*));
    memcpy(elements, a->origin, sizeof(struct _Au*) * a->count);
    free(a->origin);
    a->origin = elements;
    a->alloc = alloc;
}

// set meta type pair on Au_t: a = primary type (element/key), b = optional (value type, shape, etc.)
AU_EXPORT none set_meta(Au_t type, Au_t a, Au b) {
    type->meta.a = a;
    type->meta.b = b;
}

AU_EXPORT none set_meta_array(Au_t type, int count, ...) {
    va_list args;
    va_start(args, count);
    type->meta.a = (count > 0) ? va_arg(args, Au_t) : null;
    type->meta.b = (count > 1) ? (Au)va_arg(args, Au_t) : null;
    va_end(args);
}

// for function model, we have an arg node with a name
AU_EXPORT none set_args_array(Au_t type, int count, ...) {
    type->args.alloc  = count;
    type->args.count  = count;
    type->args.origin = calloc(count, sizeof(Au));

    va_list args;
    va_start(args, count);
    for (int i = 0; i < count; i++) {
        Au_t au     = va_arg(args, Au_t);
        Au_t au_arg = def(type, null, AU_MEMBER_VAR, 0);
        au_arg->src = au;
        type->args.origin[i] = (Au)au_arg;
    }
}

AU_EXPORT none array_init(array a) {
    if (a->alloc)
        array_alloc_sz(a, a->alloc);
    a->assorted = true;
}

AU_EXPORT none array_dealloc(array a) {
    clear(a);
    free(a->origin);
    a->origin = null;
}

AU_EXPORT none array_fill(array a, Au f) {
    for (int i = 0; i < a->alloc; i++)
        push(a, f);
}

AU_EXPORT string array_cast_string(array a) {
    string r = string(alloc, 64);
    for (int i = 0; i < a->count; i++) {
        Au e = (Au)a->origin[i];
        string s = cast(string, e);
        if (r->count)
            append(r, ", ");
        append(r, s ? s->chars : "null");
    }
    return r;
}

AU_EXPORT array array_reverse(array a) {
    array r = array((int)len(a));
    r->unmanaged = a->unmanaged;
    r->assorted  = a->assorted;
    for (int i = len(a) - 1; i >= 0; i--)
        push(r, a->origin[i]);
    return r;
}

AU_EXPORT none array_expand(array a) {
    num alloc = 512 + (a->alloc << 1);
    array_alloc_sz(a, alloc);
}

AU_EXPORT none array_push_weak(array a, Au b) {
    if (a->alloc == a->count) array_expand(a);
    a->origin[a->count++] = (Au)b;
}

AU_EXPORT array  array_copy(array a) {
    array  b = new(array, alloc, len(a));
    concat(b, a);
    return b;
}

AU_EXPORT array array_with_i32(array a, i32 alloc) {
    a->alloc = alloc;
    return a;
}

AU_EXPORT none array_push_vdata(array a, Au data, i64 count, Au_t data_type) {
    Au_t   t = data_type ? data_type : isa(a)->meta.a;
    verify(t && t != typeid(Au),
        "method requires meta object with type signature");
    verify(a->unmanaged,
        "this method requires unmanaged primitives");
    u8*     cur = (u8*)data;
    i64     t_size = t->typesize;

    while (count < (a->alloc - a->count))
        array_expand(a);

    for (i64 i = 0; i < count; i++)
        a->origin[a->count + i] = (Au)(cur + (t_size * i));

    a->count += count;
    a->last_type = t;
}

AU_EXPORT Au_t Au_meta_index(Au a, int i) {
    Au_t t = isa(a) ? (Au_t)isa(a) : (Au_t)a;
    if (i == 0) return t->meta.a;
    if (i == 1) return (Au_t)t->meta.b;
    return null;
}

AU_EXPORT Au collective_push(collective a, Au b) {
    fault("implement push method on %o", isa(a));
    return null;
}

AU_EXPORT Au array_push(array a, Au b) {
    if (!a->origin || a->alloc == a->count) {
        array_expand(a);
    }
    // unmanaged arrays hold raw non-Au pointers (cstr from strdup, OS handles,
    // etc). Their elements have no Au header — skip isa(b)/header reads and
    // the hold; just store the pointer.
    if (a->unmanaged) {
        a->origin[a->count++] = b;
        return b;
    }
    Au_t t = isa(a);
    Au_t vtype = isa(b);
    Au info = (Au)head(a);
    verify(!a->last_type || a->last_type == vtype || a->assorted,
        "unassorted array received differing type: %s, previous: %s (%s:%i)",
        vtype->ident, a->last_type->ident, info->source, info->line);
    a->last_type = vtype;

    if (Au_is_meta((Au)a) && Au_meta_index((Au)a, 0) != typeid(Au) &&
        !Au_is_meta_compatible((Au)a, (Au)b)) {
        Au_t ma = Au_meta_index((Au)a, 0);
        fault("not meta compatible: pushing %s into %s of %s (%s:%i)",
            isa(b)->ident, t->ident, ma ? ma->ident : "(null)",
            info->source, info->line);
    }

    a->origin[a->count++] = Au_hold(b);
    return b;
}

AU_EXPORT Au array_qpush(array a, Au b) {
    if (!a->origin || a->alloc == a->count)
        array_expand(a);
    a->origin[a->count++] = b;
    return b;
}

AU_EXPORT none array_clear(array a) {
    if (!a->unmanaged)
        for (num i = 0; i < a->count; i++) {
            Au info = head(a);
            Au_drop(a->origin[i]);
            a->origin[i] = null;
        }
    a->count = 0;
}

AU_EXPORT none array_concat(array a, array b) {
    each(b, Au, e) array_push(a, e);
}

AU_EXPORT Au array_getter_num(array a, num i) {
    if (i < 0 || i >= a->count)
        return null;
    Au r = a->origin[i];
    Au_t type = head(a)->meta_a;
    //if (type == typeid(i32))
    //    printf("array_getter_num[i32]: i=%lld result=%p\n", (long long)i, (void*)r);
    return r;
}

static Au* array_indexer(array a, Au ai) {
    num offset = 0;
    i32* n32 = null;
    num*    n = (num*)instance_of(ai, typeid(num));
    if (!n) n = (i64*)instance_of(ai, typeid(i64));
    if (!n) n32 = (i32*)instance_of(ai, typeid(i32));
    if  (n) {
        offset = *n;
    } else if (n32) {
        offset = *n32;
    } else {
        Au info = header(ai);
        shape i = instanceof(ai, shape);
        //verify(i, "expected shape");

        verify(!i || a->data_shape, "array has no shape");
        verify(!i || (a->data_shape && i->count <= a->data_shape->count),
            "shape index rank exceeds array rank");

        u64 stride = 1;

        // compute strides from the back (row-major)
        for (i32 d = a->data_shape->count - 1; d >= 0; d--) {
            u64 dim_size = a->data_shape->data[d];
            u64 idx = (d < i->count) ? i->data[d] : 0;

            verify(idx < dim_size,
                "index %llu out of bounds for dimension %i (size %llu)",
                idx, d, dim_size);

            offset += idx * stride;
            stride *= dim_size;

            if (d == 0) break; // avoid underflow
        }
    }
    if (offset < 0 || offset >= a->count)
        return null;

    return &a->origin[offset];
}

AU_EXPORT Au array_getter_Au(array a, Au ai) {
    Au* n = array_indexer(a, ai);
    return n ? *n : null;
}


/// assign to an Au* slot with reference management and compound ops
/// for compound ops, the slot value is treated as numeric (i64/f64)
static void Au_assign(Au* slot, Au value, i32 op, bool unmanaged) {
    if (op == OPType__assign) {
        if (*slot != value) {
            if (!unmanaged) drop(*slot);
            if (!unmanaged) hold(value);
            *slot = value;
        }
    } else {
        fault("not implemented");
    }
}

AU_EXPORT none array_setter(array a, Au key, Au value, i32 op) {
    Au* val = array_indexer(a, key);
    verify(val, "array setter: index out of bounds");
    Au_t type = head(a)->meta_a;
    Au_assign(val, value, op, a->unmanaged);
}

AU_EXPORT none array_remove(array a, num b) {
    if (b < 0 || b >= a->count) return;
    Au prev = a->origin[b];
    // shift the tail down by one (use i, not b)
    for (num i = b; i < a->count - 1; i++)
        a->origin[i] = a->origin[i + 1];
    a->origin[--a->count] = null;
    // drop the removed element exactly once
    if (!a->unmanaged)
        Au_drop(prev);
}

AU_EXPORT none array_insert(array a, Au b, num at) {
    if (at < 0) at = 0;
    if (at > a->count) at = a->count;
    if (!a->origin || a->alloc == a->count)
        array_expand(a);
    for (num i = a->count; i > at; i--)
        a->origin[i] = a->origin[i - 1];
    a->origin[at] = a->unmanaged ? b : Au_hold(b);
    a->count++;
}

AU_EXPORT none array_remove_weak(array a, num b) {
    if (b < 0 || b >= a->count) return;
    for (num i = b; i < a->count - 1; i++)
        a->origin[i] = a->origin[i + 1];
    a->origin[--a->count] = null;
}

AU_EXPORT none array_operator__assign_add(array a, Au b) {
    array_push(a, b);
}

AU_EXPORT none array_operator__assign_sub(array a, num b) {
    array_remove(a, b);
}

AU_EXPORT Au array_first_element(array a) {
    return a && a->count ? a->origin[0] : null;
}

AU_EXPORT Au array_last_element(array a) {
    return a && a->count ? a->origin[a->count - 1] : null;
}

AU_EXPORT none array_push_symbols(array a, cstr symbol, ...) {
    va_list args;
    va_start(args, symbol);
    for (cstr value = symbol; value != null; value = va_arg(args, cstr)) {
        string s = new(string, chars, value);
        push(a, (Au)s);
    }
    va_end(args);
}

AU_EXPORT none array_push_objects(array a, Au f, ...) {
    va_list args;
    va_start(args, f);
    Au value;
    while ((value = va_arg(args, Au)) != null)
        push(a, value);
    va_end(args);
}

AU_EXPORT array array_of(Au first, ...) {
    array a = new(array, alloc, 32, assorted, true);
    va_list args;
    va_start(args, first);
    if (first) {
        push(a, first);
        for (;;) {
            Au arg = va_arg(args, Au);
            if (!arg)
                break;
            push(a, arg);
        }
    }
    return a;
}

AU_EXPORT array array_of_cstr(cstr first, ...) {
    array a = Au_allocate(array, alloc, 256);
    va_list args;
    va_start(args, first);
    for (cstr arg = first; arg; arg = va_arg(args, cstr))
        push(a, (Au)string(arg));
    return a;
}

AU_EXPORT Au array_pop(array a) {
    assert(a->count > 0, "no items");
    if (!a->unmanaged) Au_drop(a->origin[a->count - 1]);
    return a->origin[--a->count];
}

AU_EXPORT num array_compare(array a, array b) {
    num diff = a->count - b->count;
    if (diff != 0)
        return diff;
    for (num i = 0; i < a->count; i++) {
        num cmp = compare((Au)a->origin[i], (Au)b->origin[i]);
        if (cmp != 0)
            return cmp;
    }
    return 0;
}

AU_EXPORT Au collective_peek(collective a, num i) {
    if (i < 0 || i >= a->count)
        return null;
    return a->origin[i];
}

AU_EXPORT array array_mix(array a, array b, f32 f) {
    int ln0 = len(a);
    int ln1 = len(b);
    if (ln0 != ln1) return b;

    Au_t fmix = null;
    Au_t expect = null;
    array res = array(ln0);
    for (int i = 0; i < ln0; i++) {
        Au aa = a->origin[i];
        Au bb = b->origin[i];

        Au_t at = isa(aa);
        Au_t bt = isa(bb);

        if (!expect) expect = at;
        verify(expect == at, "disperate types in array during mix");
        verify(at == bt, "types do not match");

        if (!fmix) fmix = find_member(at, "mix", AU_MEMBER_FUNC, 0, false);
        verify(fmix, "implement mix method for type %s", at->ident);
        Au e = ((mix_fn)fmix->value)(aa, bb, f);
        push(res, e);
    }
    return res;
}

AU_EXPORT Au array_get(array a, num i) {
    if (!a || i < 0 || i >= a->count)
        return null;
    if (i < 0 || i >= a->count)
        fault("out of bounds: %i, len = %i", i, a->count);
    return a->origin[i];
}

AU_EXPORT num array_count(array a) {
    return a->count;
}

AU_EXPORT sz string_len(string a) {
    return a->count;
}

AU_EXPORT i64 string_integer_value(string a) {
    return strtoll(a->chars, null, 10);
}

AU_EXPORT num collective_len(collective a) {
    return a->count;
}

AU_EXPORT map array_cast_map(array a) {
    map m = map(hsize, 16);
    each (a, Au, i) {
        string k = cast(string, i);
        set(m, (Au)k, i);
    }
    return m;
}

AU_EXPORT num array_index_of(array a, Au b) {
    // Au_t (type descriptors) have no Au header — isa(au_t) is null.
    // Compare by pointer for those; use content compare for real Au objects.
    bool is_au_t = b && isa(b) == typeid(Au_t_f);
    if (a->unmanaged || is_au_t) {
        for (num i = 0; i < a->count; i++) {
            if (a->origin[i] == b)
                return i;
        }
    } else {
        for (num i = 0; i < a->count; i++) {
            if (compare((Au)a->origin[i], b) == 0)
                return i;
        }
    }

    return -1;
}


struct _init_dep {
    Au_t dep;
    global_init_fn call_after;
};

static struct _init_dep* call_after;
static num             call_after_alloc;
static num             call_after_count;
static map             log_funcs;

AU_EXPORT none lazy_init(global_init_fn fn, Au_t dependency) {
    if (call_after_count == call_after_alloc) {
        global_init_fn* prev = (void*)call_after;
        num alloc_prev = call_after_alloc;
        call_after_alloc = 32 + (call_after_alloc << 1);
        call_after = calloc(call_after_alloc, sizeof(struct _init_dep));
        if (prev) {
            memcpy(call_after, prev, sizeof(struct _init_dep) * alloc_prev);
            free(prev);
        }
    }
    call_after[call_after_count].call_after = fn;
    call_after[call_after_count].dep = dependency;
    call_after_count++;
}

static global_init_fn* call_last;
static num             call_last_alloc;
static num             call_last_count;

#pragma pack(push, 1)

typedef struct _Au_combine {
    struct _Au   info;
    struct _Au_t type;
} Au_combine;
 
#pragma pack(pop)

static Au_combine* member_pool;
static int         n_members;

static Au_t   au_module;
static Au_t   module;
static micro  modules;
static array  scope;
static bool   started = false;
static pthread_rwlock_t modules_lock = PTHREAD_RWLOCK_INITIALIZER;

typedef struct _AuSpace {
    micro            modules;
    pthread_rwlock_t lock;
    struct _AuSpace* parent;
    void*            parent_owner;
    bool             capture;   // loaded modules register here (a reload)
} AuSpace_t, *AuSpace;

__thread AuSpace au_current_space = null;
__thread void*   au_space_owner   = null;

// one bucket index for all stores; low 4 key bits are dead
static inline size_t store_index(store s, size_t key) {
    return (key >> 4) % (size_t)s->hsize;
}

AU_EXPORT u64 au_hash_ident(symbol s) {
    // 3 more lines to not have a string length prior is best
    //return fnv1a_hash(a->chars, a->count, OFFSET_BASIS);
    if (!s) return 0;
    u64 h = 5381;
    for (const char* p = s; *p; p++)
        h = ((h << 5) + h) ^ *p;
    return h;
}

AU_EXPORT Au_t find_member(Au_t mdl, symbol f, int member_type, u64 traits, bool poly) {
    if (!mdl) return null;
    u64 fhash = f ? au_hash_ident(f) : 0;
    AU_EXPORT bool au_is_expanding(Au_t m);
    do {
        // index only: insertion is not total, so a hit is a shortcut and a
        // miss proves nothing — the scan below is the authority
        if (f && fhash && mdl->member_map) {
            store s = (store)mdl->member_map;
            size_t idx = store_index(s, (size_t)fhash);
            for (item it = __atomic_load_n(&s->hlist[idx], __ATOMIC_ACQUIRE); it;
                     it = __atomic_load_n(&it->next,      __ATOMIC_ACQUIRE)) {
                if (it->key == (Au)(uintptr_t)fhash) {
                    Au_t au = (Au_t)it->value;
                    if (au && au->ident && !au_is_expanding(au) && strcmp(au->ident, f) == 0) {
                        if ((!member_type || au->member_type == member_type) &&
                            (!traits || (au->traits & traits) == traits))
                            return au;
                    }
                }
            }
        }
        // a map as long as the members array missed nothing
        bool indexed = f && fhash && mdl->member_map &&
            ((store)mdl->member_map)->count == (sz)micro_count(&mdl->members);
        if (!indexed) {
            // map miss is not proof of absence: always fall back to scan
            for (int i = 0; i < micro_count(&mdl->members); i++) {
                Au_t au = (Au_t)micro_data(&mdl->members)[i];
                if (!au || au_is_expanding(au)) continue;
                if (!member_type || au->member_type == member_type) {
                    if (!traits || (au->traits & traits) == traits) {
                        if (!f || (au->ident && strcmp(au->ident, f) == 0))
                            return au;
                    }
                }
            }
        }
        if (!poly || mdl->context == mdl) break;
        mdl = mdl->context;
    } while (mdl);

    return null;
}

AU_EXPORT Au_t find_context(array lex, int member_type, int traits) {
    for (int i = len(lex) - 1; i >= 0; i--) {
        Au_t au = (Au_t)lex->origin[i];
        if (!member_type || au->member_type == member_type) {
            if (!traits || (au->traits & traits) == traits)
                return au;
        }
    }
    return null;
}

AU_EXPORT Au_t lexical_traits(array lex, symbol f, u64 traits, int member_type);

// macro-recursion guard is per parse thread, never on the shared Au_t
static __thread Au_t _expanding[64];
static __thread int  _expanding_n = 0;

AU_EXPORT bool au_is_expanding(Au_t m) {
    for (int i = 0; i < _expanding_n; i++)
        if (_expanding[i] == m) return true;
    return false;
}
AU_EXPORT none au_expanding_push(Au_t m) {
    if (_expanding_n < 64) _expanding[_expanding_n++] = m;
}
AU_EXPORT none au_expanding_pop() {
    if (_expanding_n) _expanding_n--;
}

AU_EXPORT Au_t lexical(array lex, symbol f) {
    return lexical_traits(lex, f, 0, 0);
}

AU_EXPORT Au_t lexical_traits(array lex, symbol f, u64 traits, int member_type) {

    bool top_set = false;
    bool top_Au  = false;
    u64  fhash   = f ? au_hash_ident(f) : 0;
    for (int i = len(lex) - 1; i >= 0; i--) {
        Au_t au = (Au_t)lex->origin[i];
        if (!top_set) {
            top_set = true;
            top_Au  = au == typeid(Au);
        }
        while (au) {
            if (((au != typeid(Au) || top_Au) && au->member_type == AU_MEMBER_TYPE) || is_func((Au)au))
                for (int ii = 0; ii < au->args.count; ii++) {
                    Au_t m = (Au_t)au->args.origin[ii];
                    if (m->ident && strcmp(m->ident, f) == 0 && (!traits || (m->traits & traits)) && (!member_type || m->member_type == member_type))
                        return m;
                }
            // the map holds every named member, so walk only this name's
            // entries; without a map the members array is the only source
            item cand    = null;
            bool use_map = false;
            if (fhash && au->member_map) {
                store s = (store)au->member_map;
                item it = __atomic_load_n(&s->hlist[store_index(s, (size_t)fhash)], __ATOMIC_ACQUIRE);
                while (it && it->key != (Au)(uintptr_t)fhash)
                    it = __atomic_load_n(&it->next, __ATOMIC_ACQUIRE);
                // a miss means "not indexed", not "not present" — members
                // added outside def_member never reach the map
                // a map as long as the members array missed nothing
                if (it || s->count == (sz)micro_count(&au->members)) {
                    cand    = it;
                    use_map = true;
                }
            }
            item mit = cand;
            int  ii  = 0;
            for (;;) {
                Au_t m      = null;
                item  m_rest = null;
                if (use_map) {
                    while (mit && mit->key != (Au)(uintptr_t)fhash)
                        mit = __atomic_load_n(&mit->next, __ATOMIC_ACQUIRE);
                    if (!mit) break;
                    m      = (Au_t)mit->value;
                    m_rest = __atomic_load_n(&mit->next, __ATOMIC_ACQUIRE);
                    mit    = m_rest;
                } else {
                    if (ii >= micro_count(&au->members)) break;
                    m = (Au_t)micro_data(&au->members)[ii++];
                    if (!m) continue;
                }
                if (au->is_struct || au->is_class) {
                    if (((au != typeid(Au) || top_Au) && au->member_type == AU_MEMBER_TYPE) || is_func((Au)m)) {
                        if (m->ident && strcmp(m->ident, f) == 0 && (!traits || (m->traits & traits)) && (!member_type || m->member_type == member_type))
                            return m;
                    }
                } else {
                    if (m->ident && !au_is_expanding(m) && strcmp(m->ident, f) == 0 && (!traits || (m->traits & traits)) && (!member_type || m->member_type == member_type)) {
                        // prefer functions over types when both exist with same name
                        if (m->member_type == AU_MEMBER_TYPE && !traits && !member_type) {
                            Au_t func_match = null;
                            if (use_map) {
                                for (item jt = m_rest; jt;
                                         jt = __atomic_load_n(&jt->next, __ATOMIC_ACQUIRE)) {
                                    if (jt->key != (Au)(uintptr_t)fhash) continue;
                                    Au_t mj = (Au_t)jt->value;
                                    if (mj->ident && strcmp(mj->ident, f) == 0 && is_func((Au)mj)) {
                                        func_match = mj;
                                        break;
                                    }
                                }
                            } else {
                                for (int jj = ii; jj < au->members.count; jj++) {
                                    Au_t mj = (Au_t)au->members.origin[jj];
                                    if (mj->ident && strcmp(mj->ident, f) == 0 && is_func((Au)mj)) {
                                        func_match = mj;
                                        break;
                                    }
                                }
                            }
                            if (func_match) return func_match;
                        }
                        return m;
                    }
                }
            }
            Au_t au_isa = isa(au);
            if (!is_class((Au)au)) break;
            if (au->context == au) break;
            au = au->context;
        }
    }

    return null;
}

static Au_t _push_arg(Au_t type, bool add_arg) {
    struct _Au_combine* cur = calloc(1, sizeof(struct _Au_combine));
    cur->info.refs = 0;
    cur->info.managed = 0;
    cur->info.au = (Au_f*)&Au_Au_t_f_i.type;
    
    Au_t au = &cur->type;
    au->member_type = AU_MEMBER_VAR;
    au->traits = AU_TRAIT_ALLOCATED;
    au->context = type;

    if (add_arg && type)
        micro_push(&type->args, (Au)au);
    
    return au;
}

static void persist_bind(Au_t prop);

AU_EXPORT Au_t def_prop(Au_t context, symbol ident, Au_t type, u64 traits, u32 offset, u32 abi_size, ARef value, Au_t meta_a, Au meta_b, i32 index, i32 access, symbol source, i32 src_line, Au_t meta_m, Au_t member_b) {
    Au_t prop = def(context, ident, AU_MEMBER_VAR, traits);
    prop->access_type = (interface)access;
    if (source) prop->source = cstr_copy((cstr)source);
    prop->src_line  = src_line;
    verify(type, "def_prop: src/type is null for %s.%s", context->ident, ident);
    prop->type      = type;
    prop->offset    = offset;
    //prop->abi_size  = abi_size;
    prop->value     = (object)value;
    prop->meta.a    = meta_a;
    prop->meta.b    = meta_b && !instanceof(meta_b, Au_t) ? hold(meta_b) : meta_b;
    prop->meta.m    = meta_m;
    prop->meta.member_b = member_b;
    if (prop->is_persist && value) persist_bind(prop);
    prop->af_index     = index; // AF-bit slot position (computed by the codegen)
    if (context && context->ident && ident &&
        strcmp(context->ident, "Option") == 0 && strcmp(ident, "selected") == 0)
        printf("[def_prop] Option.selected index=%d offset=%u\n", index, offset);
    return prop;
}

// a prop's declared default, the initializer's literal as written
AU_EXPORT Au_t def_prop_default(Au_t prop, symbol dflt) {
    if (prop && dflt) prop->dflt = cstr_copy((cstr)dflt);
    return prop;
}

AU_EXPORT Au_t alloc_arg(Au_t context, symbol ident, Au_t arg) {
    Au_t var = _push_arg(context, false);
    var->src = arg;
    var->ident = cstr_copy((cstr)ident);
    return var;
}

AU_EXPORT Au_t def_test(Au_t context, ARef arg) {
    return null;
}

AU_EXPORT Au_t def_arg(Au_t context, symbol ident, Au_t arg, u64 traits) {
    Au_t var = _push_arg(context, true);
    var->src = arg;
    var->ident = cstr_copy((cstr)ident);
    var->ident_hash = au_hash_ident(ident);
    var->traits = traits;
    if (traits & AU_TRAIT_EXPLICIT_REF) var->is_explicit_ref = true;
    return var;
}

AU_EXPORT Au_t def_meta(Au_t context, symbol ident, Au_t arg) {
    Au_t var = _push_arg(context, true);
    var->src = arg;
    var->ident = cstr_copy((cstr)ident);
    var->ident_hash = au_hash_ident(ident);
    return var;
}

Au_t def_func(Au_t type, symbol ident, Au_t rtype, u32 member_type,
        u32 access_type, u32 operator_type, u64 traits, ARef value, symbol alt, i32 index,
        Au_t meta_a, Au meta_b, symbol source, i32 src_line, Au_t meta_m, Au_t member_b) {
    Au_t func = def(type, ident, AU_MEMBER_TYPE, traits);
    if (source) func->source = cstr_copy((cstr)source);
    func->src_line      = src_line;
    func->rtype         = rtype;
    func->member_type   = member_type;
    func->operator_type = operator_type;
    func->access_type   = (interface)access_type;
    func->value         = (object)value;
    func->alt           = alt ? cstr_copy((cstr)alt) : null;
    func->member_index         = index;
    func->meta.a        = meta_a;
    func->meta.m = meta_m;
    func->meta.b        = meta_b;
    func->meta.member_b = member_b;
    return func;
}

static void au_member_map_unlock(int* x);
// member creation serializes: micro/member_map writers race scans
static pthread_mutex_t def_lock = PTHREAD_MUTEX_INITIALIZER;

// insert into member_map keyed by ident_hash (raw — no Au object model)
// two writers into one bucket would lose an entry; readers stay lockless
// because inserts publish at the head
static pthread_mutex_t member_map_lock = PTHREAD_MUTEX_INITIALIZER;
static void au_member_map_unlock(int* x) { (void)x; pthread_mutex_unlock(&member_map_lock); }

AU_EXPORT none au_member_map_insert(Au_t type, Au_t new_member) {
    __attribute__((cleanup(au_member_map_unlock)))
        int _mm_ = (pthread_mutex_lock(&member_map_lock), 0); (void)_mm_;
    if (!type->member_map) {
        int hsz = 0;
        if (type->member_type == AU_MEMBER_MODULE || type->member_type == AU_MEMBER_NAMESPACE)
            hsz = 1024;
        else if (type->is_class || type->is_struct)
            hsz = 256;
        if (hsz) {
            store s = calloc(1, sizeof(struct _store) + sizeof(struct _Au));
            s->hsize = hsz;
            s->hlist = (item*)calloc(hsz, sizeof(item));
            type->member_map = (void*)s;
        }
    }
    if (!type->member_map || !new_member->ident) return;
    store s = (store)type->member_map;
    size_t idx = store_index(s, (size_t)new_member->ident_hash);
    item ni = calloc(1, sizeof(struct _Au) + sizeof(struct _item));
    ni = (item)(((struct _Au*)ni) + 1);
    ni->key   = (Au)(uintptr_t)new_member->ident_hash;
    ni->value = (Au)new_member;
    // every member is kept; tail order matches the members array order.
    // lock-free readers walk this chain, so the node must be fully
    // written and published before the link that reveals it
    item tail = s->hlist[idx];
    if (!tail) {
        __atomic_store_n(&s->hlist[idx], ni, __ATOMIC_RELEASE);
    } else {
        while (tail->next) tail = tail->next;
        ni->prev = tail;
        __atomic_store_n(&tail->next, ni, __ATOMIC_RELEASE);
    }
    s->count++;
}

Au_t def(Au_t type, symbol ident, u32 member_type, u64 traits) {
    static int seq; seq++;
    pthread_mutex_lock(&def_lock);

    struct _Au_combine* cur = calloc(1, sizeof(struct _Au_combine));
    cur->info.refs = 0;
    cur->info.managed = 0;
    cur->info.au = (Au_f*)&Au_Au_t_f_i.type;

    Au_t au = &cur->type;

    au->ident = ident ? (cstr)cstr_copy((cstr)ident) : (cstr)null;
    au->ident_hash = au_hash_ident(ident);
    au->traits = traits | AU_TRAIT_ALLOCATED; // erasing modules can consist of freeing only pool origined data (or we check performance against a simple approach and fallback to non complicated)
    au->member_type = member_type;

    if (type && type->member_type == AU_MEMBER_MODULE) {
        if (au->module && au->module != type) {
            fprintf(stderr, "MODULE OVERWRITE [def_member]: %s (%p) module %p -> %p\n", au->ident, au, au->module, type);
            exit(1);
        }
        au->module = type;
    }

    if (type) {
        Au_t new_member = (Au_t)micro_push(&type->members, (Au)&cur->type);
        new_member->context = type;

        au_member_map_insert(type, new_member);

        pthread_mutex_unlock(&def_lock);
        return new_member;
    }
    pthread_mutex_unlock(&def_lock);
    return (Au_t)&cur->type;
}

static none dealloc_iter(Au_t type) {
    micro_clear(&type->members);
    micro_clear(&type->args);
    free(type->ident);
    Au_drop((Au)type);
}

// intelligently drops the inlay array elements and allocated member data
AU_EXPORT none dealloc_type(Au_t type) {
    Au info = head(type);
    if (info->managed && info->refs == 1) {
        dealloc_iter(type);
    }
    Au_drop((Au)type);
}

// silver-compiled lambdas take (context, args) — context first
AU_EXPORT Au lambda_call(lambda a, Au args) {
    return a->vfn(a->context, args);
}

AU_EXPORT bool lambda_cast_bool(lambda a) {
    return a != null;
}

// context is held in lambda_instance; drop_members skips Au props.
// the context is a struct, so Au_free skips its dealloc chain —
// release the object refs its captured fields hold here
AU_EXPORT none lambda_dealloc(lambda a) {
    // a context with no type of its own: its object slots, by bit
    if (a->context)
        for (int i = 0; i < 64; i++)
            if ((a->ctx_objs >> i) & 1) drop(((Au*)a->context)[i]);
    if (a->context) Au_drop_members(a->context);
    drop(a->context);
    a->context = null;
}

// lambda f[] on a plain function: the one instance for fn, in static
// memory; unmanaged (refs never counted), so no store or drop frees it
static int             total_objects;
static pthread_mutex_t lambda_static_lock = PTHREAD_MUTEX_INITIALIZER;
static lambda*         lambda_statics;
static callback*       lambda_static_fns;
static i32             lambda_static_n, lambda_static_size;
AU_EXPORT lambda lambda_static(Au_t au, callback fn) {
    pthread_mutex_lock(&lambda_static_lock);
    for (i32 i = 0; i < lambda_static_n; i++)
        if (lambda_static_fns[i] == fn) {
            lambda r = lambda_statics[i];
            pthread_mutex_unlock(&lambda_static_lock);
            return r;
        }
    if (lambda_static_n == lambda_static_size) {
        lambda_static_size = lambda_static_size ? lambda_static_size * 2 : 64;
        lambda_statics    = realloc(lambda_statics,
            sizeof(lambda) * lambda_static_size);
        lambda_static_fns = realloc(lambda_static_fns,
            sizeof(callback) * lambda_static_size);
    }
    lambda a = (lambda)alloc_new_np(typeid(lambda), 0, null, null, null,
        __FILE__, __LINE__, 0);
    a->au_t = au;
    a->vfn  = fn;
    head(a)->managed = 0;
    // static memory: not a live object for the census
    #ifndef NDEBUG
    __atomic_fetch_sub(&typeid(lambda)->global_count, 1, __ATOMIC_RELAXED);
    __atomic_fetch_sub(&total_objects, 1, __ATOMIC_RELAXED);
    #endif
    lambda_statics[lambda_static_n]    = a;
    lambda_static_fns[lambda_static_n] = fn;
    lambda_static_n++;
    pthread_mutex_unlock(&lambda_static_lock);
    return a;
}

AU_EXPORT lambda lambda_instance(Au_t au, callback fn, Au target, Au context) {
    lambda a = (lambda)alloc_new(typeid(lambda), 0, null, null, null, __FILE__, __LINE__, 0);
    a->au_t    = au;
    a->vfn     = fn;
    a->target  = target;
    a->context = hold(context);
    return a;
}

AU_EXPORT Au_t emplace_type(Au_t type, Au_t context, Au_t src, Au_t module, symbol ident, i32 member_type, u64 traits, u64 typesize, u64 isize, i32 icount, symbol source, i32 src_line) {
    type->member_type       = member_type;
    memset(&type->members, 0, sizeof(micro));
    memset(&type->args,    0, sizeof(micro));
    // members are gone; a surviving index would hand out freed entries.
    // dropped, not freed — lock-free readers may still be walking it
    type->member_map        = null;
    type->context           = context;
    type->src               = src;
    if (type->module && type->module != module) {
        fprintf(stderr, "MODULE OVERWRITE [def]: %s (%p) module %p -> %p\n", type->ident, type, type->module, module);
        exit(1);
    }
    type->module            = module;
    type->ident             = cstr_copy((cstr)ident);
    // where it was declared. the compiler stamps its own Au_t while
    // parsing, but THIS is the record typeid() hands out at runtime
    if (source) type->source = cstr_copy((cstr)source);
    type->src_line          = src_line;
    type->traits            = traits;
    if (!type->typesize)
        type->typesize      = typesize;
    type->table_size        = context ? context->table_size : 0; // [in module-init] increment with additional functions that do not overload
    type->isize             = isize;
    type->icount            = icount;
    if (context)
        memcpy(&type->ft, &context->ft, context->table_size);

    head(type)->au = (Au_f*)typeid(Au_t_f);
    
    if (member_type == AU_MEMBER_MODULE) {
        // a module loaded under a capturing space (a reload) registers there
        if (au_current_space && au_current_space->capture) {
            pthread_rwlock_wrlock(&au_current_space->lock);
            micro_push((micro_*)&au_current_space->modules, (Au)type);
            pthread_rwlock_unlock(&au_current_space->lock);
        } else
            micro_push((micro_*)&modules, (Au)type); // we should error if we ever find a duplicate here
    }
    return type;
}

AU_EXPORT Au_t def_type(Au_t type, symbol ident, u64 traits) {
    return def(type, ident, AU_MEMBER_TYPE, traits);
}

AU_EXPORT Au_t def_class(Au_t type, symbol ident) {
    return def(type, ident, AU_MEMBER_TYPE, AU_TRAIT_CLASS);
}

AU_EXPORT Au_t def_struct(Au_t type, symbol ident) {
    return def(type, ident, AU_MEMBER_TYPE, AU_TRAIT_STRUCT);
}

AU_EXPORT Au_t def_func_ptr(Au_t type, symbol ident) {
    return def(type, ident, AU_MEMBER_TYPE, AU_TRAIT_FUNCPTR);
}

AU_EXPORT Au_t def_pointer(Au_t context, Au_t ref, symbol ident) {
    if (!ref->ptr) {
        ref->ptr = def(context, ident, AU_MEMBER_TYPE, AU_TRAIT_POINTER);
        ref->ptr->src = (Au_t)ref;
    }
    return ref->ptr;
}

AU_EXPORT Au_t def_enum(Au_t context, symbol ident, u64 traits) {
    return def(context, ident, AU_MEMBER_TYPE, AU_TRAIT_ENUM);
}

AU_EXPORT Au_t def_enum_value(Au_t context, symbol ident, Au value) {
    Au_t res = def(context, ident, AU_MEMBER_ENUMV, 0);
    res->src   = context;
    res->value = (object)value;
    return res;
}

AU_EXPORT Au_t def_member(Au_t context, symbol ident, Au_t type_mem, u32 member_type, u64 traits) {
    Au_t au = def(context, ident, member_type, traits);
    au->type = type_mem;
    return au;
}

AU_EXPORT cstr copy_cstr(cstr input) {
    sz len = strlen(input);
    cstr res = calloc(len + 1, 1);
    memcpy(res, input, len);
    return res;
}

AU_EXPORT Au header(Au a) {
    return (((struct _Au*)a) - 1);
}

// attach a companion object onto a's header (meta_b), owning it. this is the
// per-object side-channel transitions ride on: the animated element carries
// its transition state here, freed with the element in Au_dealloc.
AU_EXPORT none Au_attach(Au a, Au other) {
    if (!a) return;
    Au hd = header(a);
    if (hd->meta_b == other) return;
    if (other) hold(other);
    if (hd->meta_b) drop(hd->meta_b);
    hd->meta_b = other;
}

AU_EXPORT Au Au_attached(Au a) {
    return a ? header(a)->meta_b : null;
}

AU_EXPORT none def_init(func f) {
    if (call_last_count == call_last_alloc) {
        global_init_fn* prev      = call_last;
        num            alloc_prev = call_last_alloc;
        call_last_alloc           = 32 + (call_last_alloc << 1);
        call_last                 = calloc(call_last_alloc, sizeof(global_init_fn));
        if (prev) {
            memcpy(call_last, prev, sizeof(global_init_fn) * alloc_prev);
            free(prev);
        }
    }
    call_last[call_last_count++] = (__typeof__(call_last[0]))f;
}

AU_EXPORT Au_t module_lookup(symbol name) {
    if (au_current_space && au_current_space->capture) {
        pthread_rwlock_rdlock(&au_current_space->lock);
        for (int i = 0; i < au_current_space->modules.count; i++) {
            Au_t m = (Au_t)au_current_space->modules.origin[i];
            if (m && strcmp(m->ident, name) == 0) {
                pthread_rwlock_unlock(&au_current_space->lock);
                return m;
            }
        }
        pthread_rwlock_unlock(&au_current_space->lock);
    }
    pthread_rwlock_rdlock(&modules_lock);
    for (int i = 0; i < modules.count; i++) {
        Au_t m = (Au_t)modules.origin[i];
        if (m && strcmp(m->ident, name) == 0) {
            pthread_rwlock_unlock(&modules_lock);
            return m;
        }
    }
    pthread_rwlock_unlock(&modules_lock);
    return def_module(name);
}

static void* au_live_window   = null;
static void* au_live_vk       = null;
static void* au_live_surface  = null;
static void* au_live_swapchain = null;

static Au au_compiler = null;
AU_EXPORT Au method_vargs(Au a, Au_t mem, int n_args, ...);

AU_EXPORT void au_set_compiler(Au inst)       { au_compiler = inst; }
AU_EXPORT bool au_compile_ready()             { return au_compiler != null; }
AU_EXPORT void au_compile_invoke(const char* name) {
    if (!au_compiler) { printf("au_compile_invoke: no compiler set\n"); return; }
    Au_t type = isa(au_compiler);
    Au_t m = find_member(type, "compile", AU_MEMBER_FUNC, 0, true);
    printf("au_compile_invoke: type=%s compile=%p\n", type ? type->ident : "?", m ? m->value : null);
    if (!m || !m->value) { printf("au_compile_invoke: compile method not found\n"); return; }
    typedef void (*compile_fn)(Au, Au);
    ((compile_fn)m->value)(au_compiler, (Au)string(name));
}

// live-reload DEFER mode: instead of auto-recompiling on a source change, the host stages
// the change, SIGNALS the app a reload is pending, and waits for the app to request it —
// so the app (orbiter) can surface a "reload ready" affordance and apply on the user's
// terms. host calls *_set_pending / *_take_apply; app calls *_get_pending / *_request_apply.
static int au_live_defer_flag   = 0;   // app -> host: stage changes, don't auto-reload
static int au_live_pending_flag = 0;   // host -> app: 0 none, 1 staged, 2 compiling
static int au_live_apply_flag   = 0;   // app -> host: please recompile + hot-swap now
static int au_live_reload_flag  = 1;   // app -> host: watch + reload at all (orbiter: off)
AU_EXPORT void au_live_set_defer(int v)   { au_live_defer_flag = v ? 1 : 0; }   // the APP turns defer on
AU_EXPORT int  au_live_get_defer()        { return au_live_defer_flag; }        // the host polls it
AU_EXPORT void au_live_set_reload(int v)  { au_live_reload_flag = v ? 1 : 0; }  // the APP turns reload off
AU_EXPORT int  au_live_get_reload()       { return au_live_reload_flag; }       // the host polls it
AU_EXPORT void au_live_set_pending(int v) { au_live_pending_flag = v; }
AU_EXPORT int  au_live_get_pending()      { return au_live_pending_flag; }
AU_EXPORT void au_live_request_apply()    { au_live_apply_flag = 1; }
AU_EXPORT int  au_live_take_apply()       { int v = au_live_apply_flag; au_live_apply_flag = 0; return v; }

// app -> host: run another module in this process, in this window (the app's
// module is destroyed and the named one loaded in its place, as a reload
// would). trinity apps ask for orbiter; the host takes the name once
static char au_live_switch_to[192];
AU_EXPORT void au_live_switch(const char* name) {
    if (!name) return;
    strncpy(au_live_switch_to, name, sizeof(au_live_switch_to) - 1);
    au_live_switch_to[sizeof(au_live_switch_to) - 1] = 0;
}
AU_EXPORT const char* au_live_take_switch() {
    static char taken[192];
    if (!au_live_switch_to[0]) return null;
    strncpy(taken, au_live_switch_to, sizeof(taken));
    au_live_switch_to[0] = 0;
    return taken;
}

AU_EXPORT handle live_window_get() { return au_live_window; }
AU_EXPORT void   live_window_set(handle w) { au_live_window = w; }

// own-stdout tee: fd 1 becomes a pipe drained each frame
static int au_tee_read = -1;
static int au_tee_real = -1;

// exit can outrun the frame drain: push whatever remains through
static void au_tee_flush() {
    if (au_tee_read < 0 || au_tee_real < 0) return;
    fflush(stdout);
    char buf[4096];
    int  n;
    while ((n = (int)au_read(au_tee_read, buf, sizeof(buf))) > 0) {
        int off = 0;
        while (off < n) {
            int w = (int)au_write(au_tee_real, buf + off, (size_t)(n - off));
            if (w <= 0) break;
            off += w;
        }
    }
}

AU_EXPORT i32 stdout_tee() {
    if (au_tee_read >= 0) return au_tee_read;
    int p[2];
    if (pipe(p)) return -1;
    au_tee_real = dup(1);
    dup2(p[1], 1);
    close(p[1]);
    au_tee_read = p[0];
    fcntl(au_tee_read, F_SETFL, O_NONBLOCK);
    // pipes are fully buffered by default; keep lines timely
    setvbuf(stdout, NULL, _IOLBF, 0);
    atexit(au_tee_flush);
    return au_tee_read;
}

// drain the tee and return the next complete line (null = none);
// every byte read is passed through to the real terminal fd
AU_EXPORT string stdout_line() {
    static char acc[8192];
    static int  acc_n = 0;
    if (au_tee_read < 0) return null;
    char buf[4096];
    int  n;
    while ((n = (int)au_read(au_tee_read, buf, sizeof(buf))) > 0) {
        if (au_tee_real >= 0) {
            int off = 0;
            while (off < n) {
                int w = (int)au_write(au_tee_real, buf + off, (size_t)(n - off));
                if (w <= 0) break;
                off += w;
            }
        }
        int keep = n;
        if (acc_n + keep > (int)sizeof(acc)) keep = (int)sizeof(acc) - acc_n;
        if (keep > 0) {
            memcpy(acc + acc_n, buf, keep);
            acc_n += keep;
        }
    }
    for (int i = 0; i < acc_n; i++) {
        if (acc[i] == '\n') {
            acc[i] = 0;
            string s = string(acc);
            memmove(acc, acc + i + 1, acc_n - i - 1);
            acc_n -= i + 1;
            return s;
        }
    }
    return null;
}

AU_EXPORT handle live_vk_get() { return au_live_vk; }
AU_EXPORT void   live_vk_set(handle vk) {
    if (au_live_vk) drop(au_live_vk);
    au_live_vk = vk ? hold(vk) : null;
}

AU_EXPORT handle live_surface_get()  { return au_live_surface; }
AU_EXPORT void   live_surface_set(handle s) { au_live_surface = s; }

AU_EXPORT handle live_swapchain_get() { return au_live_swapchain; }
AU_EXPORT void   live_swapchain_set(handle s) { au_live_swapchain = s; }

// the recording encoder's pipe outlives the module, so a reload keeps the take
static int au_live_record   = 0;
static int au_live_record_w = 0;
static int au_live_record_h = 0;
AU_EXPORT int  live_record_get()    { return au_live_record; }
AU_EXPORT int  live_record_width()  { return au_live_record_w; }
AU_EXPORT int  live_record_height() { return au_live_record_h; }
AU_EXPORT void live_record_set(int fd, int w, int h) {
    au_live_record   = fd;
    au_live_record_w = w;
    au_live_record_h = h;
}
// the muxer's place in the take: fragment sequence and the decode time of each track
static num au_live_record_seq = 0, au_live_record_vt = 0, au_live_record_at = 0;
AU_EXPORT num  live_record_seq()   { return au_live_record_seq; }
AU_EXPORT num  live_record_vtime() { return au_live_record_vt; }
AU_EXPORT num  live_record_atime() { return au_live_record_at; }
AU_EXPORT void live_record_mux_set(num seq, num vt, num at) {
    au_live_record_seq = seq;
    au_live_record_vt  = vt;
    au_live_record_at  = at;
}

// the reload's switch: a library writes out what the live instance holds
typedef void (*au_handoff_fn)(void);
static au_handoff_fn au_handoff = NULL;
AU_EXPORT void au_live_handoff_hook(au_handoff_fn fn) { au_handoff = fn; }
AU_EXPORT void au_live_handoff(void) { if (au_handoff) au_handoff(); }

// the recording's mic: the host owns the capture, apps read its ring
typedef int (*au_mic_start_fn)(void);
typedef int (*au_mic_read_fn)(int16_t*, int, int64_t*);
static au_mic_start_fn au_mic_start = NULL;
static au_mic_read_fn  au_mic_read  = NULL;
AU_EXPORT void au_live_mic_hooks(au_mic_start_fn s, au_mic_read_fn r) {
    au_mic_start = s;
    au_mic_read  = r;
}
AU_EXPORT int au_live_mic_start(void) { return au_mic_start ? au_mic_start() : -1; }
AU_EXPORT int au_live_mic_read(int16_t* out, int max, int64_t* cursor) {
    return au_mic_read ? au_mic_read(out, max, cursor) : 0;
}

// a library's caches keyed by a module's types let go of them here
typedef void (*au_erase_hook_fn)(Au_t);
static au_erase_hook_fn au_erase_hooks[8];
static int              au_erase_hook_n = 0;
AU_EXPORT void au_module_erase_hook(au_erase_hook_fn fn) {
    for (int i = 0; i < au_erase_hook_n; i++) if (au_erase_hooks[i] == fn) return;
    if (au_erase_hook_n < 8) au_erase_hooks[au_erase_hook_n++] = fn;
}

AU_EXPORT void module_erase(Au_t module, symbol name) {
    if (!module && !name) return;
    micro* mods = au_current_space ? &au_current_space->modules : &modules;
    pthread_rwlock_t* lk = au_current_space ? &au_current_space->lock : &modules_lock;
    pthread_rwlock_wrlock(lk);
    for (int i = 0; i < mods->count; i++) {
        Au_t m = (Au_t)mods->origin[i];
        if (!m || (m && !m->ident)) continue;

        if (m && module == m || (name && m->ident && strcmp(m->ident, name) == 0)) {
            for (int h = 0; h < au_erase_hook_n; h++) au_erase_hooks[h](m);
            // attrib values belong to the types: they go with the module
            for (int ti = 0; ti < m->members.count; ti++) {
                Au_t t = (Au_t)m->members.origin[ti];
                if (!t || !(t->is_class || t->is_struct)) continue;
                for (int k = 0; k < t->members.count; k++) {
                    Au_t mem = (Au_t)t->members.origin[k];
                    if (!mem || !(mem->traits & AU_TRAIT_IS_ATTRIB) || !mem->value) continue;
                    if (!mem->type || !mem->type->is_class || mem->type->is_struct) continue;
                    drop((Au)mem->value);
                    mem->value = null;
                }
            }
            mods->origin[i] = null;
            m->members.count = 0;
            m->args.count = 0;
        }
    }
    pthread_rwlock_unlock(lk);
}

typedef struct {
    Au_t member;
    void *live, *next;
    size_t bytes;
    void* snapshot;
    bool bound;
} au_persist_t;

static au_persist_t* au_persists;
static int au_persist_n;
static void* au_persist_owner;

static void* persist_slot(void* handle, Au_t m) {
    Au_t owner = m->context;
    if (owner->member_type == AU_MEMBER_MODULE)
        return dlsym(handle, m->ident);
    char name[512];
    snprintf(name, sizeof(name), "%s_%s", owner->ident, m->ident);
    return dlsym(handle, name);
}

// Only the live thread can read a changing slot.
static void persist_save_member(void* handle, Au_t m) {
    if (!m || !m->is_persist || m->member_type != AU_MEMBER_VAR) return;
    void* slot = persist_slot(handle, m);
    if (!slot || (m->value && slot != (void*)m->value)) return;
    au_persists = realloc(au_persists, (au_persist_n + 1) * sizeof(*au_persists));
    au_persist_t* p = &au_persists[au_persist_n++];
    *p = (au_persist_t){ .member = m, .live = slot };
    if (is_inlay(m)) {
        p->bytes = m->type->typesize;
        p->snapshot = malloc(p->bytes);
        memcpy(p->snapshot, slot, p->bytes);
    } else {
        p->snapshot = hold(*(Au*)slot);
    }
}

AU_EXPORT int au_persist_save(void* handle) {
    if (!handle) return 0;
    au_persist_owner = handle;
    pthread_rwlock_rdlock(&modules_lock);
    for (int mi = 0; mi < modules.count; mi++) {
        Au_t m = (Au_t)modules.origin[mi];
        if (!m || !m->ident || m->is_au_native) continue;
        for (int ti = 0; ti < m->members.count; ti++) {
            Au_t t = (Au_t)m->members.origin[ti];
            if (!t || !t->ident) continue;
            persist_save_member(handle, t);
            if (t->member_type != AU_MEMBER_TYPE || !(t->is_class || t->is_struct)) continue;
            for (int i = 0; i < t->members.count; i++)
                persist_save_member(handle, (Au_t)t->members.origin[i]);
        }
    }
    pthread_rwlock_unlock(&modules_lock);
    return au_persist_n;
}

AU_EXPORT int au_persist_load(void* handle) {
    int n = 0;
    for (int i = 0; i < au_persist_n; i++) {
        au_persist_t* p = &au_persists[i];
        p->next = persist_slot(handle, p->member);
        if (p->next && p->next != p->live) n++;
    }
    return n;
}

// A name can survive a change of type.
static void persist_bind(Au_t prop) {
    if (!au_current_space || !au_current_space->capture) return;
    for (int i = 0; i < au_persist_n; i++) {
        au_persist_t* p = &au_persists[i];
        if (p->next != (void*)prop->value || p->next == p->live) continue;
        Au_t old = p->member;
        if (old->type != prop->type || old->meta.a != prop->meta.a ||
            old->meta.b != prop->meta.b) continue;
        if (p->bytes) memcpy(p->next, p->snapshot, p->bytes);
        else *(Au*)p->next = p->snapshot;
        p->bound = true;
        return;
    }
}

AU_EXPORT bool au_persist_bound(void* slot) {
    for (int i = 0; i < au_persist_n; i++)
        if (au_persists[i].bound && au_persists[i].next == slot) return true;
    return false;
}

// Include changes made up to the last live frame.
AU_EXPORT int au_persist_release(void* handle) {
    bool switched = handle == au_persist_owner;
    int n = 0;
    for (int i = 0; i < au_persist_n; i++) {
        au_persist_t* p = &au_persists[i];
        if (p->bytes) {
            if (switched && p->bound && memcmp(p->live, p->snapshot, p->bytes))
                memcpy(p->next, p->live, p->bytes);
            free(p->snapshot);
        } else {
            Au* live = p->live;
            Au* next = p->next;
            if (switched && p->bound && *live != p->snapshot) {
                drop(*next);
                *next = hold(*live);
            }
            if (!p->bound) drop(p->snapshot);
            if (switched && p->next != p->live) {
                drop(*live);
                *live = null;
            }
        }
        if (p->bound) n++;
    }
    free(au_persists);
    au_persists = null;
    au_persist_n = 0;
    au_persist_owner = null;
    return n;
}

// erase all Silver-defined modules (not C-native ones) so module_init
// in the reloaded .so starts with a clean registry
AU_EXPORT void module_erase_silver(void) {
    pthread_rwlock_wrlock(&modules_lock);
    for (int i = 0; i < modules.count; i++) {
        Au_t m = (Au_t)modules.origin[i];
        if (!m || !m->ident) continue;
        if (m->is_au_native) continue;   // keep libAu.so system types
        modules.origin[i] = null;
        m->members.count = 0;
        m->args.count = 0;
    }
    pthread_rwlock_unlock(&modules_lock);
}

// an image about to unload: a registry entry living inside it faults on the
// next find_type walk, so null those and say who they were
AU_EXPORT int module_purge_image(void* addr_in_image) {
#ifdef _WIN32
    return 0;
#else
    Dl_info img;
    if (!addr_in_image || !dladdr(addr_in_image, &img)) return 0;
    int purged = 0;
    micro*            lists[2] = { &modules, au_current_space ? &au_current_space->modules : null };
    pthread_rwlock_t* locks[2] = { &modules_lock, au_current_space ? &au_current_space->lock : null };
    for (int l = 0; l < 2; l++) {
        if (!lists[l]) continue;
        pthread_rwlock_wrlock(locks[l]);
        for (int i = 0; i < lists[l]->count; i++) {
            Au_t m = (Au_t)lists[l]->origin[i];
            Dl_info mi;
            if (!m || !dladdr((void*)m, &mi) || mi.dli_fbase != img.dli_fbase) continue;
            fprintf(stderr, "module_purge_image: '%s' still registered inside %s\n",
                m->ident ? m->ident : "?", img.dli_fname);
            lists[l]->origin[i] = null;
            purged++;
        }
        pthread_rwlock_unlock(locks[l]);
    }
    return purged;
#endif
}

AU_EXPORT void au_space_begin(void* owner) {
    if (au_current_space && au_space_owner == owner) {
        // same owner re-entering (watch mode): reset the existing space
        free(au_current_space->modules.origin);
        memset(&au_current_space->modules, 0, sizeof(micro));
        return;
    }
    // new owner: push a new space, saving the current one
    AuSpace s = (AuSpace)calloc(1, sizeof(AuSpace_t));
    pthread_rwlock_init(&s->lock, null);
    s->parent       = au_current_space;
    s->parent_owner = au_space_owner;
    au_current_space = s;
    au_space_owner   = owner;
}

AU_EXPORT void au_space_end(void* owner) {
    if (au_space_owner == owner) {
        AuSpace s = au_current_space;
        au_current_space = s->parent;
        au_space_owner   = s->parent_owner;
        free(s->modules.origin);
        pthread_rwlock_destroy(&s->lock);
        free(s);
    }
}

// a parallel reload: the loading thread inits the new image inside a
// space, then hands the space over; the main thread makes its modules
// global once the old image's are erased
AU_EXPORT void au_space_capture(void) {
    if (au_current_space) au_current_space->capture = true;
}

AU_EXPORT void* au_space_detach(void) {
    AuSpace s = au_current_space;
    if (!s) return null;
    au_current_space = s->parent;
    au_space_owner   = s->parent_owner;
    return s;
}

AU_EXPORT void au_space_promote(void* space) {
    AuSpace s = (AuSpace)space;
    if (!s) return;
    pthread_rwlock_wrlock(&modules_lock);
    for (int i = 0; i < s->modules.count; i++) {
        Au_t m = (Au_t)s->modules.origin[i];
        if (!m) continue;
        int slot = -1;
        for (int j = 0; j < modules.count && slot < 0; j++)
            if (!modules.origin[j]) slot = j;
        if (slot >= 0) modules.origin[slot] = (Au_t)m;
        else micro_push((micro_*)&modules, (Au)m);
    }
    pthread_rwlock_unlock(&modules_lock);
    free(s->modules.origin);
    pthread_rwlock_destroy(&s->lock);
    free(s);
}

AU_EXPORT void au_space_clear(void) {
    while (au_current_space) {
        AuSpace s = au_current_space;
        au_current_space = s->parent;
        free(s->modules.origin);
        pthread_rwlock_destroy(&s->lock);
        free(s);
    }
    au_space_owner = null;
}

// resident set size as a fraction of total physical RAM. reads /proc/self/statm
// (field 2 = resident pages) and sysconf for page size + physical page count.
// returns 0 when it can't be determined so callers treat that as "no guard".
// resident / virtual size in bytes, straight from /proc/self/statm. the
// fraction below is only useful against total ram; a graph wants bytes
static void au_mem_pages(long* size_pages, long* rss_pages) {
    *size_pages = 0;
    *rss_pages  = 0;
    FILE* f = fopen("/proc/self/statm", "r");
    if (!f) return;
    if (fscanf(f, "%ld %ld", size_pages, rss_pages) < 2) {
        *size_pages = 0;
        *rss_pages  = 0;
    }
    fclose(f);
}

AU_EXPORT i64 au_mem_rss(void) {
    long sz = 0, rss = 0;
    au_mem_pages(&sz, &rss);
    long page = sysconf(_SC_PAGESIZE);
    if (rss <= 0 || page <= 0) return 0;
    return (i64)rss * (i64)page;
}

AU_EXPORT i64 au_mem_virt(void) {
    long sz = 0, rss = 0;
    au_mem_pages(&sz, &rss);
    long page = sysconf(_SC_PAGESIZE);
    if (sz <= 0 || page <= 0) return 0;
    return (i64)sz * (i64)page;
}

AU_EXPORT i64 au_mem_phys(void) {
    long page = sysconf(_SC_PAGESIZE);
    long phys = sysconf(_SC_PHYS_PAGES);
    if (page <= 0 || phys <= 0) return 0;
    return (i64)phys * (i64)page;
}

AU_EXPORT float au_mem_fraction(void) {
    FILE* f = fopen("/proc/self/statm", "r");
    if (!f) return 0.0f;
    long size_pages = 0, rss_pages = 0;
    int n = fscanf(f, "%ld %ld", &size_pages, &rss_pages);
    fclose(f);
    if (n < 2 || rss_pages <= 0) return 0.0f;
    long page = sysconf(_SC_PAGESIZE);
    long phys = sysconf(_SC_PHYS_PAGES);
    if (page <= 0 || phys <= 0) return 0.0f;
    double rss_bytes  = (double)rss_pages * (double)page;
    double phys_bytes = (double)phys      * (double)page;
    return (float)(rss_bytes / phys_bytes);
}

// redirect this process's stdout (and stderr) into a pipe so the app can read
// its own printf/puts output. returns the READ end (non-blocking) for draining.
// au_stdout_orig() hands back a dup of the original stdout so callers can tee
// output back to the real terminal. key quirk handled: once fd 1 is a pipe (not
// a tty), glibc full-buffers stdout, so we force it unbuffered or nothing ever
// shows. write end is non-blocking too, so a flood drops bytes instead of
// deadlocking the single-threaded drain loop. returns -1 on failure.
//
// INSTRUMENTED: logs to /tmp/orbiter_cap.log and runs an in-process round-trip
// self-test so we can see whether the redirect actually took effect (the log fd
// is its own descriptor, unaffected by the dup2 of 1/2).
static int g_stdout_orig = -1;

AU_EXPORT int au_capture_stdout(void) {
    FILE* dbg = fopen("/tmp/orbiter_cap.log", "a");
    int fds[2];
    if (pipe(fds) != 0) {
        if (dbg) { fprintf(dbg, "au_capture_stdout: pipe() failed errno=%d\n", errno); fclose(dbg); }
        return -1;
    }
    int orig = dup(STDOUT_FILENO);
    int r1   = dup2(fds[1], STDOUT_FILENO);
    int r2   = dup2(fds[1], STDERR_FILENO);
    close(fds[1]);                                   // fd 1/2 now hold the write end
    fcntl(fds[0],        F_SETFL, O_NONBLOCK);       // drain never blocks when empty
    fcntl(STDOUT_FILENO, F_SETFL, O_NONBLOCK);       // printf drops instead of hanging when full
    setvbuf(stdout, NULL, _IONBF, 0);                // unbuffered: output reaches the pipe immediately
    setvbuf(stderr, NULL, _IONBF, 0);
    g_stdout_orig = orig;

    // round-trip self-test: write straight to the (now redirected) fd 1 and read
    // it back off the pipe. if this lands, the redirect works in-process.
    static const char msg[] = "CAPTURE_SELFTEST\n";
    ssize_t w = au_write(STDOUT_FILENO, (void*)msg, sizeof(msg) - 1);
    usleep(2000);
    char tb[64];
    ssize_t rd = au_read(fds[0], tb, sizeof(tb) - 1);
    if (rd > 0) tb[rd] = 0; else tb[0] = 0;
    if (dbg) {
        fprintf(dbg, "au_capture_stdout: orig=%d rfd=%d dup2(out)=%d dup2(err)=%d selftest_write=%zd read=%zd got='%s'\n",
            orig, fds[0], r1, r2, w, rd, tb);
        fclose(dbg);
    }
    return fds[0];
}

AU_EXPORT int au_stdout_orig(void) { return g_stdout_orig; }

// silver-host stashes the process argv here (dlsym'd from libAu before it calls
// silver_live_init); au_apply_args then parses it into the freshly-created app
// instance, so an app receives its own command-line flags through its schema.
static cstrs g_main_argv = NULL;
static int   g_argv_stop = 0;
// a launcher's positional is its last arg: the rest are the app's
static bool  g_argv_launcher = false;
AU_EXPORT void au_argv_launcher(bool on) { g_argv_launcher = on; }
AU_EXPORT void au_main_args(int argc, cstrs argv) { (void)argc; g_main_argv = argv; }
AU_EXPORT void au_apply_args(Au a) { if (a && g_main_argv) Au_with_cstrs((Au)a, g_main_argv); }
AU_EXPORT int   au_argv_stop(void) { return g_argv_stop; }
AU_EXPORT cstrs au_argv(void)      { return g_main_argv; }
// --as <Class>: the app element made is that subclass of the app's
AU_EXPORT bool au_app_as(symbol name) {
    if (!g_main_argv || !name) return false;
    for (int i = 1; g_main_argv[i]; i++)
        if (strcmp(g_main_argv[i], "--as") == 0 && g_main_argv[i + 1])
            return strcmp(g_main_argv[i + 1], name) == 0;
    return false;
}

// live-reload rebuild flag, lives in libAu so the host and the dlopen'd app both
// see it. silver-host sets it true around a blocking recompile (pumping one app
// frame so the loading overlay paints, then it stays frozen during the compile);
// trinity reads it each on_render to append the full-screen Avatar overlay.
static bool g_rebuilding = false;
AU_EXPORT void au_set_rebuilding(bool b) { g_rebuilding = b; }
AU_EXPORT bool au_rebuilding(void) { return g_rebuilding; }

AU_EXPORT Au_t global() {
    Au_t au_module_t = isa(au_module);
    return au_module;
}

Au_t def_module(symbol next_module) {
    struct _Au_combine* combine = calloc(1, sizeof(struct _Au_combine));
    Au_t m = &combine->type;
    m->member_type = AU_MEMBER_MODULE;
    m->traits      = AU_TRAIT_ALLOCATED | AU_TRAIT_IS_AU;
    m->ident       = cstr_copy((cstr)next_module);
    combine->info.au  = (Au_f*)typeid(Au_t_f);

    // first global module is registered as main (never overridden by space modules)
    if (!au_module) {
        au_module = m;
        module    = m;
    }

    if (au_current_space) {
        pthread_rwlock_wrlock(&au_current_space->lock);
        for (int i = 0; i < au_current_space->modules.count; i++)
            if (!au_current_space->modules.origin[i]) {
                au_current_space->modules.origin[i] = (Au_t)m;
                pthread_rwlock_unlock(&au_current_space->lock);
                return m;
            }
        micro_push((micro_*)&au_current_space->modules, (Au)m);
        pthread_rwlock_unlock(&au_current_space->lock);
        return m;
    }

    pthread_rwlock_wrlock(&modules_lock);
    for (int i = 0; i < modules.count; i++)
        if (!modules.origin[i]) {
            modules.origin[i] = (Au_t)m;
            pthread_rwlock_unlock(&modules_lock);
            return m;
        }
    micro_push((micro_*)&modules, (Au)m);
    pthread_rwlock_unlock(&modules_lock);
    return m;
}

AU_EXPORT none collective_init(collective a) {
}

ffi_method_t* method_with_address(handle address, Au_t rtype, micro* atypes, Au_t method_owner);

#define members(MDL, VAR) \
    for (int __i = 0; __i < micro_count(&(MDL)->members); __i++) \
        for (Au_t VAR = (Au_t)micro_data(&(MDL)->members)[__i]; VAR; VAR = NULL)

AU_EXPORT none push_type(Au_t type, Au_t to_mod) {
    // ensure ident_hash is set for all types (static types from declare_class etc.)
    if (type->ident && !type->ident_hash)
        type->ident_hash = au_hash_ident(type->ident);

    if (!Au_Au_t_i.type.ident) {
        module = module_lookup("Au");
        Au_Au_t_i.type.ident  = "Au_t";
        Au_Au_t_i.type.ident_hash = au_hash_ident("Au_t");
        Au_Au_t_i.type.src    = typeid(Au);
        Au_Au_t_i.type.traits = AU_TRAIT_IS_AU;
        Au_Au_t_i.type.module = module;
        push_type((Au_t)&Au_Au_t_i.type, null);
    }

    if (type == typeid(Au)) {
        Au_Au_t_f_i.info.au = (Au_f*)&Au_Au_t_f_i.type;
        Au_Au_t_f_i.type.ident = "Au_t";
        Au_Au_t_f_i.type.module = module;
        Au_Au_t_f_i.type.traits = AU_TRAIT_IS_AU | AU_TRAIT_SCHEMA;
        int Au_ft_size   = sizeof(((Au_f*)typeid(Au))->ft);
        int Au_t_ft_size = sizeof(((Au_t_f*)typeid(Au_t_f))->ft);
        verify(Au_ft_size == Au_t_ft_size, "Au_f->ft not identical to Au_t_f->ft");
        memcpy(&Au_Au_t_f_i.type.ft, &typeid(Au)->ft, Au_ft_size);
        typeid(Au)->table_size = Au_ft_size;
        head(typeid(Au_t))->au = Au_Au_t_f_i.info.au;

        // expose the vtable pointer ('au') as an accessible Silver field on Au instances
        // index=0 matches the has_fn_only vtable slot; is_elaborate=1 prevents etype_implement
        // from adding a duplicate LLVM struct member (has_fn_only already emits it at slot 0)
        Au_t au_field = def(typeid(Au), "au", AU_MEMBER_VAR, 0);
        au_field->access_type = interface_public;
        au_field->offset      = 0;
        au_field->type        = typeid(Au_t);
        au_field->member_type = AU_MEMBER_VAR;
        au_field->member_index = 0;
        au_field->is_elaborate = 1;
    }
    
    // on first call, we register our basic type structures:
    if (type == typeid(Au_t)) {
        module->traits |= AU_TRAIT_IS_AU;
        // the first ever type we really register is the collective_abi
        Au_t au_collective = def(module, "collective_abi",
            AU_MEMBER_TYPE, AU_TRAIT_STRUCT | AU_TRAIT_SYSTEM);
        def_member(au_collective, "count",     typeid(i32), AU_MEMBER_VAR, 0);
        def_member(au_collective, "alloc",     typeid(i32), AU_MEMBER_VAR, 0);
        def_member(au_collective, "hsize",     typeid(i32), AU_MEMBER_VAR, 0);
        def_member(au_collective, "origin",    typeid(ARef), AU_MEMBER_VAR, 0);
        def_member(au_collective, "first",     typeid(ARef), AU_MEMBER_VAR, 0);
        def_member(au_collective, "last",      typeid(ARef), AU_MEMBER_VAR, 0); 
        def_member(au_collective, "hlist",     typeid(ARef), AU_MEMBER_VAR, 0);
        def_member(au_collective, "unmanaged", typeid(bool), AU_MEMBER_VAR, 0);
        def_member(au_collective, "assorted",  typeid(bool), AU_MEMBER_VAR, 0);
        def_member(au_collective, "hash_only", typeid(bool), AU_MEMBER_VAR, 0); 
        def_member(au_collective, "last_type", typeid(ARef), AU_MEMBER_VAR, 0);
        //def_member(au_collective, "type",      typeid(ARef), AU_MEMBER_VAR, 0);
        //def_member(au_collective, "shape",     typeid(ARef), AU_MEMBER_VAR, 0);

        Au_t au_t = type; // pushed from the first global ctr call
        au_t->member_type = AU_MEMBER_TYPE;
        au_t->traits = AU_TRAIT_CLASS;

        def_member(au_t, "context",       typeid(Au_t), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, context);
        def_member(au_t, "src",           typeid(Au_t), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, src);
        def_member(au_t, "schema",        typeid(Au_t), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, schema);
        def_member(au_t, "module",        typeid(Au_t), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, module);
        def_member(au_t, "ptr",           typeid(Au_t), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, ptr);
        def_member(au_t, "ident",         typeid(cstr), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, ident);
        def_member(au_t, "alt",           typeid(cstr), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, alt);
        def_member(au_t, "source",        typeid(cstr), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, source);
        def_member(au_t, "src_line",      typeid(i32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, src_line);
        def_member(au_t, "table_size",    typeid(u32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, table_size);
        def_member(au_t, "abi_size",      typeid(u32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, abi_size);
        def_member(au_t, "align_bits",    typeid(u32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, align_bits);
        def_member(au_t, "record_alignment", typeid(u32), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, record_alignment);
        def_member(au_t, "member_index",  typeid(i64),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, member_index);
        def_member(au_t, "af_index",      typeid(i64),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, af_index);
        def_member(au_t, "value",         typeid(ARef), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, value);
        def_member(au_t, "member_type",   typeid(u8),   AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, member_type);
        def_member(au_t, "operator_type", typeid(u8),   AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, operator_type);
        def_member(au_t, "access_type",   typeid(u8),   AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, access_type);
        def_member(au_t, "reserved",      typeid(u8),   AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, reserved);
        def_member(au_t, "traits",        typeid(u64),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, traits);
        def_member(au_t, "global_count",  typeid(i32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, global_count);
        def_member(au_t, "offset",        typeid(i32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, offset);
        def_member(au_t, "elements",      typeid(i32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, elements);
        def_member(au_t, "typesize",      typeid(i32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, typesize);
        def_member(au_t, "isize",         typeid(i32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, isize);
        def_member(au_t, "icount",       typeid(i32),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, icount);
        def_member(au_t, "ident_hash",   typeid(u64),  AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, ident_hash);
        def_member(au_t, "fn",            typeid(ARef), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, fn);
        def_member(au_t, "ffi",           typeid(ARef), AU_MEMBER_VAR, 0)->offset = offsetof(struct _Au_f, ffi);
                
        
        def_member(au_t, "members", typeid(micro), AU_MEMBER_VAR, AU_TRAIT_INLAY)
            ->offset = offsetof(struct _Au_f, members);

        def_member(au_t, "member_map", typeid(ARef), AU_MEMBER_VAR, 0)
            ->offset = offsetof(struct _Au_f, member_map);

        def_member(au_t, "args", typeid(micro), AU_MEMBER_VAR, AU_TRAIT_INLAY)
            ->offset = offsetof(struct _Au_f, args);

        def_member(au_t, "meta", typeid(meta_t), AU_MEMBER_VAR, AU_TRAIT_INLAY)
            ->offset = offsetof(struct _Au_f, meta);
        // a prop's declared default (the initializer literal), read by props_of
        def_member(au_t, "dflt", typeid(cstr), AU_MEMBER_VAR, 0)
            ->offset = offsetof(struct _Au_f, dflt);

        // register meta_t members
        Au_t mt = typeid(meta_t);
        mt->is_struct  = true;
        mt->typesize   = sizeof(meta_t);
        def_member(mt, "a", typeid(Au_t), AU_MEMBER_VAR, 0)->offset = offsetof(meta_t, a);
        def_member(mt, "b", typeid(Au),   AU_MEMBER_VAR, 0)->offset = offsetof(meta_t, b);
        def_member(mt, "m", typeid(Au_t), AU_MEMBER_VAR, 0)->offset = offsetof(meta_t, m);
        def_member(mt, "member_b", typeid(Au_t), AU_MEMBER_VAR, 0)->offset = offsetof(meta_t, member_b);
 
        Au_t required_bits = def_member(au_t, "required_bits",  typeid(u64), AU_MEMBER_VAR, 0);
        required_bits->elements = 4;

        // we are having trouble creating the space inside an inlay struct at the tail of Au_t; this is to compensate
        def_member(au_t, "ft_space", typeid(ARef), AU_MEMBER_VAR, 0)
            ->offset = offsetof(struct _Au_f, ft);
    
        Au_t ft = def(au_t, null, AU_MEMBER_TYPE, AU_TRAIT_STRUCT);
        def_member(ft, "_none_", typeid(ARef), AU_MEMBER_VAR, 0);
        def_member(au_t, "ft", ft, AU_MEMBER_TYPE, AU_TRAIT_STRUCT)->offset = offsetof(struct _Au_f, ft);
        // this process is replicated in schema creation / etype_init
    }

    members(type, m) {
        if (m->module && m->module != type->module) {
            fprintf(stderr, "MODULE OVERWRITE [etype_define]: %s (%p) module %p -> %p\n", m->ident, m, m->module, type->module);
            exit(1);
        }
        m->module = type->module;
    }

    pthread_mutex_lock(&def_lock);
    micro_push(&type->module->members, (Au)type);
    pthread_mutex_unlock(&def_lock);
    au_member_map_insert(type->module, type);

    //type->af->re_alloc = 1024;
    //type->af->re = (object*)(Au*)calloc(1024, sizeof(Au));

    if ((type->traits & AU_TRAIT_POINTER) != 0) {
        type->src = type->meta.a ? type->meta.a : null;
    }

    if ((type->traits & AU_TRAIT_ABSTRACT) == 0) {
        for (num i = 0; i < type->members.count; i++) {
            Au_t mem = (Au_t)type->members.origin[i];
            if ((mem->traits & AU_TRAIT_REQUIRED) != 0 && (mem->member_type == AU_MEMBER_VAR) && mem->af_index)
                AF_set(type->required_bits, mem->af_index - 1);
        }
    }

    for (int i = 0; i < call_after_count; i++) {
        struct _init_dep* f = &call_after[i];
        if (f->dep == type && f->call_after())
            f->dep = null;
    }
}

AU_EXPORT Au_t current_module() {
    return module;
}

AU_EXPORT i64 current_time() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (i64)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

AU_EXPORT Au_t scope_lookup(array a, string f) {
    cstr s = f->chars;
    for (int i = len(a) - 1; i >= 0; i--) {
        Au_t t = (Au_t)a->origin[i];
        while (t) {
            if (t->ident && strcmp(t->ident, s) == 0) return t;
            if (t->context == t) break;
            t = t->context;
        }
    }
    return null;
}

AU_EXPORT ARef types(ref_i64 length) {
    *length = module->members.count;
    return module->members.origin;
}

// every module registered in this process, in registration order. this is
// the global list -- a compile space holds only the module being built
AU_EXPORT ARef module_list(ref_i64 length) {
    *length = modules.count;
    return (ARef)modules.origin;
}

// all DIRECT subclasses of `base` across EVERY module (base->src match). returns a
// flat Au_t[] (reused static buffer) + count via `length`. used for class-driven
// registries (e.g. orbiter's ResourceView views) without a per-module walk in silver.
static Au_t* subclass_buf = NULL;
static int   subclass_cap = 0;
AU_EXPORT ARef subclasses(Au_t base, ref_i64 length) {
    micro* mods = au_current_space ? &au_current_space->modules : &modules;
    pthread_rwlock_t* lk = au_current_space ? &au_current_space->lock : &modules_lock;
    pthread_rwlock_rdlock(lk);
    int count = 0, total_members = 0;
    for (int pass = 0; pass < 2; pass++) {
        int k = 0;
        for (int i = 0; i < mods->count; i++) {
            Au_t mod = (Au_t)mods->origin[i];
            if (!mod) continue;
            for (int j = 0; j < mod->members.count; j++) {
                Au_t t = (Au_t)mod->members.origin[j];
                if (pass == 0) total_members++;
                if (!t || t == base || !inherits(t, base)) continue;
                if (pass == 0) count++;
                else subclass_buf[k++] = t;
            }
        }
        if (pass == 0 && count > subclass_cap) {
            subclass_cap = count;
            subclass_buf = (Au_t*)realloc(subclass_buf, sizeof(Au_t) * (subclass_cap ? subclass_cap : 1));
        }
    }
    pthread_rwlock_unlock(lk);
    *length = count;
    return (ARef)subclass_buf;
}

AU_EXPORT Au_t find_module(symbol name) {
    if (au_current_space) {
        // search space first — modules created during this compile take priority
        // but skip empty space modules (cached imports): fall through to global
        pthread_rwlock_rdlock(&au_current_space->lock);
        Au_t space_mod = null;
        for (int i = 0; i < au_current_space->modules.count; i++) {
            Au_t mod = (Au_t)au_current_space->modules.origin[i];
            if (mod && !mod->is_hidden && mod->ident && strcmp(mod->ident, name) == 0) {
                space_mod = mod;
                break;
            }
        }
        pthread_rwlock_unlock(&au_current_space->lock);
        if (space_mod && space_mod->members.count > 0)
            return space_mod;
        // fall back to global for already-loaded runtime modules (read-only reference)
        pthread_rwlock_rdlock(&modules_lock);
        for (int i = 0; i < modules.count; i++) {
            Au_t mod = (Au_t)modules.origin[i];
            if (mod && !mod->is_hidden && mod->ident && strcmp(mod->ident, name) == 0) {
                pthread_rwlock_unlock(&modules_lock);
                return mod;
            }
        }
        pthread_rwlock_unlock(&modules_lock);
        return null;
    }
    pthread_rwlock_rdlock(&modules_lock);
    for (int i = 0; i < modules.count; i++) {
        Au_t mod = (Au_t)modules.origin[i];
        if (mod && !mod->is_hidden && mod->ident && strcmp(mod->ident, name) == 0) {
            pthread_rwlock_unlock(&modules_lock);
            return mod;
        }
    }
    pthread_rwlock_unlock(&modules_lock);
    return null;
}

// a registry slot whose module reads as nonsense is a stale pointer: say
// which slot, and what sits either side of it, rather than fault on it
static bool module_sane(Au_t mod, micro* list, int i, symbol which) {
    if (mod->members.count >= 0 && mod->members.count < 65536 && mod->ident) return true;
    Au_t before = (i > 0) ? (Au_t)list->origin[i - 1] : null;
    Au_t after  = (i + 1 < list->count) ? (Au_t)list->origin[i + 1] : null;
    fprintf(stderr, "find_type: stale module %p at %s[%d] (count %d) between '%s' and '%s'\n",
        (void*)mod, which, i, mod->members.count,
        (before && before->ident) ? before->ident : "-",
        (after  && after->ident)  ? after->ident  : "-");
    return false;
}

AU_EXPORT Au_t find_type(symbol name, Au_t m) {
    if (!name)
        return null;
    if (au_current_space) {
        // search space modules first
        pthread_rwlock_rdlock(&au_current_space->lock);
        for (int i = 0; i < au_current_space->modules.count; i++) {
            Au_t mod = (Au_t)au_current_space->modules.origin[i];
            if (mod && !module_sane(mod, &au_current_space->modules, i, "space")) continue;
            if (mod && (!m || m == mod)) {
                for (int j = 0; j < mod->members.count; j++) {
                    Au_t type = (Au_t)mod->members.origin[j];
                    if (type && type->ident && strcmp(name, type->ident) == 0) {
                        pthread_rwlock_unlock(&au_current_space->lock);
                        return type;
                    }
                }
            }
        }
        pthread_rwlock_unlock(&au_current_space->lock);
        // fall back to global modules (built-ins + already-loaded runtime modules)
        pthread_rwlock_rdlock(&modules_lock);
        for (int i = 0; i < modules.count; i++) {
            Au_t mod = (Au_t)modules.origin[i];
            if (mod && !module_sane(mod, &modules, i, "modules")) continue;
            if (mod && (!m || m == mod)) {
                for (int j = 0; j < mod->members.count; j++) {
                    Au_t type = (Au_t)mod->members.origin[j];
                    if (type && type->ident && strcmp(name, type->ident) == 0) {
                        pthread_rwlock_unlock(&modules_lock);
                        return type;
                    }
                }
            }
        }
        pthread_rwlock_unlock(&modules_lock);
        return null;
    }
    pthread_rwlock_rdlock(&modules_lock);
    for (int i = 0; i < modules.count; i++) {
        Au_t mod = (Au_t)modules.origin[i];
        if (mod && !module_sane(mod, &modules, i, "modules")) continue;
        if (mod && (!m || m == mod)) {
            if (m && m != mod)
                continue;
            for (int j = 0; j < mod->members.count; j++) {
                Au_t type = (Au_t)mod->members.origin[j];
                if (type && type->ident && strcmp(name, type->ident) == 0) {
                    pthread_rwlock_unlock(&modules_lock);
                    return type;
                }
            }
        }
    }
    pthread_rwlock_unlock(&modules_lock);
    return null;
}

static inline u64* af_bits_ptr(Au a) {
    return (u64*)((u8*)a + sizeof(void*));
}

AF* Au_AF_bits(Au a) {
    return af_bits_ptr(a);
}

AU_EXPORT void Au_AF_set_id(Au a, int id) {
    AF_set(af_bits_ptr(a), id);
}

// member index is 1-based (0 == not an af-bit slot); the bit position is index-1.
AU_EXPORT void Au_AF_set_name(Au a, cstr name) {
    Au_t t = isa(a);
    Au_t m = find_member(t, name, AU_MEMBER_VAR, 0, true);
    if (m && m->af_index) AF_set(af_bits_ptr(a), m->af_index - 1);
}

AU_EXPORT i32 Au_AF_query_name(Au a, cstr name) {
    Au_t t = isa(a);
    Au_t m = find_member(t, name, AU_MEMBER_VAR, 0, true);
    return (m && m->af_index) ? (i32)AF_get(af_bits_ptr(a), m->af_index - 1) : 0;
}

AU_EXPORT bool Au_AF_get_member(Au a, Au_t mem) {
    return mem->af_index ? AF_get(af_bits_ptr(a), mem->af_index - 1) : false;
}

AU_EXPORT none Au_AF_set_member(Au a, Au_t mem) {
    if (mem->af_index) AF_set(af_bits_ptr(a), mem->af_index - 1);
}

AU_EXPORT bool Au_validator(Au a) {
    Au_t type = isa(a);

    u64* f = af_bits_ptr(a);
    if (((type->required_bits[0] & f[0]) != type->required_bits[0]) ||
        ((type->required_bits[1] & f[1]) != type->required_bits[1]) ||
        ((type->required_bits[2] & f[2]) != type->required_bits[2]) ||
        ((type->required_bits[3] & f[3]) != type->required_bits[3])) {
        for (num i = 0; i < type->members.count; i++) {
            Au_t m = (Au_t)type->members.origin[i];
            if ((m->traits & AU_TRAIT_REQUIRED) != 0 && m->af_index && AF_get(f, m->af_index - 1) == 0) {
                u8* ptr = (u8*)a + m->offset;
                Au* ref = (Au*)ptr;
                fault("expected arg [%s] not set for class %s",
                    m->ident, type->ident);
            }
        }
        exit(2);
    }
    return true;
}

i32* enum_default(Au_t type) {
    for (num i = 0; i < type->members.count; i++) {
        Au_t mem = (Au_t)type->members.origin[i];
        if (mem->member_type & AU_MEMBER_ENUMV)
            return (i32*)mem->value;
    }
    return null;
}

static Au enum_member_value(Au_t type, Au_t mem) {
    if (type->src == typeid(u8))  return _u8(*(u8*)mem->value);
    if (type->src == typeid(i8))  return _i8(*(i8*)mem->value);
    if (type->src == typeid(u16)) return _u16(*(u16*)mem->value);
    if (type->src == typeid(i16)) return _i16(*(i16*)mem->value);
    if (type->src == typeid(u32)) return _u32(*(u32*)mem->value);
    if (type->src == typeid(i32)) return _i32(*(i32*)mem->value);
    if (type->src == typeid(u64)) return _u64(*(u64*)mem->value);
    if (type->src == typeid(i64)) return _i64(*(i64*)mem->value);
    if (type->src == typeid(f32)) return _f32(*(f32*)mem->value);
    fault("implement enum conversion: %s", type->ident);
    return null;
}

AU_EXPORT i32 evalue(Au_t type, cstr cs) {
    int cur = 0;
    int default_val = INT_MIN;
    bool single = strlen(cs) == 1;
    for (num i = 0; i < type->members.count; i++) {
        Au_t mem = (Au_t)type->members.origin[i];
        if ((mem->member_type & AU_MEMBER_ENUMV) &&
            (strcasecmp(mem->ident, cs) == 0)) {
            return *(i32*)enum_member_value(type, mem);
        }
    }
    if (single) {
        for (num i = 0; i < type->members.count; i++) {
            Au_t mem = (Au_t)type->members.origin[i];
            if ((mem->member_type & AU_MEMBER_ENUMV) &&
                (tolower(mem->ident[0]) == tolower(cs[0]))) {
                return *(i32*)enum_member_value(type, mem);
            }
        }
    }
    // a numeric string is the enum value itself: match a member by value, else
    // take the number as-is (an int-backed enum accepts either name or number)
    {
        const char* p = cs;
        if (*p == '-' || *p == '+') p++;
        bool numeric = *p != 0;
        for (const char* q = p; *q; q++) if (!isdigit((unsigned char)*q)) { numeric = false; break; }
        if (numeric) {
            int want = atoi(cs);
            for (num i = 0; i < type->members.count; i++) {
                Au_t mem = (Au_t)type->members.origin[i];
                if ((mem->member_type & AU_MEMBER_ENUMV) &&
                    *(i32*)enum_member_value(type, mem) == want)
                    return want;
            }
            return want;
        }
    }
    fault("enum not found");
    return 0;
}

AU_EXPORT string estring(Au_t type, i32 value) {
    for (num i = 0; i < type->members.count; i++) {
        Au_t mem = (Au_t)type->members.origin[i];
        if (mem->member_type & AU_MEMBER_ENUMV) {
            if (memcmp((void*)mem->value, (i32*)&value, mem->src->typesize) == 0)
                return string(mem->ident); 
        }
    }
    fault ("invalid enum-value of %i for type %s", value, type->ident);
    return null;
}

AU_EXPORT none debug() {
    return;
}

static none init_recur(Au a, Au_t current, raw last_init) {
    Au_t map_type = typeid(map);
    if (!current) return;
    if (current == (Au_t)&Au_Au_i.type) return;
    Au_f* au_f = ((Au_f*)current);
    none(*init)(Au) = au_f->ft.init;
    init_recur(a, current->context, (raw)init);
    if (init && init != (none*)last_init) {
        // AU_TRACE_INIT names each type as it runs: an init that dies
        // takes the process with it, and the last name printed is it
        static int trace = -1;
        if (trace < 0) trace = getenv("AU_TRACE_INIT") ? 1 : 0;
        if (trace) {
            fprintf(stderr, "init: %s (%s:%d)\n",
                current->ident ? current->ident : "?",
                current->source ? current->source : "?",
                current->src_line);
            fflush(stderr);
        }
        init(a);
    }
}

/*
AU_EXPORT string numeric_cast_string(numeric a) {
    Au_t t = isa(a);
    if (t == typeid(i8))  return f(string, "%hhi", *(i8*) a);
    if (t == typeid(i16)) return f(string, "%hi",  *(i16*)a);
    if (t == typeid(i32)) return f(string, "%i",   *(i32*)a);
    if (t == typeid(i64)) return f(string, "%lli", *(i64*)a);

    if (t == typeid(u8))  return f(string, "%hhu", *(u8*) a);
    if (t == typeid(u16)) return f(string, "%hu",  *(u16*)a);
    if (t == typeid(u32)) return f(string, "%u",   *(u32*)a);
    if (t == typeid(u64)) return f(string, "%llu", *(u64*)a);

    if (t == typeid(f32)) return f(string, "%f",   *(f32*)a);
    if (t == typeid(f64)) return f(string, "%lf",  *(f64*)a);

    fault("numeric type not handled in string cast: %s", t->ident);
    return null;
}
*/

AU_EXPORT string f32_cast_string(f32* a) { return f(string, "%f",  *(f32*)a); }
AU_EXPORT string f64_cast_string(f64* a) { return f(string, "%lf", *(f64*)a); }

// knows pi to a thousand places; got a collection of gigantic maces; 
// even made a function table for my dog
AU_EXPORT f32 f32_round(f32* a, i32 places) {
    f32 scale   = powf(10.0f, (f32)places);
    f32 scaled  = *a * scale;
    f32 rounded = nearbyintf(scaled);
    return rounded / scale;
}

AU_EXPORT bool f32_is_nan(f32* a)     { return isnan(*a); }
AU_EXPORT bool f32_is_inf(f32* a)     { return isinf(*a); }
AU_EXPORT bool f32_is_finite(f32* a)  { return isfinite(*a); }
AU_EXPORT bool f32_is_zero(f32* a)    { return *a == 0.0f; }

AU_EXPORT f64 f64_round(f64* a, i32 places) {
    f64 scale   = pow(10.0, (f64)places);
    f64 scaled  = *a * scale;
    f64 rounded = nearbyint(scaled);
    return rounded / scale;
}

AU_EXPORT bool f64_is_nan(f64* a)     { return isnan(*a); }
AU_EXPORT bool f64_is_inf(f64* a)     { return isinf(*a); }
AU_EXPORT bool f64_is_finite(f64* a)  { return isfinite(*a); }
AU_EXPORT bool f64_is_zero(f64* a)    { return *a == 0.0; }

AU_EXPORT Au Au_initialize(Au a) {
    Au   f = header(a);
    // user-init is now implemented at design-time
    //if (f->type->traits & AU_TRAIT_USER_INIT) return a;
    // primitives, enums, and other non-class types have no init chain
    // or hold_members vtable; skip them
    if (f->au->traits & (AU_TRAIT_STRUCT | AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM)) return a; // isolate these cases and remove this code

    #ifndef NDEBUG
    //Au_validator(a);
    #endif

    // deferred-init (is_user_init): ownership is taken BEFORE init, so the
    // init that runs later owns whatever it assigns itself. normal classes
    // keep the original order: init's raw stores, then one ownership sweep
    bool deferred = ((Au_t)f->au)->is_user_init;
    if (deferred) hold_members(a);
    init_recur(a, (Au_t)f->au, null);
    Au_t_f* ptr = (Au_t_f*)isa(a);
    if (!deferred) hold_members(a);
    return a;
}

static __thread __error_t* Au_error_top = NULL;
AU_EXPORT __error_t* au_error_top_get(void)       { return Au_error_top; }
AU_EXPORT void       au_error_top_set(__error_t* f) { Au_error_top = f; }

AU_EXPORT __error_t* au_error_frame_new(void) {
    return calloc(1, sizeof(__error_t));
}

AU_EXPORT void* au_error_frame_env(__error_t* f) {
    return f ? (void*)&f->env : null;
}

AU_EXPORT void au_error_frame_push(__error_t* f) {
    if (!f) return;
    f->prev = Au_error_top;
    f->message = null;
    f->tok = null;
    Au_error_top = f;
}

AU_EXPORT void au_error_frame_pop(__error_t* f) {
    if (f && Au_error_top == f)
        Au_error_top = f->prev;
}

AU_EXPORT void au_error_frame_drop(__error_t* f) {
    if (!f) return;
    au_error_frame_pop(f);
    free(f);
}

AU_EXPORT string au_error_frame_message(__error_t* f) {
    return f ? f->message : null;
}

AU_EXPORT void au_error_raise(string msg, token tok) {
    if (Au_error_top) {
        Au_error_top->message = msg;
        Au_error_top->tok = tok;
        longjmp(Au_error_top->env, 1);
    }
    if (msg) puts(cstring(msg));
    fflush(null);
    abort();
}

AU_EXPORT void au_error_frame_rethrow(__error_t* f) {
    if (!f) abort();
    string msg = f->message;
    token tok = f->tok;
    __error_t* prev = f->prev;
    if (Au_error_top == f) Au_error_top = prev;
    free(f);
    au_error_raise(msg, tok);
}

// a debugger holds this process: the trap stops there for it
static bool au_traced() {
#ifdef __linux__
    FILE* f = fopen("/proc/self/status", "r");
    if (!f) return false;
    char ln[256];
    int  pid = 0;
    while (fgets(ln, sizeof(ln), f))
        if (sscanf(ln, "TracerPid: %d", &pid) == 1) break;
    fclose(f);
    return pid > 0;
#else
    return false;
#endif
}

AU_EXPORT void halt(string msg, token tok) {
    if (!Au_error_top) {
        // the message is out: a debugger stops here, else exit 1
        fflush(null);
        if (au_traced()) raise(SIGTRAP);
        exit(1);
    }
    Au_error_top->message = msg;
    Au_error_top->tok     = tok;
    longjmp(Au_error_top->env, 1);
}

AU_EXPORT bool au_verify_fail(int seq, symbol t, ...) {
    va_list args;
    va_start(args, t);
    string res = (string)vformatter((Au_t)null, true, stderr, (Au)true, seq, t, args);
    va_end(args);
    if (level_err >= fault_level)
        halt(res, null);
    return false;
}

AU_EXPORT none au_fault(symbol func, int seq, symbol t, ...) {
    va_list args;
    va_start(args, t);
    string res = (string)vformatter((Au_t)null, false, stderr, (Au)string(func), seq, t, args);
    va_end(args);
    halt(res, null);
}



pid_t _last_pid = 0;

AU_EXPORT i64 last_pid() {
    return (i64)_last_pid;
}

AU_EXPORT command command_with_cstr(command cmd, cstr buf) {
    int ln = strlen(buf);
    cmd->count = ln;
    cmd->alloc = ln + 1;
    cmd->chars = calloc(1, ln + 1);
    memcpy(cmd->chars, buf, ln + 1);
    return cmd;
}

// install/bin, beside the lib/ this library loads from
static char au_bin[4096];
static pthread_once_t au_bin_once = PTHREAD_ONCE_INIT;

static void au_bin_find() {
#ifndef _WIN32
    Dl_info di;
    char    real[4096];
    if (!dladdr((void*)command_with_cstr, &di) || !di.dli_fname) return;
    if (!realpath(di.dli_fname, real)) return;
    char* s = strrchr(real, '/');
    if (!s) return;
    *s = 0;
    s = strrchr(real, '/');
    if (!s) return;
    *s = 0;
    snprintf(au_bin, sizeof(au_bin), "%s/bin", real);
#endif
}

// install/bin leads PATH: our tools, whatever the user's
static string au_in_env(cstr cmd) {
    pthread_once(&au_bin_once, au_bin_find);
    if (!au_bin[0] || strchr(au_bin, '\'')) return string(cmd);
    return form(string, "PATH='%s':\"$PATH\"; export PATH; %s",
        au_bin, cmd);
}

// its output as it comes, as popen's; the caller pcloses it
AU_EXPORT handle command_stream(command cmd) {
    string run = au_in_env(cstring(cmd));
    return (handle)popen(cstring(run), "r");
}

AU_EXPORT string command_run(command cmd, bool verbose) {
    // one implementation everywhere: popen is posix and windows alike, so
    // there is no fork/exec path to keep in step. stderr is merged into the
    // output the same way the old dup2 pair did.
    // no "2>&1": there is no shell to interpret it, and popen already
    // points the child's stderr at the same pipe as its stdout
    string  result = string(alloc, 1024);
    string  run    = au_in_env(cstring(cmd));
    FILE*   p      = popen(cstring(run), "r");
    if (!p) return result;

    // fread only returns once it has filled the buffer, so a slow child's
    // output arrives in 1k blocks; read hands back whatever is ready
    char    buffer[1024];
    ssize_t bytes;
    int     fd = fileno(p);
    while ((bytes = au_read(fd, buffer, sizeof(buffer))) > 0) {
        append_count(result, buffer, (int)bytes);
        if (verbose) { fwrite(buffer, 1, (size_t)bytes, stdout); fflush(stdout); }
    }
    pclose(p);

    for (;result->count;) {
        char l = result->chars[result->count - 1];
        if (l == '\n' || l == '\r')
            ((cstr)result->chars)[--result->count] = 0;
        else
            break;
    }
    return result;
}

// output prefix for spawned shell work: a dependency build names every
// line it prints. per-thread, because imports build concurrently
static __thread char exec_prefix[64]  = { 0 };
static __thread char exec_line[4096];
static __thread int  exec_len         = 0;

AU_EXPORT void au_exec_prefix(symbol name) {
    if (name)
        snprintf(exec_prefix, sizeof(exec_prefix), "[%s] ", name);
    else
        exec_prefix[0] = 0;
    exec_len = 0;
}

// one write per LINE: a partial write would interleave with the other
// import threads writing to this same stdout
static void exec_flush_line() {
    if (!exec_len) return;
    fwrite(exec_line, 1, (size_t)exec_len, stdout);
    exec_len = 0;
}

static void exec_write(cstr buf, ssize_t bytes) {
    if (!exec_prefix[0]) {
        fwrite(buf, 1, (size_t)bytes, stdout);
        return;
    }
    int plen = (int)strlen(exec_prefix);
    for (ssize_t i = 0; i < bytes; i++) {
        if (!exec_len) {
            memcpy(exec_line, exec_prefix, plen);
            exec_len = plen;
        }
        exec_line[exec_len++] = buf[i];
        if (buf[i] == '\n' || exec_len >= (int)sizeof(exec_line) - 1)
            exec_flush_line();
    }
}

typedef bool (*command_output_hook)(void*, cstr, ssize_t);

AU_EXPORT int command_exec_hook(command cmd, bool verbose, bool merge_err,
                                command_output_hook hook, void* ctx) {
    // a lone assignment sets ours; with more after it, the shell runs it
    if (starts_with(cmd, "export ") && !strpbrk(cmd->chars, ";&|\n")) {
        string a = mid(cmd, 7, len(cmd) - 7);
        int i = index_of(a, "=");
        assert(i >= 1, "invalid syntax"); 
        string var   = trim(mid(a, 0, i));
        string value = trim(mid(a, i + 1, len(a) - i - 1));
        setenv((cstr)var->chars, (cstr)value->chars, 1);
        print("export: setting %o to %o", var, value);
        return 0;
    }

    cstr verb = getenv("VERBOSE");
    if ((verb && strcmp(verb, "0") != 0) || verbose) {
        printf("----------------------\n");
        printf("%s\n", cstring(cmd));
    }

    // one implementation everywhere: popen runs it, pclose hands back the
    // status. no fork/exec pair to keep working on two platforms.
    // a prefixed command claims its whole output: popen captures stdout
    // only, so a tool writing to stderr (curl's meter, compiler warnings)
    // would print unattributed. merge it into the pipe we prefix
    // not on windows: popen already points stderr at the pipe, and the
    // redirect would only force a shell onto an otherwise plain command
#ifdef _WIN32
    string merged = null;
#else
    string merged = (exec_prefix[0] || merge_err) ?
        form(string, "%o 2>&1", cmd) : null;
#endif
    string run = au_in_env(merged ? cstring(merged) : cstring(cmd));
    FILE* p = popen(cstring(run), "r");
    if (!p) return -1;

    // same here: read returns as soon as bytes are ready, and each chunk is
    // flushed so a long external build reports progress while it runs
    char    buffer[1024];
    ssize_t bytes;
    int     fd = fileno(p);
    while ((bytes = au_read(fd, buffer, sizeof(buffer))) > 0) {
        bool handled = hook && hook(ctx, buffer, bytes);
        if (!handled)
            exec_write(buffer, bytes);
        fflush(stdout);
    }
    if (exec_len) { // a last line with no newline of its own
        exec_line[exec_len++] = '\n';
        exec_flush_line();
        fflush(stdout);
    }

    int status = pclose(p);
    if (status == -1)      return -123456;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -128 - WTERMSIG(status);
}

AU_EXPORT int command_exec(command cmd, bool verbose) {
    return command_exec_hook(cmd, verbose, false, null, null);
}

__thread ARef af       = null;
__thread int  af_count = 2; // managed == 1 means its not in the af vector, managed == 0 means we are not managed memory; hold and drop are null ops
__thread int  af_size  = 0;
AU_EXPORT none Au_free(Au);

// the pool grows in place; the old array is not kept
static void af_grow(void) {
    int  n   = (af_size + 16) << 2;
    ARef was = af;
    af = (ARef)realloc(af, sizeof(ARef) * n);
    if (!was) memset(af, 0, sizeof(ARef) * n);
    else memset(&af[af_size], 0, sizeof(ARef) * (n - af_size));
    af_size = n;
}

// a thread's end: its drained pool's array goes with it
AU_EXPORT none au_pool_end(void) {
    auto_free();
    free(af);
    af       = null;
    af_size  = 0;
    af_count = 2;
}

AU_EXPORT none Au_drop(Au a) {
    if (!a) return;
    Au info = header(a);
    au_dead_check(a, "drop"); // TEMP-TRACE
    if (!info->managed) { DBG181(info, 7); return; }
    DBG181(info, 2);
    // read before the sub: another thread's drain may free it at 0
    i32  managed = info->managed;
    bool foreign = managed > 1 && !(managed < af_size && af[managed] == info);
    i32 n = __atomic_sub_fetch((i32*)__builtin_assume_aligned(&info->refs, 4), 1, __ATOMIC_SEQ_CST);
    if (au_leaks()) leak_site_pop(info);
    if (n <= 0) {
#ifndef NDEBUG
        // freed headers carry the -8888 sentinel: a drop landing here is a
        // DOUBLE drop — name the object and its dropper instead of crashing
        if (n < -1000) {
            // freed header: source may point at reused memory — never strlen it
            fprintf(stderr, "DOUBLE-DROP on freed object src=%p line=%i seq=%i — dropper:\n",
                (void*)info->source, info->line, info->sequence);
            void* frames[10];
            int nf = backtrace(frames, 10);
            backtrace_symbols_fd(frames + 1, nf - 1, 2);
            return;
        }
#endif
        // still in another thread's pool: that drain frees it at refs 0
        if (foreign) return;
        if (info->managed > 1 && info->managed < af_size) {
            if (af[info->managed] == info)
                af[info->managed] = null;
            else if (au_leaks() && af[info->managed])
                __atomic_fetch_add(&dbg181[6], 1, __ATOMIC_SEQ_CST);
        }
        Au_free(a);
    }
}

static int total_objects;

// live objects per type, every registered module, to stderr:
// `CENSUS <count> <module>.<type>` for types with >= min alive
AU_EXPORT void au_census(int min) {
    pthread_rwlock_rdlock(&modules_lock);
    for (int mi = 0; mi < modules.count; mi++) {
        Au_t m = (Au_t)modules.origin[mi];
        if (!m || !m->ident) continue;
        for (int ti = 0; ti < m->members.count; ti++) {
            Au_t t = (Au_t)m->members.origin[ti];
            if (!t || !t->ident || !(t->is_class || t->is_struct)) continue;
            if (t->global_count >= min)
                fprintf(stderr, "CENSUS %d %s.%s\n", t->global_count, m->ident, t->ident);
        }
    }
    pthread_rwlock_unlock(&modules_lock);
    fprintf(stderr, "CENSUS total %d\n", total_objects);
}

AU_EXPORT int alloc_count(Au_t type) {
    return type ? type->global_count : total_objects;
}

// --leaks: pointer set of live headers; report top origins at exit
static int           leaks_top  = 0;
// each tracked object carries the return addresses of its OUTSTANDING holds:
// pushed on hold, popped on drop, so whatever remains at exit is precisely
// the hold nobody balanced — with the call site that took it
#define LEAK_SITES 4
typedef struct { Au p; void* site[LEAK_SITES][2]; u8 nsite; } leak_ent;
static leak_ent*     leak_set   = null;
static num           leak_cap   = 0;
static num           leak_live  = 0;
static volatile char leak_lock;

AU_EXPORT int au_leaks(void) { return leaks_top; }

static inline none leak_acquire() {
    while (__atomic_test_and_set(&leak_lock, __ATOMIC_ACQUIRE));
}

static bool leak_try_acquire(num spins) {
    while (spins--)
        if (!__atomic_test_and_set(&leak_lock, __ATOMIC_ACQUIRE))
            return true;
    return false;
}

static inline none leak_release() {
    __atomic_clear(&leak_lock, __ATOMIC_RELEASE);
}

static inline num leak_hash(Au p) {
    u64 h = (u64)(uintptr_t)p;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return (num)(h & 0x7fffffffffffffffULL);
}

static none leak_grow() {
    num cap  = leak_cap ? leak_cap << 1 : 4096;
    leak_ent* set = calloc(cap, sizeof(leak_ent));
    for (num i = 0; i < leak_cap; i++) {
        Au p = leak_set[i].p;
        if (!p) continue;
        num j = leak_hash(p) & (cap - 1);
        while (set[j].p) j = (j + 1) & (cap - 1);
        set[j] = leak_set[i];
    }
    free(leak_set);
    leak_set = set;
    leak_cap = cap;
}

static none leak_insert(Au p) {
    leak_acquire();
    if (leak_live * 4 >= leak_cap * 3) leak_grow();
    num mask = leak_cap - 1;
    num i    = leak_hash(p) & mask;
    while (leak_set[i].p && leak_set[i].p != p) i = (i + 1) & mask;
    if (!leak_set[i].p) {
        leak_set[i].p = p;
        leak_set[i].nsite = 0;
        leak_live++;
    }
    leak_release();
}

static none leak_remove(Au p) {
    leak_acquire();
    if (leak_cap) {
        num mask = leak_cap - 1;
        num i    = leak_hash(p) & mask;
        while (leak_set[i].p && leak_set[i].p != p) i = (i + 1) & mask;
        if (leak_set[i].p) {
            leak_live--;
            num j = i;
            for (;;) {
                j = (j + 1) & mask;
                if (!leak_set[j].p) break;
                num ideal = leak_hash(leak_set[j].p) & mask;
                if (((j - ideal) & mask) >= ((j - i) & mask)) {
                    leak_set[i] = leak_set[j];
                    i = j;
                }
            }
            memset(&leak_set[i], 0, sizeof(leak_ent));
        }
    }
    leak_release();
}

// find the tracked entry for an object header (null when untracked)
static leak_ent* leak_find(Au h) {
    if (!leak_cap) return null;
    num mask = leak_cap - 1;
    num i    = leak_hash(h) & mask;
    while (leak_set[i].p) {
        if (leak_set[i].p == h) return &leak_set[i];
        i = (i + 1) & mask;
    }
    return null;
}

// hold/drop bookkeeping: the caller's return address identifies the site
AU_EXPORT none leak_site_push(Au h, void* site, void* caller) {
    // diagnostics must never block or deadlock the mutator: if the table is
    // busy (insert/remove/grow/report) simply skip this sample
    if (!leak_try_acquire(64)) return;
    leak_ent* e = leak_find(h);
    if (e && e->nsite < LEAK_SITES) {
        e->site[e->nsite][0] = site;
        e->site[e->nsite][1] = caller;
        e->nsite++;
    }
    leak_release();
}

// --leaks: print an object's outstanding hold sites (a diagnostic)
AU_EXPORT none au_leak_sites(Au h) {
    if (!leaks_top || !h) return;
    leak_ent* le = leak_find(header(h));
    printf("--sites %s refs=%d nsite=%d\n", ((Au_t)header(h)->au)->ident,
        (int)header(h)->refs, le ? (int)le->nsite : -1);
    for (int q = 0; le && q < le->nsite; q++) {
        printf("   hold:");
        for (int fr = 0; fr < 2; fr++) {
            Dl_info di;
            void* pc = le->site[q][fr];
            if (!pc) continue;
            if (dladdr(pc, &di) && di.dli_sname)
                printf(" %s+0x%lx <-", di.dli_sname, (unsigned long)((char*)pc - (char*)di.dli_saddr));
            else printf(" %p <-", pc);
        }
        printf("\n");
    }
}

AU_EXPORT none leak_site_pop(Au h) {
    if (!leak_try_acquire(64)) return;
    leak_ent* e = leak_find(h);
    if (e && e->nsite) e->nsite--;
    leak_release();
}

typedef struct {
    Au_t   type;
    cstr   source;
    i32    line;
    num    count;
    num    bytes;
    num    held;
    num    pinned;   // refs=0, managed=1: survived a reset/drain pass
    num    undrained;// refs=0, managed>1: its af pool never processed it
} leak_origin;

static int leak_live_cmp(const void* A, const void* B) {
    Au a = *(Au*)A, b = *(Au*)B;
    int c = strcmp(a->au->ident, b->au->ident);
    if (c) return c;
    c = strcmp(a->source ? a->source : "", b->source ? b->source : "");
    if (c) return c;
    return a->line - b->line;
}

static int leak_origin_cmp(const void* A, const void* B) {
    const leak_origin* a = A;
    const leak_origin* b = B;
    return (a->count < b->count) - (a->count > b->count);
}

// holder-graph scratch (report time only)
static Au*  lg_keys   = null;
static num* lg_vals   = null;
static num  lg_mask   = 0;
static num* lg_holder = null;
// every reference edge (referrer -> target), so an object's COMPLETE holder
// set is known; refs beyond this set are phantom holds with no owner
static num* lg_efrom  = null;
static num* lg_eto    = null;
static u8*  lg_ekind  = null; // 0 = owned, 1 = manual/unmanaged borrow
static cstr* lg_ename = null; // member/slot ident forming the edge
static num  lg_ecount = 0;
static num  lg_ecap   = 0;

static num lg_idx(Au h) {
    if (!h || !lg_keys) return -1;
    num s = leak_hash(h) & lg_mask;
    while (lg_keys[s]) {
        if (lg_keys[s] == h) return lg_vals[s];
        s = (s + 1) & lg_mask;
    }
    return -1;
}

static void lg_link_k2(Au target_data, num from_i, u8 kind, cstr name) {
    if (!target_data) return;
    num t = lg_idx(header(target_data));
    if (t < 0 || t == from_i) return;
    // only OWNED edges elect a holder; borrows are informational
    if (!kind && lg_holder[t] < 0) lg_holder[t] = from_i;
    if (lg_ecount == lg_ecap) {
        lg_ecap  = lg_ecap ? lg_ecap * 2 : 8192;
        lg_efrom = realloc(lg_efrom, lg_ecap * sizeof(num));
        lg_eto   = realloc(lg_eto,   lg_ecap * sizeof(num));
        lg_ekind = realloc(lg_ekind, lg_ecap * sizeof(u8));
        lg_ename = realloc(lg_ename, lg_ecap * sizeof(cstr));
    }
    lg_efrom[lg_ecount] = from_i;
    lg_eto  [lg_ecount] = t;
    lg_ekind[lg_ecount] = kind;
    lg_ename[lg_ecount] = name;
    lg_ecount++;
}
static void lg_link_k(Au target_data, num from_i, u8 kind) {
    lg_link_k2(target_data, from_i, kind, null);
}
static void lg_link(Au target_data, num from_i) {
    lg_link_k2(target_data, from_i, 0, null);
}

static bool lg_vector_managed(vector a);
static i64  lg_vector_stride(vector a);

// AU_LEAKS_TYPE is one type name or a comma list of them
static bool leaks_type_wanted(cstr want, cstr ident) {
    size_t n = strlen(ident);
    for (cstr p = want; p && *p; ) {
        cstr e = strchr(p, ',');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == n && strncmp(p, ident, n) == 0) return true;
        p = e ? e + 1 : null;
    }
    return false;
}

AU_EXPORT none au_leak_report(void) {
    // AU_LEAKS_EACH: a report per call (every reload), not once
    static bool reported;
    if ((reported && !getenv("AU_LEAKS_EACH")) || !leaks_top) return;
    reported = true;
    printf("--dbg181: alloc=%d hold=%d drop=%d free=%d hm=%d dm=%d "
           "hold_unmanaged=%d drop_unmanaged=%d str-adds-after-last-drain=%d\n",
        dbg181[0], dbg181[1], dbg181[2], dbg181[3], dbg181[4], dbg181[5],
        dbg181[6], dbg181[7], dbg_add_since_drain);
    if (!leak_live) {
        printf("--leaks: no Au objects alive at exit\n");
        return;
    }
    // hold the set lock through aggregation: a concurrent teardown frees
    // headers mid-walk otherwise (Au_free blocks in leak_remove while we
    // read). bounded acquire — a signal can land mid-insert on this thread
    bool locked = leak_try_acquire(50000000);
    num max  = leak_live;
    num n    = 0;
    Au* live = calloc(max, sizeof(Au));
    for (num i = 0; i < leak_cap && n < max; i++)
        if (leak_set[i].p && leak_set[i].p->au) {
            // a type in an unloaded image: its descriptor is gone
            Dl_info di;
            Au h = leak_set[i].p;
            if (!dladdr((void*)h->au, &di)) continue;
            // Vector elements can come from an unloaded module.
            if (inherits((Au_t)h->au, typeid(vector)) &&
                !dladdr((void*)vector_elem_type((vector)&h[1]), &di))
                continue;
            // made by code in an unloaded image: its file name went with it
            if (leak_set[i].p->source && !dladdr((void*)leak_set[i].p->source, &di))
                leak_set[i].p->source = null;
            live[n++] = leak_set[i].p;
        }
    qsort(live, n, sizeof(Au), leak_live_cmp);

    leak_origin* origins = calloc(n, sizeof(leak_origin));
    num on = 0, total_bytes = 0;
    for (num i = 0; i < n; i++) {
        Au   h     = live[i];
        Au_t type  = (Au_t)h->au;
        // a vector's elements are inline at their own stride
        num  bytes = sizeof(struct _Au) + (inherits(type, typeid(vector))
            ? ((type->typesize + 15) & ~15) + lg_vector_stride((vector)&h[1]) * h->alloc
            : type->typesize * h->alloc);
        total_bytes += bytes;
        num held = h->refs > 0 ? 1 : 0;
        num pin  = 0;
        num und  = (h->refs <= 0 && h->managed > 1) ? 1 : 0;
        leak_origin* o = on ? &origins[on - 1] : null;
        bool same = o && strcmp(o->type->ident, type->ident) == 0 &&
            o->line == h->line &&
            ((o->source == h->source) ||
             (o->source && h->source && strcmp(o->source, h->source) == 0));
        if (same) {
            o->count++;
            o->bytes += bytes;
            o->held  += held;
            o->pinned    += pin;
            o->undrained += und;
        } else
            origins[on++] = (leak_origin){ type, h->source, h->line, 1, bytes, held, pin, und };
    }
    qsort(origins, on, sizeof(leak_origin), leak_origin_cmp);
    // AU_LEAKS_TYPE=<ident>: that type's origins first, so its holder
    // chain prints whatever its count
    cstr want = getenv("AU_LEAKS_TYPE");
    cstr wline = getenv("AU_LEAKS_LINE");   // with the type: that init line only
    if (want) {
        num w = 0;
        for (num i = 0; i < on; i++)
            if (origins[i].type && origins[i].type->ident &&
                leaks_type_wanted(want, origins[i].type->ident) &&
                (!wline || origins[i].line == atoi(wline))) {
                leak_origin t = origins[i]; origins[i] = origins[w]; origins[w++] = t;
            }
    }

    num top = leaks_top < on ? leaks_top : on;
    printf("--leaks: %lld Au objects alive at exit (%lld KB) from %lld init origins; top %lld:\n",
        (i64)n, (i64)(total_bytes / 1024), (i64)on, (i64)top);
    printf("   count        held      pinned   undrained       bytes  type              init origin\n");
    for (num i = 0; i < top; i++) {
        leak_origin* o = &origins[i];
        printf("%8lld  %10lld  %10lld  %10lld  %10lld  %-16s  %s:%d\n",
            (i64)o->count, (i64)o->held, (i64)o->pinned, (i64)o->undrained,
            (i64)o->bytes, o->type->ident,
            o->source ? o->source : "(no source)", (int)o->line);
    }
    // ---- holder graph -------------------------------------------------
    // every live object's outgoing refs (members + collection contents) are
    // walked to build a reverse index: for each leak, WHO still points at it.
    // an object with no live holder is a ROOT — its refcount outlives every
    // reference to it, i.e. an unbalanced hold. runs only here, at exit.
    num*  holder = calloc(n, sizeof(num));   // index of a referrer, or -1
    for (num i = 0; i < n; i++) holder[i] = -1;

    // pointer -> live index, via the same open-addressed hash as leak_set
    num  imask = 1;
    while (imask < n * 2) imask <<= 1;
    Au*  ikeys = calloc(imask, sizeof(Au));
    num* ivals = calloc(imask, sizeof(num));
    imask -= 1;
    for (num i = 0; i < n; i++) {
        num s = leak_hash(live[i]) & imask;
        while (ikeys[s]) s = (s + 1) & imask;
        ikeys[s] = live[i];
        ivals[s] = i;
    }
    lg_keys = ikeys; lg_vals = ivals; lg_mask = imask; lg_holder = holder;
    for (num i = 0; i < n; i++) {
        Au   h    = live[i];
        Au   data = (Au)&h[1];
        Au_t t    = (Au_t)h->au;
        for (Au_t w = t; w && w != typeid(Au); w = w->context) {
            for (num m = 0; m < w->members.count; m++) {
                Au_t mem = (Au_t)w->members.origin[m];
                if (mem->member_type != AU_MEMBER_VAR || mem->is_static) continue;
                if (mem->is_override || mem->is_elaborate) continue;
                if (!mem->type || is_inlay(mem) || !mem->type->is_class) continue;
                // ownership edges only: weak/context point upward, never own
                if (mem->meta.a == typeid(weak) || mem->is_context) continue;
                // manual slots own via explicit hold; tag the edge kind
                lg_link_k2(*(Au*)((u8*)data + mem->offset), i,
                    (mem->traits & AU_TRAIT_UNMANAGED) ? 1 : 0,
                    (cstr)mem->ident);
            }
            if (w->context == w) break;
        }
        if (inherits(t, typeid(array))) {
            array ar = (array)data;
            if (!ar->unmanaged)
                for (num k = 0; k < ar->count; k++) lg_link(ar->origin[k], i);
        }
        // a vec of objects holds each element, the same as an array does
        if (inherits(t, typeid(vector)) && lg_vector_managed((vector)data)) {
            vector vc = (vector)data;
            for (num k = 0; k < vc->count; k++) lg_link(vc->origin[k], i);
        }
        if (inherits(t, typeid(list)) || inherits(t, typeid(map))) {
            list ls = (list)data;
            if (!ls->unmanaged)
                for (item it = ls->first; it; it = it->next) {
                    lg_link((Au)it, i);
                    lg_link(it->key, i);
                    lg_link(it->value, i);
                }
        }
        // a map holds each entry TWICE — the hash item and the fifo item —
        // and drops both on removal. count both or every map value reads
        // as short one reference
        if (inherits(t, typeid(map))) {
            map mp = (map)data;
            if (!mp->unmanaged && mp->hlist)
                for (num b = 0; b < mp->hsize; b++)
                    for (item it = ((item*)mp->hlist)[b]; it; it = it->next) {
                        lg_link((Au)it, i);
                        lg_link(it->key, i);
                        lg_link(it->value, i);
                    }
        }
    }

    printf("--leaks holders: who still points at each leak (top %lld):\n", (i64)top);
    // AU_LEAKS_LINE: every object at the filtered origin, not one example
    int each_max = getenv("AU_LEAKS_LINE") ? 16 : 1;
    for (num i = 0; i < top; i++) {
        leak_origin* o = &origins[i];
      int shown = 0;
      for (num start = 0; start < n && shown < each_max; ) {
        num rep = -1;
        for (num k = start; k < n && rep < 0; k++)
            if ((Au_t)live[k]->au == o->type && live[k]->line == o->line)
                rep = k;
        if (rep < 0) break;
        start = rep + 1; shown++;
        // walk up, listing EVERY live reference at each level. a level whose
        // refs exceed its referrer count carries phantom holds — refs nothing
        // in the heap accounts for, i.e. the actual leak
        num cur = rep, depth = 0, prev_cur = -1;
        while (depth < 24) {
            Au   hh = live[cur];
            num  nref = 0;
            for (num e = 0; e < lg_ecount; e++)
                if (lg_eto[e] == cur && !lg_ekind[e]) nref++;
            cstr via = null;
            if (prev_cur >= 0)
                for (num e = 0; e < lg_ecount && !via; e++)
                    if (lg_efrom[e] == cur && lg_eto[e] == prev_cur)
                        via = lg_ename[e];
            printf("  %s%-14s refs=%d refs-found=%lld%s  %s:%d %p%s%s\n",
                depth ? "  held by " : "", ((Au_t)hh->au)->ident,
                (int)hh->refs, (i64)nref,
                (i64)hh->refs > nref ? "  <-- PHANTOM" : "",
                hh->source ? hh->source : "?", hh->line, hh->data,
                via ? " via ." : "", via ? via : "");
            // name the unbalanced hold: its call site was recorded at hold time
            if ((i64)hh->refs > nref) {
                leak_ent* le = leak_find(hh);
                for (int q = 0; le && q < le->nsite; q++) {
                    printf("          unbalanced hold:");
                    for (int fr = 0; fr < 2; fr++) {
                        Dl_info di;
                        void* pc = le->site[q][fr];
                        if (!pc) continue;
                        if (dladdr(pc, &di) && di.dli_sname)
                            printf(" %s+0x%lx <-", di.dli_sname,
                                (unsigned long)((char*)pc - (char*)di.dli_saddr));
                        else if (dladdr(pc, &di) && di.dli_fname)
                            printf(" %s+0x%lx <-", di.dli_fname,
                                (unsigned long)((char*)pc - (char*)di.dli_fbase));
                        else
                            printf(" %p <-", pc);
                    }
                    printf("\n");
                }
                // raw scan: live objects containing this pointer anywhere
                void* tgt = hh->data;
                int bs = 0;
                for (num k = 0; k < n && bs < 4; k++) {
                    if (k == cur) continue;
                    Au ok2 = live[k];
                    Au_t ot = (Au_t)ok2->au;
                    if (!ot || !ot->typesize) continue;
                    if (ok2->data != (none*)&ok2[1]) continue;
                    // a collection's count is its buffer's, not this block's
                    if (inherits(ot, typeid(collective))) continue;
                    num words = (ot->typesize *
                        (ok2->count ? ok2->count : 1)) / (num)sizeof(void*);
                    void** dw = (void**)ok2->data;
                    for (num wi = 0; wi < words; wi++)
                        if (dw[wi] == tgt) {
                            printf("          raw-scan: %s %s:%d word[%lld]\n",
                                ot->ident, ok2->source ? ok2->source : "?",
                                ok2->line, (i64)wi);
                            bs++;
                            break;
                        }
                }
                if (!bs) printf("          raw-scan: not in any live object\n");
            }
            for (num e = 0, shown = 0; e < lg_ecount && shown < 4; e++)
                if (lg_eto[e] == cur && lg_efrom[e] != holder[cur]) {
                    Au oh = live[lg_efrom[e]];
                    printf("          also held by %-12s %s:%d%s\n",
                        ((Au_t)oh->au)->ident,
                        oh->source ? oh->source : "?", oh->line,
                        lg_ekind[e] ? " (manual)" : "");
                    shown++;
                }
            if (holder[cur] < 0) {
                if (hh->refs <= 0)
                    printf("      pool orphan — never held; af pool never drained (worker thread?)\n");
                else
                    printf("      ROOT — no live object points at this\n");
                break;
            }
            prev_cur = cur;
            cur = holder[cur];
            depth++;
        }
      }
    }
    free(ikeys); free(ivals); free(holder);
    free(lg_efrom); free(lg_eto);
    lg_efrom = null; lg_eto = null; lg_ecount = 0; lg_ecap = 0;

    free(live);
    free(origins);
    if (locked) leak_release();
    fflush(stdout);
}

static void (*leak_prev_int) (int);
static void (*leak_prev_term)(int);

static volatile sig_atomic_t quit_flag = 0;

AU_EXPORT bool quit_requested() { return quit_flag != 0; }
AU_EXPORT none quit_request()   { quit_flag = 1; }

AU_EXPORT none leak_report() { au_leak_report(); fflush(stdout); }

static void leak_signal(int sig) {
    // first ctrl-c: request an orderly quit — the app loop exits, the
    // graph tears down, and the exit report shows only true leaks.
    // a second ctrl-c (or TERM) reports immediately and dies.
    if (sig == SIGINT && !quit_flag) {
        quit_flag = 1;
        return;
    }
    au_leak_report();
    void (*prev)(int) = sig == SIGINT ? leak_prev_int : leak_prev_term;
    if (prev && prev != SIG_DFL && prev != SIG_IGN)
        prev(sig);
    else {
        signal(sig, SIG_DFL);
        raise(sig);
    }
}

AU_EXPORT Au alloc_instance(Au_t type, sz n_bytes, bool managed) {
    Au a = null;
    //af && n_bytes == recycle_size;

    #ifndef NDEBUG
    __atomic_fetch_add(&type->global_count, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&total_objects, 1, __ATOMIC_RELAXED);
    #endif

    a = calloc(1, n_bytes);
    if (leaks_top) leak_insert(a);
    a->refs = 0;
    a->managed = 0;
    if (managed) {
        if (af_count >= af_size) af_grow();
        a->managed = af_count;
        af[af_count++] = a;
    }
    return a;
}

AU_EXPORT none Au_free(Au a);

// one hold given up without a free: an object nothing holds rejoins
// this thread's pool, and the next drain frees it unless it is held
AU_EXPORT Au au_release(Au o) {
    if (!o) return o;
    Au info = header(o);
    if (!info->managed) return o;
    i32 n = __atomic_sub_fetch(&info->refs, 1, __ATOMIC_SEQ_CST);
    if (au_leaks()) leak_site_pop(info);
    if (n <= 0 && info->managed == 1) {
        if (af_count >= af_size) af_grow();
        info->managed = af_count;
        af[af_count++] = info;
    }
    return o;
}

// where a drain stops: what entered the pool before it stays (code
// that drains, run inside a caller that holds pooled objects)
static __thread i32 af_floor = 2;

AU_EXPORT i32 auto_floor(i32 floor) {
    i32 was = af_floor;
    af_floor = floor < 2 ? 2 : floor;
    return was;
}

// drain this thread's pool: every unreferenced object in it is freed
AU_EXPORT none auto_free(void) {
    dbg_add_since_drain = 0;
    // AU_TRACE_FREE names each type as the pool releases it, in the
    // order it goes, so a dependent freed after its owner is visible
    static int tf = -1;
    if (tf < 0) tf = getenv("AU_TRACE_FREE") ? 1 : 0;
    // only managed objects go into af
    for (num i = af_floor; i < af_count; i++) {
        Au a = af[i];
        // only the lifetimes under investigation: a full trace is
        // millions of lines and changes the timing it is measuring
        if (tf && a && a->au && a->au->ident &&
            (strstr(a->au->ident, "Render") ||
             strstr(a->au->ident, "Window") ||
             strstr(a->au->ident, "Display") ||
             strstr(a->au->ident, "vk_context")))
            fprintf(stderr, "free[%d] %s refs=%d\n",
                (int)i, a->au->ident, (int)a->refs), fflush(stderr);
        if (a && a->refs == 0)
            Au_free(&a[1]);
        else if (a)
            a->managed = 1; // says i am not in the list, but managed
    }
    af_count = af_floor;
}

// the pool's current end, for auto_free_to
AU_EXPORT i32 auto_mark(void) {
    return af_count;
}

// drain only what entered the pool after the mark
AU_EXPORT none auto_free_to(i32 mark) {
    if (mark < af_floor) mark = af_floor;
    for (num i = mark; i < af_count; i++) {
        Au a = af[i];
        if (a && a->refs == 0)
            Au_free(&a[1]);
        else if (a)
            a->managed = 1;
    }
    if (af_count > mark) af_count = mark;
}

// a forked child: the parent's pool is not ours to free
AU_EXPORT void auto_forget(void) {
    af_count = 2;
}

AU_EXPORT Au alloc_dbg(Au_t type, num count, symbol source, i32 line, i32 sequence) {
    sz map_sz = sizeof(map);
    sz _sz   = sizeof(struct _Au);
    Au a = alloc_instance(type, _sz + (type->typesize << 1) * count, true);
    a->au       = (Au_f*)type;
    a->data       = &a[1];
    if (type->is_class) *(void**)a->data = (void*)type;
    a->count      = count;
    a->alloc      = count;
    a->source     = (cstr)source;
    a->line       = line;
    a->sequence   = sequence;
    if (!type->is_au_native && !source) {
        printf("warning: no source binding for allocation %s:%i\n", a->source, a->line);
        exit(0);
    }
    return a->data; /// return fields (Au)
}


static ARef  tracing = null;
static int   tracing_count = 0;



AU_EXPORT void alloc_trace() {
    tracing = calloc(1024 * 100, sizeof(ARef));
    tracing_count = 0;
}


AU_EXPORT int get_total_objects(Au_t type) {
    if (type) {
        return type->global_count;
    }
    return total_objects;
}

AU_EXPORT void alloc_validate() {
    for (int i = 0; i < tracing_count; i++) {
        Au obj  = tracing[i];
        if (!obj) continue;
        Au info = head(obj);

        printf("target-remains:%llx, refs:%i, source:%s:%i managed:%i\n",
            (unsigned long long)(uintptr_t)obj, (int)info->refs, info->source, (int)info->line, info->managed);
    }
}

static i64 vector_elem_stride(Au_t et);
static u8* vector_inline(vector a);
Au alloc(Au_t type, num count, shape shape_data, Au_t meta_a, Au meta_b, symbol source, i32 line, i32 seq) {
    sz map_sz = sizeof(map);
    sz _sz   = sizeof(struct _Au);

    sz alloc_count = shape_data ? shape_total(shape_data) : (count ? count : 1);
    // a vector's elements live inline after its struct: one allocation
    Au_t velem = (meta_a && inherits(type, typeid(vector))) ? meta_a : null;
    sz n_bytes = velem
        ? _sz + ((type->typesize + 15) & ~15) + vector_elem_stride(velem) * alloc_count
        : _sz + type->typesize * alloc_count;
    if (n_bytes == _sz)
        printf("alloc: WARNING typesize=0 type=%s _sz=%lld\n", type->ident, (long long)_sz);
    Au a = alloc_instance(type, n_bytes, true);

    a->au       = (Au_f*)type;
    a->data       = &a[1];
    if (type->is_class) *(void**)a->data = (void*)type;
    a->count      = alloc_count;
    a->alloc      = alloc_count;
    a->data_shape = hold(shape_data);
    a->source     = (cstr)source;
    a->line       = line;
    a->sequence   = seq;
    DBG181(a, 0);
    if (au_leaks() && line == 5446 && source && strstr((cstr)source, "Au.c")) {
        static int dbg_tid_prints;
        if (dbg_tid_prints++ < 4) {
            char nm[32] = { 0 };
            pthread_getname_np(pthread_self(), nm, sizeof(nm));
            printf("--dbg 5438-thread: %s\n", nm);
        }
    }

    if (!type->is_au_native && !source) {
        printf("warning: no source binding for allocation of type %s\n", type->ident);
        exit(0);
    }

    if (meta_a) a->meta_a = meta_a;
    if (meta_b) a->meta_b = meta_b;
    if (tracing)
        tracing[tracing_count++] = a->data;

    return a->data;
}

Au alloc_new(Au_t type, num count, shape shape_data, Au_t meta_a, Au meta_b,
             symbol source, i32 line, i32 seq) {
    return alloc(type, count, shape_data, meta_a, meta_b, source, line, seq);
}

// binding stamp: '<holder>:<bind>' names this object in au_log
Au alloc_object(Au_t type, num count, shape shape_data, Au_t meta_a, Au meta_b,
                symbol source, i32 line, i32 seq, symbol bind, Au_t holder) {
    Au a  = alloc(type, count, shape_data, meta_a, meta_b, source, line, seq);
    Au hd = header(a);
    hd->bind   = (cstr)bind;   // emitted const: lives with the module
    hd->holder = holder;
    return a;
}

static char au_log_buf[1024];
AU_EXPORT symbol au_log_last(void) { return au_log_buf; }

// the binding stamp ('Holder:ident') prefixes every message
AU_EXPORT none Au_log(Au a, symbol msg) {
    Au hd = a ? header(a) : null;
    char stamp[128];
    if (hd && hd->bind && hd->holder && hd->holder->ident)
        snprintf(stamp, sizeof(stamp), "[%s:%s]", hd->holder->ident, hd->bind);
    else if (a)
        snprintf(stamp, sizeof(stamp), "[%s]", isa(a)->ident ? isa(a)->ident : "?");
    else
        stamp[0] = 0;
    // the stamp column is 16 wide so messages line up
    snprintf(au_log_buf, sizeof(au_log_buf), "%-16s%s", stamp, msg);
    puts(au_log_buf);
}

// managed, but NOT pooled. managed==1 is the state the header comment already
// names: out of the af vector, still refcounted. an object born at refs==0 is
// pool garbage, and auto_free frees it with Au_free -- not a drop -- so
// anything the pool must never reap has to allocate this way
Au alloc_new_np(Au_t type, num count, shape shape_data, Au_t meta_a, Au meta_b,
                symbol source, i32 line, i32 seq) {
    Au a  = alloc(type, count, shape_data, meta_a, meta_b, source, line, seq);
    Au hd = header(a);
    if (hd->managed > 1 && hd->managed < af_size && af[hd->managed] == hd)
        af[hd->managed] = null;
    hd->managed = 1;
    return a;
}


// N-slot reference holder — the held type's dealloc chain does NOT apply to
// the holder's raw buffer; slots are user-managed refs.
#define AU_IF_HOLDER 0x02

Au alloc_vector(Au_t type, num count, shape shape_data, Au_t meta_a, Au meta_b,
                symbol source, i32 line, i32 seq) {
    Au a  = alloc(type, count, shape_data, meta_a, meta_b, source, line, seq);
    Au hd = header(a);
    hd->iflags  |= AU_IF_HOLDER;
    return a;
}

AU_EXPORT Au alloc2(Au_t type, Au_t scalar, shape s, symbol source, i32 line, i32 seq) {
    i64 _sz      = sizeof(struct _Au);
    i64 count     = shape_total(s);
    Au a      = alloc_instance(type,
        _sz + scalar->typesize * count, true);
    a->scalar     = scalar;
    a->au       = (Au_f*)type;
    a->data       = &a[1];
    a->data_shape = hold(s);
    a->count      = count;
    a->alloc      = count;
    a->source     = (cstr)source;
    a->line       = line;
    a->sequence   = seq;
    return a->data;
}

AU_EXPORT Au new_object(Au_t type, Au_t meta_a, Au meta_b, bool call_init, symbol source, i32 line, i32 seq) {
    Au a = alloc_new(type, 1, null, meta_a, meta_b, source, line, seq);
    if (call_init)
        Au_initialize(a);
    return a;
}

// the address and its type info; method_call dispatches on them directly
ffi_method_t* method_with_address(handle address, Au_t rtype, micro* args, Au_t method_owner) {
    const num max_args = 16;
    (void)method_owner;
    ffi_method_t* method = calloc(1, sizeof(ffi_method_t));
    method->atypes   = args;
    method->rtype    = rtype;
    method->address  = address;
    assert(args->count <= max_args, "adjust arg maxima");
    return method;
}

__attribute__((no_sanitize("address"))) 
AU_EXPORT Au method_call(Au_t m, array args) {
    if (!m->ffi) m->ffi = method_with_address(m->value, m->type, (micro*)&m->args, m->context);
    ffi_method_t* a = m->ffi;
    const num max_args = 64;
    none* arg_values[max_args];
    Au    arg_data[max_args];

    memset(arg_values, 0, sizeof(arg_values));
    memset(arg_data,   0, sizeof(arg_data));
    
    // populate provided args, create default objects for any missing
    for (num i = 0; i < a->atypes->count; i++) {
        Au_t arg_type = au_arg_type((Au)a->atypes->origin[i]);
        assert(arg_type->typesize > 0 || (arg_type->traits & (AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM | AU_TRAIT_ABSTRACT | AU_TRAIT_CLASS)), "arg type %s has zero typesize", arg_type->ident);
        if (args && i < args->count) {
            arg_values[i] = (arg_type->traits & (AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM)) ?
                (none*)args->origin[i] : (none*)&args->origin[i];
        } else {
            arg_data[i] = alloc(arg_type, 1, null, null, null, __FILE__, __LINE__, 0);
            arg_values[i] = (arg_type->traits & (AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM)) ?
                (none*)arg_data[i] : (none*)&arg_data[i];
        }
    }
#ifndef _WIN32
    // System V and AAPCS64 fill integer and float registers apart, in
    // order: one pointer typed (six integers, eight doubles) reaches
    // any method whose integers fit six and floats fit eight
#if defined(__aarch64__)
    const int int_regs = 8;
#else
    const int int_regs = 6;
#endif
    // past the registers each argument takes the next stack slot
    i64 iv[8];
    f64 fv[8];
    i64 sv[10];
    memset(iv, 0, sizeof(iv));
    memset(fv, 0, sizeof(fv));
    memset(sv, 0, sizeof(sv));
    int ni = 0, nf = 0, ns = 0;
    for (num i = 0; i < a->atypes->count; i++) {
        Au_t at   = au_arg_type((Au)a->atypes->origin[i]);
        bool prim = (at->traits & (AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM)) != 0;
        none* data = arg_values[i];
        if (prim && (at == typeid(f64) || at == typeid(f32))) {
            f64* slot = nf < 8 ? &fv[nf++] : (f64*)&sv[ns++];
            assert(ns <= 10, "method_call takes up to 10 stack arguments");
            if (data && at == typeid(f64)) *slot = *(f64*)data;
            else if (data) memcpy(slot, data, sizeof(f32));
            continue;
        }
        i64* slot = ni < int_regs ? &iv[ni++] : &sv[ns++];
        assert(ns <= 10, "method_call takes up to 10 stack arguments");
        if (prim) {
            i64 v = 0;
            if (data) {
                if (at == typeid(i8))       v = *(i8*)data;
                else if (at == typeid(i16)) v = *(i16*)data;
                else if (at == typeid(i32)) v = *(i32*)data;
                else memcpy(&v, data, at->typesize < 8 ? at->typesize : 8);
            }
            *slot = v;
        } else
            *slot = data ? (i64)*(none**)data : 0;
    }
    #if defined(__aarch64__)
    #define AU_CALL_IREGS iv[0], iv[1], iv[2], iv[3], iv[4], iv[5], \
        iv[6], iv[7]
    #define AU_CALL_ISIG i64, i64, i64, i64, i64, i64, i64, i64
    #else
    #define AU_CALL_IREGS iv[0], iv[1], iv[2], iv[3], iv[4], iv[5]
    #define AU_CALL_ISIG i64, i64, i64, i64, i64, i64
    #endif
    #define AU_CALL_ARGS AU_CALL_IREGS, \
        fv[0], fv[1], fv[2], fv[3], fv[4], fv[5], fv[6], fv[7], \
        sv[0], sv[1], sv[2], sv[3], sv[4], sv[5], sv[6], sv[7], \
        sv[8], sv[9]
    #define AU_CALL_SIG AU_CALL_ISIG, \
        f64, f64, f64, f64, f64, f64, f64, f64, \
        i64, i64, i64, i64, i64, i64, i64, i64, i64, i64
    if (a->rtype->traits & AU_TRAIT_PRIMITIVE) {
        none* result[8];
        memset(result, 0, sizeof(result));
        if (a->rtype == typeid(f32)) {
            f32 r = ((f32 (*)(AU_CALL_SIG))a->address)(AU_CALL_ARGS);
            memcpy(result, &r, sizeof(r));
        } else if (a->rtype == typeid(f64)) {
            f64 r = ((f64 (*)(AU_CALL_SIG))a->address)(AU_CALL_ARGS);
            memcpy(result, &r, sizeof(r));
        } else {
            i64 r = ((i64 (*)(AU_CALL_SIG))a->address)(AU_CALL_ARGS);
            memcpy(result, &r, sizeof(r));
        }
        return primitive(a->rtype, result);
    }
    if (a->rtype->traits & AU_TRAIT_ENUM) {
        verify(a->rtype->src == typeid(i32), "i32 enums supported");
        i32 r  = ((i32 (*)(AU_CALL_SIG))a->address)(AU_CALL_ARGS);
        Au  res = alloc(a->rtype, 1, null, null, null, __FILE__, __LINE__, 0);
        *((i32*)res) = r;
        return res;
    }
    return ((Au (*)(AU_CALL_SIG))a->address)(AU_CALL_ARGS);
    #undef AU_CALL_ARGS
    #undef AU_CALL_SIG
    #undef AU_CALL_IREGS
    #undef AU_CALL_ISIG
#else
    // the address is called directly -- no libffi. x64 is caller-cleanup in
    // both ABIs, so a longer argument list than the callee declares cannot
    // corrupt the stack. arg_values holds &object for an object arg and the
    // object itself for a primitive, so only the former is dereferenced
    assert(a->atypes->count <= 8, "method_call takes up to 8 arguments");
    none* v[8];
    memset(v, 0, sizeof(v));
    for (num i = 0; i < a->atypes->count; i++) {
        Au_t at   = au_arg_type((Au)a->atypes->origin[i]);
        bool prim = (at->traits & (AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM)) != 0;
        v[i] = (prim || !arg_values[i]) ? null : *(none**)arg_values[i];
    }

    // primitive and enum returns come back in rax/xmm0; read the register the
    // return type names by calling through a matching pointer type
    if (a->rtype->traits & AU_TRAIT_PRIMITIVE) {
        none* result[8];
        memset(result, 0, sizeof(result));
        if (a->rtype == typeid(f32)) {
            typedef f32 (*fn_f32)(none*, none*, none*, none*, none*, none*, none*, none*);
            f32 r = ((fn_f32)a->address)(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
            memcpy(result, &r, sizeof(r));
        } else if (a->rtype == typeid(f64)) {
            typedef f64 (*fn_f64)(none*, none*, none*, none*, none*, none*, none*, none*);
            f64 r = ((fn_f64)a->address)(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
            memcpy(result, &r, sizeof(r));
        } else {
            typedef i64 (*fn_i64)(none*, none*, none*, none*, none*, none*, none*, none*);
            i64 r = ((fn_i64)a->address)(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
            memcpy(result, &r, sizeof(r));
        }
        return primitive(a->rtype, result);
    }
    if (a->rtype->traits & AU_TRAIT_ENUM) {
        typedef i32 (*fn_i32)(none*, none*, none*, none*, none*, none*, none*, none*);
        verify(a->rtype->src == typeid(i32), "i32 enums supported");
        i32 r  = ((fn_i32)a->address)(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
        Au  res = alloc(a->rtype, 1, null, null, null, __FILE__, __LINE__, 0);
        *((i32*)res) = r;
        return res;
    }
    typedef Au (*fn_obj)(none*, none*, none*, none*, none*, none*, none*, none*);
    return ((fn_obj)a->address)(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
#endif
}

/// a's method by name, its arguments from words (space apart, each
/// converted to its parameter's type; a last string takes the rest
/// of the line); 1 called, 0 no such method, -1 too few words
AU_EXPORT int Au_call_words(Au a, symbol name, cstr words) {
    if (!a || !name) return 0;
    Au_t type = isa(a);
    if (!type || type->is_struct) return 0;
    Au_t cf = find_member(type, (cstr)name, AU_MEMBER_FUNC, 0, true);
    if (!cf || !cf->value) return 0;
    array args = new(array, alloc, cf->args.count + 1);
    push(args, a);
    cstr at = words ? words : "";
    for (num i = 1; i < cf->args.count; i++) {
        Au_t pt = au_arg_type((Au)cf->args.origin[i]);
        while (*at == ' ') at++;
        if (!*at) return -1;
        bool rest = i == cf->args.count - 1 && pt == typeid(string);
        cstr end = rest ? at + strlen(at) : strchr(at, ' ');
        if (!end) end = at + strlen(at);
        string w = string(chars, at, ref_length, (i32)(end - at));
        push(args, convert(pt, (Au)w));
        at = end;
    }
    method_call(cf, args);
    return 1;
}

/// this calls type methods
AU_EXPORT Au method(Au_t type, cstr method_name, array args) {
    Au_t mem = find_member(type, method_name, AU_MEMBER_FUNC, 0, false);
    assert(mem->ffi, "method not set");
    Au res = method_call(mem, args);
    return res;
}

AU_EXPORT i64 au_int_of(Au v);

/// a boxed number by its own type (no schema entry: the compiler
/// calls these by name, so Au's method table keeps its layout) (an enum by its value, a string
/// read as a number); null is 0
AU_EXPORT f64 au_real_of(Au v) {
    if (!v) return 0;
    Au_t t = isa(v);
    if (t == typeid(f64)) return *(f64*)v;
    if (t == typeid(f32)) return *(f32*)v;
    if (t == typeid(string)) return atof(((string)v)->chars);
    return (f64)au_int_of(v);
}

AU_EXPORT i64 au_int_of(Au v) {
    if (!v) return 0;
    Au_t t = isa(v);
    if (t == typeid(f64)) return (i64)*(f64*)v;
    if (t == typeid(f32)) return (i64)*(f32*)v;
    if (t == typeid(i64) || t == typeid(u64) || t == typeid(num) ||
        t == typeid(sz)) return *(i64*)v;
    if (t == typeid(i32)) return *(i32*)v;
    if (t == typeid(u32)) return *(u32*)v;
    if (t == typeid(i16)) return *(i16*)v;
    if (t == typeid(u16)) return *(u16*)v;
    if (t == typeid(i8))  return *(i8*)v;
    if (t == typeid(u8))  return *(u8*)v;
    if (t == typeid(bool)) return *(bool*)v ? 1 : 0;
    if (t && (t->traits & AU_TRAIT_ENUM)) return *(i32*)v;
    if (t == typeid(string)) return atoll(((string)v)->chars);
    return 0;
}

AU_EXPORT Au convert(Au_t type, Au input) {
    Au info = head(input);
    if (type == isa(input))
        return input;
    return construct_with(type, input, null);
}

AU_EXPORT Au method_vargs(Au a, Au_t mem, int n_args, ...) {
    assert(mem->ffi, "method not set");
    ffi_method_t* m = mem->ffi;
    va_list  vargs;
    va_start(vargs, n_args);
    array args = new(array, alloc, n_args + 1);
    push(args, a);
    for (int i = 0; i < n_args; i++) {
        Au arg = va_arg(vargs, Au);
        push(args, arg);
    }
    va_end(vargs);
    Au res = method_call(mem, args);
    return res;
}


int fault_level;

static __attribute__((constructor)) bool Aglobal_AF();

AU_EXPORT string Au_cast_string(Au a);
AU_EXPORT string numeric_cast_string(numeric a);

AU_EXPORT none member_override(Au_t type, Au_t type_mem, AFlag f) {
    Au_t base = type->context;

    while (base) {
        for (num i = 0; i < base->members.count; i++) {
            Au_t m = (Au_t)base->members.origin[i];
            if (m->member_type == f && strcmp(m->ident, type_mem->ident) == 0) {
                type_mem->offset        = m->offset; // todo: better idea to use src on type_mem
                for (int ar = 0; ar < m->args.count; ar++) {
                    Au_t arg = (Au_t)m->args.origin[ar];
                    verify(arg->member_type == AU_MEMBER_VAR, "unexpected member_type on arg");
                    def_arg(type_mem, arg->ident, arg->src, 0);
                }
                //type_mem->args          = m->args;
                type_mem->src           = m->type;
                type_mem->member_type   = m->member_type;// | AU_MEMBER_OVERRIDE;
                type_mem->is_override   = 1;
                type_mem->member_index         = m->member_index;

                verify(m->member_index, "method %s.%s cannot be overridden\n", base->ident, m->ident);

                verify(m->value, "method pointer not set on source yet (%s.%s); cannot override\n",
                    base->ident, m->ident);
                 
                struct _string*(*base_method)(Au) = (void*)((ARef)&base->ft.__none__)[m->member_index];
                struct _string*(*ptr_method)(Au) = (void*)m->value;
                verify((void*)base_method == (void*)m->value, "method not stored in base table correctly");
                return;
            }
        }
        if (base == typeid(Au)) break;
        base = base->context;
    }

    fprintf(stderr, "override could not find member %s from type %s\n", type_mem->ident, type->ident);

    base = type->context;
    while (base) {
        for (num i = 0; i < base->members.count; i++) {
            Au_t m = (Au_t)base->members.origin[i];
            //printf("existing member on type %s = %p\n", base->ident, m);
            if (m->ident && strcmp(m->ident, type_mem->ident) == 0) {
                type_mem->offset = m->offset; // todo: better idea to use src on type_mem
                type_mem->args   = m->args;
                type_mem->src    = m->type;
                type_mem->member_type = m->member_type;// | AU_MEMBER_OVERRIDE;
                ARef ptr_find = (ARef)m->value;
                verify(m->member_index, "method %s.%s cannot be overridden\n", base->ident, m->ident);
                verify(m->value, "method pointer not set on source yet (%s.%s); cannot override\n",
                    base->ident, m->ident);
                ((ARef)&type->ft)[m->member_index] = (Au)m->value;
                return;
            }
        }
        if (base == typeid(Au)) break;
        base = base->context;
    }
}

AU_EXPORT path path_share_path();
AU_EXPORT path path_cwd();
static path startup_cwd_ = null;   // the cwd we launched in, before cd to share
AU_EXPORT none engage(cstrs argv) {
    Au_t f32_type = typeid(f32);
    if (started) return;

    int argc    = 0;
    if (argv) while (argv[argc]) argc++;
    started     = true;
    fault_level = level_err;
    log_funcs   = hold(map(hsize, 32, unmanaged, true));

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--leaks") == 0) {
            leaks_top = 20;
            if (argv[i + 1] && argv[i + 1][0] >= '1' && argv[i + 1][0] <= '9')
                leaks_top = atoi(argv[i + 1]);
            atexit(au_leak_report);
            leak_prev_int  = signal(SIGINT,  leak_signal);
            leak_prev_term = signal(SIGTERM, leak_signal);
            break;
        }
    }

    /// initialize logging; * == all
    bool explicit_listen = false;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) {
            string s = string(argv[i + 1]);
            array  a = split(s, ",");
            each(a, string, s) {
                set(log_funcs, (Au)(eq(s, "all") ? string("*") : s), _bool(true));
                explicit_listen = true;
            }
        }
    }
 
#ifndef NDEBUG
    if (!explicit_listen) set(log_funcs, string("*"), _bool(true));
#endif

    if (len(log_funcs)) {
        string topics = string(alloc, 32);
        pairs(log_funcs, i) {
            if (len(topics) > 0)
                append(topics, ", ");
            concat(topics, (string)i->key);
        }
        if (len(topics) && !eq(topics, "*"))
            printf("listening-to: %s\n", topics->chars);
    }

    // capture the launch cwd before we change it to the app's share dir
    if (!startup_cwd_) startup_cwd_ = hold(path_cwd());
    path sh = path_share_path();
    if (sh) cd(sh);

    // call user-defined module initializers (after we have initialized)
    for (int i = 0; i < call_last_count; i++)
        call_last[i]();
    /*
    if (!app_schema) {
        string default_arg = null;
        if (item f = def->fifo->first; f; f = f->next) {
            default_arg = instanceof(f->key, string);
            if (default_arg)
                break;
        }
        return Au_arguments(argc, argv, def, default_arg);
    }
    */
}

AU_EXPORT map args(cstrs argv, symbol default_arg, ...) {
    int argc = 0;
    while (argv[argc]) argc++;
    va_list  args;
    va_start(args, default_arg);
    symbol arg = default_arg;
    map    defaults = map(assorted, true);
    while (arg) {
        Au val = va_arg(args, Au);
        set(defaults, (Au)string(arg), hold(val));
        arg = va_arg(args, symbol);
    }
    va_end(args);
    return arguments(argc, argv, defaults,
        (Au)(default_arg ? string(default_arg) : null));
}

AU_EXPORT none tap(symbol f, hook sub) {
    string fname = string(f);
    set(log_funcs, (Au)fname, sub ? (Au)sub : (Au)_bool(true)); /// if subprocedure, then it may receive calls for the logging
}

AU_EXPORT none untap(symbol f) {
    string fname = string(f);
    set(log_funcs, (Au)fname, _bool(false));
}

Au_t find_ctr(Au_t type, Au_t with, bool poly) {
    for (num i = 0; i < type->members.count; i++) {
        Au_t mem = (Au_t)type->members.origin[i];
        if ((mem->member_type & AU_MEMBER_CONSTRUCT) && meta_index((Au)mem, 0) == with)
            return mem;
    }
    if (poly && type->context && type->context != typeid(Au))
        return find_ctr(type->context, with, true);
    return 0;
}

AU_EXPORT bool is_inlay(Au_t m) {
    return (m->type->traits & AU_TRAIT_STRUCT    |
            m->type->traits & AU_TRAIT_PRIMITIVE |
            m->type->traits & AU_TRAIT_ENUM      |
            m->type->traits & AU_TRAIT_INLAY     |
            m->type->traits & AU_TRAIT_POINTER) != 0;
}

// the members hold_members takes ownership of at construction end
static bool au_member_owned(Au_t mem) {
    if (mem->member_type != AU_MEMBER_VAR) return false;
    if (mem->is_override || mem->is_elaborate) return false;
    if (!mem->type || mem->is_unmanaged || mem->is_static || mem->type == typeid(ARef)) return false;
    if (mem->type == typeid(Au_t)) return false;
    if (is_inlay(mem) || !mem->type->is_class) return false;
    if (mem->meta.a == typeid(weak) || mem->is_context) return false;
    if (mem->type == typeid(Au)) return false;
    return true;
}

AU_EXPORT none Au_hold_members(Au a) {
    Au_t type = isa(a);
    Au head = header(a);
    if (head->iflags & 0x01) return;
    head->iflags |= 0x01;
    while (type != typeid(Au)) {
        for (num i = 0; i < type->members.count; i++) {
            Au_t mem = (Au_t)type->members.origin[i];
            if (mem->member_type != AU_MEMBER_VAR) continue;
            // override/elaborate reuse the base slot — walk it once
            if (mem->is_override || mem->is_elaborate) continue;
            if (!mem->type || mem->is_unmanaged || mem->is_static || mem->type == typeid(ARef)) continue;
            if (mem->type == typeid(Au_t)) continue;   // a descriptor is never owned
            bool hold = (!is_inlay(mem) && mem->type->is_class);
            if (!hold) continue;
            if (mem->meta.a == typeid(weak) || mem->is_context) continue;
            // literal-Au members opt out of lifecycle (e_assign never holds
            // them: generics are manual) — dropping unheld slots over-drops
            if (mem->type == typeid(Au)) continue;
            Au *mdata = (Au*)((cstr)a + mem->offset);
            Au member_value = *mdata;
            if (!member_value) continue;
            Au hd = header(member_value);
            if (hd->managed) {
                DBG181(hd, 4);
                __atomic_fetch_add((i32*)__builtin_assume_aligned(&hd->refs, 4), 1, __ATOMIC_SEQ_CST);
                if (au_leaks()) leak_site_push(hd, __builtin_return_address(0), null);
            }
        }
        type = type->context;
    }
}

AU_EXPORT int Au_call_changed(Au a, symbol name);

AU_EXPORT Au Au_set_property(Au a, symbol name, Au value) {
    Au_t type = isa(a);
    Au_t m = find_member(type, (cstr)name, AU_MEMBER_VAR, 0, true);
    /// a persisted .agi outlives the schema that wrote it; skip dropped fields
    if (!m) {
        return value;
    }
    // a struct has no ftable to dispatch through
    if (type->is_struct) Au_member_set(a, m, value);
    else                 member_set(a, m, value);
    // a change block on the member (silver: statements under its declaration)
    // runs after the store, once the object is past its init
    if (!type->is_struct && (header(a)->iflags & 0x01))
        Au_call_changed(a, name);
    return value;
}

// the member's change block, if the class declares one: 1 called, 0 none,
// -1 declared but never implemented
AU_EXPORT int Au_call_changed(Au a, symbol name) {
    if (!a || !name) return 0;
    Au_t type = isa(a);
    if (!type || type->is_struct) return 0;
    char cn[256];
    snprintf(cn, sizeof(cn), "_changed_%s", name);
    Au_t cf = find_member(type, cn, AU_MEMBER_FUNC, 0, true);
    if (!cf) return 0;
    if (!cf->value) return -1;
    array args = new(array, alloc, 1);
    push(args, a);
    method_call(cf, args);
    return 1;
}

// call a method that takes no arguments, by name: 1 called, 0 no such method
AU_EXPORT int Au_call_named(Au a, symbol name) {
    if (!a || !name) return 0;
    Au_t type = isa(a);
    if (!type || type->is_struct) return 0;
    Au_t cf = find_member(type, (cstr)name, AU_MEMBER_FUNC, 0, true);
    if (!cf || !cf->value) return 0;
    array args = new(array, alloc, 1);
    push(args, a);
    method_call(cf, args);
    return 1;
}


static Au* member_slot(Au a, Au_t m) {
    if (m->is_persist) return (Au*)m->value;
    return (Au*)((cstr)a + m->offset);
}

AU_EXPORT Au Au_get_property_by_type(Au a, Au_t find_type) {
    Au_t type = isa(a);
    while (type && type != typeid(Au)) {
        for (num i = 0; i < type->members.count; i++) {
            Au_t mem = (Au_t)type->members.origin[i];
            if (mem->member_type != AU_MEMBER_VAR) continue;
            if (mem->access_type == interface_intern) continue;
            if (mem->type == find_type || (Au_t)au_arg_type((Au)mem->type) == find_type) {
                Au* mdata = member_slot(a, mem);
                if (!mdata) continue;
                return is_inlay(mem) ? primitive(mem->type, mdata) : *mdata;
            }
        }
        type = type->context;
    }
    return null;
}

AU_EXPORT none Au_set_context_from(Au target, Au source) {
    Au_t type     = isa(target);
    Au_t src_type = isa(source);
    while (type && type != typeid(Au)) {
        for (num i = 0; i < type->members.count; i++) {
            Au_t mem = (Au_t)type->members.origin[i];
            if (mem->member_type != AU_MEMBER_VAR || !mem->is_context) continue;
            Au val = inherits(src_type, mem->src) ? source : Au_get_property_by_type(source, mem->type);
            Au_t_f* fn = (Au_t_f*)isa(target);
            if (val) member_set(target, mem, val);
        }
        type = type->context;
    }
}

AU_EXPORT Au Au_get_property(Au a, symbol name) {
    Au_t type = isa(a);
    Au_t m = find_member(type, (cstr)name, AU_MEMBER_VAR, 0, true);
    if (!m) return null;
    Au* mdata = member_slot(a, m);
    if (!mdata) return null;
    if (is_inlay(m)) return primitive(m->type, mdata);
    return *mdata;
}

AU_EXPORT map arguments(int argc, cstrs argv, map default_values, Au default_key) {
    map result = new(map, hsize, 16, assorted, true);
    for (item ii = default_values->first; ii; ii = ii->next) {
        Au k = ii->key;
        Au v = ii->value;
        set(result, (Au)k, v);
    }
    int    i = 1;
    bool found_single = false;
    while (i < argc + 1) {
        symbol arg = argv[i];
        if (!arg) {
            i++;
            continue;
        }
        if (arg[0] == '-') {
            // -s or --silver
            bool doub  = arg[1] == '-';
            string s_key = new(string, chars, (cstr)&arg[doub + 1]);
            cstr   nxt   = argv[i + 1];
            // a flag takes the next token only when it is a value: a bool
            // flag followed by another flag (or nothing) is simply true
            bool   bool_flag = false;
            for (item f = default_values->first; f; f = f->next) {
                Au def_value = f->value;
                if (def_value && isa(def_value) == typeid(bool) &&
                    ((!doub && strncmp(((string)f->key)->chars, s_key->chars, 1) == 0) ||
                     ( doub && compare(f->key, (Au)s_key) == 0)))
                    bool_flag = true;
            }
            bool literal = nxt && (!strcmp(nxt, "true") || !strcmp(nxt, "false") ||
                                   !strcmp(nxt, "1")    || !strcmp(nxt, "0"));
            bool takes_value = !bool_flag || literal;
            string s_val = new(string, chars, (cstr)(takes_value ? nxt : "true"));

            for (item f = default_values->first; f; f = f->next) {
                /// import Au types from runtime
                Au def_value = f->value;
                Au_t   def_type = def_value ? (Au_t)isa(def_value) : typeid(string);
                assert(f->key == f->key, "keys do not match"); /// make sure we copy it over from refs
                if ((!doub && strncmp(((string)f->key)->chars, s_key->chars, 1) == 0) ||
                    ( doub && compare(f->key, (Au)s_key) == 0)) {
                    /// inter-op with Au-based Au sells it.
                    /// its also a guide to use the same schema
                    Au value = formatter(def_type, false, null, (Au)false, seq, "%o", s_val);
                    assert(isa(value) == def_type, "");
                    set(result, (Au)f->key, value);
                }
            }
            if (!takes_value) { i += 1; continue; }
        } else if (!found_single && default_key) {
            Au default_key_obj = header(default_key);
            string s_val     = new(string, chars, (cstr)arg);
            Au def_value = get(default_values, default_key);
            Au_t  def_type  = isa(def_value);
            Au value     = formatter(def_type, false, null, (Au)false, seq, "%o", s_val);
            set(result, (Au)default_key, value);
            found_single = true;
        }
        i += 2;
    }
    return result;
}

Au primitive(Au_t type, none* data) {
    Au copy = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
    memcpy(copy, data, type->typesize);
    return copy;
}

AU_EXPORT Au _i8   (i8 data)   { return primitive(typeid(i8),   &data); }
AU_EXPORT Au _u8   (u8 data)   { return primitive(typeid(u8),   &data); }
AU_EXPORT Au _i16  (i16 data)  { return primitive(typeid(i16),  &data); }
AU_EXPORT Au _u16  (u16 data)  { return primitive(typeid(u16),  &data); }
AU_EXPORT Au _i32  (i32 data)  { return primitive(typeid(i32),  &data); }
AU_EXPORT Au _u32  (u32 data)  { return primitive(typeid(u32),  &data); }
AU_EXPORT Au _i64  (i64 data)  { return primitive(typeid(i64),  &data); }
AU_EXPORT Au i      (i64 data)  { return primitive(typeid(i64),  &data); }
AU_EXPORT Au _sz   (sz  data)  { return primitive(typeid(sz),   &data); }
AU_EXPORT Au _u64  (u64 data)  { return primitive(typeid(u64),  &data); }
AU_EXPORT Au _fp16 (fp16* data) { return primitive(typeid(fp16), data); }
AU_EXPORT Au _bf16 (bf16* data) { return primitive(typeid(bf16), data); }
AU_EXPORT Au _f32  (f32 data)  { return primitive(typeid(f32),  &data); }
AU_EXPORT Au _f64  (f64 data)  { return primitive(typeid(f64),  &data); }
AU_EXPORT Au float32(f32 data) { return primitive(typeid(f32),  &data); }
AU_EXPORT Au real64(f64 data)  { return primitive(typeid(f64),  &data); }
AU_EXPORT Au _cstr(cstr data) { return primitive(typeid(cstr), &data); }
AU_EXPORT Au _none()          { return primitive(typeid(none), NULL);  }
AU_EXPORT Au _bool(bool data) { return primitive(typeid(bool), &data); }

/// Au -------------------------
AU_EXPORT none Au_init(Au a) { }

AU_EXPORT none Au_drop_members(Au a) {
    Au   f = header((Au)a);
    Au_t type = (Au_t)f->au;
    // symmetric with hold_members for DEFERRED-init classes only: an
    // unmounted user-init template never ran hold_members, so no slot was
    // ever owned. everything else drops normally.
    if (!(f->iflags & 0x01) && type && type->is_user_init) {
        if (au_leaks()) printf("--dbg skip-drop %s %s:%d\n", type->ident,
            f->source ? f->source : "?", f->line);
        return;
    }
    #ifndef NDEBUG
    const char *type_ident = (type && type->ident) ? type->ident : "";
    if (au_skip_drop_check(type_ident, NULL)) return;
    #endif
    // lambda context structs have a null base — stop there, not at Au
    while (type && type != typeid(Au)) {
        for (num i = 0; i < type->members.count; i++) {
            Au_t m = (Au_t)type->members.origin[i];
            if (m->is_override || m->is_elaborate) continue;
            if (m->is_static) continue;   // no instance slot (offset 0)
            if (m->type == typeid(Au_t)) continue;   // a descriptor is never owned
            if ((m->member_type == AU_MEMBER_VAR) &&
                    ((!is_inlay(m) && m->type->is_class) ||
                     (m->is_shaped || m->type->is_shaped))) {
                if (m->type == typeid(Au))
                    continue;
                if (m->meta.a == typeid(weak))
                    continue;
                if (m->is_context)
                    continue;
                if (m->traits & AU_TRAIT_UNMANAGED)
                    continue;
                #ifndef NDEBUG
                if (au_skip_drop_check(type_ident, m->ident)) continue;
                #endif
                Au*  ref = (Au*)((u8*)a + m->offset);
                Au info = head(*ref);
                if (*ref) DBG181(info, 5);
                if (au_dtop < 64) { au_dstack[au_dtop].owner = a; au_dstack[au_dtop].member = m->ident; } // TEMP-TRACE
                au_dtop++;
                Au_drop(*ref);
                au_dtop--;
                *ref = null;
            }
        }
        type = type->context;
    }
}

AU_EXPORT none Au_dealloc(Au a) {
    Au   f    = header(a);
    Au_t type = (Au_t)f->au;

    drop_members(a);
    // alloc, alloc2 and vector_init hold the header's shape
    drop((Au)f->data_shape);
    f->data_shape = null;
    // NOTE: do NOT drop f->meta_b here. collections store their value/element
    // TYPE in the header meta_b (a shared singleton, unheld) — dropping it
    // underflows the type's refcount and corrupts the heap. Au_attach's
    // companion is intentionally not auto-freed until a safe owner exists.

    if ((Au)f->data != (Au)a) {
        drop(f->data);
        f->data = null;
    }
}

AU_EXPORT u64 fnv1a_hash(const none* data, size_t length, u64 hash);

// auto-wash
u64  Au_hash(Au a) {
    au_dead_check(a, "hash"); // TEMP-TRACE
    Au_t info = isa(a);
    if (info == typeid(Au_t)) return (u64)(size_t)a;

    u64 hash = 0;
    Au_f* fn = (Au_f*)info;
    if (fn->ft.hash && fn->ft.hash != ((Au_f*)typeid(Au))->ft.hash) {
        hash = hash(a);
    } else if (info->is_enum || (info->traits & AU_TRAIT_PRIMITIVE)) {
        // silver-built enums/primitives carry no ftable — hash the value bytes
        hash = (u64)fnv1a_hash(a, info->typesize, OFFSET_BASIS);
    } else {
        string s = cast(string, a);
        verify(s, "%o cast string required");
        hash = (u64)fnv1a_hash(s->chars, s->count, OFFSET_BASIS);
    }
    return hash;
}

// map-key compare that survives types with no ftable (silver enums): dispatch
// the override when present, else raw byte compare
static i32 au_key_compare(Au a, Au b) {
    Au_t t = isa(a);
    if (((Au_f*)t)->ft.compare && ((Au_f*)t)->ft.compare != ((Au_f*)typeid(Au))->ft.compare)
        return compare(a, b);
    return Au_compare(a, b);
}

AU_EXPORT bool Au_cast_bool (Au a) {
    Au info = header(a);
    bool has_count = info->count > 0;
    if (has_count && info->au == typeid(bool))
        return *(bool*)a;

    return has_count;
}

Au_t Au_member_type(Au_t type, AFlag mt, Au_t f, bool poly) {
    for (num i = 0; i < type->members.count; i++) {
        Au_t mem = (Au_t)type->members.origin[i];
        if ((mt == 0) || (mem->member_type & mt) && (mem->type == f))
            return mem;
    }
    if (poly && type->context && type->context != typeid(Au))
        return Au_member_type(type->context, mt, f, true);
    return 0;
}

static i64 read_integer(Au data) {
    Au_t data_type = isa(data);
    i64 v = 0;
         if (data_type == typeid(i8))   v = *(i8*)  data;
    else if (data_type == typeid(i16))  v = *(i16*) data;
    else if (data_type == typeid(i32))  v = *(i32*) data;
    else if (data_type == typeid(i64))  v = *(i64*) data;
    else if (data_type == typeid(u8))   v = *(u8*)  data;
    else if (data_type == typeid(u16))  v = *(u16*) data;
    else if (data_type == typeid(u32))  v = *(u32*) data;
    else if (data_type == typeid(u64))  v = *(u64*) data;
    else fault("unknown data");
    return v;
}

static cstr ws(cstr p) {
    cstr scan = p;
    bool retry = true;
    while (retry) {
        retry = false;
        while (*scan && isspace(*scan))
            scan++;
        if (*scan == '#') {
            scan++;
            while (*scan && *scan != '\n')
                scan++;
            retry = *scan != 0;
        } else if (strncmp(scan, "/*", 2) == 0) {
            scan += 2;
            scan = strstr(scan, "*/");
            if (scan) {
                scan = scan + 2;
                retry = true;
            }
        }
    }
    return scan;
}

AU_EXPORT string prep_cereal(cereal cs) {
    cstr   scan = (cstr)cs.value;
    string res;

    if (*scan == '\"') {
        scan++; // skip opening quote
        cstr start = scan;
        bool escaped = false;

        while (*scan) {
            if (escaped) {
                escaped = false;
            } else if (*scan == '\\') {
                escaped = true;
            } else if (*scan == '\"') {
                break;
            }
            scan++;
        }

        assert(*scan == '\"', "missing end-quote");

        i64 len = scan - start;
        res = string(alloc, len); // string handles +1 for null-terminator
        memcpy((cstr)res->chars, start, len);
    } else
        res = string((symbol)scan);

    return res;
}

// print `usage: <prog> <default-arg> [options]` (from argv[0] + the type's
// default/positional member) and exit cleanly — used for missing required args
// and unknown flags (e.g. --help) instead of trapping.
static void au_arg_usage(Au a, cstrs argv) {
    symbol defname = null;
    for (Au_t rt = isa(a); rt && rt != typeid(Au); ) {
        for (num i = 0; i < rt->members.count; i++) {
            Au_t d = (Au_t)rt->members.origin[i];
            if (d->is_default && d->ident) { defname = d->ident; break; }
        }
        if (defname || rt->context == rt) break;
        rt = rt->context;
    }
    if (!defname) defname = "module";
    cstr prog = (argv && argv[0]) ? argv[0] : "program";
    cstr base = strrchr(prog, '/'); base = base ? base + 1 : prog;
    fprintf(stderr, "usage: %s <%s> [options]\n", base, defname);
    exit(0);
}

// a path-typed arg is built into a real absolute path, never stored as a
// string. cwd is the app's share bundle (cd_share), so a RELATIVE user arg
// resolves against SILVER_STARTUP (the launch dir); an absolute one passes
// through. this is why apps declare file inputs as `path`, not `string`.
static Au au_arg_path(cstr value) {
    if (!value) return null;
    // absolute: unix "/x", or windows "C:\x" / "C:/x" / "\x"
    bool absolute = value[0] == '/' || value[0] == '\\' ||
                    (value[0] && value[1] == ':');
    if (absolute) return (Au)path(value);
    const char* sp = getenv("SILVER_STARTUP");
    if (!sp || !*sp) return (Au)path(value);
    char buf[4096];
    snprintf(buf, sizeof(buf), "%s/%s", sp, value);
    return (Au)path(buf);
}

AU_EXPORT Au Au_with_cstrs(Au a, cstrs argv) {
    engage(argv);
    // app object allocates before engage — register it retroactively
    if (au_leaks()) leak_insert(header(a));
    // the generated main drops the app at exit; own it from birth so
    // auto_free drains never reap the live app at refs=0
    Au_hold(a);
    if (!g_main_argv) g_main_argv = argv;
    int argc = argv[0] ? 1 : 0; // skip executable
    Au_t rtype = isa(a);
    bool positional_done = false;  // the default arg was taken; our flags may still follow
    while (argv[argc]) { // C standard puts a null char* on end, by law (see: Brannigans law)
        cstr arg = argv[argc];
        // --leaks [N] is a runtime flag owned by engage, not the app
        // --as <Class> picked the app element's class: not a member
        if (strcmp(arg, "--as") == 0) {
            argc += argv[argc + 1] ? 2 : 1;
            continue;
        }
        if (strcmp(arg, "--leaks") == 0) {
            if (argv[argc + 1] && argv[argc + 1][0] >= '1' && argv[argc + 1][0] <= '9')
                argc++;
            argc++;
            continue;
        }
        if (arg[0] == '-') {
            bool single = arg[1] != '-';
            Au_t mem    = null;
            Au_t type   = isa(a);
            // --module.name: the member of the type that module declares
            cstr flag   = &arg[2];
            cstr dot    = single ? null : strchr(flag, '.');
            num  modlen = dot ? (num)(dot - flag) : 0;
            if (dot) flag = dot + 1;
            while (type != typeid(Au)) {
                // the module's plain name: silver-trinity is trinity
                cstr mid = type->module ? type->module->ident : null;
                cstr mnm = mid ? strrchr(mid, '-') : null;
                mnm = mnm ? mnm + 1 : mid;
                bool in_mod = !dot || (mnm &&
                    strlen(mnm) == (size_t)modlen &&
                    strncmp(mnm, &arg[2], modlen) == 0);
                for (num i = 0; in_mod && i < type->members.count; i++) {
                    Au_t m = (Au_t)type->members.origin[i];
                    // state is not a flag: intern and mutable never match
                    if (m->access_type == interface_intern ||
                        m->access_type == interface_mutable) continue;
                    // && binds tighter than || — parenthesized so BOTH forms
                    // require a VAR member (a method must never match a flag)
                    if ((m->member_type == AU_MEMBER_VAR) &&
                        (( single &&        m->ident[0] == arg[1]) ||
                         (!single && strcmp(m->ident,     flag) == 0))) {
                        mem = m;
                        break;
                    }
                }
                if (mem) break; // most-derived match wins; don't let a base class clobber it
                type = type->context;
            }
            if (!mem && positional_done) {
                // a flag we do not own, after the default arg: it belongs to
                // the program this one launches (silver: the app's own flags)
                g_argv_stop = argc;
                break;
            }
            if (!mem) {
                if (getenv("AU_ARG_DEBUG")) {
                    Au_t t2 = isa(a);
                    while (t2 && t2 != typeid(Au)) {
                        fprintf(stderr, "AU_ARG walk %s:\n", t2->ident);
                        for (num i = 0; i < t2->members.count; i++) {
                            Au_t m2 = (Au_t)t2->members.origin[i];
                            fprintf(stderr, "  member %s mt=%d at=%d\n",
                                m2->ident, (int)m2->member_type, (int)m2->access_type);
                        }
                        if (t2->context == t2) break;
                        t2 = t2->context;
                    }
                }
                au_arg_usage(a, argv);   // unknown flag (e.g. --help)
            }
            bool is_bool = mem->src == typeid(bool);
            cstr value = null;
            if (is_bool && argv[argc + 1] && (
                strcmp(argv[argc + 1], "1") == 0 ||
                strcmp(argv[argc + 1], "0") == 0 ||
                strcmp(argv[argc + 1], "true") == 0 ||
                strcmp(argv[argc + 1], "false") == 0)) {
                value = argv[++argc];
            }
            else if (is_bool || !argv[argc + 1] ||
                    (argv[argc + 1][0] == '-' &&
                     !(argv[argc + 1][1] >= '0' && argv[argc + 1][1] <= '9') &&
                       argv[argc + 1][1] != '.'))
                value = null;
            else
                value = argv[++argc];

            bool is_array = mem->src == typeid(array);
            verify(value || is_bool || is_array,
                "expected value after %s", &arg[1 + !single]);
            
            // arrays consume the remaining set; construct from the meta type
            if (is_array) {
                array arr = array();
                argc++;
                Au_t element = is_meta(a) ? meta_index(a, 0) : null;
                while (argv[argc]) {
                    string ar = string(argv[argc]);
                    if (element && element != typeid(none) && element != typeid(Au))
                        push(arr, (Au)construct_with(element, (Au)ar, null));
                    else
                        push(arr, (Au)ar);
                    argc++;
                }
                Au_set_property(a, mem->ident, (Au)arr);
                break;
            }

            Au conv;
            if (mem->src == typeid(path))
                conv = value ? au_arg_path(value) : null;
            else
                conv = value ? convert(mem->type, (Au)string(value)) : _bool(true);
            if (getenv("AU_ARG_DEBUG"))
                fprintf(stderr, "AU_ARG %s = %s (af_index %lld)\n",
                    mem->ident, value ? value : "(true)", (long long)mem->af_index);
            Au_set_property(a, mem->ident, conv);
        } else {
            if (positional_done) {
                // a second bare word: the launched program's, not ours
                g_argv_stop = argc;
                break;
            }
            Au_t def  = find_member(rtype, null, AU_MEMBER_VAR, AU_TRAIT_IS_DEFAULT, true);
            Au   conv = null;
            if (def && def->src == typeid(path))
                conv = au_arg_path(arg);
            else if (def && def->src == typeid(string)) {
                // a string default takes the ENTIRE remainder, so an app can
                // hand the tail to whatever program it launches
                string all = string(alloc, 64);
                for (int k = argc; argv[k]; k++) {
                    if (k > argc) append(all, " ");
                    append(all, argv[k]);
                }
                conv = (Au)all;
            } else if (def)
                conv = convert(def->type, (Au)string(arg));
            if  (conv) Au_set_property(a, def->ident, (Au)conv);
            // a string default took the whole remainder. any other keeps
            // parsing OUR flags past it, stopping at the first that is not
            // ours (see au_argv_stop): `app rom --flag` reaches app
            g_argv_stop = argc + 1;
            if (def && def->src == typeid(string)) break;
            if (g_argv_launcher) break;
            positional_done = true;
        }
        argc++;
    }

    // verify all required properties were given. if one is missing, Au already
    // knows the required + default (positional) args — print a usage line and
    // exit cleanly rather than trapping with a raw "expected <member>".
    while (rtype && rtype != typeid(Au)) {
        for (num i = 0; i < rtype->members.count; i++) {
            Au_t m = (Au_t)rtype->members.origin[i];
            if (m->member_type == AU_MEMBER_VAR && m->is_required && !m->is_context && m->offset) {
                Au val = *(Au*)((cstr)a + m->offset);
                if (!val) au_arg_usage(a, argv);
            }
        }
        if (rtype->context == rtype) break;
        rtype = rtype->context;
    }
    return a;
}

AU_EXPORT Au Au_with_cereal(Au a, cereal _cs) {
    cstr cs = _cs.value;
    sz len = strlen(cs);
    Au        f = header(a);
    Au_t type = (Au_t)f->au;
    if (type->is_scalar) type = type->src;
    if      (type == typeid(f64)) sscanf(cs, "%lf",  (f64*)a);
    else if (type == typeid(f32)) sscanf(cs, "%f",   (f32*)a);
    else if (type == typeid(i8))  sscanf(cs, "%hhi", (i8*)a);
    else if (type == typeid(u8))  sscanf(cs, "%hhu", (u8*)a);
    else if (type == typeid(i16)) sscanf(cs, "%hi",  (i16*)a);
    else if (type == typeid(u16)) sscanf(cs, "%hu",  (u16*)a);
    else if (type == typeid(i32)) sscanf(cs, "%i",   (i32*)a);
    else if (type == typeid(u32)) sscanf(cs, "%u",   (u32*)a);
    else if (type == typeid(i64)) sscanf(cs, "%lli", (i64*)a);
    else if (type == typeid(u64)) sscanf(cs, "%llu", (u64*)a);
    else if (type == typeid(bool)) {
        *(bool*)a = (cs[0] == 't' || cs[0] == 'T' || cs[0] == '1');
    }
    else if (type == typeid(unichar)) {
        // first UTF-8 codepoint of the text
        u8 *p = (u8*)cs;
        u32 c = p[0];
        if      ((c & 0xE0) == 0xC0) c = ((c & 0x1F) << 6)  |  (p[1] & 0x3F);
        else if ((c & 0xF0) == 0xE0) c = ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6)  |  (p[2] & 0x3F);
        else if ((c & 0xF8) == 0xF0) c = ((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        *(unichar*)a = (unichar)c;
    }
    else if (type == typeid(string)) {
        string  res = (string)a;
        sz     a_ln = len > -1 ? len : strlen(cs);
        res->chars  = calloc(a_ln + 1, 1);
        res->count    = a_ln;
        memcpy((cstr)res->chars, cs, a_ln);
        return (Au)res;
    }
    else {
        bool can = constructs_with((Au_t)f->au, typeid(string));
        if (can) {
            return construct_with((Au_t)f->au, (Au)string(cs), null);
        } else if (constructs_with((Au_t)f->au, typeid(cstr))) {
            return construct_with((Au_t)f->au, (Au)string(cs), null);
        }
        constructs_with((Au_t)f->au, typeid(cstr));
        printf("implement ctr cstr for %s\n", f->au->ident);
        exit(-1);
    }
    return a;
}

AU_EXPORT bool constructs_with(Au_t type, Au_t with_type) {
    for (num i = 0; i < type->members.count; i++) {
        Au_t mem = (Au_t)type->members.origin[i];
        if ((mem->member_type & AU_MEMBER_CONSTRUCT) != 0) {
            if (mem->args.count < 2) continue;
            Au_t arg = au_arg_type(micro_get(&mem->args, 1));
            if (arg == with_type)
                return true;
        }
    }
    return false;
}

/// used by parse (from json) to construct objects from data
// set while construct_with stores a fresh object's props
static __thread bool au_raw_props = false;
static bool au_member_owned(Au_t mem);
// an init's delegate stores like init: raw, until hold_members runs
AU_EXPORT void au_raw_props_set(bool on) { au_raw_props = on; }

Au construct_with(Au_t type, Au data, ctx context) { sequencer
    // the map is the value: fresh like any construction, the store owns it
    if (type == typeid(map)) {
        verify(isa(data) == typeid(map), "expected map");
        return data;
    }

    /// this will lookup ways to construct the type from the available data
    Au_t data_type = isa(data);
    Au result = null;
    map    mdata  = null;

    /// construct with map of fields
    if (!(type->traits & AU_TRAIT_PRIMITIVE) && data_type == typeid(map)) {
        map m = (map)data;
        result = alloc(type, 1, null, null, null, __FILE__, __LINE__, seq);
        au_raw_props = true;
        pairs(m, i) {
            verify(isa(i->key) == typeid(string),
                "expected string key when constructing Au from map");
            string s_key = (string)instanceof(i->key, string);
            Au_set_property(result, s_key->chars, i->value);
        }
        au_raw_props = false;
        mdata = m;
    }
    /// check for identical constructor
    Au_t au = type;
    while (au && au != typeid(Au)) {
        for (num i = 0; i < au->members.count; i++) {
            Au_t mem = (Au_t)au->members.origin[i];
            
            if (!result && mem->member_type == AU_MEMBER_CONSTRUCT) {
                none* addr = mem->value;
                Au_t arg = au_arg_type(micro_get(&mem->args, 1));
                /// no meaningful way to do this generically, we prefer to call these first
                if (arg == typeid(path) && data_type == typeid(string)) {
                    result = alloc(type, 1, null, null, null, __FILE__, __LINE__, seq);
                    ((none(*)(Au, path))addr)(result, path(((string)data)));
                    verify(is_struct((Au)type) || Au_validator(result), "invalid Au");
                    break;
                }
                if ((arg == typeid(cstr) || arg == typeid(symbol)) &&
                        data_type == typeid(string)) {
                    result = alloc(type, 1, null, null, null, __FILE__, __LINE__, seq);
                    ((none(*)(Au, cstr))addr)(result, ((string)data)->chars);
                    verify(is_struct((Au)type) || Au_validator(result), "invalid Au");
                    break;
                }
                if (arg == data_type) {
                    result = alloc(type, 1, null, null, null, __FILE__, __LINE__, seq);
                    ((none(*)(Au, Au))addr)(result, data);
                    verify(is_struct((Au)type) || Au_validator(result), "invalid Au");
                    break;
                }
            } else if (context && result && mdata) {
                // lets set required properties from context
                string k = string(mem->ident);
                if ((mem->traits & AU_TRAIT_REQUIRED) != 0 && (mem->member_type == AU_MEMBER_VAR) && 
                    !contains(mdata, (Au)k))
                {
                    Au from_ctx = get(context, (Au)k);
                    verify(from_ctx,
                        "context requires property: %s (%s) in class %s",
                            mem->ident, mem->type->ident, au->ident);
                    member_set(result, mem, from_ctx);
                }
            }
        }
        au = au->context;
    }

    /// simple enum conversion, with a default handled in Au_enum_value and type-based match here
    if (!result)
    if (type->traits & AU_TRAIT_ENUM) {
        i64 v = 0;
        if (data_type->traits & AU_TRAIT_INTEGRAL)
            v = read_integer((Au)data_type);
        else if (data_type == typeid(symbol) || data_type == typeid(cstr))
            v = evalue (type, (cstr)data);
        else if (data_type == typeid(string))
            v = evalue (type, (cstr)((string)data)->chars);
        else
            v = evalue (type, null);
        result = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
        *((i32*)result) = (i32)v;
    }

    if (!result && (type->is_primitive || type->is_scalar) &&
        (data_type == typeid(string) || data_type == typeid(cstr) ||
         data_type == typeid(symbol))) {
        result = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
        if (data_type == typeid(string))
            Au_with_cereal(result, (cereal) { .value = (cstr)((string)data)->chars } );
        else
            Au_with_cereal(result, (cereal) { .value = (cstr)data });
    }

    /// check for compatible constructor
    if (!result)
    for (num i = 0; i < type->members.count; i++) {
        Au_t mem = (Au_t)type->members.origin[i];
        if (!mem->value) continue;
        none* addr = mem->value;
        /// check for compatible constructors
        if (mem->member_type == AU_MEMBER_CONSTRUCT) {
            u64 combine = mem->type->traits & data_type->traits;
            if (combine & AU_TRAIT_INTEGRAL) {
                i64 v = read_integer(data);
                result = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
                     if (mem->type == typeid(i8))   ((none(*)(Au, i8))  addr)(result, (i8)  v);
                else if (mem->type == typeid(i16))  ((none(*)(Au, i16)) addr)(result, (i16) v);
                else if (mem->type == typeid(i32))  ((none(*)(Au, i32)) addr)(result, (i32) v);
                else if (mem->type == typeid(i64))  ((none(*)(Au, i64)) addr)(result, (i64) v);
            } else if (combine & AU_TRAIT_REALISTIC) {
                result = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
                if (mem->type == typeid(f64))
                    ((none(*)(Au, double))addr)(result, (double)*(float*)data);
                else
                    ((none(*)(Au, float)) addr)(result, (float)*(double*)data);
                break;
            } else if ((mem->type == typeid(symbol) || mem->type == typeid(cstr)) && 
                       (data_type == typeid(symbol) || data_type == typeid(cstr))) {
                result = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
                ((none(*)(Au, cstr))addr)(result, (cstr)data);
                break;
            } else if (mem->type == typeid(string) && data_type == typeid(string)) {
                result = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
                ((none(*)(Au, string))addr)(result, (string)data);
                break;
            } else if ((mem->type == typeid(string)) &&
                       (data_type == typeid(symbol) || data_type == typeid(cstr))) {
                result = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
                ((none(*)(Au, string))addr)(result, string((symbol)data));
                break;
            } else if ((mem->type == typeid(symbol) || mem->type == typeid(cstr)) &&
                       (data_type == typeid(string))) {
                result = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
                ((none(*)(Au, cstr))addr)(result, (cstr)((string)data)->chars);
                break;
            }
        }
    }

    // set field bits here (removed case where json parser was doing this)
    if (result && data_type == typeid(map)) {
        map f = (map)data;
        pairs(f, i) {
            string name = (string)i->key;
            Au_AF_set_name(result, (cstr)name->chars);
        }
    }
    
    if (!result && data) {
        // if constructor not found
        verify(data_type == typeid(string) || data_type == typeid(path),
            "failed to construct type %s with %s", type->ident, data_type->ident);

        // load from presumed .json as fallback
        path f = (data_type == typeid(string)) ? path((string)data) : (path)data;
        return load(f, type, null);
    }
    return result ? Au_initialize(result) : null;
}

// call matching constructor on an already-allocated object (context props set beforehand)
AU_EXPORT none Au_call_construct(Au obj, Au data) {
    Au_t type      = isa(obj);
    Au_t data_type = isa(data);
    Au_t au = type;
    while (au && au != typeid(Au)) {
        for (num i = 0; i < au->members.count; i++) {
            Au_t mem = (Au_t)au->members.origin[i];
            if (mem->member_type != AU_MEMBER_CONSTRUCT) continue;
            none* addr = mem->value;
            Au_t  arg  = au_arg_type(micro_get(&mem->args, 1));
            if (arg == data_type) {
                ((none(*)(Au, Au))addr)(obj, data);
                hold_members(obj);   // a construction: its raw stores are owned now
                return;
            }
            if (arg == typeid(string) && data_type == typeid(string)) {
                ((none(*)(Au, string))addr)(obj, (string)data);
                hold_members(obj);   // a construction: its raw stores are owned now
                return;
            }
            if ((arg == typeid(cstr) || arg == typeid(symbol)) && data_type == typeid(string)) {
                ((none(*)(Au, cstr))addr)(obj, ((string)data)->chars);
                hold_members(obj);   // a construction: its raw stores are owned now
                return;
            }
        }
        au = au->context;
    }
    Au_initialize(obj);
}

AU_EXPORT Au_t __typeid(Au input) {
    Au_t i = isa(input);
    return i;
}

AU_EXPORT Au __convert(Au_t type, Au value) {
    Au_t vtype = isa(value);
    if (vtype == type)
        return value;
    return formatter(type, false, null, (Au)false, 0, "%o", value);
}

static bool au_num_value(Au v, f64* out) {
    Au_t t = isa(v);
    if      (t == typeid(f32)) *out = *(f32*)v;
    else if (t == typeid(f64)) *out = *(f64*)v;
    else if (t == typeid(i32)) *out = *(i32*)v;
    else if (t == typeid(i64)) *out = (f64)*(i64*)v;
    else if (t == typeid(u32)) *out = *(u32*)v;
    else if (t == typeid(u64)) *out = (f64)*(u64*)v;
    else if (t == typeid(i16)) *out = *(i16*)v;
    else if (t == typeid(u16)) *out = *(u16*)v;
    else if (t == typeid(i8))  *out = *(i8*) v;
    else if (t == typeid(u8))  *out = *(u8*) v;
    else return false;
    return true;
}

AU_EXPORT Au Au_mix(Au a, Au target, f64 amount) {
    // numeric scalars mix directly — primitives register no operator members
    f64 av, bv;
    if (au_num_value(a, &av) && au_num_value(target, &bv)) {
        f64  rv = av + (bv - av) * amount;
        Au_t ty = isa(a);
        if (ty == typeid(f32)) { f32 v = (f32)rv; return primitive(ty, &v); }
        if (ty == typeid(f64)) return _f64(rv);
        i64 iv = llround(rv);
        if (ty == typeid(i32)) { i32 v = (i32)iv; return primitive(ty, &v); }
        if (ty == typeid(i64)) return _i64(iv);
        if (ty == typeid(u32)) { u32 v = (u32)iv; return primitive(ty, &v); }
        if (ty == typeid(u64)) { u64 v = (u64)iv; return primitive(ty, &v); }
        if (ty == typeid(i16)) { i16 v = (i16)iv; return primitive(ty, &v); }
        if (ty == typeid(u16)) { u16 v = (u16)iv; return primitive(ty, &v); }
        if (ty == typeid(i8))  { i8  v = (i8) iv; return primitive(ty, &v); }
        if (ty == typeid(u8))  { u8  v = (u8) iv; return primitive(ty, &v); }
    }
    Au t_val = _f64(amount);
    Au diff  = __op(OPType__sub, target, a);
    Au scale = __op(OPType__mul, diff, t_val);
    Au result = __op(OPType__add, a, scale);
    drop(t_val);
    return result;
}

AU_EXPORT Au Au_member_ref(Au container, Au_t m) {
    if (m->member_type != AU_MEMBER_VAR) return null;
    return (Au)((char*)container + m->offset);
}

AU_EXPORT none mix_structs(Au_t type, Au dst, Au a, Au b, f64 t) {
    f64 inv = 1.0 - t;
    for (int i = 0; i < type->members.count; i++) {
        Au_t m = (Au_t)type->members.origin[i];
        if (m->member_type != AU_MEMBER_VAR) continue;
        Au_t  st = m->type;
        u32   o  = m->offset;
        char* pa = (char*)a   + o;
        char* pb = (char*)b   + o;
        char* po = (char*)dst + o;
             if (st == typeid(f32)) *(f32*)po = (f32)((f64)*(f32*)pa * inv + (f64)*(f32*)pb * t);
        else if (st == typeid(f64)) *(f64*)po = *(f64*)pa * inv + *(f64*)pb * t;
        else if (st == typeid(i32)) *(i32*)po = (i32)((f64)*(i32*)pa * inv + (f64)*(i32*)pb * t);
        else if (st == typeid(u32)) *(u32*)po = (u32)((f64)*(u32*)pa * inv + (f64)*(u32*)pb * t);
        else if (st == typeid(i16)) *(i16*)po = (i16)((f64)*(i16*)pa * inv + (f64)*(i16*)pb * t);
        else if (st == typeid(u16)) *(u16*)po = (u16)((f64)*(u16*)pa * inv + (f64)*(u16*)pb * t);
        else if (st == typeid(i8))  *(i8*) po = (i8) ((f64)*(i8*) pa * inv + (f64)*(i8*) pb * t);
        else if (st == typeid(u8))  *(u8*) po = (u8) ((f64)*(u8*) pa * inv + (f64)*(u8*) pb * t);
        else if (st == typeid(i64)) *(i64*)po = (i64)((f64)*(i64*)pa * inv + (f64)*(i64*)pb * t);
        else if (st == typeid(u64)) *(u64*)po = (u64)((f64)*(u64*)pa * inv + (f64)*(u64*)pb * t);
        else memcpy(po, (t < 0.5) ? (void*)pa : (void*)pb, st->typesize);
    }
}

AU_EXPORT Au __op(i32 optype, Au L, Au R) {
    Au_t type = isa(L);
    Au_t op_mem = null;
    Au_t search = type;
    while (search && !op_mem) {
        for (int i = 0; i < search->members.count; i++) {
            Au_t mem = (Au_t)search->members.origin[i];
            if (mem->operator_type == optype) {
                op_mem = mem;
                break;
            }
        }
        if (search->context == search) break;
        search = search->context;
    }
    static symbol op_names[] = { "?", "lmul", "ldiv", "lright", "lleft",
        "add", "sub", "mul", "div", "or", "and", "bitwise_or", "bitwise_and",
        "xor", "mod" };
    symbol op_name = (optype > 0 && optype <= 14) ? op_names[optype] : "?";
    assert(op_mem, "operator %s (%d) not found on type %s — generic Au operand; convert to a concrete type at the call site",
        op_name, optype, type->ident ? type->ident : "?");
    char*  type_bytes = (char*)type;
    void** ft = (void**)(type_bytes + offsetof(struct _Au_f, ft));
    typedef Au (*op_fn)(Au, Au);
    op_fn fn = (op_fn)ft[op_mem->member_index];
    return fn(L, R);
}

none serialize(Au_t type, string res, Au a) {
    if (type->traits & AU_TRAIT_PRIMITIVE) {
        char buf[128];
        int len = 0;
        if      (type == typeid(bool)) len = sprintf(buf, "%s", *(bool*)a ? "true" : "false");
        else if (type == typeid(i64)) len = sprintf(buf, "%lld", *(i64*)a);
        else if (type == typeid(num)) len = sprintf(buf, "%lld", *(i64*)a);
        else if (type == typeid(sz))  len = sprintf(buf, "%lld", *(sz*) a);
        else if (type == typeid(i32)) len = sprintf(buf, "%d",   *(i32*)a);
        else if (type == typeid(i16)) len = sprintf(buf, "%hd",  *(i16*)a);
        else if (type == typeid(i8))  len = sprintf(buf, "%hhd", *(i8*) a);
        else if (type == typeid(u64)) len = sprintf(buf, "%llu", *(u64*)a);
        else if (type == typeid(u32)) len = sprintf(buf, "%u",   *(u32*)a);
        else if (type == typeid(u16)) len = sprintf(buf, "%hu",  *(u16*)a);
        else if (type == typeid(u8))  len = sprintf(buf, "%hhu", *(u8*) a);
        // shortest form that keeps the digits given (4.5, not 4.500000);
        // a whole value keeps ".0" so it reads back as a float
        else if (type == typeid(f64) || type == typeid(f32)) {
            if (type == typeid(f64)) len = sprintf(buf, "%.15g", *(f64*)a);
            else                     len = sprintf(buf, "%.7g",  *(f32*)a);
            if (!strpbrk(buf, ".eEn")) len += sprintf(buf + len, ".0");
        }
        else if (type == typeid(cstr)) len = sprintf(buf, "%s",  *(cstr*)a);
        else if (type == typeid(unichar)) len = sprintf(buf, "%c",  *(unichar*)a);
        else if (type == typeid(symbol)) len = sprintf(buf, "%s",  *(cstr*)a);
        else if (type == typeid(hook)) len = sprintf(buf, "%p",  *(hook*)a);
        else {
            fault("implement primitive cast to str: %s", type->ident);
        }
        append(res, buf); // should allow for a -1 or len
    } else {
        string s = cast(string, a);
        if (s) {
            append(res, "\"");
            /// encode the characters
            concat(res, escape(s));
            append(res, "\"");
        } else
            append(res, "null");
    }
}

AU_EXPORT bool Au_member_set(Au a, Au_t m, Au value) {
    if (!(m->member_type == AU_MEMBER_VAR))
        return false;

    Au_t type         = isa(a);
    ARef member_ptr   = (ARef)member_slot(a, m);
    if (!member_ptr) return false;
    Au_t vtype        = isa(value);
    Au   vinfo        = head(value);

    if (m->type->is_struct) {
        // partial vectors are valid (e.g. gltf accessor min/max carries 1..4
        // elements depending on the accessor type, into a vec3f field) —
        // copy what fits and leave the remainder at its default.
        i64 vbytes = (i64)vtype->typesize * vinfo->count;
        i64 sz     = vbytes < (i64)m->type->typesize ? vbytes : (i64)m->type->typesize;
        memcpy(member_ptr, value, sz);
    } else if (m->type->is_enum || m->type->is_inlay || m->type->is_primitive) {
        Au_t ref = m->type->meta.a;
        verify(!m->type->is_struct || vtype == m->type ||
            vtype == ref,
            "%s: expected vmember_type (%s) to equal isa(value) (%s)",
            m->ident, ref->ident, vtype->ident);
        verify(!m->type->is_struct || vtype == m->type ||
            m->type->typesize == vtype->typesize * vinfo->count,
            "vector size mismatch for %s", m->ident);
        int sz = m->type->typesize < vtype->typesize ? 
            m->type->typesize : vtype->typesize;
        memcpy(member_ptr, value, sz);
    } else if ((Au)*member_ptr != value) {
        if (m->is_context) {
            *member_ptr = value;
        } else if (au_raw_props && au_member_owned(m)) {
            // construction: hold_members owns the slot after init
            *member_ptr = value;
        } else {
            Au old = *member_ptr;
            *member_ptr = Au_hold(value);
            Au_drop(old);
        }
    }
    Au_AF_set_member(a, m);
    return true;
}

// try to use this where possible
AU_EXPORT Au Au_member_object(Au a, Au_t m) {
    if (!(m->member_type == AU_MEMBER_VAR))
        return null; // we do this so much, that its useful as a filter in for statements

    bool is_primitive = (m->type->traits & AU_TRAIT_PRIMITIVE) != 0 ||
                        (m->type->traits & AU_TRAIT_STRUCT) != 0 ||
                        (m->type->traits & AU_TRAIT_ENUM) != 0;
    bool is_inlay     = (m->type->traits & AU_TRAIT_INLAY) != 0;
    Au result;
    ARef member_ptr = (ARef)member_slot(a, m);
    if (!member_ptr) return null;
    if (is_inlay || is_primitive) {
        result = alloc(m->type, 1, null, null, null, __FILE__, __LINE__, 0);
        memcpy(result, member_ptr, m->type->typesize);
        // issue with having a separate state with object header; it doesnt make enough sense, too
        //result = (Au)member_ptr;
    } else {
        result = *member_ptr;
    }
    return result;
}

// a struct's fields as text: [ x: 1.0, y: 2.0 ]
static void struct_text(Au_t t, string res, u8* ptr) {
    append(res, "[ ");
    bool once = false;
    for (num i = 0; i < t->members.count; i++) {
        Au_t m = (Au_t)t->members.origin[i];
        if (m->member_type != AU_MEMBER_VAR) continue;
        if (once) append(res, ", ");
        append(res, m->ident);
        append(res, ": ");
        u8* fp = ptr + m->offset;
        if (m->type->traits & (AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM))
            serialize(m->type, res, (Au)fp);
        else if (m->type->traits & AU_TRAIT_STRUCT)
            struct_text(m->type, res, fp);
        else {
            Au e = *(Au*)fp;
            string es = e ? Au_cast_string(e) : null;
            if (es) concat(res, es);
            else    append(res, "null");
        }
        once = true;
    }
    append(res, " ]");
}

AU_EXPORT string Au_cast_string(Au a) {
    Au_t type = isa(a);
    
    // convenient feature of new object abi
    if (type == typeid(Au_t_f)) {
        type = (Au_t)a;
        //return f(string, "wtf");
        if (type->is_pointer && !type->ident) {
            return f(string, "ref %s", type->src->ident);
        }
        return string(type->ident);
    } else if (!type) {
        verify(!a, "invalid type");
        return null;
    }

    Au a_header = header(a);
    bool  once = false; 
    if (instanceof(a, string)) return (string)a;
    // a list: its elements, [ 1, 2 ]; a byte list is its text
    if (instanceof(a, vector)) {
        vector v  = (vector)a;
        Au_t   et = vector_elem_type(v);
        num    n  = len(v);
        if (et == typeid(u8) || et == typeid(i8)) {
            num k = 0;
            while (k < n && ((cstr)vector_vget(v, 0))[k]) k++;
            return new(string, chars, (cstr)vector_vget(v, 0), ref_length, k);
        }
        string res = new(string, alloc, 64);
        append(res, n ? "[ " : "[");
        for (num i = 0; i < n; i++) {
            if (i) append(res, ", ");
            ARef slot = vector_vget(v, i);
            if (et->traits & (AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM))
                serialize(et, res, (Au)slot);
            else if (et->traits & AU_TRAIT_STRUCT)
                struct_text(et, res, (u8*)slot);
            else {
                Au e = *(Au*)slot;
                string es = e ? Au_cast_string(e) : null;
                if (es) concat(res, es);
                else    append(res, "null");
            }
        }
        append(res, n ? " ]" : "]");
        return res;
    }
    string res = new(string, alloc, 1024);
    if (type->traits & AU_TRAIT_PRIMITIVE)
        serialize(type, res, a);
    else {
        //append(res, type->ident);
        append(res, "[");
        for (num i = 0; i < type->members.count; i++) {
            Au_t m = (Au_t)type->members.origin[i];
            // todo: intern members wont be registered
            if (m->member_type == AU_MEMBER_VAR) {
                if (once)
                    append(res, ", ");
                u8*    ptr = (u8*)a + m->offset;
                Au inst = null;
                bool is_primitive = (m->type->traits & AU_TRAIT_PRIMITIVE) != 0;
                if (is_primitive)
                    inst = (Au)ptr;
                else
                    inst = *(Au*)ptr;
                Au inst_h = header(inst);
                append(res, m->ident);
                append(res, ":");
                if (is_primitive)
                    serialize(m->type, res, inst);
                else {
                    string s_value = inst ? Au_cast_string(inst) : null; /// isa may be called on this, but not primitive data
                    if (!s_value)
                        append(res, "null");
                    else {
                        if (instanceof(inst, string)) {
                            s_value = escape(s_value);
                            append(res, "\"");
                            concat(res, s_value);
                            append(res, "\"");
                        } else {
                            concat(res, s_value);
                        }
                    }
                }
                once = true;
            }
        }
        append(res, "]");
    }
    return res;
}

#define set_v() \
    Au_t type = isa(a); \
    if (type == typeid(i8))  *(i8*) a = (i8) v; \
    if (type == typeid(i16)) *(i16*)a = (i16)v; \
    if (type == typeid(i32)) *(i32*)a = (i32)v; \
    if (type == typeid(i64)) *(i64*)a = (i64)v; \
    if (type == typeid(u8))  *(u8*) a = (u8) v; \
    if (type == typeid(u16)) *(u16*)a = (u16)v; \
    if (type == typeid(u32)) *(u32*)a = (u32)v; \
    if (type == typeid(u64)) *(u64*)a = (u64)v; \
    if (type == typeid(f32)) *(f32*)a = (f32)v; \
    if (type == typeid(f64)) *(f64*)a = (f64)v; \
    return a;

AU_EXPORT Au numeric_with_i8 (Au a, i8   v) { set_v(); }
AU_EXPORT Au numeric_with_i16(Au a, i16  v) { set_v(); }
AU_EXPORT Au numeric_with_i32(Au a, i32  v) { set_v(); }
AU_EXPORT Au numeric_with_i64(Au a, i64  v) {
    Au_t type = isa(a);
    if (type == typeid(i8))  *(i8*) a = (i8) v;
    if (type == typeid(i16)) *(i16*)a = (i16)v;
    if (type == typeid(i32)) *(i32*)a = (i32)v; \
    if (type == typeid(i64)) *(i64*)a = (i64)v; \
    if (type == typeid(u8))  *(u8*) a = (u8) v; \
    if (type == typeid(u16)) *(u16*)a = (u16)v; \
    if (type == typeid(u32)) *(u32*)a = (u32)v; \
    if (type == typeid(u64)) *(u64*)a = (u64)v; \
    if (type == typeid(f32)) *(f32*)a = (f32)v; \
    if (type == typeid(f64)) *(f64*)a = (f64)v; \
    return a;
}
AU_EXPORT Au numeric_with_u8 (Au a, u8   v) { set_v(); }
AU_EXPORT Au numeric_with_u16(Au a, u16  v) { set_v(); }
AU_EXPORT Au numeric_with_u32(Au a, u32  v) { set_v(); }
AU_EXPORT Au numeric_with_u64(Au a, u64  v) { set_v(); }
AU_EXPORT Au numeric_with_f32(Au a, f32  v) { set_v(); }
AU_EXPORT Au numeric_with_f64(Au a, f64  v) { set_v(); }
AU_EXPORT Au numeric_with_bool(Au a, bool v) { set_v(); }
AU_EXPORT Au numeric_with_num(Au a, num  v) { set_v(); }

AU_EXPORT Au Au_method(Au_t type, cstr method_name, array args);

AU_EXPORT sz Au_len(Au a) {
    if (!a) return 0;
    Au_t t = isa(a);
    if (instanceof(t, string))     return ((string)a)->count;
    if (instanceof(t, collective)) return ((array) a)->count;
    if (t == typeid(cstr) || t == typeid(symbol) || t == typeid(cereal))
        return strlen((cstr)a);
    Au aa = header(a);
    return aa->count;
}

i32 Au_compare(Au a, Au b) {
    Au_t au = isa(a);
    Au_t btype = isa(b);
    if (au != btype) return ((ssize_t)au - (ssize_t)btype) < 0 ? -1 : 1;
    return memcmp(a, b, au->typesize);
}

AU_EXPORT num parse_formatter(cstr start, cstr res, num sz) {
    cstr scan = start;
    num index = 0;
    if (*scan == '%') {
        if (index < sz - 1)
            res[index++] = *scan++;
        while (*scan) {
            if (strchr("diouxXeEfFgGaAcspn%", *scan)) {
                if (index < sz - 1) res[index++] = *scan++;
                break;  // end of the format specifier
            } else if (strchr("0123456789.-+lhjztL*", *scan)) {
                if (index < sz - 1) res[index++] = *scan++;
            } else
                break;
        }
    }
    res[index] = 0;
    return (num)(scan - start);
}

Au formatter(Au_t type, bool print_info, handle ff, Au opt, int seq, symbol template, ...) {
    va_list args;
    va_start(args, template);
    Au r = vformatter(type, print_info, ff, opt, seq, template, args);
    va_end(args);
    return r;
}

// a progress line the terminal shows: cleared before a print
AU_EXPORT void (*au_print_prelude)(void) = NULL;
AU_EXPORT void (*au_print_after)(void)   = NULL;
// a copy of what is printed to the terminal, plain (a build's log)
AU_EXPORT FILE* au_print_mirror = NULL;

AU_EXPORT Au vformatter(Au_t type, bool print_info, handle ff, Au opt, int seq, symbol template, va_list args) {
    FILE* f = (FILE*)ff;
    string  res  = new(string, alloc, 1024);
    cstr    scan = (cstr)template;
    bool write_ln = (i64)opt == true;
    bool is_input = (f == stdin);
    string  field = (!is_input && !write_ln && opt) ? instanceof(opt, string) : null;
    
    while (*scan) {
        /// format %o as Au's string cast
        char cmd[8] = { *scan, *(scan + 1), 0 };
        int column_size = 0;
        int skip = 0;
        int f = cmd[1];
        /// column size formatting
        if (cmd[0] == '%' && (cmd[1] == '-' || isdigit(cmd[1]))) {
            /// register to fill this space
            for (int n = 1; n; n++) {
                if (cmd[n] && !isdigit(cmd[1 + n])) {
                    int column_digits = 1 + n;
                    verify(column_digits < 32, "column size out of range");
                    char val[32];
                    memcpy(val, scan + 1, column_digits);
                    val[column_digits] = 0;
                    column_size = atoi(val);
                    skip = 1 + column_digits + 1;
                    cmd[1] = scan[skip - 1];
                    break;
                }
            }
        }
        if (cmd[0] == '%' && cmd[1] == 'o') {
            Au arg = va_arg(args, Au);
            string   a;
            Au_t isa_arg = isa(arg);
            bool success = !arg || isa_arg;
            verify(!arg || isa_arg, "unexpected null isa on object");
            if (isa_arg == typeid(Au_t_f) || isa_arg == (Au_t)arg) {
                if (!arg) {
                    a = string("null");
                } else {
                    Au_t au = (Au_t)arg;
                    if (au->is_pointer && !au->ident && au->src)
                        a = f(string, "ref %s", au->src->ident ? au->src->ident : "?");
                    else
                        a = string(au->ident ? au->ident : "(anon)");
                }
            } else
                a = arg ? cast(string, arg) : string((symbol)"null");
            num    len = a->count;
            reserve(res, len);
            if (column_size < 0) {
                for (int i = 0; i < -column_size - len; i++)
                    ((cstr)res->chars)[res->count++] = ' ';
            }
            memcpy((cstr)&res->chars[res->count], a->chars, len);
            res->count += len;
            if (column_size) {
                for (int i = 0; i < column_size - len; i++)
                    ((cstr)res->chars)[res->count++] = ' ';
            }
            scan     += skip ? skip : 2; // Skip over %o
        } else {
            /// format with vsnprintf
            const char* next_percent = strchr(scan, '%');
            num segment_len = next_percent ? (num)(next_percent - scan) : (num)strlen(scan);
            reserve(res, segment_len);
            memcpy((cstr)&res->chars[res->count], scan, segment_len);
            res->count += segment_len;
            scan     += segment_len;
            if (*scan == '%') {
                if (*(scan + 1) == 'o')
                    continue;
                char formatter[128];
                int symbol_len = parse_formatter(scan, formatter, 128);
                // the argument is taken ONCE: a retry after growing the
                // buffer must not pull the next one and shift the rest
                char   conv = formatter[symbol_len - 1];
                double dv = 0; int iv = 0; long long lv = 0; none* pv = null;
                int    kind = strchr("fFgGeEaA", conv) ? 0 :
                              strchr("diouxXc", conv)  ? 1 :
                              conv == '%'              ? 4 : 2;
                // l, ll, j, z, t: a 64 bit integer, as printf takes it
                if (kind == 1 && strpbrk(formatter, "ljzt")) kind = 3;
                if      (kind == 0) dv = va_arg(args, double);
                else if (kind == 1) iv = va_arg(args, int);
                else if (kind == 3) lv = va_arg(args, long long);
                else if (kind == 2) pv = va_arg(args, none*);
                for (;;) {
                    num f_len = 0;
                    num avail = res->alloc - res->count;
                    cstr  end = (cstr)&res->chars[res->count];
                    if      (kind == 0) f_len = snprintf(end, avail, formatter, dv);
                    else if (kind == 1) f_len = snprintf(end, avail, formatter, iv);
                    else if (kind == 3) f_len = snprintf(end, avail, formatter, lv);
                    else if (kind == 4) f_len = snprintf(end, avail, "%%");
                    else                f_len = snprintf(end, avail, formatter, pv);
                    // snprintf counts the text; the terminator needs one more
                    if (f_len >= avail) {
                        reserve(res, res->alloc << 1);
                        continue;
                    }
                    res->count += f_len;
                    break;
                }
                scan += symbol_len;
            }
        }
    }
    bool symbolic_logging = false;
    
    // handle generic logging with type and function name labels, ability to filter based on log_funcs global map
    // map is setup with *:true on debug builds, unless we explicitly listen
    if (f && field && print_info) {
        char info[256];
        symbolic_logging = true;
        Au fvalue = get(log_funcs, (Au)field); // make get be harmless to map; null is absolutely fine identity wise to understand that
        int    l      = 0;
        string tname  = null;
        string fname  = field;
        static string  asterick = null;
        if (!asterick) asterick = hold(string("*"));
        bool   listen = fvalue ? cast(bool, fvalue) : false;
        if ((l = index_of(fname, "_")) > 1) {
            tname = mid(fname, 0, l);
            fname = mid(fname, l + 1, len(fname) - (l + 1));
            if (!listen && (contains(log_funcs, (Au)tname) || contains(log_funcs, (Au)fname)))
                listen = true;
        }
        if (!listen && !contains(log_funcs, (Au)asterick)) return null;
        if (au_print_prelude) au_print_prelude();
        // write type / function
        if (tname)
            sprintf(info, "\x1b[34m%s::%s [%i]\x1b[21G \x1b[0m", tname->chars, fname->chars, seq);
        else
            sprintf(info, "\x1b[34m%s [%i]\x1b[21G \x1b[0m", fname->chars, seq);

        // based on the number of columns left, we need to isue multiple prints starting at 30
        fwrite(info, strlen(info), 1, f);
    } else if (f && field) {
        write_ln = true;
    }

    bool term = f == stdout || f == stderr;
    if (term && !symbolic_logging && au_print_prelude) au_print_prelude();
    // only errors reach stderr here: red
    if (f == stderr)
        fputs("\033[38;2;255;140;140m", f);

    if (f) {
        // based on the number of columns left, we need to isue multiple prints starting at 30
        // write message
        /*
        string prepend = string(alloc, 32);

        char label[64];
        snprintf(label, sizeof(label), "[ %i ]", seq);
        append(prepend, label);
        concat(prepend, res);
        res = prepend;
        */

        string_writef(res, f, false);
        if (symbolic_logging || write_ln) {
            fwrite("\n", 1, 1, f);
            fflush(f);
        }

    }
    
    if (f == stderr) {
        fwrite("\033[0m", 4, 1, f); // ANSI reset
        fflush(f);
    }
    if (term && au_print_mirror && res) {
        string_writef(res, au_print_mirror, false);
        if (!res->count || res->chars[res->count - 1] != '\n')
            fwrite("\n", 1, 1, au_print_mirror);
        fflush(au_print_mirror);
    }
    if (term && au_print_after) {
        fflush(f);
        au_print_after();
    }

    if (type && (type->traits & AU_TRAIT_ENUM)) {
        // convert res to instance of this enum
        i32 v = evalue(type, (cstr)res->chars);
        return primitive(typeid(i32), &v);
    }
    if (type && is_struct((Au)type))
        return construct_with(type, (Au)res, null);

    return type ? (Au)
        ((Au_f*)type)->ft.with_cereal(alloc(type, 1, null, null, null, __FILE__, __LINE__, 0), (cereal) { .value = (cstr)res->chars }) :
        (Au)res;
}

// a UTF-8 sequence's code point and byte count (0: not one)
static u32 utf8_point(const u8* s, int* n) {
    u8 c = s[0];
    int k = (c >= 0xF0 && c < 0xF8) ? 4 : (c >= 0xE0) ? 3
          : (c >= 0xC2 && c < 0xE0) ? 2 : 0;
    if (c >= 0xF8) k = 0;
    u32 cp = (k == 4) ? (c & 7) : (k == 3) ? (c & 15) : (c & 31);
    for (int i = 1; i < k; i++) {
        if ((s[i] & 0xC0) != 0x80) { *n = 0; return 0; }
        cp = (cp << 6) | (s[i] & 63);
    }
    *n = k;
    return cp;
}

// beyond ASCII, a letter unless it is space, punctuation or a symbol
static bool point_is_letter(u32 cp) {
    if (cp < 0xC0)                    return cp == 0xAA || cp == 0xB5
                                          || cp == 0xBA;
    if (cp == 0xD7 || cp == 0xF7)     return false;    // × ÷
    if (cp >= 0x2000 && cp <= 0x2BFF) return false;    // punctuation, symbols, arrows
    if (cp >= 0x2E00 && cp <= 0x2E7F) return false;    // more punctuation
    if (cp >= 0x3000 && cp <= 0x3003) return false;    // CJK space 、。〃
    if (cp >= 0x3008 && cp <= 0x3020) return false;    // CJK brackets 「」【】
    if (cp == 0x3030 || cp == 0x303D) return false;
    if (cp >= 0xFE10 && cp <= 0xFE6F) return false;    // vertical, small forms
    if (cp >= 0xFF01 && cp <= 0xFF0F) return false;    // fullwidth ！＂…／
    if (cp >= 0xFF1A && cp <= 0xFF20) return false;    // fullwidth ：；＜＝＞？＠
    if (cp >= 0xFF3B && cp <= 0xFF40) return false;
    if (cp >= 0xFF5B && cp <= 0xFF65) return false;
    if (cp == 0xFEFF || (cp >= 0xFFF0 && cp <= 0xFFFF)) return false;
    if (cp >= 0x1F000 && cp <= 0x1FAFF) return false;  // emoji, pictographs
    if (cp >= 0xE000 && cp <= 0xF8FF)   return false;  // private use
    return true;
}

// the bytes of the name character at s (0: none); first: may start one
AU_EXPORT int au_name_len(const char* s, int first) {
    if (!s || !*s) return 0;
    u8 c = (u8)s[0];
    if (c < 0x80)
        return (isalpha(c) || c == '_' || (!first && isdigit(c))) ? 1 : 0;
    int n = 0;
    u32 cp = utf8_point((const u8*)s, &n);
    return (n && point_is_letter(cp)) ? n : 0;
}

#include "nfc.h"

#define NFC_ROWS(t) (int)(sizeof(t) / sizeof(t[0]))

// hangul syllables compose by arithmetic, not by table
enum { H_S = 0xAC00, H_L = 0x1100, H_V = 0x1161, H_T = 0x11A7,
       H_LN = 19, H_VN = 21, H_TN = 28, H_N = 11172 };

static int nfc_class(u32 cp) {
    int lo = 0, hi = NFC_ROWS(nfc_ccc) - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if      (cp < nfc_ccc[m][0]) hi = m - 1;
        else if (cp > nfc_ccc[m][1]) lo = m + 1;
        else return (int)nfc_ccc[m][2];
    }
    return 0;
}

// cp's canonical decomposition, whole, onto out
static void nfc_decompose(u32 cp, u32* out, int* n) {
    if (cp >= H_S && cp < H_S + H_N) {
        u32 si = cp - H_S;
        out[(*n)++] = H_L + si / (H_VN * H_TN);
        out[(*n)++] = H_V + (si % (H_VN * H_TN)) / H_TN;
        if (si % H_TN) out[(*n)++] = H_T + si % H_TN;
        return;
    }
    int lo = 0, hi = NFC_ROWS(nfc_decomp) - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if      (cp < nfc_decomp[m][0]) hi = m - 1;
        else if (cp > nfc_decomp[m][0]) lo = m + 1;
        else {
            nfc_decompose(nfc_decomp[m][1], out, n);
            if (nfc_decomp[m][2]) nfc_decompose(nfc_decomp[m][2], out, n);
            return;
        }
    }
    out[(*n)++] = cp;
}

// the primary composite of a and b, else 0
static u32 nfc_pair(u32 a, u32 b) {
    if (a >= H_L && a < H_L + H_LN && b >= H_V && b < H_V + H_VN)
        return H_S + ((a - H_L) * H_VN + (b - H_V)) * H_TN;
    if (a >= H_S && a < H_S + H_N && (a - H_S) % H_TN == 0 &&
            b > H_T && b < H_T + H_TN)
        return a + (b - H_T);
    int lo = 0, hi = NFC_ROWS(nfc_comp) - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        u32 ma = nfc_comp[m][0], mb = nfc_comp[m][1];
        if      (a < ma || (a == ma && b < mb)) hi = m - 1;
        else if (a > ma || (a == ma && b > mb)) lo = m + 1;
        else return nfc_comp[m][2];
    }
    return 0;
}

// decompose, put marks in canonical order, compose (UAX #15)
AU_EXPORT char* au_nfc(const char* s) {
    if (!s) return null;
    size_t len = strlen(s);
    bool ascii = true;
    for (size_t i = 0; i < len; i++)
        if ((u8)s[i] >= 0x80) { ascii = false; break; }
    if (ascii) return null;
    u32* cp = (u32*)malloc((len * 4 + 4) * sizeof(u32));
    int  n  = 0;
    for (size_t i = 0; i < len; ) {
        int k = 0;
        u32 c = utf8_point((const u8*)&s[i], &k);
        if (!k) { c = (u8)s[i]; k = 1; }
        nfc_decompose(c, cp, &n);
        i += k;
    }
    for (int i = 1; i < n; i++) {
        int c = nfc_class(cp[i]);
        for (int j = i; c && j > 0 && nfc_class(cp[j - 1]) > c; j--) {
            u32 t = cp[j]; cp[j] = cp[j - 1]; cp[j - 1] = t;
        }
    }
    int out = 0;
    if (n) {
        int at = 0, last = nfc_class(cp[0]) ? 256 : 0;
        out = 1;
        for (int i = 1; i < n; i++) {
            u32 ch = cp[i];
            int cc = nfc_class(ch);
            u32 cm = nfc_pair(cp[at], ch);
            if (cm && (last == 0 || last < cc)) {
                cp[at] = cm;
                continue;
            }
            if (cc == 0) at = out;
            last = cc;
            cp[out++] = ch;
        }
    }
    char* r = (char*)malloc(out * 4 + 1);
    int   w = 0;
    for (int i = 0; i < out; i++) {
        u32 c = cp[i];
        if (c < 0x80) r[w++] = (char)c;
        else if (c < 0x800) {
            r[w++] = (char)(0xC0 | (c >> 6));
            r[w++] = (char)(0x80 | (c & 63));
        } else if (c < 0x10000) {
            r[w++] = (char)(0xE0 | (c >> 12));
            r[w++] = (char)(0x80 | ((c >> 6) & 63));
            r[w++] = (char)(0x80 | (c & 63));
        } else {
            r[w++] = (char)(0xF0 | (c >> 18));
            r[w++] = (char)(0x80 | ((c >> 12) & 63));
            r[w++] = (char)(0x80 | ((c >> 6) & 63));
            r[w++] = (char)(0x80 | (c & 63));
        }
    }
    r[w] = 0;
    free(cp);
    if ((size_t)w == len && !memcmp(r, s, len)) {
        free(r);
        return null;
    }
    return r;
}

AU_EXPORT int au_name_start(const char* s) { return au_name_len(s, 1) > 0; }
AU_EXPORT int au_name_char (const char* s) { return au_name_len(s, 0) > 0; }

AU_EXPORT u64 fnv1a_hash(const none* data, size_t length, u64 hash) {
    const u8* bytes = (const u8*)data;
    for (size_t i = 0; i < length; ++i) {
        hash ^= bytes[i];  // xor bottom with current byte
        hash *= FNV_PRIME; // multiply by FNV prime
    }
    return hash;
}

AU_EXPORT list   list_copy(list a) {
    list  b = new(list);
    for (item i = a->first; i; i = i->next)
        push(b, i->value);
    return b;
}

AU_EXPORT u64 item_hash(item f) {
    return Au_hash(f->key ? f->key : f->value);
}

AU_EXPORT none item_init(item a) {
}

AU_EXPORT num clamp(num i, num mn, num mx) {
    if (i < mn) return mn;
    if (i > mx) return mx;
    return i;
}

AU_EXPORT real clampf(real i, real mn, real mx) {
    if (i < mn) return mn;
    if (i > mx) return mx;
    return i;
}

AU_EXPORT none vector_init(vector a);
AU_EXPORT Au   vector_push(vector a, Au value);
static i64 vector_stride(vector a);

// grow the vector's user-space `origin` buffer to hold at least `alloc` elements.
// the buffer is sized in `vdata_stride` units (scalar size for primitive vectors,
// pointer size for object vectors). updates a->alloc; leaves a->count alone.
static void vector_grow(vector a, sz alloc) {
    if (alloc <= a->alloc) return;
    sz   stride = vector_stride(a);
    u8*  prev   = (u8*)a->origin;
    u8*  data   = calloc(alloc, stride);
    if (prev && a->count > 0)
        memcpy(data, prev, a->count * stride);
    if (prev && prev != vector_inline(a)) free(prev);
    a->origin = (Au*)data;
    a->alloc  = alloc;
}

AU_EXPORT vector vector_with_i32(vector a, i32 count) {
    vector_grow(a, count);
    return a;
}

AU_EXPORT sz vector_len(vector a) {
    return a->count;
}

// we want hashmap to do less memory refs than map; also no ordering needed
AU_EXPORT none store_init(store a) {
    Au_t au = isa(a);
    int sz = sizeof(struct _store);
    if (a->hsize <= 0) a->hsize = 4096;
    if (a->hsize) a->hlist = (item*)calloc(a->hsize, sizeof(item));
}

AU_EXPORT none store_dealloc(store a) {
    for (int h = 0; h < a->hsize; h++) {
        item n = null;
        for (item i = a->hlist[h]; i; i = n) {
            n = i->next;
            if (!a->unmanaged) Au_drop(i->value);
            drop(i);
        }
    }
    a->count = 0;
}

AU_EXPORT Au store_get(store a, Au key) {
    item f = a->hlist[store_index(a, (size_t)(uintptr_t)key)];
    for (item i = f; i; i = i->next) {
        if (i->key == key)
            return i->value;
    }
    return null;
}

// writers serialize; get() stays lockless (head-publish insert)
static pthread_mutex_t store_wlock = PTHREAD_MUTEX_INITIALIZER;

AU_EXPORT none store_set(store a, Au key, Au val) {
    pthread_mutex_lock(&store_wlock);
    item *loc = &a->hlist[store_index(a, (size_t)(uintptr_t)key)];
    item f = *loc;
    for (item i = f; i; i = i->next) {
        if (i->key == key) {
            i->value = a->unmanaged ? val : Au_hold(val);
            // prev ref leaks: a lockless reader may still hold it
            pthread_mutex_unlock(&store_wlock);
            return;
        }
    }
    item i = (item)Au_hold((Au)item(key, key, value, a->unmanaged ? val : Au_hold(val)));
    if (f) {
        i->next = *loc;
        (*loc)->prev = i;
    }
    __atomic_store_n(loc, i, __ATOMIC_RELEASE);
    a->count++;
    pthread_mutex_unlock(&store_wlock);
}

AU_EXPORT none store_rm(store a, Au key) {
    pthread_mutex_lock(&store_wlock);
    item *loc = &a->hlist[store_index(a, (size_t)(uintptr_t)key)];
    item  f   = *loc;
    for (item i = f; i; i = i->next) {
        if (i->key == key) {
            if (i->prev) {
                i->prev->next = i->next;
            } else
                *loc = i->next;
            
            if (i->next) {
                i->next->prev = i->prev;
            }
            
            a->count--;
            if (!a->unmanaged) Au_drop(i->value);
            drop(i);
            pthread_mutex_unlock(&store_wlock);
            return;
        }
    }
    pthread_mutex_unlock(&store_wlock);
}


AU_EXPORT none map_init(map m) {
    if (m->hsize <= 0) m->hsize = 256;
    if (m->hsize) m->hlist = (item*)calloc(m->hsize, sizeof(item));
    m->assorted = true;
}

AU_EXPORT map map_copy(map m) {
    map a = map(hsize, 16, assorted, m->assorted, unmanaged, m->unmanaged);
    pairs(m, i) {
        set(a, i->key, i->value);
    }
    return a;
}

AU_EXPORT none map_dealloc(map m) {
    clear(m);
    free(m->hlist);
}

AU_EXPORT item map_lookup(map m, Au k) {
    if (!m->hlist) {
        u64 h = Au_hash(k);
        for (item i = m->first; i; i = i->next)
            if (i->h == h && (m->hash_only || au_key_compare(i->key, k) == 0))
                return i;
        return null;
    }
    item* hlist = m->hlist;
    Au_t k_type = isa(k);
    u64 h = Au_hash(k);
    i64 b = h % m->hsize;
    for (item i = hlist[b]; i; i = i->next) {
        if (i->h == h && (m->hash_only || au_key_compare(i->key, k) == 0))
            return i;
    }
    return null;
}

AU_EXPORT bool map_contains(map m, Au k) {
    return map_lookup(m, k) != null;
}

Au map_get(map m, Au k) {
    item i = map_lookup(m, k);
    return i ? i->value : null;
}

AU_EXPORT item map_fetch(map m, Au k) {
    item i = map_lookup(m, k);
    if (!i) {
        u64 h = Au_hash(k);
        i64 b = h % m->hsize;

        ((item*)m->hlist)[b] = i = hold(
            item(next, ((item*)m->hlist)[b],
                key, hold(k), h, h)); // keys are the map's index — ALWAYS owned
        if (m->hsize == 0)
            m->count++;
    }
    return i;
}

AU_EXPORT Au map_value_by_index(map m, num idx) {
    int i = 0;
    pairs(m, ii) {
        if (i++ == idx)
            return ii->value;
    }
    return null;
}

AU_EXPORT Au list_push(list a, Au e);

// equal when the same keys hold values that compare equal
AU_EXPORT num map_compare(map a, map b) {
    if (a == b) return 0;
    if (!a || !b) return a ? 1 : -1;
    if (a->count != b->count) return a->count < b->count ? -1 : 1;
    pairs(a, i) {
        Au v = map_get(b, i->key);
        if (i->value == v) continue;
        if (!i->value || !v) return i->value ? 1 : -1;
        // a value type with no compare of its own (a plain class) compares
        // by identity: the raw dispatch jumped to a null compare
        num c = au_key_compare(i->value, v);
        if (c != 0) return c;
    }
    return 0;
}

// n buckets for a map about to hold many keys, its entries (if
// any) moved by the hash each keeps; called once, by its maker
AU_EXPORT none map_reserve(map m, i32 n) {
    if (n <= m->hsize) return;
    item* nl = (item*)calloc(n, sizeof(item));
    item* ol = (item*)m->hlist;
    if (ol)
        for (i32 b = 0; b < m->hsize; b++)
            for (item i = ol[b]; i; ) {
                item next = i->next;
                u64  nb   = (u64)i->h % (u64)n;
                i->next   = nl[nb];
                nl[nb]    = i;
                i         = next;
            }
    free(ol);
    m->hlist = nl;
    m->hsize = n;
}

AU_EXPORT none map_set(map m, Au k, Au v) {
    if (!m->hlist) m->hlist = (item*)calloc(m->hsize, sizeof(item));
    item i = map_fetch(m, k);
    Au_t vtype = m->unmanaged ? null : isa(v);
    Au info = head(m);

    bool allowed = m->unmanaged || !m->last_type || m->last_type == vtype || m->assorted;
    verify(allowed,
        "unassorted map set to differing type: %s, previous: %s (%s:%i)",
        vtype->ident, m->last_type->ident, info->source, info->line);
    m->last_type = vtype;
    
    item ref = (item)i->ref;
    if (ref && i->value == v) return;
    if (!m->unmanaged && i->value) drop(i->value);
    i->value = m->unmanaged ? v : Au_hold(v);
    if (ref) {
        if (!m->unmanaged && ref->value) drop(ref->value);
        ref->value = m->unmanaged ? v : Au_hold(v);
    } else {
        ref = (item)list_push((list)m, v);
        ref->key = Au_hold(k);
        ref->ref = (Au)i; // these reference each other
        i->ref = (Au)ref;
    }
}

AU_EXPORT none map_rm_item(map m, item i) {
    item ref = (item)i->ref;
    // keys are always owned; unmanaged borrows VALUES only
    if (i->key)   drop(i->key);
    if (ref && ref->key) drop(ref->key);
    if (!m->unmanaged) {
        if (i->value) drop(i->value);
        if (ref && ref->value) drop(ref->value);
    }
    if (ref) {
        list_remove_item((list)m, ref);
        drop(ref);
    }
    drop(i);
}

AU_EXPORT none map_rm(map m, Au k) {
    u64  h    = Au_hash(k);
    i64  b    = h % m->hsize;
    item prev = null;
    if (m->hlist)
        for (item i = ((item*)m->hlist)[b]; i; i = i->next) {
            if (i->h == h && (m->hash_only || au_key_compare(i->key, k) == 0)) {
                if (prev) {
                    prev->next = i->next;
                } else {
                    ((item*)m->hlist)[b] = i->next;
                }
                map_rm_item(m, i);
                return;
            }
            prev = i;
        }
}

AU_EXPORT none map_clear(map m) {
    if (m->hlist) {
        for (int b = 0; b < m->hsize; b++) {
            item cur = ((item*)m->hlist)[b];
            // clear empties the hash table along with its items
            ((item*)m->hlist)[b] = null;
            while (cur) {
                item next = cur->next;
                map_rm_item(m, cur);
                cur = next;
            }
        }
    }
}

AU_EXPORT sz map_len(map a) {
    return a->count;
}

// find out how these two get mixed up on import
AU_EXPORT Au map_getter_sz(map a, sz index) {
    assert(index >= 0 && index < a->count, "index out of range");
    item i = (item)list_value_by_index((list)a, (Au)_sz(index));
    return i ? i->value : null;
}

AU_EXPORT Au map_getter_Au(map a, Au key) {
    return map_get(a, key);
}

AU_EXPORT none map_setter(map a, Au key, Au value, i32 op) {
    if (op == OPType__assign) {
        map_set(a, key, value);
    } else {
        Au existing = map_get(a, key);
        verify(existing, "setter: key not found for compound assignment");
        map_set(a, key, value);
    }
}

AU_EXPORT map map_with_i32(map a, i32 size) {
    a->hsize = size;
    return a;
}

AU_EXPORT string map_cast_string(map a) {
    string res  = string(alloc, 1024);
    bool   once = false;
    for (item i = a->first; i; i = i->next) {
        string key   = cast(string, i->key);
        string value = cast(string, i->value);
        if (once) append(res, " ");
        append(res, key->chars);
        append(res, ":");
        append(res, value->chars);
        once = true;
    }
    return res;
}

AU_EXPORT none map_concat(map a, map b) {
    pairs(b, e) set(a, e->key, e->value);
}

AU_EXPORT bool map_cast_bool(map a) {
    return a->count > 0;
}

AU_EXPORT map map_of(symbol first_key, ...) {
    map a = map(hsize, 16, assorted, true);
    va_list args;
    va_start(args, first_key);
    symbol key = first_key;
    if (!key) return a;
    for (;;) {
        Au arg = va_arg(args, Au);
        set(a, (Au)string(key), arg);
        key = va_arg(args, cstr);
        if (key == null)
            break;
    }
    return a;
}

AU_EXPORT srcfile srcfile_with_Au(srcfile a, Au obj) {
    a->obj = obj;
    return a;
}

AU_EXPORT string srcfile_cast_string(srcfile a) {
    Au i = head(a->obj);
    return f(string, "%s:%i", i->source, i->line);
}


AU_EXPORT bool string_is_numeric(string a) {
    return a->chars[0] == '-' ||
          (a->chars[0] >= '0' && a->chars[0] <= '9');
}

AU_EXPORT i32 string_first(string a) {
    return a->count ? a->chars[0] : 0;
}

AU_EXPORT i32 string_last(string a) {
    return a->count ? a->chars[a->count - 1] : 0;
}

AU_EXPORT f64 string_real_value(string a) {
    double v = 0.0;
    sscanf(a->chars, "%lf", &v);
    return v;
}


AU_EXPORT string string_ucase(string a) {
    string res = string(a->chars);
    for (cstr s = (cstr)res->chars; *s; ++s) *s = toupper((unsigned char)*s);
    return res;
}

AU_EXPORT string string_lcase(string a) {
    string res = string(a->chars);
    for (cstr s = (cstr)res->chars; *s; ++s) *s = tolower((unsigned char)*s);
    return res;
}

AU_EXPORT string string_escape(string input) {
    struct {
        char   ascii;
        symbol escape;
    } escape_map[] = {
        {'\n', "\\n"},
        {'\t', "\\t"},
        {'\"', "\\\""},
        {'\\', "\\\\"},
        {'\r', "\\r"}
    };
    int escape_count = sizeof(escape_map) / sizeof(escape_map[0]);
    int input_len    = len(input);
    int extra_space  = 0;
    for (int i = 0; i < input_len; i++)
        for (int j = 0; j < escape_count; j++)
            if (input->chars[i] == escape_map[j].ascii) {
                extra_space += strlen(escape_map[j].escape) - 1;
                break;
            }

    // allocate memory for escaped string with applied space
    cstr escaped = calloc(input_len + extra_space + 1, 1);
    if (!escaped) return NULL;

    // fill escaped string
    int pos = 0;
    for (int i = 0; i < input_len; i++) {
        bool found = false;
        for (int j = 0; j < escape_count; j++) {
            if (input->chars[i] == escape_map[j].ascii) {
                const char *escape_seq = escape_map[j].escape;
                int len = strlen(escape_seq);
                strncpy(escaped + pos, escape_seq, len);
                pos += len;
                found = true;
                break;
            }
        }
        if (!found) escaped[pos++] = input->chars[i];
    }
    escaped[pos] = '\0';
    string res = string((symbol)escaped); /// with cstr constructor, it does not 'copy' but takes over life cycle
    free(escaped);
    return res;
}

AU_EXPORT string string_unescape(string input) {
    int input_len = len(input);
    cstr buf = calloc(input_len + 1, 1);
    int pos = 0;
    for (int i = 0; i < input_len; i++) {
        if (input->chars[i] == '\\' && i + 1 < input_len) {
            switch (input->chars[i + 1]) {
                case 'n':  buf[pos++] = '\n'; i++; break;
                case 'r':  buf[pos++] = '\r'; i++; break;
                case 't':  buf[pos++] = '\t'; i++; break;
                // octal escape: \ followed by 1-3 octal digits (e.g. \033 = ESC, \0 = nul)
                case '0': case '1': case '2': case '3':
                case '4': case '5': case '6': case '7': {
                    int oct = 0, d = 0;
                    while (d < 3 && i + 1 + d < input_len &&
                           input->chars[i + 1 + d] >= '0' &&
                           input->chars[i + 1 + d] <= '7') {
                        oct = oct * 8 + (input->chars[i + 1 + d] - '0');
                        d++;
                    }
                    buf[pos++] = (char)oct;
                    i += d;
                    break;
                }
                case '\\': buf[pos++] = '\\'; i++; break;
                case '\'': buf[pos++] = '\''; i++; break;
                case '"':  buf[pos++] = '"';  i++; break;
                case 'x': {
                    int h = 0;
                    char hex[3] = {0};
                    if (i + 2 < input_len && isxdigit(input->chars[i + 2]))
                        hex[h++] = input->chars[i + 2];
                    if (i + 3 < input_len && isxdigit(input->chars[i + 3]))
                        hex[h++] = input->chars[i + 3];
                    if (h > 0) {
                        buf[pos++] = (char)strtol(hex, NULL, 16);
                        i += 1 + h;
                    } else {
                        buf[pos++] = input->chars[i];
                    }
                    break;
                }
                default:   buf[pos++] = input->chars[i]; break;
            }
        } else {
            buf[pos++] = input->chars[i];
        }
    }
    buf[pos] = '\0';
    string res = string(chars, buf, ref_length, pos);
    free(buf);
    return res;
}

// the last strings handed to free, so a crash inside one can say where
// that string was made. au_crash_notes prints them from a signal handler
typedef struct { void* chars; cstr src; int line; int seq;
                 long long alloc; long long count; char text[28]; } au_free_note;
static au_free_note au_free_ring[24];
static int          au_free_ix = 0;

AU_EXPORT none au_crash_notes() {
    fprintf(stderr, "\nlast strings freed (newest first):\n");
    for (int i = 0; i < 24; i++) {
        int k = (au_free_ix - 1 - i + 48) % 24;
        au_free_note* n = &au_free_ring[k];
        if (!n->chars) continue;
        fprintf(stderr, "  chars=%p alloc=%lld count=%lld at %s:%d#%d '%s'\n",
            n->chars, n->alloc, n->count, n->src ? n->src : "?", n->line, n->seq, n->text);
    }
    fflush(stderr);
}

AU_EXPORT none  string_dealloc(string a) {
    object h = (object)head(a);
    au_free_note* n = &au_free_ring[au_free_ix];
    au_free_ix = (au_free_ix + 1) % 24;
    n->chars = (void*)a->chars;
    n->src   = h->source;
    n->line  = h->line;
    n->seq   = h->sequence;
    n->alloc = (long long)a->alloc;
    n->count = (long long)a->count;
    n->text[0] = 0;
    if (a->chars) { strncpy(n->text, (cstr)a->chars, 27); n->text[27] = 0; }
    free((cstr)a->chars);
}
AU_EXPORT num   string_compare(string a, string b) { au_dead_check((Au)a, "compare"); au_dead_check((Au)b, "compare"); if (a == b) return 0; if (!a || !b) return a ? 1 : -1; return strcmp(a->chars, b->chars); } // TEMP-TRACE
AU_EXPORT num   string_cmp    (string a, symbol b) { return strcmp(a->chars, b); }
AU_EXPORT bool  string_eq     (string a, symbol b) { return strcmp(a->chars, b) == 0; }

AU_EXPORT string string_copy(string a) {
    return string((symbol)a->chars);
}

AU_EXPORT bool inherits(Au_t src, Au_t check) {
    if (!src) return false;
    if (src->member_type == AU_MEMBER_VAR)
        src = src->src;
    while (src && src->is_alias && src->src && src->src != src)
        src = src->src;
    while (check && check->is_alias && check->src && check->src != check)
        check = check->src;
    while (src && src != typeid(Au)) {
        if (src == check) return true;
        if (src->context == src) break;
        src = src->context;
    }
    if (src == typeid(Au) && check == typeid(Au))
        return true;
    return src == check;
}

static inline char just_a_dash(char a) {
    return a == '-' ? '_' : a;
}

AU_EXPORT array string_split_parts(string a) {
    array  res = array(alloc, 32);
    cstr   s   = (cstr)a->chars;
    string buf = string(alloc, 256);

    while (*s) {
        if (*s == '{' && s[1] == '{') {
            append(buf, "{");
            s += 2;
        } else if (*s == '}' && s[1] == '}') {
            append(buf, "}");
            s += 2;
        } else if (*s == '{') {
            // flush literal
            if (len(buf) > 0) {
                push(res, (Au)ipart(is_expr, false, content, buf));
                buf = string(alloc, 256);
            }
            // scan expression
            s++;
            int  depth = 1;
            cstr expr_start = s;
            while (*s && depth > 0) {
                if      (*s == '{' && s[1] == '{') { s += 2; continue; }
                else if (*s == '{') depth++;
                else if (*s == '}') { depth--; if (depth == 0) break; }
                else if (*s == '\'' || *s == '"') {
                    char q = *s++;
                    while (*s && *s != q) {
                        if (*s == '\\' && s[1] == q) s += 2;
                        else s++;
                    }
                    if (*s) s++;
                    continue;
                }
                s++;
            }
            // unterminated: bail with null so the caller (aether) can report it
            // with the original .ag source location instead of halting here blind.
            if (depth != 0) return null;
            cstr expr_end = s;
            while (expr_end > expr_start && isspace(*(expr_end - 1))) expr_end--;
            string expr = string(chars, expr_start, ref_length, (sz)(expr_end - expr_start));
            push(res, (Au)ipart(is_expr, true, content, expr));
            s++;
        } else {
            char c[2] = { *s, 0 };
            append(buf, c);
            s++;
        }
    }
    if (len(buf) > 0)
        push(res, (Au)ipart(is_expr, false, content, buf));

    return res;
}


AU_EXPORT string string_interpolate(string a, Au ff) {
    cstr   s    = (cstr)a->chars;
    cstr   prev = null;
    string res  = string(alloc, 256);
    map    f    = instanceof(ff, map);

    verify( f || ff,       "no object given for interpolation");
    verify(!f || f->hsize, "no hashmap on map, set hsize > 0");

    while (*s) {
        if (*s == '{') {
            if (s[1] == '{') {
                if (prev) {
                    append_count(res, prev, (sz)(s - prev));
                    prev = null;
                }
                append(res, "{");
                s += 2;
                continue;
            } else {
                if (prev) {
                    append_count(res, prev, (sz)(s - prev));
                    prev = null;
                }
                cstr kstart = ++s;
                string v = null;
                if (f) {
                    u64  hash   = OFFSET_BASIS;
                    while (*s != '}') {
                        verify (*s, "unexpected end of string", 1);
                        hash ^= just_a_dash((u8)*(s++));
                        hash *= FNV_PRIME;
                    }
                    item b = ((item*)f->hlist)[hash % f->hsize]; // todo: change schema of hashmap to mirror map
                    item i = null;
                    for (i = b; i; i = i->next)
                        if (i->h == hash)
                            break;
                    verify(i, "key not found in map");
                    v = cast(string, i->value);
                } else {
                    cstr   s_ind = strchr(kstart, '}');
                    verify(s_ind, "unexpected end of string");
                    int    ind   = (size_t)s_ind - (size_t)kstart;
                    string k     = string(chars, kstart, ref_length, ind);
                    Au      vv    = Au_get_property(ff, k->chars);
                    verify(vv, "property %o does not exist on object", k);
                    v            = cast(string, vv);
                    s           += ind;
                }
                if (!v)
                    append(res, "null");
                else
                    concat(res, v);
                
                s++; // skip the }
            }
        } else if (*s == '}') {
            verify(s[1] == '}', "missing extra '}'", 2);
            if (prev) {
                append_count(res, prev, (sz)(s - prev));
                prev = null;
            }
            append(res, "}");
            s += 2;
        } else if (!prev) {
            prev = s++;
        } else
            s++;
    }
    if (prev) {
        append_count(res, prev, (sz)(s - prev));
        prev = null;
    }
    return res;
}

AU_EXPORT i8    string_getter_i64(string a, i64 index) {
    if (index < 0)
        index += a->count;
    if (index >= a->count)
        return 0;
    return (i8)a->chars[index];
}

AU_EXPORT array string_split(string a, symbol sp) {
    cstr next = (cstr)a->chars;
    sz   slen = strlen(sp);
    array result = array(32);
    while (next) {
        cstr   n = strstr(next, sp);
        sz     vlen = n ? (sz)(n - next) : strlen(next);
        string v    = vlen ? string(chars, next, ref_length, vlen) : new(string, alloc, 1);
        next = n ? n + slen : null;
        push(result, (Au)v);
        if (!next || !next[0])
            break;
    }
    return result;
}

AU_EXPORT none string_alloc_sz(string a, sz alloc) {
    char* chars = calloc(1 + alloc, sizeof(char));
    memcpy(chars, a->chars, sizeof(char) * a->count);
    chars[a->count] = 0;
    free((char*)a->chars);
    a->chars = chars;
    a->alloc = alloc;
}

AU_EXPORT string string_mid(string a, num start, num len) {
    if (start < 0)
        start = a->count + start;
    if (start < 0)
        start = 0;
    if (len <= 0)
        return new(string, alloc, 1);
    if (start + len > a->count)
        len = a->count - start;
    return new(string, chars, &a->chars[start], ref_length, len);
}

AU_EXPORT none  string_reserve(string a, num extra) {
    if (a->alloc - a->count >= extra)
        return;
    string_alloc_sz(a, a->alloc + extra);
}

AU_EXPORT none  string_alloc_ahead(string a, i64 extra_space) {
    // a formatted string carries alloc == 0: grow from what it holds, not
    // from alloc, or the copy in alloc_sz runs past the new buffer
    if (extra_space + a->count >= a->alloc) {
        i64 base = a->alloc > a->count ? a->alloc : a->count;
        string_alloc_sz(a, (base << 1) + extra_space);
    }
}

AU_EXPORT none  string_append(string a, symbol b) {
    if (!b) return;
    sz blen = strlen(b);
    alloc_ahead(a, blen);
    memcpy((cstr)&a->chars[a->count], b, blen);
    a->count += blen;
    a->h = 0; /// mutable operations must clear the hash value
    ((cstr)a->chars)[a->count] = 0;
}

AU_EXPORT none  string_append_count(string a, symbol b, i32 blen) {
    alloc_ahead(a, blen);
    memcpy((cstr)&a->chars[a->count], b, blen);
    a->count += blen;
    a->h = 0; /// mutable operations must clear the hash value
    ((cstr)a->chars)[a->count] = 0;
}

static bool trim_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

AU_EXPORT string string_trim(string a) {
    cstr s = cstring(a);
    int count = len(a);
    while (trim_ws(*s)) {
        s++;
        count--;
    }
    while (count && trim_ws(s[count - 1]))
        count--;

    return string(chars, s, ref_length, count);
}

AU_EXPORT string string_ltrim(string a) {
    cstr s = cstring(a);
    int count = len(a);
    while (*s == ' ') {
        s++;
        count--;
    }
    return string(chars, s, ref_length, count);
}

AU_EXPORT string string_rtrim(string a) {
    cstr s = cstring(a);
    int count = len(a);
    while (s[count - 1] == ' ')
        count--;
    return string(chars, s, ref_length, count);
}

AU_EXPORT none string_operator__assign_add(string a, string b) {
    concat(a, b);
}

AU_EXPORT string string_operator__add(string a, string b) {
    if (au_leaks())
        __atomic_fetch_add(&dbg_add_since_drain, 1, __ATOMIC_SEQ_CST);
    string res = string(alloc, (a ? a->count : 0) + (b ? b->count : 0) + 1);
    concat(res, a);
    concat(res, b);
    return res;
}

AU_EXPORT none  string_push(string a, u32 b) {
    sz blen = 1;
    alloc_ahead(a, blen);
    memcpy((cstr)&a->chars[a->count], &b, 1);
    a->count += blen;
    a->h = 0; /// mutable operations must clear the hash value
    ((cstr)a->chars)[a->count] = 0;
}

AU_EXPORT none  string_concat(string a, string b) {
    if (b)
        string_append(a, b->chars);
}

AU_EXPORT num   string_index_of(string a, symbol cs) {
    cstr f = strstr(a->chars, cs);
    return f ? (num)(f - a->chars) : (num)-1;
}

AU_EXPORT num   string_rindex_of(string a, symbol cs) {
    cstr   haystack = a->chars;
    cstr   last     = NULL;
    size_t len      = strlen(haystack);
    size_t cs_len   = strlen(cs);
    for (size_t i = 0; i + cs_len <= len; i++) {
        if (memcmp(haystack + i, cs, cs_len) == 0)
            last = haystack + i;
    }
    return last ? (num)(last - haystack) : (num)-1;
}

// the words for false read as false; anything else non-empty is true
AU_EXPORT bool string_cast_bool(string a) {
    if (!a || a->count == 0) return false;
    cstr s = (cstr)a->chars;
    return !(strcasecmp(s, "false") == 0 || strcasecmp(s, "no") == 0 ||
             strcasecmp(s, "off")   == 0 || strcmp(s, "0") == 0);
}

AU_EXPORT sz string_cast_sz(string a) {
    return a->count;
}

AU_EXPORT cstr string_cast_cstr(string a) {
    return (cstr)a ? a->chars : null;
}

AU_EXPORT none string_writef(string a, handle f, bool new_line) {
    FILE* output = f ? f : stdout;
    fwrite(a->chars, a->count, 1, output);
    if (new_line) fwrite("\n", 1, 1, output);
    fflush(output);
}

AU_EXPORT path string_cast_path(string a) {
    return new(path, chars, a->chars);
}



AU_EXPORT u64 string_hash(string a) {
    if (a->h) return a->h;
    a->h = fnv1a_hash(a->chars, a->count, OFFSET_BASIS);
    return a->h;
}

AU_EXPORT none msg_init(msg a) {
    a->role    = cstr_copy(a->role);
    a->content = cstr_copy(a->content);
}

AU_EXPORT none msg_dealloc(msg a) {
    free(a->role);
    free(a->content);
}

AU_EXPORT none string_init(string a) {
    cstr value = (cstr)a->chars;
    if (a->chars && a->alloc) return; // we're allocated already

    if (a->alloc)
        a->chars = (char*)calloc(1, 1 + a->alloc);
    if (value) {
        sz len = a->ref_length ? a->ref_length : strlen(value);
        if (!a->alloc)
            a->alloc = len;
        if (a->chars == value)
            a->chars = (char*)calloc(1, len + 1);
        //char buf[256];
        //snprintf(buf, 256, "string len = %i, chars buf was %p (%s)\n", (int)len, value, value);
        //puts(buf);
        memcpy((cstr)a->chars, value, len);
        ((cstr)a->chars)[len] = 0;
        a->count = len;
    }
}


AU_EXPORT string string_with_unichar(string a, unichar value) {
    char buf[4];
    int  n = 0;
    if      (value < 0x80)     { buf[n++] = value; }
    else if (value < 0x800)    { buf[n++] = 0xC0 | (value >> 6);
                                 buf[n++] = 0x80 | (value & 0x3F); }
    else if (value < 0x10000)  { buf[n++] = 0xE0 | (value >> 12);
                                 buf[n++] = 0x80 | ((value >> 6) & 0x3F);
                                 buf[n++] = 0x80 | (value & 0x3F); }
    else if (value <= 0x10FFFF){ buf[n++] = 0xF0 | (value >> 18);
                                 buf[n++] = 0x80 | ((value >> 12) & 0x3F);
                                 buf[n++] = 0x80 | ((value >> 6) & 0x3F);
                                 buf[n++] = 0x80 | (value & 0x3F); }
    else                       { a->count = 0; a->chars = NULL; return a; }
    a->count = n;
    a->chars = calloc(n + 1, 1);
    memcpy((cstr)a->chars, buf, n);
    return a;
}

AU_EXPORT string unicode_char(i32 value) {
    string s = string();
    string_with_unichar(s, value);
    return s;
}

AU_EXPORT string string_with_i64(string a, i64 value) {
    a->alloc = 64;
    a->chars = calloc(a->alloc, 1);
    a->count = snprintf(a->chars, 64, "%lli", value);
    return a;
}

AU_EXPORT string string_with_u64(string a, u64 value) {
    a->alloc = 64;
    a->chars = calloc(a->alloc, 1);
    a->count = snprintf(a->chars, 64, "%llu", value);
    return a;
}

AU_EXPORT string string_with_f64(string a, f64 value) {
    a->alloc = 64;
    a->chars = calloc(a->alloc, 1);
    a->count = snprintf(a->chars, 64, "%g", value);
    return a;
}

string string_with_cstr(string a, cstr value) {
    a->count = value ? strlen(value) : 0;
    a->alloc = a->count + 1;
    a->chars = calloc(a->alloc, 1);
    memcpy((cstr)a->chars, value, a->count);
    return a;
}


AU_EXPORT string string_with_symbol(string a, symbol value) {
    return string_with_cstr(a, (cstr)value);
}


AU_EXPORT bool string_starts_with(string a, symbol value) {
    sz ln = strlen(value);
    if (!ln || ln > a->count) return false;
    return strncmp(&a->chars[0], value, ln) == 0;
}

AU_EXPORT bool string_ends_with(string a, symbol value) {
    sz ln = strlen(value);
    if (!ln || ln > a->count) return false;
    return strcmp(&a->chars[a->count - ln], value) == 0;
}

AU_EXPORT none list_quicksort(list a, i32(*sfn)(Au, Au)) {
    item f = a->first;
    int  n = a->count;
    for (int i = 0; i < n - 1; i++) {
        int jc = 0;
        for (item j = f; jc < n - i - 1; j = j->next, jc++) {
            item j1 = j->next;
            if (sfn(j->value, j1->value) > 0) {
                Au t = j->value;
                j ->value = j1->value;
                j1->value = t;
            }
        }
    }
}

AU_EXPORT none list_sort(list a, ARef fn) {
    list_quicksort(a, (i32(*)(Au, Au))fn);
}

AU_EXPORT Au list_get(list a, Au at_index);

AU_EXPORT Au Au_copy(Au a) {
    Au f = header(a);
    assert(f->count > 0, "invalid count");
    Au_t type = isa(a);
    Au b = alloc(type, f->count, null, null, null, __FILE__, __LINE__, 0);
    memcpy(b, a, f->au->typesize * f->count);
    Au_hold_members(b);
    return b;
}

AU_EXPORT none Au_free(Au a) {
    Au       aa = header(a);
#ifndef NDEBUG
    // freed headers carry -8888: freeing twice corrupts the heap — name it
    if (aa->refs < -1000) {
        fprintf(stderr, "DOUBLE-FREE on object %s:%i — freer:\n",
            aa->source ? aa->source : "?", aa->line);
        void* frames[10];
        int nf = backtrace(frames, 10);
        backtrace_symbols_fd(frames + 1, nf - 1, 2);
        return;
    }
#endif
    // auto_free frees without Au_drop — purge here so recycled
    // addresses never show a previous object's records

    // C-imported types are flat memory — no init/dealloc/hold/drop vtable.
    // just free the allocation and skip the chain walk entirely.
    DBG181(aa, 3);
    bool     is_c = aa->au && ((Au_t)aa->au)->is_c;
    // reference holder (`new Type[N]`): the held type's dealloc chain does
    // NOT apply to the holder's raw buffer; slots are user-managed refs.
    bool     is_holder = (aa->iflags & AU_IF_HOLDER) != 0;
    Au_f*  type = (Au_f*)aa->au;
    none* prev = null;
    Au_f*   cur = (is_c || is_holder || ((Au_t)aa->au)->is_struct) ? null : type;
#ifndef NDEBUG
    //if (aa->line == 894)
    //    return;
    //if (aa->source)
    //    printf("Au_free type=%s source=%s:%i seq=%i\n", aa->au->ident, aa->source, aa->line, aa->sequence);
#endif

    while (cur) {
        if (prev != cur->ft.dealloc) {
            cur->ft.dealloc(a);
            prev = cur->ft.dealloc;
        }
        if (cur == &Au_Au_i.type)
            break;
        cur = (Au_f*)cur->context;
    }

    // Au_vrealloc moved a raw holder's buffer off the identity alloc
    if (is_holder && aa->data && aa->data != (Au)&aa[1])
        free(aa->data);

    if (leaks_top) leak_remove(aa);

#ifndef NDEBUG
    if (tracing)
        for (int i = 0; i < tracing_count; i++)
            if (tracing[i] == a)
                tracing[i] = null;

    if (__atomic_sub_fetch(&total_objects, 1, __ATOMIC_RELAXED) < 0)
        printf("total_objects < 0\n");

    if (__atomic_sub_fetch(&type->global_count, 1, __ATOMIC_RELAXED) < 0)
        printf("global_count < 0 for type %s\n", type->ident);
    
    aa->refs = -8888;
    //printf("freeing %s %s:%i\n", type->ident, aa->source, aa->line);

    if (au_quarantine_on()) { au_quarantine_push(aa); return; } // TEMP-TRACE
    free(aa);
#else
    free(aa);
#endif

}



/// binding works with delegate callback registration efficiently to 
/// avoid namespace collisions, and allow enumeration interfaces without override and base Au boilerplate
AU_EXPORT callback Au_binding(Au a, Au target, bool required, Au_t rtype, Au_t arg_type, symbol id, symbol name) {
    Au_t self_type   = isa(a);
    Au_t target_type = isa(target);
    bool inherits     = instance_of(target, self_type) != null;
    string method     = f(string, "%s%s%s", id ? id : 
        (!inherits ? self_type->ident : ""), (id || !inherits) ? "_" : "", name);
    Au_t m  = find_member(target_type, method->chars, AU_MEMBER_FUNC, 0, true);
    verify(!required || m, "bind: required method not found: %o", method);
    if (!m) return null;
    callback f       = (callback)m->value;
    verify(f, "expected method address");
    verify(m->args.count  == 2, "%s: expected method address with instance, and arg*", name);
    Au_t first_arg_node = ((Au_t)m->args.origin[1]);
    Au_t first_arg_type = first_arg_node->type;
    //verify(!arg_type || first_arg_type == (Au)arg_type, "%s: expected arg type: %s", name, arg_type->ident);
    verify(!rtype    || m->type == rtype, "%s: expected return type: %s", name, rtype->ident);
    return f;
}

AU_EXPORT Au Au_vdata(Au a) {
    Au obj = header(a);
    return obj->data;
}

AU_EXPORT i64 Au_vdata_stride(Au a) {
    // direct call: the vdata_type MACRO dispatches through the element
    // type's ftable, and silver struct types have no such slot (null jump)
    Au_t t = Au_vdata_type(a);
    // classes ride as held pointer slots; all else packs by typesize
    return t->is_class ? (i64)sizeof(none*) : (i64)t->typesize;
}

AU_EXPORT Au_t Au_vdata_type(Au a) {
    Au f = header(a);
    return f->scalar ? f->scalar : (Au_t)f->au;
}

AU_EXPORT Au Au_instance_of(Au inst, Au_t type) {
    if (!inst) return null;

    verify(inst, "instanceof given a null value");
    Au_t t  = type;
    Au_t it = isa(inst); 
    Au_t it_copy = it;
    while (it) {
        if (it == t)
            return inst;
        else if (it == typeid(Au))
            break;
        it = it->context; 
    }
    return null;
}

/// list -------------------------
AU_EXPORT none list_push_item(list a, item i) {
    if (a->last) {
        a->last->next = i;
        i->prev = a->last;
        i->next = null;
        a->last = i;
    } else {
        a->first = a->last = i;
        i->next = null;
        i->prev = null;
    }
    a->count++;
}

AU_EXPORT Au list_push(list a, Au e) {
    item n = (item)Au_hold((Au)item());
    n->value = a->unmanaged ? e : Au_hold(e);
    if (a->last) {
        a->last->next = n;
        n->prev       = a->last;
    } else {
        a->first      = n;
    }
    a->last = n;
    a->count++;
    return (Au)n;
}


AU_EXPORT none list_dealloc(list a) {
    while (pop(a)) { }
}

AU_EXPORT item list_insert_after(list a, Au e, i32 after) {
    num index = 0;
    item found = null;
    if (after >= 0)
        for (item ai = a->first; ai; ai = ai->next) {
            if (after <= index) {
                found = ai;
                break;
            }
            index++;
        }
    // `item.value` is a WEAK prop — constructing with item(value, e) does NOT retain e,
    // so the inserted element would be freed the moment the caller's local drops (e.g.
    // the next keystroke then slices a dangling string buffer). hold it explicitly, the
    // same way list_push does.
    item n = (item)Au_hold((Au)item());
    n->value = a->unmanaged ? e : Au_hold(e);
    if (!found) {
        n->next = a->first;
        if (a->first)
            a->first->prev = n;
        a->first = n;
        if (!a->last)
             a->last = n;
    } else {
        // splice n in AFTER found: n takes found->next; only found and the old
        // successor are relinked. (the previous code zeroed n->next — truncating
        // everything past found — and rewrote found->prev->next, corrupting the
        // node BEFORE found. that desynced the list and crashed the next read,
        // e.g. typing on any line but the first.)
        n->prev = found;
        n->next = found->next;
        if (found->next)
            found->next->prev = n;
        found->next = n;
        if (a->last == found)
            a->last = n;
    }
    a->count++;
    return n;
}

AU_EXPORT num list_index_of(list a, Au value) {
    num index = 0;
    for (item ai = a->first; ai; ai = ai->next) {
        if (ai->value == value)
            return index;
        index++;
    }
    return -1;
}

AU_EXPORT item list_item_of(list a, Au value) {
    num index = 0;
    for (item ai = a->first; ai; ai = ai->next) {
        if (ai->value == value) {
            ai->key = _i64(index);
            return ai;
        }
        index++;
    }
    return null;
}

AU_EXPORT none list_remove(list a, num index) {
    num i = 0;
    item res = null;
    for (item ai = a->first; ai; ai = ai->next) {
        if (i++ == index) {
            res = ai;
            if (ai == a->first) a->first = ai->next;
            if (ai == a->last)  a->last  = ai->prev;
            if (ai->prev)       ai->prev->next = ai->next;
            if (ai->next)       ai->next->prev = ai->prev;
            a->count--;
            res->prev = null;
            res->next = null;
        }
    }
}

AU_EXPORT none list_remove_item(list a, item ai) {
    num i = 0;
    if (ai) {
        if (ai == a->first) a->first = ai->next;
        if (ai == a->last)  a->last  = ai->prev;
        if (ai->prev)       ai->prev->next = ai->next;
        if (ai->next)       ai->next->prev = ai->prev;
        a->count--;
    }
}

AU_EXPORT num list_compare(list a, list b) {
    num diff  = a->count - b->count;
    if (diff != 0)
        return diff;
    Au_t ai_t = a->first ? isa(a->first->value) : null;
    if (ai_t) {
        // the same guard as map_compare: no compare on the type, identity
        for (item ai = a->first, bi = b->first; ai; ai = ai->next, bi = bi->next) {
            num v = au_key_compare(ai->value, bi->value);
            if (v != 0) return v;
        }
    }
    return 0;
}

AU_EXPORT Au list_pop(list a) {
    item l = a->last;
    if (!l)
        return null;
    Au info = head(a);
    a->last = a->last->prev;
    if (!a->last)
        a->first = null;
    l->prev = null;
    if (!a->unmanaged)
        drop(l->value);
    drop(l->key);
    a->count--;
    drop(l);
    return (Au)l;
}

AU_EXPORT Au list_value_by_index(list a, Au at_index) {
    sz index = 0;
    Au_t itype = isa(at_index);
    sz at = 0;
    if (itype == typeid(sz)) {
        at = *(sz*)at_index;
    } else if (itype == typeid(i64)) {
        // silver integer literals box as i64
        at = (sz)*(i64*)at_index;
    } else {
        if (itype != typeid(i32)) {
            fprintf(stderr, "invalid indexing type: %s (list count %i)\n",
                itype ? itype->ident : "null", (int)a->count);
            void* fr[32];
            backtrace_symbols_fd(fr, backtrace(fr, 32), 2);
        }
        assert(itype == typeid(i32), "invalid indexing type");
        at = (sz)*(i32*)at_index;
    }
    for (item i = a->first; i; i = i->next) {
        if (at == index)
            return i->value;
        index++;
    }
    assert(false, "could not fetch item at index %i", at);
    return null;
}


AU_EXPORT bool Au_is_meta(Au a) {
    Au_t t = isa(a);
    return t->meta.a != null;
}

AU_EXPORT bool Au_is_meta_compatible(Au a, Au b) {
    Au_t t = isa(a);
    if (t->meta.a) {
        Au_t bt = isa(b);
        if (inherits(bt, t->meta.a))
            return true;
        if (t->meta.b && inherits(bt, (Au_t)t->meta.b))
            return true;
    }
    return false;
}

AU_EXPORT Au Au_vrealloc(Au a, sz alloc) {
    Au   i = header(a);
    if (alloc > i->alloc) {
        // direct calls: struct element types have no ftable slots to dispatch
        Au_t type = Au_vdata_type(a);
        sz  size  = Au_vdata_stride(a);
        u8* data  = calloc(alloc, size);
        u8* prev  = (u8*)i->data;
        memcpy(data, prev, i->count * size);
        i->data  = (Au)data;
        i->alloc = alloc;
        if ((Au)prev != a) free(prev);
    }
    return i->data;
}


// the element type: instance meta first, then the class's meta
AU_EXPORT Au_t vector_elem_type(vector a) {
    Au f = head(a);
    if (f->scalar) return f->scalar;
    if (f->meta_a) return f->meta_a;
    if (f->au && f->au->meta.a) return meta_index((Au)a, 0);
    return a->au ? (Au_t)a->au : typeid(i8);
}

// class elements are held refs; every other element packs raw
static bool vector_managed(vector a) {
    Au_t et = vector_elem_type(a);
    return et && et->is_class && !et->is_c;
}
static bool lg_vector_managed(vector a) { return vector_managed(a); }
static i64  lg_vector_stride(vector a)  { return vector_stride(a); }

static i64 vector_elem_stride(Au_t et) {
    if (et && et->is_class && !et->is_c) return (i64)sizeof(none*);
    i64 sz = et ? (i64)et->typesize : 0;
    verify(sz > 0, "vector: element type %s has no size", et && et->ident ? et->ident : "?");
    return sz;
}

static i64 vector_stride(vector a) {
    return vector_elem_stride(vector_elem_type(a));
}

// the element area alloc() placed right after the struct
static u8* vector_inline(vector a) {
    return (u8*)a + ((isa(a)->typesize + 15) & ~15);
}

AU_EXPORT none vector_init(vector a) {
    Au f = head(a);
    // a ctr (with_array) may have filled origin before init runs
    f->scalar  = vector_elem_type(a);
    // alloc_new may have put the shape in the header: keep it
    if (a->data_shape)
        f->data_shape = hold(a->data_shape);
    else if (f->data_shape) {
        // raw before hold_members, owned after it (deferred init)
        a->data_shape = f->data_shape;
        Au_slot_replace((Au)a, (Au)a->data_shape, null);
    }
    verify(f->scalar, "scalar not set");
    if (!a->origin) {
        // alloc() sized f->count elements inline: adopt them, no second alloc
        a->count  = 0;
        a->origin = (Au*)vector_inline(a);
        a->alloc  = f->count > 0 ? f->count : 1;
    }
    if (f->data_shape)
        vector_grow(a, shape_total(f->data_shape));
}

AU_EXPORT none vector_dealloc(vector a) {
    vector_clear(a);
    if (a->origin && (u8*)a->origin != vector_inline(a)) free(a->origin);
    a->origin = null;
}

AU_EXPORT vector vector_with_Au_t(vector a, Au_t elem) {
    head(a)->meta_a = elem;
    head(a)->scalar = elem;
    return a;
}

// an array's elements fill the vector; the element type is the
// vector's meta, else the array's, else the first element's class
AU_EXPORT vector vector_with_array(vector a, array src) {
    Au f = head(a);
    if (!f->meta_a) {
        Au_t et = src ? head(src)->meta_a : null;
        if (!et && src && src->count > 0 && src->origin[0]) et = isa(src->origin[0]);
        f->meta_a = et ? et : typeid(Au);
    }
    f->scalar = f->meta_a;
    if (src)
        for (num i = 0; i < src->count; i++)
            vector_push(a, src->origin[i]);
    return a;
}

// debug builds check every inline index against count
AU_EXPORT none vector_index_fault(vector a, i64 idx) {
    Au_t et = a ? vector_elem_type(a) : null;
    fault("vector index %lli out of range (count %i, vec %s)", (long long)idx,
        a ? a->count : 0, et && et->ident ? et->ident : "?");
}

AU_EXPORT vector vector_of(Au_t elem) {
    Au v = alloc(typeid(vector), 1, null, elem, null, (symbol)"vector", __LINE__, 0);
    Au_initialize(v);
    return (vector)v;
}

// an array's elements become the vector's; class elements are held
AU_EXPORT vector vector_from(array src, Au_t elem) {
    vector v = vector_of(elem);
    if (!src) return v;
    for (num i = 0; i < src->count; i++)
        vector_push(v, src->origin[i]);
    return v;
}

// a primitive element read as an integer or a float
static bool prim_is_float(Au_t t) { return t == typeid(f32) || t == typeid(f64); }
static i64 prim_get_i(Au_t t, u8* p) {
    if (t == typeid(i8))   return *(i8*)p;
    if (t == typeid(u8))   return *(u8*)p;
    if (t == typeid(i16))  return *(i16*)p;
    if (t == typeid(u16))  return *(u16*)p;
    if (t == typeid(i32))  return *(i32*)p;
    if (t == typeid(u32))  return *(u32*)p;
    if (t == typeid(u64))  return (i64)*(u64*)p;
    if (t == typeid(bool)) return *(bool*)p;
    if (t == typeid(f32))  return (i64)*(f32*)p;
    if (t == typeid(f64))  return (i64)*(f64*)p;
    return *(i64*)p;
}
static f64 prim_get_f(Au_t t, u8* p) {
    if (t == typeid(f32)) return *(f32*)p;
    if (t == typeid(f64)) return *(f64*)p;
    if (t == typeid(u64)) return (f64)*(u64*)p;
    return (f64)prim_get_i(t, p);
}
static none prim_put(Au_t t, u8* p, Au_t from, u8* v) {
    if (t == typeid(f32)) { *(f32*)p = (f32)prim_get_f(from, v); return; }
    if (t == typeid(f64)) { *(f64*)p = prim_get_f(from, v); return; }
    i64 iv = prim_get_i(from, v);
    if      (t == typeid(i8)  || t == typeid(u8))  *(u8*)p  = (u8)iv;
    else if (t == typeid(i16) || t == typeid(u16)) *(u16*)p = (u16)iv;
    else if (t == typeid(i32) || t == typeid(u32)) *(u32*)p = (u32)iv;
    else if (t == typeid(bool))                    *(bool*)p = iv != 0;
    else                                           *(i64*)p = iv;
}

// a new vector of elem, each element converted from src's
AU_EXPORT vector vector_convert(vector src, Au_t elem) {
    vector v = vector_of(elem);
    if (!src) return v;
    Au_t st = vector_elem_type(src);
    i64  ss = vector_stride(src);
    bool cls = elem->is_class && !elem->is_c;
    for (num i = 0; i < src->count; i++) {
        // an object converts by its own cast, else elem's constructor
        if (cls) {
            Au o = *(Au*)((u8*)src->origin + i * ss);
            Au r = o ? typecast(elem, o) : null;
            if (o && !r) r = convert(elem, o);
            vector_push(v, r);
            continue;
        }
        // the same type (a struct too): its bytes as they are
        if (st == elem) {
            vector_push(v, (Au)((u8*)src->origin + i * ss));
            continue;
        }
        u8 buf[16] = { 0 };
        prim_put(elem, buf, st, (u8*)src->origin + i * ss);
        vector_push(v, (Au)buf);
    }
    return v;
}

// the slot at idx; a class element is the object pointer in it
static u8* vector_slot(vector a, num idx) {
    return (u8*)a->origin + idx * vector_stride(a);
}

// ensure room for one more element, bump count, hand back its slot
static u8* vector_append_slot(vector a) {
    if (a->count >= a->alloc)
        vector_grow(a, (a->alloc << 1) + 8);
    return vector_slot(a, a->count++);
}

// store an element value into a slot: the Au is the object for a class
// element, else a pointer at the value (a boxed primitive or a struct)
static none vector_store(vector a, u8* slot, Au value, bool drop_prev) {
    i64  stride = vector_stride(a);
    Au_t et     = vector_elem_type(a);
    if (vector_managed(a)) {
        Au prev = *(Au*)slot;
        if (prev == value && drop_prev) return;
        *(Au*)slot = value ? Au_hold(value) : null;
        if (drop_prev && prev) Au_drop(prev);
    } else if (et && et->is_pointer)
        *(ARef*)slot = (ARef)value;   // a pointer element arrives as itself
    else if (value)
        memcpy(slot, value, stride);
    else
        memset(slot, 0, stride);
}

AU_EXPORT Au vector_push(vector a, Au value) {
    u8* slot = vector_append_slot(a);
    vector_store(a, slot, value, false);
    return value;
}

AU_EXPORT none vector_operator__assign_add(vector a, Au value) {
    vector_push(a, value);
}

AU_EXPORT none vector_unshift(vector a, Au value) {
    vector_insert(a, value, 0);
}

AU_EXPORT none vector_insert(vector a, Au value, num idx) {
    if (idx < 0) idx = 0;
    if (idx > a->count) idx = a->count;
    if (a->count >= a->alloc)
        vector_grow(a, (a->alloc << 1) + 8);
    i64 stride = vector_stride(a);
    u8* d = (u8*)a->origin;
    memmove(d + (idx + 1) * stride, d + idx * stride, (a->count - idx) * stride);
    a->count++;
    vector_store(a, d + idx * stride, value, false);
}

AU_EXPORT none vector_remove(vector a, num idx) {
    if (idx < 0 || idx >= a->count) return;
    i64 stride = vector_stride(a);
    u8* d = (u8*)a->origin;
    if (vector_managed(a)) {
        Au e = *(Au*)(d + idx * stride);
        if (e) Au_drop(e);
    }
    memmove(d + idx * stride, d + (idx + 1) * stride, (a->count - idx - 1) * stride);
    a->count--;
}

AU_EXPORT none vector_clear(vector a) {
    if (vector_managed(a)) {
        Au* slots = (Au*)a->origin;
        for (num i = 0; i < a->count; i++)
            if (slots[i]) Au_drop(slots[i]);
    }
    a->count = 0;
}

// the element at idx: the object for a class element, else a pointer
// at the packed value (silver loads it through the vector's meta)
AU_EXPORT Au vector_getter_num(vector a, num idx) {
    if (idx < 0 || idx >= a->count) return null;
    u8* slot = vector_slot(a, idx);
    return vector_managed(a) ? *(Au*)slot : (Au)slot;
}

AU_EXPORT none vector_setter(vector a, Au key, Au value, i32 op) {
    verify(op == OPType__assign, "vector setter: only = is supported");
    num idx = -1;
    num* n = (num*)instance_of(key, typeid(num));
    if (!n) n = (i64*)instance_of(key, typeid(i64));
    if (n) idx = *n;
    else {
        i32* n32 = (i32*)instance_of(key, typeid(i32));
        verify(n32, "vector setter: integer index required");
        idx = *n32;
    }
    verify(idx >= 0 && idx < a->count, "vector setter: index out of bounds");
    vector_store(a, vector_slot(a, idx), value, true);
}

// ownership of the last element transfers to the caller: no drop.
// the value stays in place until the next append
AU_EXPORT Au vector_pop(vector a) {
    if (a->count <= 0) return null;
    a->count--;
    u8* slot = vector_slot(a, a->count);
    // the vector's hold goes back to the pool: a caller holds to keep it
    return vector_managed(a) ? au_release(*(Au*)slot) : (Au)slot;
}

// the front element moves to the slot past the end, then transfers
AU_EXPORT Au vector_shift(vector a) {
    if (a->count <= 0) return null;
    i64 stride = vector_stride(a);
    u8* d = (u8*)a->origin;
    if (a->count >= a->alloc)
        vector_grow(a, a->alloc + 1);
    d = (u8*)a->origin;
    u8* spare = d + a->count * stride;
    memcpy(spare, d, stride);
    memmove(d, d + stride, (a->count - 1) * stride);
    a->count--;
    u8* slot = d + a->count * stride;
    memcpy(slot, spare, stride);
    return vector_managed(a) ? au_release(*(Au*)slot) : (Au)slot;
}

AU_EXPORT Au vector_first(vector a) {
    return vector_getter_num(a, 0);
}

AU_EXPORT Au vector_last(vector a) {
    return vector_getter_num(a, a->count - 1);
}

// reverse returns a NEW vector; the source is untouched
AU_EXPORT vector vector_reverse(vector a) {
    vector r = vector_of(vector_elem_type(a));
    i64 stride = vector_stride(a);
    for (num i = a->count - 1; i >= 0; i--) {
        u8* slot = vector_append_slot(r);
        memcpy(slot, vector_slot(a, i), stride);
        if (vector_managed(a) && *(Au*)slot) Au_hold(*(Au*)slot);
    }
    return r;
}

// element types must match; class elements are held on entry
AU_EXPORT none vector_concat(vector a, vector other) {
    if (!other) return;
    i64 stride = vector_stride(a);
    num n = other->count;
    for (num i = 0; i < n; i++) {
        // other's origin re-reads per element: a == other must
        // survive the grow that the append may perform
        u8* slot = vector_append_slot(a);
        memcpy(slot, vector_slot(other, i), stride);
        if (vector_managed(a) && *(Au*)slot) Au_hold(*(Au*)slot);
    }
}

// classes dispatch compare when overridden, else pointer identity;
// packed elements compare by bytes
AU_EXPORT num vector_index_of(vector a, Au value) {
    Au_t et      = vector_elem_type(a);
    i64  stride  = vector_stride(a);
    bool managed = vector_managed(a);
    bool has_cmp = managed && ((Au_f*)et)->ft.compare &&
        ((Au_f*)et)->ft.compare != ((Au_f*)typeid(Au))->ft.compare;
    num (*cmpf)(Au, Au) = has_cmp ? (num(*)(Au, Au))((Au_f*)et)->ft.compare : null;
    for (num i = 0; i < a->count; i++) {
        u8* s = vector_slot(a, i);
        if (managed) {
            Au ev = *(Au*)s;
            if (ev == value) return i;
            if (ev && value && cmpf && cmpf(ev, value) == 0) return i;
        } else if (et && et->is_pointer) {
            if (*(ARef*)s == (ARef)value) return i;
        } else if (value && memcmp(s, value, stride) == 0)
            return i;
    }
    return -1;
}

AU_EXPORT bool vector_contains(vector a, Au value) {
    return vector_index_of(a, value) >= 0;
}

AU_EXPORT bool vector_equals(vector a, vector b) {
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->count != b->count) return false;
    if (vector_elem_type(a) != vector_elem_type(b)) return false;
    i64 stride = vector_stride(a);
    if (!vector_managed(a))
        return memcmp(a->origin, b->origin, (size_t)(stride * a->count)) == 0;
    Au* xa = (Au*)a->origin;
    Au* xb = (Au*)b->origin;
    for (num i = 0; i < a->count; i++) {
        if (xa[i] == xb[i]) continue;
        if (!xa[i] || !xb[i]) return false;
        if (compare(xa[i], xb[i]) != 0) return false; // by content, not by struct bytes
    }
    return true;
}

AU_EXPORT vector vector_with_path(vector a, path file_path) {
    Au f = head(a);
    f->scalar = typeid(i8);
    verify(exists(file_path), "file %o does not exist", file_path);
    FILE* ff = fopen(cstring(file_path), "rb");
    fseek(ff, 0, SEEK_END);
    sz flen = ftell(ff);
    fseek(ff, 0, SEEK_SET);

    vector_grow(a, flen);
    a->count = flen;
    size_t n = fread(a->origin, 1, flen, ff);
    verify(n == flen, "could not read file: %o", a);
    fclose(ff);
    return a;
}

AU_EXPORT ARef vector_vget(vector a, num index) {
    return (ARef)vector_slot(a, index);
}

AU_EXPORT none vector_vset(vector a, num index, ARef element) {
    memcpy(vector_slot(a, index), element, vector_stride(a));
}

AU_EXPORT ARef vector_resize(vector a, sz size) {
    vector_grow(a, size);
    a->count = size;
    return (ARef)a->origin;
}

AU_EXPORT ARef vector_reallocate(vector a, sz size) {
    vector_grow(a, size);
    return (ARef)a->origin;
}

AU_EXPORT none vector_vconcat(vector a, ARef any, num count) {
    if (count <= 0) return;
    if (a->alloc < a->count + count)
        vector_grow(a, (a->alloc << 1) + 32 + count);

    u8* ptr  = (u8*)a->origin;
    i64 size = vector_stride(a);
    memcpy(&ptr[a->count * size], any, size * count);
    a->count += count;
    Au f = head(a);
    if (f->data_shape)
        f->data_shape->data[f->data_shape->count - 1] = a->count;
}

AU_EXPORT none vector_vpush(vector a, Au any) {
    vector_vconcat(a, (ARef)any, 1);
}

AU_EXPORT num abso(num i) {
    return (i < 0) ? -i : i;
}

AU_EXPORT vector vector_vslice(vector a, num from, num to) {
    Au   f      = head(a);
    num  count  = (1 + abso(from - to));
    Au   res    = alloc((Au_t)f->au, 1, null, f->meta_a, null, __FILE__, __LINE__, 0);
    vector vres = (vector)res;
    Au_initialize(res);
    vector_grow(vres, count);
    u8* src    = (u8*)a->origin;
    u8* dst    = (u8*)vres->origin;
    i64 stride = vector_stride(a);
    if (from < to)
        memcpy(dst, &src[from * stride], count * stride);
    else
        for (int i = from; i > to; i--, dst += stride)
            memcpy(dst, &src[i * stride], stride);
    vres->count = count;
    return vres;
}

AU_EXPORT sz vector_count(vector a) {
    return a->count;
}

define_class(vector, collective);


AU_EXPORT Au subprocedure_invoke(subprocedure a, Au arg) {
    Au(*addr)(Au, Au, Au) = a->addr;
    return addr(a->target, arg, a->ctx);
}


// windows hands back both separators (and mixes them in one path).
// paths keep a single form so parent_dir/change_ext and friends can
// simply scan for '/'; windows accepts forward slashes everywhere.
static void path_norm_sep(cstr s) {
#ifdef _WIN32
    if (!s) return;
    for (; *s; s++) if (*s == '\\') *s = '/';
#endif
}

AU_EXPORT none path_init(path a) {
    // string_init already owns the path buffer.
    if (!a->chars) string_with_cstr((string)a, "");
    path_norm_sep((cstr)a->chars);
}

AU_EXPORT string path_mime(path a) {
    string e = ext(a);
    cstr res = null;
    if      (eq(e, "png"))  res = "image/png";
    else if (eq(e, "jpg"))  res = "image/jpeg";
    else if (eq(e, "jpeg")) res = "image/jpeg";
    else if (eq(e, "gif"))  res = "image/gif";
    else if (eq(e, "txt"))  res = "text/plain";
    else if (eq(e, "json")) res = "application/json";
    else if (eq(e, "bmp"))  res = "image/bmp";
    else if (eq(e, "jpg"))  res = "image/jpeg";
    verify(res, "unsupported extension: %o", e);
    return string(res);
}

AU_EXPORT none path_cd(path a) {
    chdir(a->chars);
}

// backslash-escape shell metacharacters so the path survives as a single argument
// (matches what a terminal inserts when you drag a file onto it)
AU_EXPORT string path_shell_escape(path a) {
    cstr s   = (cstr)a->chars;
    num  len = a->count;
    if (!s) return string("");
    cstr out = calloc(len * 2 + 1, 1);
    num  pos = 0;
    for (num i = 0; i < len; i++) {
        char c = s[i];
        if (c == ' '  || c == '\t' || c == '\\' || c == '\'' || c == '"' ||
            c == '('  || c == ')'  || c == '&'  || c == ';'  || c == '|'  ||
            c == '<'  || c == '>'  || c == '$'  || c == '`'  || c == '*'  ||
            c == '?'  || c == '['  || c == ']'  || c == '#'  || c == '~'  ||
            c == '!'  || c == '{'  || c == '}'  || c == '^')
            out[pos++] = '\\';
        out[pos++] = c;
    }
    out[pos] = '\0';
    string res = string((symbol)out);
    free(out);
    return res;
}

AU_EXPORT string path_base64(path a) {
    FILE*    f = fopen(a->chars, "rb");
    if (!f) return null;

    fseek(f, 0, SEEK_END);
    sz    flen = ftell(f);
    fseek(f, 0, SEEK_SET);

    int    rem = flen % 3;
    int    pad = (3 - rem) % 3;
    int    thr = ceil(flen / 3.0);
    int    cnt = thr  * 4;

    u8*   data = calloc(1, flen + 3);
    fread(data, flen, 1, f);
    
    string res = string(alloc, cnt);

    static const char b64[64] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "abcdefghijklmnopqrstuvwxyz"
        "0123456789+/";

    for (int i = 0; i < flen / 3; i++) {
        int istart = i * 3;
        u32 chrs   = data[istart] << 16 | data[istart+1] << 8 | data[istart+2] << 0;
        u8  i0     = (chrs >> 18) & 0x3f;
        u8  i1     = (chrs >> 12) & 0x3f;
        u8  i2     = (chrs >> 6)  & 0x3f;
        u8  i3     = (chrs >> 0)  & 0x3f;
        char b[5]  = { b64[i0], b64[i1], b64[i2], b64[i3], 0 };
        append(res, b);
    }
    if (pad != 0) {
        int istart = flen / 3 * 3;
        u32 chrs = data[istart] << 16 | data[istart+1] << 8 | data[istart+2] << 0;
        u8 i0 = (chrs >> 18) & 0x3f;
        u8 i1 = (chrs >> 12) & 0x3f;
        u8 i2 = (chrs >> 6)  & 0x3f;
        u8 i3 = (chrs >> 0)  & 0x3f;
        char b[5] = { b64[i0], pad >= 3 ? 0 : b64[i1], pad >= 2 ? 0 : b64[i2], pad >= 1 ? 0 : b64[i3], 0 };
        append(res, b);
    }

    free(data);

    for (int i = 0; i < pad; i++)
        append(res, "=");

    return res;
}

AU_EXPORT bool path_touch(path a) {
    FILE* f = fopen(a->chars, "wbx");
    if (f)
        fclose(f);
    return f != null;
}

AU_EXPORT bool path_remove(path a) {
    return unlink(a->chars) == 0;
}

AU_EXPORT bool path_remove_dir(path a) {
    DIR* d = opendir(a->chars);
    if (!d) return true;
    struct dirent* entry;
    char full[PATH_MAX];
    while ((entry = readdir(d))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        snprintf(full, sizeof(full), "%s/%s", a->chars, entry->d_name);
        if (entry->d_type == DT_DIR)
            remove_dir(path(full));
        else
            unlink(full);
    }
    closedir(d);
    return rmdir(a->chars) == 0;
}

AU_EXPORT path path_tempfile(symbol tmpl) {
    path p = null;
    do {
        i64    h = (i64)rand() << 32 | (i64)rand();
        string r = f(string, "%s/%p.%s", temp_dir(), (none*)h, tmpl);
        p        = path(chars, r->chars);
    } while (exists(p));
    return p;
}

path path_with_string(path a, string s) {
    cstr cs = (s && s->chars) ? (cstr)s->chars : "";
    return (path)string_with_cstr((string)a, cs);
}

AU_EXPORT path path_with_tokens(path a, tokens s) {
    return path_with_string(a, (string)s);
}

AU_EXPORT bool path_create_symlink(path target, path link) {
    bool is_err = symlink(target->chars, link->chars) == -1;
    return !is_err;
}

AU_EXPORT num path_len(path a) {
    return strlen(cstring(a));
}

AU_EXPORT bool path_is_ext(path a, symbol e) {
    string ex = ext(a);
    if (ex && cmp(ex, e) == 0)
        return true;
    return false;
}

AU_EXPORT bool path_cast_bool(path a) {
    return a->chars && strlen(a->chars) > 0;
}

AU_EXPORT sz path_cast_sz(path a) {
    return strlen(a->chars);
}

AU_EXPORT cstr path_cast_cstr(path a) {
    return (cstr)a->chars;
}

AU_EXPORT string path_cast_string(path a) {
    return new(string, chars, a->chars);
}

AU_EXPORT path path_with_cstr(path a, cstr cs) {
    return (path)string_with_cstr((string)a, cs);
}

AU_EXPORT path path_with_symbol(path a, symbol cs) {
    return path_with_cstr(a, (cstr)cs);
}

AU_EXPORT bool path_move(path a, path b) {
    return rename(a->chars, b->chars) == 0;
}

AU_EXPORT bool path_make_dir(path a) {
    cstr cs  = (cstr)a->chars;
    sz   len = strlen(cs);
    for (num i = 1; i < len; i++) {
        if (cs[i] == '/' || i == len - 1) {
            bool set = false;
            if (cs[i] == '/') { cs[i] = 0; set = true; }
            mkdir(cs, 0755);
            if (set) cs[i] = '/';
        }
    }
    struct stat st = {0};
    return stat(cs, &st) == 0 && S_ISDIR(st.st_mode);
}

AU_EXPORT i64 get_stat_millis(struct stat* st) {
#if defined(__APPLE__)
    return (i64)(st->st_mtimespec.tv_sec) * 1000 + st->st_mtimespec.tv_nsec / 1000000;
#elif defined(_WIN32)
    return (i64)(st->st_mtime) * 1000;  // Windows: only seconds resolution
#else
    return (i64)(st->st_mtim.tv_sec) * 1000 + st->st_mtim.tv_nsec / 1000000;
#endif
}

static path _path_latest_modified(path a, ARef mvalue, map visit) {
    cstr base_dir = (cstr)a->chars;
    if (!is_dir(a))
        return 0;

    cstr canonical = realpath(base_dir, null);
    if (!canonical) return null;
    string k = string(canonical);
    free(canonical);
    if (contains(visit, (Au)k)) return null;
    set(visit, (Au)k, _bool(true));
    
    DIR *dir = opendir(base_dir);
    char abs[4096];
    struct dirent *entry;
    struct stat statbuf;
    i64  latest   = 0;
    path latest_f = null;

    verify(dir, "opendir");
    while ((entry = readdir(dir)) != null) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;

        snprintf(abs, sizeof(abs), "%s/%s", base_dir, entry->d_name);

        if (stat(abs, &statbuf) == 0) {
            if (S_ISREG(statbuf.st_mode)) {
                i64 stat_millis = get_stat_millis(&statbuf);
                if (stat_millis > latest) {
                    latest = stat_millis;
                    *((i64*)mvalue) = latest;
                    latest_f = path(abs);
                }
            } else if (S_ISDIR(statbuf.st_mode)) {
                path subdir = new(path, chars, abs);
                i64 sub_latest = 0;
                path lf = _path_latest_modified(subdir, (ARef)&sub_latest, visit);
                if (lf && sub_latest > latest) {
                    latest = sub_latest;
                    *((i64*)mvalue) = latest;
                    latest_f = lf;
                }
            }
        }
    }
    closedir(dir);
    return latest_f;
}

#ifdef __APPLE__
#include <sys/event.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

AU_EXPORT i64 path_wait_for_change(path a, i64 last_mod, i64 millis) {
    struct stat st;

    int fd = open(a->chars, O_EVTONLY);
    if (fd < 0) return last_mod;

    int kq = kqueue();
    if (kq < 0) {
        close(fd);
        return last_mod;
    }

    struct kevent ev;
    EV_SET(&ev, fd, EVFILT_VNODE,
           EV_ADD | EV_CLEAR,
           NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB | NOTE_RENAME | NOTE_DELETE,
           0, NULL);

    // poll loop similar to your Linux version
    while (1) {
        i64 m = modified_time(a);
        if (m != last_mod && m != 0) {
            last_mod = m;
            break;
        }

        // wait for new events (block up to 'millis')
        struct timespec ts;
        ts.tv_sec  = millis / 1000;
        ts.tv_nsec = (millis % 1000) * 1000000;

        struct kevent out;
        int n = kevent(kq, &ev, 1, &out, 1, &ts);

        if (n > 0) {
            // something happened — check again
            continue;
        }

        // timeout → loop again
    }

    close(kq);
    close(fd);
    return last_mod;
}

#else

AU_EXPORT i64 path_wait_for_change(path a, i64 last_mod, i64 millis) {
    // closed on exec: a child (a bus daemon) kept every watch alive
    int    fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    int    wd = inotify_add_watch(fd, a->chars, IN_MODIFY | IN_CLOSE_WRITE);
    char   buf[4096];
    struct stat st;

    while (1) {
        i64 m = modified_time(a);
        if (m != last_mod && m != 0) {
            last_mod = m;
            break;
        }
        // drain any pending events (old ones)
        au_read(fd, buf, sizeof(buf));

        // block until something *new* arrives
        int ln = au_read(fd, buf, sizeof(buf));
        if (ln > 0) continue;
        usleep(100000); // 100 ms safety
    }

    inotify_rm_watch(fd, wd);
    close(fd);
    return last_mod;
}
#endif

AU_EXPORT path path_latest_modified(path a, ARef mvalue) {
    return _path_latest_modified(a, mvalue, map(hsize, 64));
}

AU_EXPORT i64 path_modified_time(path a) {
    struct stat st;
    if (stat((cstr)a->chars, &st) != 0) return 0;

    if (path_is_dir(a)) {
        i64  mtime  = 0;
        path latest = latest_modified(a, (ARef)&mtime);
        return mtime;
    } else {

#if defined(__APPLE__)
    return (i64)(st.st_mtimespec.tv_sec) * 1000 + st.st_mtimespec.tv_nsec / 1000000;
#elif defined(_WIN32)
    return (i64)(st.st_mtime) * 1000;  // Windows: only seconds resolution
#else
    return (i64)(st.st_mtim.tv_sec) * 1000 + st.st_mtim.tv_nsec / 1000000;
#endif

    }
}

// the SINGLE shared loader for a silver --format (.f) map. returns an array of fmt_file
// (one per source file), each carrying its canonical path, source mtime, and per-line
// token arrays. used by BOTH silver (incremental: skip files whose mtime is unchanged)
// and orbiter (syntax coloring) — there is no second copy of this parser anywhere.
// layout (LE): u32 magic('SFMT') u32 ver(=4);  section: u32 0xC0DEFACE u32 path_len,
//   path bytes, i64 mtime, u32 decl_count, decl_count*{u32 len, bytes}, u32 line_count,
//   line_count*{u32 ntok, ntok*{u32 col,len,syntax,decl_idx,decl_line,
//   type_idx,type_line,type_name_idx}};  end: u32 0.
// wanted: only sections whose source path is a key of it are built
static Au read_format_sections(path a, map wanted) {
    Au out = (Au)vector_of(typeid(Au));
    FILE* f = fopen((cstr)a->chars, "rb");
    if (!f) return out;
    u32 magic = 0, ver = 0;
    if (fread(&magic, 4, 1, f) != 1 || fread(&ver, 4, 1, f) != 1 ||
        magic != SILVER_FMT_MAGIC || ver != SILVER_FMT_VERSION) { fclose(f); return out; }
    for (;;) {
        u32 tag = 0;
        if (fread(&tag, 4, 1, f) != 1 || tag != SILVER_FMT_SECTION) break;  // 0 = clean end
        u32 plen = 0;
        if (fread(&plen, 4, 1, f) != 1) break;
        char* p = malloc((size_t)plen + 1);
        if (fread(p, 1, plen, f) != plen) { free(p); break; }
        p[plen] = 0;
        i64 mt = 0;
        if (fread(&mt, 8, 1, f) != 1) { free(p); break; }
        // a section nobody asked for is stepped over: no objects made
        if (wanted && !get(wanted, (Au)string(p))) {
            bool sk = true;
            u32  nd = 0, nl = 0;
            if (fread(&nd, 4, 1, f) != 1) sk = false;
            for (u32 i = 0; sk && i < nd; i++) {
                u32 dl = 0;
                if (fread(&dl, 4, 1, f) != 1 || fseek(f, (long)dl, SEEK_CUR) != 0) sk = false;
            }
            if (sk && fread(&nl, 4, 1, f) != 1) sk = false;
            for (u32 L = 0; sk && L < nl; L++) {
                u32 nt = 0;
                if (fread(&nt, 4, 1, f) != 1 || fseek(f, (long)nt * 32, SEEK_CUR) != 0) sk = false;
            }
            free(p);
            if (!sk) break;
            continue;
        }
        bool   ok = true;
        u32    np = 0;
        char** dp = null;
        if (fread(&np, 4, 1, f) != 1) ok = false;
        if (ok && np) dp = calloc(np, sizeof(char*));
        for (u32 i = 0; ok && i < np; i++) {
            u32 pl = 0;
            if (fread(&pl, 4, 1, f) != 1) { ok = false; break; }
            char* pb = malloc((size_t)pl + 1);
            if (fread(pb, 1, pl, f) != pl) { free(pb); ok = false; break; }
            pb[pl] = 0;
            dp[i] = pb;
        }
        u32 nlines = 0;
        if (ok && fread(&nlines, 4, 1, f) != 1) ok = false;
        // the lines prop holds its vector: a second hold here leaked it
        fmt_file ff = fmt_file(
            source, string(p), mtime, mt,
            lines, (Au)vector_of(typeid(Au)));
        free(p);
        for (u32 L = 0; ok && L < nlines; L++) {
            u32 ntok = 0;
            if (fread(&ntok, 4, 1, f) != 1) { ok = false; break; }
            vector ltk = vector_of(typeid(fmt_token));
            for (u32 t = 0; t < ntok; t++) {
                u32 rec[8];
                if (fread(rec, 4, 8, f) != 8) { ok = false; break; }
                cstr ds = (dp && rec[3] > 0 && rec[3] <= np) ? dp[rec[3] - 1] : null;
                cstr ts = (dp && rec[5] > 0 && rec[5] <= np) ? dp[rec[5] - 1] : null;
                cstr tn = (dp && rec[7] > 0 && rec[7] <= np) ? dp[rec[7] - 1] : null;
                vector_push(ltk, (Au)fmt_token(
                    column, (num)rec[0], length, (num)rec[1], syntax, (Syntax)rec[2],
                    decl_source, ds ? string(ds) : null, decl_line, (num)rec[4],
                    type_source, ts ? string(ts) : null, type_line, (num)rec[6],
                    type_name, tn ? string(tn) : null));
            }
            vector_push((vector)ff->lines, (Au)ltk);
        }
        for (u32 i = 0; i < np; i++) if (dp && dp[i]) free(dp[i]);
        free(dp);
        vector_push((vector)out, (Au)ff);
        if (!ok) break;
    }
    fclose(f);
    return out;
}

AU_EXPORT Au path_read_format(path a) {
    return read_format_sections(a, null);
}

AU_EXPORT Au path_read_format_of(path a, map wanted) {
    return read_format_sections(a, wanted);
}

AU_EXPORT bool path_is_dir(path a) {
    DIR   *dir = opendir(a->chars);
    if (dir == NULL)
        return false;
    closedir(dir);
    return true;
}

AU_EXPORT bool path_is_empty(path a) {
    int    n = 0;
    struct dirent *d;
    DIR   *dir = opendir(a->chars);

    if (dir == NULL)  // Not a directory or doesn't exist
        return false;

    while ((d = readdir(dir)) != NULL) {
        if (++n > 2)
            break;
    }
    closedir(dir);
    return n <= 2;  // Returns true if the directory is empty (only '.' and '..' are present)
}

AU_EXPORT string path_ext(path a) {
    for (int i = strlen(a->chars) - 1; i >= 0; i--)
        if (a->chars[i] == '.')
            return string(&a->chars[i + 1]);
    return string((cstr)null);
}

AU_EXPORT string path_stem(path a) {
    cstr cs  = (cstr)a->chars; /// this can be a bunch of folders we need to make in a row
    sz   len = strlen(cs);
    string res = new(string, alloc, len + 1);
    sz     dot = 0;
    for (num i = len - 1; i >= 0; i--) {
        if (cs[i] == '.')
            dot = i;
        if (cs[i] == '/' || i == 0) {
            int offset = cs[i] == '/';
            cstr start = &cs[i + offset];
            int n_bytes = (dot > 0 ? dot : len) - (i + offset);
            memcpy((cstr)res->chars, start, n_bytes);
            res->count = n_bytes;
            break;
        }
    }
    return res;
}

AU_EXPORT string path_filename(path a) {
    cstr cs  = (cstr)a->chars;
    sz   len = strlen(cs);
    string res = new(string, alloc, len + 1);
    for (num i = len - 1; i >= 0; i--) {
        if (cs[i] == '/' || i == 0) {
            cstr start = &cs[i + (cs[i] == '/')];
            sz n_bytes = len - (start - cs);
            memcpy((cstr)res->chars, start, n_bytes);
            res->count = n_bytes;
            break;
        }
    }
    return res;
}

AU_EXPORT path path_absolute(path a) {
    cstr rpath = realpath(a->chars, null);
    path result = new(path, chars, rpath ? rpath : "");
    free(rpath);
    return result;
}

AU_EXPORT path path_directory(path a) {
    char* cp = cstr_copy(a->chars);
    path result = new(path, chars, dirname(cp));
    free(cp);
    return result;
}

AU_EXPORT path path_parent_dir(path a) {
    int len = strlen(a->chars);
    for (int i = len - 2; i >= 0; i--) { // -2 because we dont mind the first
        char ch = a->chars[i];
        if  (ch == '/') {
            // slash at 0: ref_length 0 means strlen — would copy a whole
            if (i == 0)
                return new(path, chars, "/");
            string trim = new(string, chars, a->chars, ref_length, i);
            return new(path, chars, trim->chars);
        }
    }
    return null;
}

AU_EXPORT path path_change_ext(path a, cstr ext) {
    int   e_len = strlen(ext);
    int     len = strlen(a->chars);
    int ext_pos = -1;
    for (int i = len - 1; i >= 0; i--) {
        if (a->chars[i] == '/')
            break;
        if (a->chars[i] == '.') {
            ext_pos = i;
            break;
        }
    }
    path res = new(path, alloc, len + e_len + 2);
    if (ext_pos >= 0) {
        memcpy( (cstr)res->chars, a->chars, ext_pos + 1);
        if (e_len)
            memcpy((cstr)&res->chars[ext_pos + 1], ext, e_len);
        else
            ((cstr)res->chars)[ext_pos] = 0;
    } else {
        memcpy( (cstr)res->chars, a->chars, len);
        if (e_len) {
            memcpy((cstr)&res->chars[len], ".", 1);
            memcpy((cstr)&res->chars[len + 1], ext, e_len);
        }
    }
    res->count = strlen(res->chars);
    return res;
}

AU_EXPORT path path_self() {
    char exe[4096];
#if defined(__APPLE__)
    uint32_t size = sizeof(exe);
    if (_NSGetExecutablePath(exe, &size) != 0) return path(""); // fail safe
#else
    ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (len == -1) return path(""); // fail safe
    exe[len] = '\0';
#endif
    return path(exe);
}

AU_EXPORT Exists resource_exists(Au o);

static char app_share_name[4096];

AU_EXPORT none path_set_share_name(cstr name) {
    snprintf(app_share_name, sizeof(app_share_name), "%s",
        name ? name : "");
}

AU_EXPORT cstr path_share_name() {
    return app_share_name[0] ? app_share_name : null;
}

AU_EXPORT path path_share_path() {
#ifdef __ANDROID__
    cstr files = getenv("HOME");
    if (files && app_share_name[0])
        return form(path, "%s/share/%s/", files, app_share_name);
#endif
    path exe    = path_self();
    path parent = path_parent_dir(exe); // verify this folder is bin?
    string n = app_share_name[0]
        ? string(app_share_name) : stem(exe);
#if defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
    path res = form(path, "%o/share/%o/", parent, n);
#else
    path res = form(path, "%o/../share/%o/", parent, n);
#endif
    if (dir_exists("%o", res))
        return res;
    // a system install names the share after the app, as the bin is
    res = form(path, "%o/../share/%o/", parent, stem(exe));
    if (dir_exists("%o", res))
        return res;
    return null;
}

// disposable per-app cache, scoped by name: safe to delete anytime.
// linux ~/.cache/<app> (XDG), mac ~/Library/Caches, win LOCALAPPDATA.
AU_EXPORT path path_cache(cstr app) {
    string dir = null;
#ifdef _WIN32
    cstr la = getenv("LOCALAPPDATA");
    if (la && strlen(la)) dir = f(string, "%s/%s/cache", la, app);
#elif defined(__APPLE__)
    cstr home = getenv("HOME");
    if (home && strlen(home))
        dir = f(string, "%s/Library/Caches/%s", home, app);
#else
    cstr xdg = getenv("XDG_CACHE_HOME");
    if (xdg && strlen(xdg))
        dir = f(string, "%s/%s", xdg, app);
    else {
        cstr home = getenv("HOME");
        if (home && strlen(home))
            dir = f(string, "%s/.cache/%s", home, app);
    }
#endif
    if (!dir) return null;
    path p = f(path, "%o", dir);
    make_dir(p);
    return p;
}

// app-private mutable state, scoped by name (usually the module).
// share is static build resources; this is the runtime home:
// linux ~/.local/state/<app> (XDG), mac Application Support, win
// LOCALAPPDATA. created on first use.
AU_EXPORT path path_storage(cstr app) {
    string dir = null;
#ifdef _WIN32
    cstr la = getenv("LOCALAPPDATA");
    if (la && strlen(la)) dir = f(string, "%s/%s", la, app);
#elif defined(__APPLE__)
    cstr home = getenv("HOME");
    if (home && strlen(home))
        dir = f(string, "%s/Library/Application Support/%s", home, app);
#else
    cstr xdg = getenv("XDG_STATE_HOME");
    if (xdg && strlen(xdg))
        dir = f(string, "%s/%s", xdg, app);
    else {
        cstr home = getenv("HOME");
        if (home && strlen(home))
            dir = f(string, "%s/.local/state/%s", home, app);
    }
#endif
    if (!dir) return null;
    path p = f(path, "%o", dir);
    make_dir(p);
    return p;
}

// the platform's file name for a shared library called name
AU_EXPORT string path_library(cstr name) {
#ifdef _WIN32
    return f(string, "%s.dll", name);
#elif defined(__APPLE__)
    return f(string, "lib%s.dylib", name);
#else
    return f(string, "lib%s.so", name);
#endif
}

AU_EXPORT bool path_is_symlink(path p) {
    struct stat st;
    return lstat(p->chars, &st) == 0 && S_ISLNK(st.st_mode);
}

AU_EXPORT path path_normalize(path p) {
    const char *s = p->chars;
    const int is_abs = s[0] == '/';

    const char *parts[256];
    int depth = 0;

    while (*s) {
        while (*s == '/') s++;
        if (!*s) break;

        const char *start = s;
        while (*s && *s != '/') s++;

        size_t len = s - start;

        if (len == 1 && start[0] == '.') {
            continue;
        }
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            if (depth > 0) depth--;
            continue;
        }

        parts[depth++] = strndup(start, len);
    }

    // rebuild
    char buf[4096];
    char *out = buf;

    if (is_abs) *out++ = '/';

    for (int i = 0; i < depth; i++) {
        size_t len = strlen(parts[i]);
        memcpy(out, parts[i], len);
        out += len;
        if (i + 1 < depth) *out++ = '/';
        free((void *)parts[i]);
    }

    *out = 0;
    return path(buf);
}

AU_EXPORT path path_resolve(path p) {
    char buf[4096];
    ssize_t len = readlink(p->chars, buf, sizeof(buf) - 1);
    if (len == -1) return hold(p);
    buf[len] = '\0';
    return path(buf);
}
 
AU_EXPORT bool path_eq(path a, symbol b) {
    struct stat sa, sb;
    int ia = stat(a->chars, &sa);
    int ib = stat(b,        &sb);
    return ia == 0 &&
           ib == 0 &&
           sa.st_ino == sb.st_ino &&
           sa.st_dev == sb.st_dev;
}

#define MAX_PATH_LEN 4096

/// public statics are not 'static'
AU_EXPORT path path_cwd() {
    sz size = MAX_PATH_LEN;
    path a = new(path, alloc, size);
    char* res = getcwd((cstr)a->chars, size);
    a->count   = strlen(a->chars);
    assert(res != null, "getcwd failure");
    return a;
}

// the cwd the process launched in. silver-host records it in SILVER_STARTUP before
// it cd's to the share dir (host is plain C, can't reach this global); a direct run
// has it captured in engage() before its own cd. falls back to the live cwd.
AU_EXPORT path path_startup() {
    symbol e = getenv("SILVER_STARTUP");
    if (e && *e) return path(e);
    return startup_cwd_ ? startup_cwd_ : path_cwd();
}

// the install root. silver-host cd's to <install>/share/<name> before the
// module runs, so cwd is that share dir and install is two up. if that
// share dir is not there, cd_share never fired and cwd is the launch dir,
// so return null rather than a confidently wrong path
// the stamp of an export func run under this product (the share
// folder it runs in), in <install>/tmp/exports
static void export_stamp(char* out, size_t n, const char* key) {
    char cwd[1024] = "";
    if (!getcwd(cwd, sizeof(cwd))) cwd[0] = 0;
    const char* host = strrchr(cwd, '/');
    host = host ? host + 1 : cwd;
    path ins = path_install();
    snprintf(out, n, "%s/tmp/exports/%s.%s",
        ins ? ins->chars : ".", host, key);
}

AU_EXPORT int au_export_due(const char* key, const char* hash) {
    if (getenv("SILVER_EXPORT_FORCE")) return 1;
    char sp[1400];
    export_stamp(sp, sizeof(sp), key);
    FILE* f = fopen(sp, "r");
    if (!f) return 1;
    char had[128] = "";
    if (!fgets(had, sizeof(had), f)) had[0] = 0;
    had[strcspn(had, "\r\n")] = 0;
    int due = strcmp(had, hash) != 0;
    // An export may list its files after the source hash.
    char file[4096];
    while (!due && fgets(file, sizeof(file), f)) {
        file[strcspn(file, "\r\n")] = 0;
        struct stat st;
        due = stat(file, &st) || !S_ISREG(st.st_mode) || !st.st_size;
    }
    due |= ferror(f) != 0;
    fclose(f);
    return due;
}

AU_EXPORT void au_export_done(const char* key, const char* hash) {
    char sp[1400];
    export_stamp(sp, sizeof(sp), key);
    char dir[1400];
    snprintf(dir, sizeof(dir), "%s", sp);
    char* sl = strrchr(dir, '/');
    if (sl) { *sl = 0; mkdir(dir, 0755); }
    FILE* f = fopen(sp, "w");
    const char* files = getenv("SILVER_EXPORT_OUTPUTS");
    if (f) {
        fputs(hash, f);
        if (files && *files) fprintf(f, "\n%s", files);
        fclose(f);
    }
    if (files) unsetenv("SILVER_EXPORT_OUTPUTS");
}

// every expect of a module passed (silver --test, a release's own
// test run): <install>/tmp/<module>.tested is touched; an app whose
// export asks for it reloads only once this is newer
AU_EXPORT void au_tested_mark(const char* module) {
    path ins = path_install();
    if (!ins || !module) return;
    char fp[1400];
    snprintf(fp, sizeof(fp), "%s/tmp/%s.tested", ins->chars, module);
    FILE* f = fopen(fp, "w");
    if (!f) return;
    fprintf(f, "%ld\n", (long)time(NULL));
    fclose(f);
}

AU_EXPORT path path_install() {
    path cwd = path_cwd();
    path up  = f(path, "%o/../..", cwd);
    path shr = f(path, "%o/share", up);
    if (dir_exists("%o", shr))
        return up;
#ifndef _WIN32
    // any folder: the install that libAu loads from (<install>/lib)
    Dl_info di;
    if (dladdr((void*)path_install, &di) && di.dli_fname) {
        char dir[4096];
        snprintf(dir, sizeof(dir), "%s", di.dli_fname);
        cstr sl = strrchr(dir, '/');
        if (sl) {
            *sl = 0;
            path lib = f(path, "%s/..", dir);
            if (dir_exists("%o/share", lib))
                return lib;
        }
    }
#endif
    return null;
}

AU_EXPORT Exists resource_exists(Au o) {
    Au_t type = isa(o);
    path  f = null;
    if (type == typeid(string))
        f = cast(path, (string)o);
    else if (type == typeid(path))
        f = (path)o;
    assert(f, "type not supported");
    bool is_dir = is_dir(f);
    bool r = path_exists(f);
    if (is_dir)
        return r ? Exists_dir  : Exists_no;
    else
        return r ? Exists_file : Exists_no;
}

AU_EXPORT bool path_exists(path a) {
    struct stat st;
    return stat(a->chars, &st) == 0;
}

AU_EXPORT u64 path_hash(path a) {
    return fnv1a_hash(a->chars, strlen(a->chars), OFFSET_BASIS);
}

static cstr ws_inline(cstr p) {
    cstr scan = p;
    while (*scan && isspace(*scan) && *scan != '\n')
        scan++;
    return scan;
}

static cstr read_word(cstr i, string* result) {
    i = ws_inline(i);
    *result = null;
    if (*i == '\n' || !*i)
        return i;

    int depth = 0;

    while (*i) {
        // stop only if: outside nesting AND hit whitespace
        if (depth == 0 && isspace(*i)) break;

        // detect start of $(...) anywhere
        if (*i == '$' && *(i + 1) == '(') {
            if (!*result) *result = string(alloc, 64);
            append_count(*result, i, 2);
            i += 2;
            depth++;
            continue;
        }

        // track end of $(...)
        if (*i == ')' && depth > 0) {
            append_count(*result, i, 1);
            i++;
            depth--;
            continue;
        }

        // quoted strings inside word (optional but safe)
        if (*i == '"' || *i == '\'') {
            char quote = *i;
            if (!*result) *result = string(alloc, 64);
            append_count(*result, i, 1);
            i++;
            while (*i && *i != quote) {
                if (*i == '\\' && *(i + 1)) {
                    append_count(*result, i, 1);
                    i++;
                }
                append_count(*result, i, 1);
                i++;
            }
            if (*i) {
                append_count(*result, i, 1);
                i++;
            }
            continue;
        }

        if (!*result) *result = string(alloc, 64);
        append_count(*result, i, 1);
        i++;
    }

    return i;
}

static cstr read_indent(cstr i, i32* result) {
    int t = 0;
    int s = 0;
    while (*i == ' ' || *i == '\t') {
        if (*i == ' ')
            s++;
        else if (*i == '\t')
            t++;
        i++;
    }
    *result = t + s / 4;
    return i;
}

static array read_lines(path f) {
    array  lines   = array(256);
    string content = (string)load(f, typeid(string), null);
    if (!content) return lines;
    cstr   scan    = cstring(content);

    while (*scan) {
        i32 indent = 0;
        scan = read_indent(scan, &indent);
        array words = array(32);
        for (;;) {
            string w = null;
            scan = read_word(scan, &w);
            if (!w) break;
            push(words, (Au)w);
        }
        if (len(words)) {
            line l = line(indent, indent, text, words);
            push(lines, (Au)l);
        }
        if (*scan == '\n') scan++;
    }

    return lines;
}

AU_EXPORT bool path_save(path a, Au content, ctx context) {
    if (is_dir(a)) return false;
    string s = cast(string, content);
    // "wb", never "w": text mode rewrites newlines to CRLF on write,
    // and the reader opens "rb" -- so the CR came back and broke parse_agi
    FILE* f = fopen(a->chars, "wb");
    if  (!f) return false;
    bool success = !s->count || fwrite(s->chars, s->count, 1, f) == 1;
    return fclose(f) == 0 && success;
}

AU_EXPORT Au parse(Au_t schema, cstr s, ctx context);

// ---- .agi : tab-indented JSON (no braces) ----------------------------------
// dedicated parser (parse_agi, defined below after parse_object). a `key: Type`
// line whose next non-blank line is deeper opens that Type's indented body; a
// dedent closes it. leaf `key: value` lines parse their value via parse_object.
// tabs only for indent; a blank line does NOT close a block.
// `target` is optional: when non-null its fields are SET (member_set), recursing
// into existing sub-objects; when null a fresh object is constructed from schema.
AU_EXPORT Au parse_agi(Au_t schema, cstr s, Au target);

static int agi_peek_indent(cstr scan) {
    while (*scan) {
        cstr ls = scan; int ind = 0;
        while (*ls == '\t') { ind++; ls++; }
        while (*ls == ' ')  ls++;
        if (*ls == '\n') { scan = ls + 1; continue; }   // blank line — skip
        if (*ls == '#') {                               // comment line — skip
            while (*ls && *ls != '\n') ls++;
            scan = (*ls == '\n') ? ls + 1 : ls;
            continue;
        }
        if (*ls == 0)     return -1;
        return ind;
    }
    return -1;
}

AU_EXPORT Au path_load(path a, Au_t type, ctx context) {
    if (path_is_dir(a)) return null;
    if (type == typeid(array))
        return (Au)read_lines(a);
    FILE* f = fopen(a->chars, "rb");
    if (!f) return null;
    bool is_obj = type && !(type->traits & AU_TRAIT_PRIMITIVE);
    fseek(f, 0, SEEK_END);
    sz flen = ftell(f);
    fseek(f, 0, SEEK_SET);
    string str = string(alloc, flen + 1);
    size_t n = fread((cstr)str->chars, 1, flen, f);
    fclose(f);
    assert(n == flen, "could not read enough bytes");
    str->count   = flen;
    if (type == typeid(string))
        return (Au)str;
    if (is_obj) {
        Au obj = is_ext(a, "agi")
            ? parse_agi((Au_t)type, (cstr)str->chars, null)      // tab-indented (fresh)
            : parse    ((Au_t)type, (cstr)str->chars, context);  // braced json
        return obj;
    }
    assert(false, "not implemented");
    return null;
}



static none copy_file(path from, path to) {
    bool own = is_dir(to);
    path f_to = own ? f(path, "%o/%o", to, filename(from)) : to;
    FILE *src = fopen(cstring(from), "rb");
    FILE *dst = fopen(cstring(f_to), "wb");
    if (own) drop(f_to);
    verify(src && dst, "copy_file: cannot open file");

    char buffer[8192];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), src)) > 0)
        fwrite(buffer, 1, n, dst);

    fclose(src);
    fclose(dst);
}

AU_EXPORT none path_cp(path from, path to, bool recur, bool if_newer) {
    if (dir_exists("%o", from) && file_exists("%o", to))
        fault("attempting to copy from directory to a file");
    
    bool same_kind = is_dir(from) == is_dir(to);
    if (file_exists("%o", from)) {
        if (!if_newer || (!same_kind || modified_time(from) > modified_time(to)))
            copy_file(from, to);
    } else {
        verify(is_dir(from), "source must be directory");
        make_dir(to);
    
        DIR *dir = opendir(cstring(from));
        struct dirent *entry;
        verify(dir, "opendir");
    
        while ((entry = readdir(dir)) != null) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                continue;
            path src = form(path, "%o/%s", from, entry->d_name);
            path dst = form(path, "%o/%s", to,   entry->d_name);
            cp(src, dst, recur, if_newer);
        }
        closedir(dir);
    }
}

AU_EXPORT array path_ls(path a, string pattern, bool recur) {
    cstr base_dir = (cstr)a->chars;
    array list = new(array, alloc, 32); // Initialize array for storing paths
    if (!is_dir(a))
        return list;
    DIR *dir = opendir(base_dir);
    char abs[MAX_PATH_LEN];
    struct dirent *entry;
    struct stat statbuf;

    assert (dir, "opendir");
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        snprintf(abs, sizeof(abs), "%s/%s", base_dir, entry->d_name);
        string s_abs = string(abs);
        if (stat(abs, &statbuf) == 0) {
            // sockets are listable files too (app-bus presence lives on them)
            if (S_ISREG(statbuf.st_mode) || S_ISSOCK(statbuf.st_mode)) {
                if (!pattern || !pattern->count || ends_with(s_abs, pattern->chars))
                    push(list, (Au)new(path, chars, abs));

            } else if (S_ISDIR(statbuf.st_mode)) {
                if (recur) {
                    path subdir = new(path, chars, abs);
                    array sublist = ls(subdir, pattern, recur);
                    concat(list, sublist);
                    drop((Au)sublist);
                    drop((Au)subdir);
                } else if (!pattern)
                    push(list, (Au)new(path, chars, abs));
            }
        }
        // per-entry temp; index workers walk 100k+ files off-thread
        // where the auto-free pool never drains
        drop((Au)s_abs);
    }
    closedir(dir);
    return list;
}


struct mutex_t {
    pthread_mutex_t lock;
    pthread_cond_t  cond;
};

AU_EXPORT none mutex_init(mutex m) {
    m->mtx = calloc(sizeof(struct mutex_t), 1);
    pthread_mutex_init(&m->mtx->lock, null);
    if (m->cond) pthread_cond_init(&m->mtx->cond, null);
}

AU_EXPORT none mutex_dealloc(mutex m) {
    pthread_mutex_destroy(&m->mtx->lock);
    if (m->cond) pthread_cond_destroy(&m->mtx->cond);
    free(m->mtx);
}

AU_EXPORT none mutex_lock(mutex m) {
    pthread_mutex_lock(&m->mtx->lock);
}

AU_EXPORT none mutex_unlock(mutex m) {
    pthread_mutex_unlock(&m->mtx->lock);
}

AU_EXPORT none mutex_cond_broadcast(mutex m) {
    pthread_cond_broadcast(&m->mtx->cond);
}

AU_EXPORT none mutex_cond_signal(mutex m) {
    pthread_cond_signal(&m->mtx->cond);
}

AU_EXPORT none mutex_cond_wait(mutex m) {
    pthread_cond_wait(&m->mtx->cond, &m->mtx->lock);
}

// idea:
// silver should: swap = and : ... so : is const, and = is mutable-assign
// we serialize our data with : and we do not think of this as a changeable form, its our data and we want it intact, lol
// serialize Au into json
AU_EXPORT string json(Au a) {
    Au_t  type  = isa(a);
    string res   = string(alloc, 1024);
    /// start at 1024 pre-alloc
    if (!a) {
        append(res, "null");
    } else if (instanceof(a, string)) {
        push(res, '"');
        concat(res, escape((string)a));
        push(res, '"');
    } else if (instanceof(a, vector)) {
        vector v = (vector)a;
        Au_t elem = vector_elem_type(v);
        bool managed = vector_managed(v);
        push(res, '[');
        for (num i = 0; i < v->count; i++) {
            if (i) push(res, ',');
            Au value = vector_getter_num(v, i);
            if (managed) concat(res, json(value));
            else if (elem->is_primitive) serialize(elem, res, value);
            else if (elem->is_enum) serialize(elem->src, res, value);
            else concat(res, json(primitive(elem, value)));
        }
        push(res, ']');
    } else if (instanceof(a, array)) {
        // array with items
        push(res, '[');
        bool first = true;
        each ((collective)a, Au, i) {
            if (!first) push(res, ',');
            concat(res, json(i));
            first = false;
        }
        push(res, ']');
    } else if (instanceof(a, map)) {
        push(res, '{');
        map ma = (map)a;
        bool first = true;
        pairs (ma, i) {
            if (!first) push(res, ',');
            string k = json(i->key);
            string v = json(i->value);
            concat(res, k);
            push(res, ':');
            concat(res, v);
            first = false;
        }
        push(res, '}');
    } else if (!(type->traits & AU_TRAIT_PRIMITIVE)) {
        // Au with fields
        push(res, '{');
        bool one = false;
        for (num i = 0; i < type->members.count; i++) {
            Au_t mem = (Au_t)type->members.origin[i];
            if (mem->member_type != AU_MEMBER_VAR) continue;
            if (one) push(res, ',');
            concat(res, json((Au)string(mem->ident)));
            push  (res, ':');
            Au value = Au_get_property(a, mem->ident);
            concat(res, json(value));
            one = true;
        }
        push(res, '}');
    } else {
        serialize(type, res, a);
    }
    return res;
}

static string parse_symbol(cstr input, cstr* remainder, ctx context) {
    cstr start = null;
    bool second = false;
    int n;
    while ((n = au_name_len(input, !second)) > 0 ||
           (*input == '-' && second))
    {
        if (!start) start = input;
        input += (n > 0) ? n : 1;
        second = true;
    }
    *remainder = ws(input);

    if (start) {
        string r = string(chars, start, ref_length, (size_t)input - (size_t)start);
        for (int i = 0; i < r->count; i++)
            if (r->chars[i] == '-') ((cstr)r->chars)[i] = '_';
        char* one = au_nfc(r->chars);
        if (one) {
            r = string(one);
            free(one);
        }
        return r;
    }
    
    return null;
}

static string parse_json_string(cstr origin, cstr* remainder, ctx context) {
    char delim = *origin;
    if (delim != '\"' && delim != '\'')
        return null;
    
    string res = string(alloc, 64);
    cstr scan;
    for (scan = &origin[1]; *scan;) {
        if (*scan == delim) {
            scan++;
            break;
        }
        if (*scan == '\\') {
            scan++;
            if (*scan == 'n') push(res, 10);
            else if (*scan == 'r') push(res, 13);
            else if (*scan == 't') push(res,  9);
            else if (*scan == 'b') push(res,  8);
            else if (*scan == '/') push(res, '/');
            else if (*scan == '"')  push(res, '"');
            else if (*scan == '\'') push(res, '\'');
            else if (*scan == '\\') push(res, '\\');
            else if (*scan == 'u') {
                // Read the next 4 hexadecimal digits and compute the Unicode codepoint
                uint32_t code = 0;
                for (int i = 0; i < 4; i++) {
                    scan++;
                    char c = *scan;
                    if      (c >= '0' && c <= '9') code = (code << 4) | (c - '0');
                    else if (c >= 'a' && c <= 'f') code = (code << 4) | (c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') code = (code << 4) | (c - 'A' + 10);
                    else
                        fault("Invalid Unicode escape sequence");
                }
                // Convert the codepoint to UTF-8 encoded bytes
                if (code <= 0x7F) {
                    push(res, (i8)code);
                } else if (code <= 0x7FF) {
                    push(res, (i8)(0xC0 | (code >> 6)));
                    push(res, (i8)(0x80 | (code & 0x3F)));
                } else if (code <= 0xFFFF) {
                    push(res, (i8)(0xE0 | ( code >> 12)));
                    push(res, (i8)(0x80 | ((code >> 6) & 0x3F)));
                    push(res, (i8)(0x80 | ( code       & 0x3F)));
                } else if (code <= 0x10FFFF) {
                    push(res, (i8)(0xF0 | ( code >> 18)));
                    push(res, (i8)(0x80 | ((code >> 12) & 0x3F)));
                    push(res, (i8)(0x80 | ((code >> 6)  & 0x3F)));
                    push(res, (i8)(0x80 | ( code        & 0x3F)));
                } else {
                    fault("Unicode code point out of range");
                }
            }
        } else
            push(res, *scan);
        scan++;
    }
    *remainder = scan;
    return (context && delim == '\'') ? interpolate(res, (Au)context) : res;
}

static Au parse_array(cstr s, Au_t schema, Au_t meta, cstr* remainder, ctx context);

AU_EXPORT Au_t member_first(Au_t type, Au_t find, bool poly) {
    if (poly && type->context != typeid(Au)) {
        Au_t m = member_first(type->context, find, poly);
        if (m) return m;
    }
    for (num i = 0; i < type->members.count; i++) {
        Au_t m = (Au_t)type->members.origin[i];
        if (!(m->member_type == AU_MEMBER_VAR)) continue;
        if (m->access_type == interface_intern) continue;
        if (m->type == type) return m;
    }
    return null;
}

static Au parse_object(cstr input, Au_t schema, Au_t meta_type, cstr* remainder, ctx context) {
    cstr   scan   = ws(input);
    cstr   origin = null;
    Au res    = null;
    char  *endptr;

    if (remainder)
       *remainder = null;

    string sym     = parse_symbol(scan, &scan, context);
    bool   set_ctx = sym && context && !remainder && context->establishing && eq(sym, "ctx");
    bool   is_true = false;

    if (sym && (eq(sym, "null"))) {
        res = null;
    }
    else if (sym && ((is_true = eq(sym, "true")) || eq(sym, "false"))) {
        // a string field takes the word as text (a prop's value: 'false')
        if (schema == typeid(string))
            res = (Au)hold(sym);
        else {
            verify(!schema || schema == typeid(bool), "type mismatch");
            res = _bool(is_true);
        }
    }
    else if (*scan == '[') {
        if (sym) {
            // can be an enum, can be a struct, or class
            // for these special syntax, we cannot take schema & meta_type into account
            // this is effectively 'ason' syntax
            scan = ws(scan + 1);
            Au_t type = find_type(sym->chars, null);
            verify(type, "type not found: %o", sym);

            if (type->traits & AU_TRAIT_ENUM) {
                // its possible we could reference a context variable within this enum [ value-area ]
                // in which case, we could effectively look it up
                Au evalue = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
                string enum_symbol = parse_symbol(scan, &scan, context);
                verify(enum_symbol, "enum symbol expected");
                verify(*scan == ']', "expected ']' after enum symbol");
                scan++;
                Au_t e = find_member(
                    type, enum_symbol->chars, AU_MEMBER_ENUMV, 0, false);
                verify(e, "enum symbol %o not found in type %s", enum_symbol, type->ident);
                memcpy(evalue, e->value, e->type->typesize);

                res = evalue;
            } else if (type->traits & AU_TRAIT_STRUCT) {
                Au svalue = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
                for (num i = 0; i < type->members.count; i++) {
                    Au_t m = (Au_t)type->members.origin[i];
                    if (!(m->member_type == AU_MEMBER_VAR)) continue;
                    Au f = (Au)((cstr)svalue + m->offset);
                    Au r = parse_object(scan, null, null, &scan, context);
                    verify(r && isa(r) == m->type, "type mismatch while parsing struct %s:%s (read: %s, expect: %s)",
                        type->ident, m->ident, !r ? "null" : (isa(r))->ident, m->type->ident);
                    if (*scan == ',') scan = ws(scan + 1); // these dumb things are optional
                }
                scan++;
                res = svalue;
            } else {
                // this is parsing a 'constructor call', so we must effectively call this constructor with the arg given
                // only a singular arg is allowed for these
                Au r = parse_object(scan, null, null, &scan, context);
                verify(r, "expected value to give to type %s", type->ident);
                verify(*scan == ']', "expected ']' after construction of %s", type->ident);
                scan++;

                res = construct_with(type, r, null);
            }
        } else {
            // a list cut off (an unended string) leaves no place
            cstr after = null;
            res = parse_array (scan, schema, meta_type, &after, context);
            if (!after)
                return null;
            scan = after;
        }
    }
    else if ((*scan >= '0' && *scan <= '9') || *scan == '-') {
        verify(!sym, "unexpected numeric after symbol %o", sym);
        origin = scan;
        int has_dot = 0;
        while (*++scan) {
            has_dot += *scan == '.';
            if (*scan == 'f')
                break;
            if (*scan != '.' && !(*scan >= '0' && *scan <= '9'))
                break;
        }
        if (has_dot || (schema && schema->traits & AU_TRAIT_REALISTIC)) {
            bool force_f32 = false;
            if (has_dot) {
                force_f32 = *scan == 'f';
                if (force_f32) scan++;
            }
            if (schema == typeid(i64)) {
                double v = strtod(origin, &scan);
                res = _i64((i64)floor(v));
            }
            else if (force_f32 || schema == typeid(f32)) {
                res = _f32(strtof(origin, &scan));
                if (force_f32)
                    scan++;
            }
            else
                res = _f64(strtod(origin, &scan));
        } else
            res = _i64(strtoll(origin, &scan, 10));
    }
    else if (*scan == '"' || *scan == '\'') {
        verify(!sym, "unexpected string after symbol %o", sym);
        origin = scan;
        string js = parse_json_string(origin, &scan, context); // todo: use context for string interpolation
        res = construct_with((schema && schema != typeid(Au)) 
            ? schema : typeid(string), (Au)js, context);
    }
    else if (*scan == '{') { /// Type will make us convert to the Au, from map, and set is_map back to false; what could possibly get crossed up with this one
        if (sym) {
            verify(!schema || schema == typeid(Au) || eq(sym, schema->ident),
                "expected type: %s, found %o", schema->ident, sym);

            if (!schema) {
                schema = find_type(sym->chars, null);
                verify(schema, "type not found: %o", sym);
            }

            if (schema == typeid(Au)) {
                schema = find_type(sym->chars, null);
                verify(schema, "%s not found", sym->chars);
            }
        }
        Au_t use_schema = schema ? schema : typeid(map);
        bool  is_map     = use_schema == typeid(map);
        scan = ws(&scan[1]);
        map props = map(hsize, 16, assorted, true);

        for (;;) {
            scan = ws(&scan[0]);
            if (*scan == '}') {
                scan++;
                break;
            }

            if (!context && *scan != '\"')
                return null;

            origin        = scan;
            string name   = null;
            Au_t mem    = null;
            bool   quick_map = false;
            bool   json_type = false;

            // if Au, then we find the first Au
            if (*scan == '{' && use_schema) {
                /// this goes to the bottom class above Au first, then proceeds to look
                /// if you throw a map onto a subclass of element, its going to look through element first
                mem = member_first(use_schema, typeid(map), true);
                verify(mem, "map not found in Au %s (shorthand {syntax})",
                    use_schema->ident);
                name = string(mem->ident);
                quick_map = true;
            } else
                name = (*scan != '\"' && *scan != '\'') ?
                    (string)parse_symbol(origin, &scan, context) : 
                    (string)parse_json_string(origin, &scan, context);
            
            if (!mem) {
                json_type = cmp(name, "Type") == 0;
                mem  = (is_map) ? null :
                    find_member(use_schema, name->chars, AU_MEMBER_VAR, 0, true);
            }

            if (!json_type && !mem && !is_map && !context) {
                // forward-compat: an unknown field is a warning, not a parse
                // abort (returning null here also left *remainder null from
                // entry -> the caller dereferenced it: SIGSEGV mid-file).
                // parse the value generically and discard it.
                printf("parse_object: skipping unknown field '%s' in type %s\n",
                    name ? name->chars : "?", use_schema ? use_schema->ident : "?");
                if (*scan == ':') {
                    scan = ws(&scan[1]);
                    parse_object(scan, null, null, &scan, context);
                    if (!scan) return null;
                    if (*scan == ',') { scan++; continue; }
                    else if (*scan != '}') return null;
                    continue;
                }
                return null;
            }
            
            if (!quick_map) {
                bool short_hand_key = false;
                if (context && *scan == '{') {
                    scan = ws(origin); // nice trick here for this mode, effectively reads symbol again in parse_object
                    short_hand_key = true;
                } else if (*scan != ':')
                    return null;
                else
                    scan = ws(&scan[1]);
            }
            Au value = parse_object(scan,
                (Au_t)(mem ? mem->type : (is_map ? meta_type : null)),
                mem ? mem->meta.a : null, &scan, context);
            // a failed inner parse leaves scan null (set at its entry, never
            // reset on early-return paths) — bail instead of dereferencing
            if (!scan)
                return null;

            if (set_ctx && value)
                set((map)context, (Au)name, (Au)value);

            if (json_type) {
                string type_name = (string)value;
                use_schema = find_type(type_name->chars, null);
                verify(use_schema, "type not found: %o", type_name);
            } else
                set(props, (Au)name, value);

            if (*scan == ',') {
                scan++;
                continue;
            } else if (!context && *scan != '}')
                return null;
        }

        if (set_ctx && use_schema == typeid(ctx)) // nothing complex; we have a ctx already and will merge these props in
            use_schema = typeid(map);
        
        res = construct_with(use_schema, (Au)props, context); // makes a bit more sense to implement required here
    } else {
        res = (context && sym) ? get(context, (Au)sym) : null;
        if (res) {
            verify(!schema || inherits(isa(res), schema),
                "variable type mismatch: %s does not match expected %s",
                isa(res)->ident, schema->ident);
        } else
            verify(!sym, "cannot resolve symbol: %o", sym);
    }
    if (remainder) *remainder = ws(scan);
    return res;
}

// ---- .agi : tab-indented object parser -------------------------------------
// parse the block of lines at exactly `indent` into an object of `schema` (or a
// generic map). a member whose next line is deeper is a nested typed block (the
// rest of its line names the Type, else the member's declared type / a map); a
// leaf parses its value via parse_object. advances *rem past the block.
static bool agi_type_is_array(Au_t t) {
    for (Au_t w = t; w; w = w->src) {
        if (w == typeid(array)) return true;
        if (w == w->src) break;
    }
    return false;
}

static Au parse_agi_block(cstr scan, int indent, Au_t schema, Au_t meta, cstr* rem, Au target) {
    // when `target` is set we SET members directly onto it (its type drives member
    // lookup); otherwise we build a props map and construct a fresh object/map.
    Au_t use_schema = target ? isa(target) : (schema ? schema : typeid(map));
    bool is_map     = use_schema == typeid(map);
    map  props      = target ? null : map(hsize, 16, assorted, true);

    while (*scan) {
        cstr ls = scan; int ind = 0;
        while (*ls == '\t') { ind++; ls++; }
        while (*ls == ' ')  ls++;                         // tolerate trailing spaces
        if (*ls == '\n') { scan = ls + 1; continue; }   // blank line
        if (*ls == 0)     break;
        if (*ls == '#') {                                 // comment line — to line break
            while (*ls && *ls != '\n') ls++;
            scan = (*ls == '\n') ? ls + 1 : ls;
            continue;
        }
        if (ind < indent) break;                          // dedent ends the block

        // key — unquoted symbol or quoted string
        cstr   ks  = ls;
        string key = (*ks == '"' || *ks == '\'')
            ? parse_json_string(ks, &ks, null)
            : parse_symbol(ks, &ks, null);
        verify(key, "agi: expected key");
        while (*ks == ' ' || *ks == '\t') ks++;
        verify(*ks == ':', "agi: expected ':' after key %o", key);
        ks++;                                             // past ':'
        while (*ks == ' ' || *ks == '\t') ks++;          // ks = start of value

        Au_t mem      = is_map ? null : find_member(use_schema, key->chars, AU_MEMBER_VAR, 0, true);
        Au_t mem_type = mem ? mem->type   : (is_map ? meta : null);
        Au_t mem_meta = mem ? mem->meta.a : null;

        // content end: stop at newline or an unquoted '#' (comment runs to line break)
        cstr re = ks; char q = 0;
        while (*re && *re != '\n') {
            if (q)      { if (*re == q) q = 0; }
            else if (*re == '\'' || *re == '"') q = *re;
            else if (*re == '#') break;
            re++;
        }
        cstr eol = re; while (*eol && *eol != '\n') eol++; // past any comment text
        cstr after = (*eol == '\n') ? eol + 1 : eol;       // start of next line
        int  nx    = agi_peek_indent(after);

        Au value = null;
        // a string value may continue on deeper-indented lines. each line at
        // the FIRST continuation indent stands on its own (kept as a newline);
        // anything indented past that wraps the line above it, joined by a
        // space. so a block reads as a list of commands, wrapped as you like
        if (nx > indent && mem_type == typeid(string)) {
            string acc = string(alloc, 256);
            cstr   v0  = ks, v0e = re;
            while (v0e > v0 && (v0e[-1] == ' ' || v0e[-1] == '\t')) v0e--;
            if (v0e > v0)
                concat(acc, string(chars, v0, ref_length, (sz)(v0e - v0)));
            int  base = -1;
            cstr p    = after;
            while (*p) {
                cstr l = p; int li = 0;
                while (*l == '\t') { li++; l++; }
                while (*l == ' ')  l++;
                if (*l == '\n') { p = l + 1; continue; }
                if (*l == 0) break;
                if (li <= indent) break;
                cstr e2 = l; while (*e2 && *e2 != '\n') e2++;
                if (*l != '#') {
                    cstr te = e2;
                    while (te > l && (te[-1] == ' ' || te[-1] == '\t')) te--;
                    if (te > l) {
                        if (base < 0) base = li;
                        if (len(acc)) append(acc, li > base ? " " : "\n");
                        concat(acc, string(chars, l, ref_length, (sz)(te - l)));
                    }
                }
                p = (*e2 == '\n') ? e2 + 1 : e2;
            }
            value = (Au)acc;
            scan  = p;
        } else if (nx > indent) {
            bool arr_member = mem &&
                (agi_type_is_array(mem->type) || agi_type_is_array(mem->src));
            bool vec_member = mem && !arr_member &&
                (inherits(mem->type, typeid(vector)) || (mem->src && inherits(mem->src, typeid(vector))));
            if (arr_member || vec_member) {
                // keyed blocks -> array elements (string_agi emits items keyed
                // by their name/ident); insertion order is the array order
                Au_t elem = mem->meta.b ? (Au_t)mem->meta.b : mem->meta.a;
                cstr brem = after;
                map  mm   = (map)parse_agi_block(after, nx, typeid(map), elem, &brem, null);
                array arr = array(32);
                pairs(mm, ii) {
                    Au e = ii->value;
                    if (e && instanceof(ii->key, string)) {
                        // restore the key into name/ident when the block left it unset
                        Au_t nm = find_member(isa(e), "name", AU_MEMBER_VAR, 0, true);
                        if (!nm) nm = find_member(isa(e), "ident", AU_MEMBER_VAR, 0, true);
                        if (nm && nm->type == typeid(string) && !Au_get_property(e, nm->ident))
                            member_set(e, nm, ii->key);
                    }
                    push(arr, e);
                }
                if (vec_member) {
                    // the same keyed blocks land in a vector for a `vec T` member
                    vector vv = vector_of(elem);
                    each(arr, Au, e) vector_push(vv, e);
                    value = (Au)vv;
                } else
                    value = (Au)arr;
                scan  = brem;
            } else {
                // nested block — the rest of the line (if any) names the Type. always
                // constructs fresh (target == null), then it's set onto the parent.
                Au_t btype = mem_type;
                cstr ts = ks;
                if (ts < re && *ts != ' ' && *ts != '\t') {
                    string tn = parse_symbol(ts, &ts, null);
                    if (tn) { Au_t ft = find_type(tn->chars, null); if (ft) btype = ft; }
                }
                cstr brem = after;
                value = parse_agi_block(after, nx, btype, mem_meta, &brem, null);
                scan  = brem;
            }
        } else {
            // leaf value. structured starters (quote / [ / { / number / -) and the
            // keywords true|false|null go through parse_object; a bare word is taken
            // as an unquoted string (json-in-value position can't, but .agi wants it).
            cstr v  = ks;
            cstr ve = re; while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
            int  vlen = (int)(ve - v);
            char c0   = vlen ? *v : 0;
            bool structured = c0 == '"' || c0 == '\'' || c0 == '[' || c0 == '{' ||
                              c0 == '-' || (c0 >= '0' && c0 <= '9');
            bool keyword = (vlen == 4 && strncmp(v, "true",  4) == 0) ||
                           (vlen == 5 && strncmp(v, "false", 5) == 0) ||
                           (vlen == 4 && strncmp(v, "null",  4) == 0);
            // Preserve leading zeros in names and device IDs.
            if ((c0 == '-' || (c0 >= '0' && c0 <= '9')) && mem_type &&
                mem_type != typeid(Au) && (mem_type == typeid(string) ||
                !(mem_type->traits & (AU_TRAIT_PRIMITIVE | AU_TRAIT_ENUM))))
                structured = false;
            if (vlen == 0) {
                value = null;
            } else if (c0 == '[') {
                // agi arrays allow bare symbols: [ inL, inR ]
                // a vec-typed member packs the parsed list into a vec of
                // its element — storing the array itself misreads later
                Au_t vsrc = mem ? (mem->src ? mem->src : mem->type) : null;
                while (vsrc && vsrc->member_type == AU_MEMBER_VAR) vsrc = vsrc->src;
                bool vec_mem = vsrc && inherits(vsrc, typeid(vector));
                Au_t elem = mem ? (mem->meta.b ? (Au_t)mem->meta.b : mem->meta.a) : meta;
                array arr = array(32);
                cstr  p   = v + 1;
                while (p < ve && *p != ']') {
                    while (p < ve && (*p == ' ' || *p == '\t' || *p == ',')) p++;
                    if (p >= ve || *p == ']') break;
                    Au item = null;
                    if (*p == '\'' || *p == '"')
                        item = (Au)parse_json_string(p, &p, null);
                    else {
                        cstr w = p;
                        while (p < ve && *p != ',' && *p != ']') p++;
                        cstr we = p; while (we > w && (we[-1] == ' ' || we[-1] == '\t')) we--;
                        int wl = (int)(we - w);
                        if (wl > 0) {
                            string ws2 = string(alloc, wl + 1);
                            memcpy((cstr)ws2->chars, w, wl);
                            ((cstr)ws2->chars)[wl] = 0;
                            ws2->count = wl;
                            item = (Au)ws2;
                        }
                    }
                    if (item)
                        push(arr, (elem && elem != typeid(none) && elem != typeid(Au) && elem != typeid(string))
                            ? (Au)construct_with(elem, item, null) : item);
                }
                value = vec_mem ? (Au)vector_from(arr, elem ? elem : typeid(Au)) : (Au)arr;
            } else if (structured || keyword) {
                cstr vrem = v;
                value = parse_object(v, mem_type, mem_meta, &vrem, null);
            } else if (mem && (mem->src == typeid(array) ||
                       (mem->src && inherits(mem->src, typeid(vector))))) {
                // array/vec member with a bare value: split on WHITESPACE ONLY
                // into the element type (member meta-b, or the vec's element).
                // commas are NOT separators — a build-arg token may contain
                // them (-Wl,-rpath,...).
                bool vec_mem = inherits(mem->src, typeid(vector));
                Au_t elem = vec_mem ? mem->meta.a : (Au_t)mem->meta.b;
                array arr  = array();
                cstr  p    = v;
                while (p < ve) {
                    while (p < ve && (*p == ' ' || *p == '\t')) p++;
                    cstr w = p;
                    while (p < ve && *p != ' ' && *p != '\t') p++;
                    int wl = (int)(p - w);
                    if (wl <= 0) break;
                    string ws = string(alloc, wl + 1);
                    memcpy((cstr)ws->chars, w, wl);
                    ((cstr)ws->chars)[wl] = 0;
                    ws->count = wl;
                    push(arr, (elem && elem != typeid(none) && elem != typeid(Au) && elem != typeid(string))
                        ? (Au)construct_with(elem, (Au)ws, null) : (Au)ws);
                }
                value = vec_mem ? (Au)vector_from(arr, elem ? elem : typeid(Au)) : (Au)arr;
            } else {
                string sv = string(alloc, vlen + 1);
                memcpy((cstr)sv->chars, v, vlen);
                ((cstr)sv->chars)[vlen] = 0;
                sv->count = vlen;
                value = (mem_type && mem_type != typeid(Au) && mem_type != typeid(string))
                    ? construct_with(mem_type, (Au)sv, null) : (Au)sv;
            }
            scan = after;
        }

        if (target) {
            if (is_map)          set((map)target, (Au)key, value);  // map target
            else if (mem)        member_set(target, mem, value);    // set member
        } else
            set(props, (Au)key, value);
    }

    if (rem) *rem = scan;
    if (target) return target;
    Au res = construct_with(use_schema, (Au)props, null);
    return res;
}

// schema: type to construct when target is null. target: optional object to SET
// members onto (its existing type wins). returns the target (if given) or a fresh
// object/map. used so orbiter can read settings.agi straight onto itself.
AU_EXPORT Au parse_agi(Au_t schema, cstr s, Au target) {
    cstr rem = s;
    return parse_agi_block(s, 0, schema, null, &rem, target);
}

// ---- .agi : generic writer (inverse of parse_agi) ---------------------------
static bool agi_symbol_safe(cstr s) {
    if (!s || !au_name_start(s)) return false;
    for (cstr p = s; *p; ) {
        int n = au_name_len(p, false);
        if (!n && *p != '-') return false;
        p += n ? n : 1;
    }
    return true;
}

// a word the reader takes as a value of its own: written quoted as text
static bool agi_keyword(cstr s) {
    return !strcmp(s, "true") || !strcmp(s, "false") || !strcmp(s, "null");
}

static none agi_indent(string res, int n) {
    for (int i = 0; i < n; i++)
        push(res, '\t');
}

// typed leaves (shape 32x32x1, path models/look.bin) may start with a digit
static bool agi_bare_safe(cstr s) {
    if (!s || !*s) return false;
    for (cstr p = s; *p; ) {
        int n = au_name_len(p, false);
        if (!n && *p != '-' && *p != '.' && *p != '/')
            return false;
        p += n ? n : 1;
    }
    return true;
}

static cstr agi_enum_ident(Au_t et, i64 v) {
    for (num i = 0; i < et->members.count; i++) {
        Au_t m = (Au_t)et->members.origin[i];
        if (m->member_type != AU_MEMBER_ENUMV || !m->value) continue;
        i64 mv = (et->src && et->src->typesize == 8) ? *(i64*)m->value : (i64)*(i32*)m->value;
        if (mv == v) return m->ident;
    }
    return null;
}

static none agi_write_block(string res, Au a, int indent, int depth);

// leaf text for a value; false when the value needs a nested block
static bool agi_leaf(string res, Au v, int depth) {
    Au_t t = isa(v);
    if (instanceof(v, string)) {
        string s = (string)v;
        if (agi_symbol_safe(s->chars) && !agi_keyword(s->chars))
            concat(res, s);
        else {
            push(res, '\'');
            concat(res, escape(s));
            push(res, '\'');
        }
        return true;
    }
    if (t->traits & AU_TRAIT_PRIMITIVE) {
        // %g keeps small floats (epsilon 1e-8) from flattening to 0.000000
        if      (t == typeid(f32)) concat(res, f(string, "%g", (f64)*(f32*)v));
        else if (t == typeid(f64)) concat(res, f(string, "%g", *(f64*)v));
        else serialize(t, res, v);
        return true;
    }
    if (t->is_enum) {
        i64  ev = (t->src && t->src->typesize == 8) ? *(i64*)v : (i64)*(i32*)v;
        cstr id = agi_enum_ident(t, ev);
        if (id) append(res, (cstr)id);
        else    concat(res, f(string, "%lli", ev));
        return true;
    }
    if (instanceof(v, array)) {
        // arrays of class objects need keyed blocks — not a leaf
        each((collective)v, Au, e)
            if (e && isa(e)->is_class && !instanceof(e, string) && !instanceof(e, path))
                return false;
        push(res, '[');
        bool first = true;
        each((collective)v, Au, e) {
            append(res, first ? " " : ", ");
            if (!e)                        append(res, "null");
            else if (!agi_leaf(res, e, depth + 1))
                concat(res, json(e));
            first = false;
        }
        append(res, " ]");
        return true;
    }
    if (instanceof(v, vector)) {
        vector vv     = (vector)v;
        Au_t et      = vector_elem_type(vv);
        bool managed = et && et->is_class && !et->is_c;
        num  n       = vv->count;
        u8*  d       = (u8*)vv->origin;
        i64  stride  = vector_stride(vv);
        if (managed) {
            // vecs of class objects need keyed blocks — not a leaf
            for (num i = 0; i < n; i++) {
                Au e = ((Au*)d)[i];
                if (e && isa(e)->is_class && !instanceof(e, string) && !instanceof(e, path))
                    return false;
            }
        }
        push(res, '[');
        bool first = true;
        for (num i = 0; i < n; i++) {
            append(res, first ? " " : ", ");
            if (managed) {
                Au e = ((Au*)d)[i];
                if (!e)                             append(res, "null");
                else if (!agi_leaf(res, e, depth + 1)) concat(res, json(e));
            } else if (et == typeid(f32)) concat(res, f(string, "%g", (f64)*(f32*)(d + i * stride)));
            else   if (et == typeid(f64)) concat(res, f(string, "%g", *(f64*)(d + i * stride)));
            else   serialize(et, res, (Au)(d + i * stride));
            first = false;
        }
        append(res, " ]");
        return true;
    }
    if (instanceof(v, map))
        return false;
    // string-castable leaves (path, shape); structs inline as json
    if (instanceof(v, path) || instanceof(v, shape) || t->is_struct) {
        string s = t->is_struct ? json(v) : cast(string, v);
        if (!s) return false;
        if (agi_bare_safe(s->chars) || t->is_struct)
            concat(res, s);
        else {
            push(res, '\'');
            concat(res, escape(s));
            push(res, '\'');
        }
        return true;
    }
    return false;
}

static none agi_write_key(string res, string k) {
    if (k && agi_symbol_safe(k->chars))
        concat(res, k);
    else {
        push(res, '\'');
        if (k) concat(res, escape(k));
        push(res, '\'');
    }
}

// key already written (no colon); writes ": value\n" or a typed nested block
static none agi_write_entry(string res, Au v, int indent, int depth) {
    // an unset member is an empty block; the reader lands it as null
    if (!v) {
        append(res, ":\n");
        return;
    }
    if (depth > 12) {
        append(res, ": ");
        concat(res, json(v));
        push(res, '\n');
        return;
    }
    // vecs of class objects: keyed blocks, same form as arrays below
    if (instanceof(v, vector)) {
        vector vv     = (vector)v;
        Au_t et      = vector_elem_type(vv);
        bool managed = et && et->is_class && !et->is_c;
        if (managed) {
            Au*  items = (Au*)vv->origin;
            bool objs  = false;
            for (num i = 0; i < vv->count; i++)
                if (items[i] && isa(items[i])->is_class &&
                    !instanceof(items[i], string) && !instanceof(items[i], path))
                    objs = true;
            if (objs) {
                append(res, ":\n");
                int idx = 0;
                for (num i = 0; i < vv->count; i++) {
                    Au e = items[i];
                    if (!e) { idx++; continue; }
                    agi_indent(res, indent + 1);
                    string nm = (string)instanceof(Au_get_property(e, "name"),  string);
                    if (!nm)  nm = (string)instanceof(Au_get_property(e, "ident"), string);
                    agi_write_key(res, nm ? nm : f(string, "e%i", idx));
                    append(res, ": ");
                    append(res, (cstr)isa(e)->ident);
                    push(res, '\n');
                    agi_write_block(res, e, indent + 2, depth + 1);
                    idx++;
                }
                return;
            }
        }
    }
    // arrays of class objects: keyed blocks (element's name/ident, else index)
    if (instanceof(v, array)) {
        bool objs = false;
        each((collective)v, Au, e)
            if (e && isa(e)->is_class && !instanceof(e, string) && !instanceof(e, path))
                objs = true;
        if (objs) {
            append(res, ":\n");
            int idx = 0;
            each((collective)v, Au, e) {
                if (!e) { idx++; continue; }
                agi_indent(res, indent + 1);
                string nm = (string)instanceof(Au_get_property(e, "name"),  string);
                if (!nm)  nm = (string)instanceof(Au_get_property(e, "ident"), string);
                agi_write_key(res, nm ? nm : f(string, "e%i", idx));
                append(res, ": ");
                append(res, (cstr)isa(e)->ident);
                push(res, '\n');
                agi_write_block(res, e, indent + 2, depth + 1);
                idx++;
            }
            return;
        }
    }
    if (instanceof(v, map)) {
        append(res, ":\n");
        agi_write_block(res, v, indent + 1, depth + 1);
        return;
    }
    string leaf = string(alloc, 64);
    if (agi_leaf(leaf, v, depth)) {
        append(res, ": ");
        concat(res, leaf);
        push(res, '\n');
        return;
    }
    // class object: type name in value position, members as a nested block
    append(res, ": ");
    append(res, (cstr)isa(v)->ident);
    push(res, '\n');
    agi_write_block(res, v, indent + 1, depth + 1);
}

static none agi_write_members(string res, Au a, Au_t type, int indent, int depth) {
    // base-first so inherited members (name, inputs) lead each block
    if (type->context && type->context->is_class && type->context != type &&
        type->context != typeid(Au))
        agi_write_members(res, a, type->context, indent, depth);
    for (num i = 0; i < type->members.count; i++) {
        Au_t m = (Au_t)type->members.origin[i];
        if (m->member_type != AU_MEMBER_VAR)          continue;
        if (m->is_static)                             continue;
        if (m->access_type == interface_intern)       continue;
        if (!m->type)                                 continue;
        // raw pointers (ref f32 buffers etc) have no text form
        if (m->type->is_pointer ||
            (m->traits & AU_TRAIT_EXPLICIT_REF)) continue;
        Au v = Au_get_property(a, m->ident);
        if (!v) continue;
        agi_indent(res, indent);
        append(res, (cstr)m->ident);
        agi_write_entry(res, v, indent, depth);
    }
}

static none agi_write_block(string res, Au a, int indent, int depth) {
    if (instanceof(a, map)) {
        map ma = (map)a;
        pairs(ma, i) {
            agi_indent(res, indent);
            string k = instanceof(i->key, string) ? (string)i->key : cast(string, i->key);
            agi_write_key(res, k);
            agi_write_entry(res, i->value, indent, depth);
        }
        return;
    }
    agi_write_members(res, a, isa(a), indent, depth);
}

// generic object -> tab-indented .agi text via reflection (publics only)
// C-style format postfix (x.4f, n.05d, s.4s): the dot is the C precision
// dot, so spec is what follows it; integers widen to long long
AU_EXPORT string format_f64(f64 v, symbol spec) {
    char fmt[64], out[512];
    snprintf(fmt, sizeof(fmt), "%%.%s", spec);
    snprintf(out, sizeof(out), fmt, v);
    return string(out);
}

AU_EXPORT string format_i64(i64 v, symbol spec) {
    char fmt[64], out[512];
    size_t n = strlen(spec);
    char conv = n ? spec[n - 1] : 'd';
    if (conv == 'c')
        snprintf(fmt, sizeof(fmt), "%%.%.*sc", (int)(n - 1), spec);
    else
        snprintf(fmt, sizeof(fmt), "%%.%.*sll%c", (int)(n - 1), spec, conv);
    if (conv == 'c') snprintf(out, sizeof(out), fmt, (int)v);
    else             snprintf(out, sizeof(out), fmt, (long long)v);
    return string(out);
}

AU_EXPORT string format_cstr(cstr v, symbol spec) {
    char fmt[64], out[1024];
    snprintf(fmt, sizeof(fmt), "%%.%s", spec);
    snprintf(out, sizeof(out), fmt, v ? v : "");
    return string(out);
}

AU_EXPORT string string_agi(Au a) {
    string res = string(alloc, 1024);
    if (a) agi_write_block(res, a, 0, 0);
    return res;
}

static array parse_array_objects(cstr* s, Au_t element_type, ctx context) {
    cstr scan = *s;
    array res = array(64);

    for (;;) {
        if (scan[0] == ']') {
            scan = ws(&scan[1]);
            break;
        }
        cstr before = scan;
        Au a = parse_object(scan, element_type, null, &scan, context);
        if (!scan) {
            break;
        }
        push(res, a);
        scan = ws(scan);
        if (scan && scan[0] == ',') {
            scan = ws(&scan[1]);
            continue;
        }
    }
    *s = scan;
    return res;
}

static Au parse_array(cstr s, Au_t schema, Au_t meta_type, cstr* remainder, ctx context) { sequencer
    cstr scan = ws(s);
    verify(*scan == '[', "expected array '['");
    scan = ws(&scan[1]);
    Au res = null;
    if (schema == typeid(vector)) {
        // vec T member: parse elements as T (the member's meta), pack a vector
        Au_t elem = meta_type ? meta_type : typeid(Au);
        array arb = parse_array_objects(&scan, elem, context);
        res = (Au)vector_from(arb, elem);
    } else if (!schema || (schema == typeid(array) || schema->src == typeid(array))) {
        // schema-less arrays (unknown/discarded fields, generic JSON) must not
        // force map elements — a ["string", ...] array would fault in
        // construct_with("expected map"). null lets parse_object infer.
        Au_t element_type = meta_type ? meta_type : (schema ? schema->meta.a : null);
        res = (Au)parse_array_objects(&scan, element_type, context);
    } else if (schema->meta.a == typeid(i64)) { // should support all vector types of i64 (needs type bounds check with vmember_count)
        array arb = parse_array_objects(&scan, typeid(i64), context);
        int vcount = len(arb);
        res = alloc2(schema, typeid(i64), new_shape(vcount, 0), __FILE__, __LINE__, seq);
        int n = 0;
        each(arb, Au, a) {
            verify(isa(a) == typeid(i64), "expected i64");
            ((i64*)res)[n++] = *(i64*)a;
        }
    } else if (schema->meta.a == typeid(f32)) { // should support all vector types of f32 (needs type bounds check with vmember_count)
        array arb = parse_array_objects(&scan, typeid(f32), context);
        int vcount = len(arb);
        res = alloc(typeid(f32), vcount, null, null, null, __FILE__, __LINE__, seq);
        int n = 0;
        each(arb, Au, a) {
            Au_t a_type = isa(a);
            if (a_type == typeid(i64))      ((f32*)res)[n++] =  (float)*(i64*)a;
            else if (a_type == typeid(f32)) ((f32*)res)[n++] = *(float*)a;
            else if (a_type == typeid(f64)) ((f32*)res)[n++] =  (float)*(double*)a;
            else fault("unexpected type");
        }
    } else if (constructs_with(schema, typeid(array))) {
        // i forget where we use this!
        array arb = parse_array_objects(&scan, typeid(i64), context);
        res = construct_with(schema, (Au)arb, null);
    } else if (schema->src == typeid(vector)) {
        Au_t scalar_type = schema->meta.a;
        verify(scalar_type, "scalar type required when using vector (define a meta-type of vector with type)");
        
        array prelim = parse_array_objects(&scan, null, context);
        int count = len(prelim);
        // this should contain multiple arrays of scalar values; we want to convert each array to our 'scalar_type'
        // for instance, we may parse [[1,2,3,4,5...16],...] mat4x4's; we merely need to validate vmember_count and vmember_type and convert
        // if we have a vmember_count of 0 then we are dealing with a single primitive type
        vector vres = (vector)alloc(schema, 1, null, null, null, __FILE__, __LINE__, 0);
        vres->data_shape = new_shape(count, 0);
        Au_initialize((Au)vres);
        i8* data = (i8*)vres->origin;
        int index = 0;
        each (prelim, Au, o) {
            Au_t itype = isa(o);
            if (itype->traits & AU_TRAIT_PRIMITIVE) {
                /// parse Au here (which may require additional
                memcpy(&data[index], o, scalar_type->typesize);
                index += scalar_type->typesize;
            } else {
                fault("implement struct parsing");
            }
        }
        res = (Au)vres;
    } else {
        fault("unhandled vector type: %s", schema ? schema->ident : null);
    }
    if (remainder) *remainder = scan;
    return res;
}

static map ctx_checksums; // where context goes to live, lol.

static string extract_context(cstr src, cstr *endptr) {
    src = ws(src);
    const char *start = strstr(src, "ctx");
    if (!start) return NULL;

    const char *scan = start;
    while (*scan && *scan != '{') scan++;  // find first {
    if (*scan != '{') return NULL;
    scan++;  // past initial {

    int depth = 1;
    bool in_string = false;
    char string_delim = 0;

    while (*scan && depth > 0) {
        if (in_string) {
            if (*scan == '\\' && scan[1]) {
                scan += 2;
                continue;
            } else if (*scan == string_delim) {
                in_string = false;
                scan++;
                continue;
            }
        } else {
            if (*scan == '\'' || *scan == '"') {
                in_string = true;
                string_delim = *scan++;
                continue;
            } else if (*scan == '#' || strncmp(scan, "/*", 2) == 0) {
                scan = ws((cstr)scan);
                continue;
            } else if (*scan == '{') {
                depth++;
            } else if (*scan == '}') {
                depth--;
            }
        }
        scan++;
    }

    size_t len = scan - start;
    if (endptr) *endptr = (cstr)scan;
    return string(chars, (cstr)start, ref_length, len);
}

AU_EXPORT Au parse(Au_t schema, cstr s, ctx context) {
    if (context) {
        if (!ctx_checksums) ctx_checksums = hold(map(hsize, 32));
        string key = f(string, "%p", context);
        u64*   chk = (u64*)get(ctx_checksums, (Au)key);
        string ctx = extract_context(s, &s);
        u64 h = hash(ctx);
        if (!chk || *chk != h) {
            set(ctx_checksums, (Au)key, _u64(h));
            context->establishing = true;
            map ctx_update = (map)parse_object((cstr)ctx->chars, null, null, null, context);
            context->establishing = false;
        }
    }
    return parse_object(s, schema, null, null, context);
}

typedef struct thread_t {
    pthread_t       obj;
    mutex           lock;
    i32             index;
    bool            done;
    Au               w;
    Au               next;
    async           t;
    i32             jobs;
    bool            joined;         // a thread joins once
} thread_t;

static none async_runner(thread_t* thread) {
    async t = thread->t;

    // the first work always runs: a sync can clear next before we start
    lock(thread->lock);
    for (;;) {
        unlock(thread->lock);
        // work_fn is a lambda: self/captures ride its context
        lambda_call(t->work_fn, thread->w);
        // task boundary: drain THIS thread's auto-free pool (it is
        // __thread — nothing else ever collects a worker's temporaries)
        auto_free();
        lock(thread->lock);
        thread->done = true;
        cond_signal(thread->lock);
        cond_broadcast(t->global);
        while (thread->next == thread->w)
            cond_wait(thread->lock);
        if (!thread->next)
            break;
        thread->done = false;
        drop(thread->w);
        thread->w    = thread->next;
        thread->jobs++; // set something so sync can know
    }
    unlock(thread->lock);
    au_pool_end();
}

// work is a vec (or a legacy array while any remains)
static i32 async_work_count(async t) {
    if (!t->work) return 0;
    if (instanceof(t->work, vector)) return (i32)((vector)t->work)->count;
    return (i32)len(t->work);
}
static Au async_work_get(async t, int i) {
    if (instanceof(t->work, vector)) return ((Au*)((vector)t->work)->origin)[i];
    return ((array)t->work)->origin[i];
}

// every async with live workers, and every detached spawn, so an image
// about to unload can wait for the code it owns to stop running
#define AU_ASYNC_LIVE_MAX 256
static async           au_async_live[AU_ASYNC_LIVE_MAX];
static void*           au_spawn_live[AU_ASYNC_LIVE_MAX];
static pthread_mutex_t au_async_live_mx = PTHREAD_MUTEX_INITIALIZER;

static void au_async_live_add(async t) {
    pthread_mutex_lock(&au_async_live_mx);
    for (int i = 0; i < AU_ASYNC_LIVE_MAX; i++)
        if (!au_async_live[i]) { au_async_live[i] = t; break; }
    pthread_mutex_unlock(&au_async_live_mx);
}

static void au_async_live_remove(async t) {
    pthread_mutex_lock(&au_async_live_mx);
    for (int i = 0; i < AU_ASYNC_LIVE_MAX; i++)
        if (au_async_live[i] == t) { au_async_live[i] = null; break; }
    pthread_mutex_unlock(&au_async_live_mx);
}

static void au_spawn_live_add(void* fn) {
    pthread_mutex_lock(&au_async_live_mx);
    for (int i = 0; i < AU_ASYNC_LIVE_MAX; i++)
        if (!au_spawn_live[i]) { au_spawn_live[i] = fn; break; }
    pthread_mutex_unlock(&au_async_live_mx);
}

static void au_spawn_live_remove(void* fn) {
    pthread_mutex_lock(&au_async_live_mx);
    for (int i = 0; i < AU_ASYNC_LIVE_MAX; i++)
        if (au_spawn_live[i] == fn) { au_spawn_live[i] = null; break; }
    pthread_mutex_unlock(&au_async_live_mx);
}

#ifndef _WIN32
static bool au_in_image(void* fn, void* base) {
    Dl_info fi;
    return fn && dladdr(fn, &fi) && fi.dli_fbase == base;
}
#endif

// an image about to unload: a worker still inside it runs freed code the
// moment it returns, so join every task whose work lives there
AU_EXPORT int async_wait_image(void* addr_in_image) {
#ifdef _WIN32
    return 0;
#else
    Dl_info img;
    if (!addr_in_image || !dladdr(addr_in_image, &img)) return 0;
    async mine[AU_ASYNC_LIVE_MAX];
    int    n = 0;
    pthread_mutex_lock(&au_async_live_mx);
    for (int i = 0; i < AU_ASYNC_LIVE_MAX; i++) {
        async t = au_async_live[i];
        if (!t || !t->work_fn || !au_in_image((void*)t->work_fn->vfn, img.dli_fbase)) continue;
        mine[n++] = (async)hold(t);
    }
    pthread_mutex_unlock(&au_async_live_mx);
    for (int i = 0; i < n; i++) {
        sync(mine[i], null);
        drop(mine[i]);
    }
    // detached spawns cannot be joined: wait for them to leave the image
    for (int ms = 0; ms < 30000; ms += 2) {
        bool any = false;
        pthread_mutex_lock(&au_async_live_mx);
        for (int i = 0; i < AU_ASYNC_LIVE_MAX && !any; i++)
            if (au_spawn_live[i] && au_in_image(au_spawn_live[i], img.dli_fbase)) any = true;
        pthread_mutex_unlock(&au_async_live_mx);
        if (!any) break;
        usleep(2000);
    }
    return n;
#endif
}

AU_EXPORT none async_init(async t) {
    i32    n = async_work_count(t);
    verify(n > 0, "no work given, no threads needed");
    // work is a literal-Au member: own it by hand for the threads' life
    hold(t->work);
    // we can then have a worker modulo restriction
    // (1 by default to grab the next available work; 
    //  or say modulo of work length to use a pool)
    t->threads = (thread_t*)calloc(sizeof(thread_t), n);
    t->global = hold(mutex(cond, true));
    for (int i = 0; i < n; i++) {
        thread_t* thread = &t->threads[i];
        thread->index = i;
        thread->w     = async_work_get(t, i);
        thread->next  = thread->w;
        thread->t     = t;
        thread->lock  = hold(mutex(cond, true));
        lock(thread->lock);
        pthread_create(&thread->obj, null, (void*)async_runner, thread);
    }
    au_async_live_add(t);
    for (int i = 0; i < n; i++) {
        thread_t* thread = &t->threads[i];
        unlock(thread->lock);
    }
}

AU_EXPORT none async_dealloc(async t) {
    au_async_live_remove(t);
    sync(t, null);
    for (int i = 0, n = async_work_count(t); i < n; i++) {
        thread_t* thread = &t->threads[i];
        drop(thread->lock);
    }
    drop(t->work);
    drop(t->global);
}

typedef struct { callback fn; Au target; Au work; } au_spawn_t;
static void* au_spawn_runner(void* data) {
    au_spawn_t* s = (au_spawn_t*)data;
    void* fn = (void*)s->fn;
    s->fn(s->target, s->work);
    // thread exit: nothing else ever drains this __thread pool
    au_pool_end();
    free(s);
    au_spawn_live_remove(fn);
    return null;
}
AU_EXPORT void au_spawn(callback fn, Au target, Au work) {
    au_spawn_t* s = (au_spawn_t*)malloc(sizeof(au_spawn_t));
    s->fn     = fn;
    s->target = target;
    s->work   = work;
    pthread_t tid;
    au_spawn_live_add((void*)fn);
    pthread_create(&tid, null, au_spawn_runner, s);
    pthread_detach(tid);
}

AU_EXPORT Au async_sync(async t, Au w) {
    int n = async_work_count(t);
    Au result = null;

    if (w) {
        /// in this mode, wait for one to finish
        /// can we set a condition here or purely wait real fast?
        for (;;) {
            bool found = false;
            lock(t->global);
            for (int i = 0; i < n; i++) {
                thread_t* thread = &t->threads[i];
                lock(thread->lock);
                if (thread->done) {
                    result = copy(thread->w);
                    thread->next = w;
                    found = true;
                    cond_signal(thread->lock);
                    unlock(thread->lock);
                    break;
                }
                unlock(thread->lock);
            }
            if (found) {
                unlock(t->global);
                if (found)
                    break;
            }
            cond_wait(t->global);
        }
    } else {
        for (int i = 0; i < n; i++) {
            thread_t* thread = &t->threads[i];
            lock(thread->lock);
            thread->next = null;
            cond_signal(thread->lock); // wake a parked runner or join hangs
            unlock(thread->lock);
            if (!thread->joined) pthread_join(thread->obj, null);
            thread->joined = true;
        }
        // user can get thread->work for simple cases of sync
        // why return either array or individual work based on argument?
    }
    return result;
}

/*
struct inotify_event {
    int wd;           // THIS is the ID of the watch
    uint32_t mask;
    uint32_t cookie;
    uint32_t len;
    char name[];      // Optional file name (if watching a dir)
};
*/

#undef remove
#ifdef _WIN32
#include <io.h>
#endif

#ifndef __APPLE__
// recursively register an inotify watch on dir and every subdirectory under it.
// inotify is per-directory (not recursive), so we walk the tree once at start.
// hidden entries (dotfiles, .git) are skipped; depth is bounded like the indexer.
static void watch_add_tree(int fd, const char* dir, int depth) {
    if (depth > 8) return;
    inotify_add_watch(fd, dir,
        IN_MODIFY | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO);
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        // vendored dependency source; the indexer skips it for the same
        // reason and nothing under it is ours to react to
        if (strcmp(e->d_name, "checkout") == 0) continue;
        // build output and logs: the indexer skips them too
        if (strcmp(e->d_name, "install") == 0 ||
            strcmp(e->d_name, "platform") == 0 ||
            strcmp(e->d_name, "build") == 0 ||
            strcmp(e->d_name, "packages") == 0) continue;
        char p[4096];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode))
            watch_add_tree(fd, p, depth + 1);
    }
    closedir(d);
}

// thread body: poll inotify for any change under res. on the first event of a
// batch, fire the callback (target = argument, work = null) so the listener can
// mark its index stale. heavy work stays on the listener's own thread.
// no hold/drop here — Au refs are non-atomic, so the object is kept alive by
// pause()/dealloc joining this thread before any free.
// each running watch's wake pipe: pause writes one byte and the runner,
// blocked in poll(), returns at once. a small table keyed by the watch keeps
// the type's layout unchanged
#ifndef _WIN32
#include <poll.h>
#endif
#define AU_WATCH_MAX 256
static struct { watch w; int rd, wr; } au_watch_wake[AU_WATCH_MAX];
static pthread_mutex_t au_watch_wake_mx = PTHREAD_MUTEX_INITIALIZER;

static int au_watch_wake_add(watch a) {
    int p[2];
    if (pipe(p) != 0) return -1;
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    pthread_mutex_lock(&au_watch_wake_mx);
    for (int i = 0; i < AU_WATCH_MAX; i++)
        if (!au_watch_wake[i].w) {
            au_watch_wake[i].w  = a;
            au_watch_wake[i].rd = p[0];
            au_watch_wake[i].wr = p[1];
            pthread_mutex_unlock(&au_watch_wake_mx);
            return p[0];
        }
    pthread_mutex_unlock(&au_watch_wake_mx);
    close(p[0]); close(p[1]);
    return -1;
}

static void au_watch_wake_signal(watch a) {
    pthread_mutex_lock(&au_watch_wake_mx);
    for (int i = 0; i < AU_WATCH_MAX; i++)
        if (au_watch_wake[i].w == a) { char c = 1; (void)!au_write(au_watch_wake[i].wr, &c, 1); break; }
    pthread_mutex_unlock(&au_watch_wake_mx);
}

static void au_watch_wake_remove(watch a) {
    pthread_mutex_lock(&au_watch_wake_mx);
    for (int i = 0; i < AU_WATCH_MAX; i++)
        if (au_watch_wake[i].w == a) {
            close(au_watch_wake[i].rd); close(au_watch_wake[i].wr);
            au_watch_wake[i].w = null;
            break;
        }
    pthread_mutex_unlock(&au_watch_wake_mx);
}

// thread body: block in poll() on the inotify descriptor and the wake pipe.
// nothing runs until the kernel reports a change or pause() wakes it, so an
// idle app spends no time here. a change calls the callback once per batch
// (the queue is drained first); the listener does the heavy work itself.
// no hold/drop here: pause()/dealloc join this thread before any free.
static void* watch_runner(void* arg) {
    watch a  = (watch)arg;
    int   fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) return null;
    a->fd = fd;
    if (a->res) watch_add_tree(fd, a->res->chars, 0);
    int   wk = au_watch_wake_add(a);

    char buf[8192]
        __attribute__((aligned(__alignof__(struct inotify_event))));

    while (a->running) {
        struct pollfd pf[2] = { { fd, POLLIN, 0 }, { wk, POLLIN, 0 } };
        int r = poll(pf, (wk >= 0) ? 2 : 1, (wk >= 0) ? -1 : 1000);
        if (r < 0) { if (errno == EINTR) continue; break; }
        if (!a->running) break;
        if (r > 0 && (pf[0].revents & POLLIN)) {
            bool any = false;
            while (au_read(fd, buf, sizeof(buf)) > 0) any = true; // drain the batch
            // callback is a lambda: captures ride its context
            if (any && a->running && a->callback)
                lambda_call(a->callback, null);
        }
    }

    au_watch_wake_remove(a);
    close(fd);
    a->fd = -1;
    return null;
}
#endif

#ifdef __APPLE__
// macOS: FSEvents. the kernel pushes changes to a stream, so an idle app
// does no work at all (no polling thread). the CoreServices and
// CoreFoundation calls are resolved at runtime with dlopen: no framework
// headers here (their names collide with Au's), no link flag in Au.g.
// the stream lives in a->tid; callbacks arrive on a private dispatch queue,
// as the linux runner's do on its thread.
#include <dlfcn.h>
#include <dispatch/dispatch.h>
typedef struct { long version; void* info; void* retain; void* release; void* describe; } au_fse_ctx;
typedef void (*au_fse_cb)(const void*, void*, size_t, void*, const uint32_t*, const uint64_t*);
static struct {
    bool   tried, ok;
    void*  (*fs_str)(void*, const char*, uint32_t);
    void*  (*fs_arr)(void*, const void**, long, const void*);
    void   (*fs_rel)(const void*);
    const void* fs_cbs;
    void*  (*fs_new)(void*, au_fse_cb, au_fse_ctx*, void*, uint64_t, double, uint32_t);
    void   (*fs_queue)(void*, dispatch_queue_t);
    unsigned char (*fs_go)(void*);
    void   (*fs_halt)(void*);
    void   (*fs_inval)(void*);
    void   (*fs_free)(void*);
} au_fse;

static bool au_fse_load(void) {
    if (au_fse.tried) return au_fse.ok;
    au_fse.tried = true;
    void* cf = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_LAZY);
    void* cs = dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_LAZY);
    if (!cf || !cs) return false;
    au_fse.fs_str     = dlsym(cf, "CFStringCreateWithCString");
    au_fse.fs_arr     = dlsym(cf, "CFArrayCreate");
    au_fse.fs_rel        = dlsym(cf, "CFRelease");
    au_fse.fs_cbs  = dlsym(cf, "kCFTypeArrayCallBacks");
    au_fse.fs_new         = dlsym(cs, "FSEventStreamCreate");
    au_fse.fs_queue      = dlsym(cs, "FSEventStreamSetDispatchQueue");
    au_fse.fs_go          = dlsym(cs, "FSEventStreamStart");
    au_fse.fs_halt           = dlsym(cs, "FSEventStreamStop");
    au_fse.fs_inval     = dlsym(cs, "FSEventStreamInvalidate");
    au_fse.fs_free = dlsym(cs, "FSEventStreamRelease");
    au_fse.ok = au_fse.fs_str && au_fse.fs_arr && au_fse.fs_rel &&
        au_fse.fs_cbs && au_fse.fs_new && au_fse.fs_queue &&
        au_fse.fs_go && au_fse.fs_halt && au_fse.fs_inval && au_fse.fs_free;
    return au_fse.ok;
}

static dispatch_queue_t au_fse_queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("au.watch", DISPATCH_QUEUE_SERIAL); });
    return q;
}

static void au_fse_event(const void* stream, void* info, size_t n,
        void* paths, const uint32_t* flags, const uint64_t* ids) {
    watch a = (watch)info;
    if (!a || !a->running || !a->callback || n == 0) return;
    // git's own bookkeeping (.git/index, locks, objects) changes on every
    // status or diff; reporting it would loop a listener that runs git.
    // a ref or HEAD move is a real change (a commit, a checkout) and stays
    char** ps = (char**)paths;
    bool   real = false;
    for (size_t i = 0; i < n && !real; i++) {
        const char* p = ps[i];
        const char* g = p ? strstr(p, "/.git/") : null;
        if (!g) { real = true; break; }
        if (strstr(g, "/.git/refs/") == g || strcmp(g, "/.git/HEAD") == 0) real = true;
    }
    // one batch, one call: the listener marks its state stale and does the
    // heavy work on its own thread, as on linux
    if (real) lambda_call(a->callback, null);
}
#endif

// every running watch, so an unloading image can stop the ones whose
// callback lives inside it (its code goes away; the stream does not)
#define AU_WATCH_LIVE_MAX 256
static watch           au_watch_live[AU_WATCH_LIVE_MAX];
static pthread_mutex_t au_watch_live_mx = PTHREAD_MUTEX_INITIALIZER;

static void au_watch_live_add(watch a) {
    pthread_mutex_lock(&au_watch_live_mx);
    for (int i = 0; i < AU_WATCH_LIVE_MAX; i++)
        if (!au_watch_live[i]) { au_watch_live[i] = a; break; }
    pthread_mutex_unlock(&au_watch_live_mx);
}

static void au_watch_live_remove(watch a) {
    pthread_mutex_lock(&au_watch_live_mx);
    for (int i = 0; i < AU_WATCH_LIVE_MAX; i++)
        if (au_watch_live[i] == a) { au_watch_live[i] = null; break; }
    pthread_mutex_unlock(&au_watch_live_mx);
}

// an image about to unload: a watch still running would call freed code on
// its next event, so stop every watch whose callback is inside it
AU_EXPORT int watch_pause_image(void* addr_in_image) {
#ifdef _WIN32
    return 0;
#else
    Dl_info img;
    if (!addr_in_image || !dladdr(addr_in_image, &img)) return 0;
    watch mine[AU_WATCH_LIVE_MAX];
    int   n = 0;
    pthread_mutex_lock(&au_watch_live_mx);
    for (int i = 0; i < AU_WATCH_LIVE_MAX; i++) {
        watch w = au_watch_live[i];
        Dl_info ci;
        if (!w || !w->running || !w->callback || !w->callback->vfn) continue;
        if (!dladdr((void*)w->callback->vfn, &ci) || ci.dli_fbase != img.dli_fbase) continue;
        mine[n++] = w;
    }
    pthread_mutex_unlock(&au_watch_live_mx);
    for (int i = 0; i < n; i++) pause(mine[i]);   // drains the queue too
    return n;
#endif
}

AU_EXPORT none watch_init(watch a) {
    a->fd      = -1;
    a->running = false;
}

AU_EXPORT none watch_dealloc(watch a) {
    pause(a);
}

AU_EXPORT none watch_pause(watch a) {
    au_watch_live_remove(a);
#ifdef __APPLE__
    if (!a->running) return;
    a->running = false;
    void* st = (void*)(uintptr_t)a->tid;
    a->tid = 0;
    if (st && au_fse.ok) {
        // stop, then drain the queue so no callback is still reading `a`
        // when this returns (pause runs before any free)
        au_fse.fs_halt(st);
        au_fse.fs_inval(st);
        dispatch_sync(au_fse_queue(), ^{});
        au_fse.fs_free(st);
    }
#else
    if (!a->running) return;
    a->running = false;       // runner observes this and exits its loop
    au_watch_wake_signal(a);  // and poll() returns now, not on some event
    if (a->tid) {
        pthread_join((pthread_t)a->tid, null); // wait so it stops touching us
        a->tid = 0;
    }
#endif
}

AU_EXPORT none watch_start(watch a) {
#ifdef __APPLE__
    if (a->running || !a->res || !au_fse_load()) return;
    void* ps  = au_fse.fs_str(null, a->res->chars, 0x08000100);   // UTF-8
    if (!ps) return;
    const void* one[1] = { ps };
    void* arr = au_fse.fs_arr(null, one, 1, au_fse.fs_cbs);
    au_fse.fs_rel(ps);
    if (!arr) return;
    au_fse_ctx ctx = { 0, a, null, null, null };
    // since now; 0.3s latency coalesces a burst (a build, a checkout) into
    // one call; file-level events so a change deep in a tree is reported
    void* st = au_fse.fs_new(null, au_fse_event, &ctx, arr,
        0xFFFFFFFFFFFFFFFFull, 0.3, 0x10);
    au_fse.fs_rel(arr);
    if (!st) return;
    a->running = true;
    au_fse.fs_queue(st, au_fse_queue());
    if (!au_fse.fs_go(st)) {
        a->running = false;
        au_fse.fs_inval(st);
        au_fse.fs_free(st);
        return;
    }
    a->tid = (i64)(uintptr_t)st;
    au_watch_live_add(a);
#else
    if (a->running || !a->res) return;
    a->running = true;
    pthread_t tid;
    if (pthread_create(&tid, null, watch_runner, a) != 0) {
        a->running = false;
        return;
    }
    a->tid = (i64)tid; // joined in pause()/dealloc; object outlives the thread
    au_watch_live_add(a);
#endif
}

AU_EXPORT bool is_alphabetic(char ch) {
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))
        return true;
    return false;
}


AU_EXPORT Au subs_invoke(subs a, Au arg) {
    each (a->entries, subscriber, sub) {
        sub->method(sub->target, arg);
    }
    return null;
}

AU_EXPORT none subs_add(subs a, Au target, callback fn) {
    subscriber sub = subscriber(target, target, method, fn);
    push(a->entries, (Au)sub);
}

#undef cast
// generic casting function
AU_EXPORT Au typecast(Au_t type, Au a) {
    if (Au_instance_of(a, type)) return (Au)a;
    Au_t au = isa(a);
    Au_t m = Au_member_type(au, AU_MEMBER_CAST, type, true);
    if (m) {
        Au(*fcast)(Au) = (void*)m->value;
        return fcast(a);
    }
    return null;
}

// ----------------------------------------
AU_EXPORT i64 shape_flat_index(shape data_shape, shape index_shape) {
    i64 flat = 0;
    i64 stride = 1;
    for (int d = data_shape->count - 1; d >= 0; d--) {
        flat += index_shape->data[d] * stride;
        stride *= data_shape->data[d];
    }
    return flat;
}

AU_EXPORT none shape_dealloc(shape a) {
    if (!a->is_global)
        free(a->data);
}

AU_EXPORT none shape_push(shape a, i64 i) {
    i64* prev = a->data;
    a->data = calloc(sizeof(i64), (a->count + 2));
    memcpy(a->data, prev, a->count * sizeof(i64));
    a->data[a->count++] = i;
    a->data[a->count]   = 0;
    if (!a->is_global)
        free(prev);
    a->is_global = false;
}

AU_EXPORT shape shape_with_i64(shape a, i64 i) {
    a->data         = &head(a)->count; // head wont mind if we redefine its count field for only shape.
    a->data[0]      = i;
    a->count        = 1;
    a->is_global    = true;
    return a;
}

// inverse of shape_cast_string ("32x32x1", also plain "5")
AU_EXPORT shape shape_with_string(shape a, string s) {
    a->data  = (i64*)calloc(sizeof(i64), 17);
    a->count = 0;
    cstr p = (cstr)s->chars;
    while (p && *p && a->count < 16) {
        char* e = null;
        i64   d = strtoll(p, &e, 10);
        if (e == p) break;
        a->data[a->count++] = d;
        p = (*e == 'x') ? e + 1 : null;
    }
    return a;
}

AU_EXPORT none shape_init(shape a) {
    if (!a->is_global) {
        i64 sz = a->count ? a->count : 16;
        i64* cp = calloc(sizeof(i64), (sz + 1));
        if (a->data)
            memcpy(cp, a->data, sizeof(i64) * a->count);
        else
            memset(cp, 0, sizeof(i64) * sz);
        cp[a->count] = 0;
        a->data = cp;
    }
}


// ----------------------------------------
AU_EXPORT token token_with_cstr(token a, cstr s) {
    a->chars = s;
    a->count   = strlen(s);
    return a;
}

AU_EXPORT token token_copy(token a) {
    return token(chars, a->chars, line, a->line, column, a->column);
}

AU_EXPORT Au token_get_literal(token a, Au_t of_type) {
    if (!a) return null;
    if (a && a->literal && (!of_type || inherits(isa(a->literal), of_type))) {
        return a->literal;
    } else if (of_type == typeid(i64) && inherits(isa(a->literal), typeid(shape))) {
        shape vshape = (shape)a->literal;
        Au res = _i64(vshape->data[0]);
        return res;
    }
    return null;
}


AU_EXPORT string read_string(cstr cs, bool is_const) {
    int ln = strlen(cs) + 1;
    string res = is_const ? (string)const_string(alloc, ln) : string(alloc, ln);
    char*   cur = cs;
    while (*cur) {
        int inc = 1;
        if (cur[0] == '\\') {
            symbol app = null;
            switch (cur[1]) {
                case 'n':  app = "\n"; break;
                case 't':  app = "\t"; break;
                case 'r':  app = "\r"; break;
                case '\\': app = "\\"; break;
                case '\'': app = "\'"; break;
                case '\"': app = "\""; break;
                case '\f': app = "\f"; break;
                case '\v': app = "\v"; break;
                case '\a': app = "\a"; break;
                default:   app = "?";  break;
            }
            inc = 2;
            append(res, (cstr)app);
        } else {
            char app[2] = { cur[0], 0 };
            append(res, (cstr)app);
        }
        cur += inc;
    }
    return res;
}


AU_EXPORT Au read_numeric(token a) {
    cstr cs = (cstr)a->chars;
    if (cs[0] == '.' && a->count == 1) return null;

    if (strcmp(cs, "true") == 0) {
        bool v = true;
        return primitive(typeid(bool), &v);
    }
    if (strcmp(cs, "false") == 0) {
        bool v = false;
        return primitive(typeid(bool), &v);
    }
    bool is_base16 = cs[0] == '0' && cs[1] == 'x'; //0xff_ff_ff_ff_ff_ff_ff_ffull
    i32  is_unsigned = 0;
    i32  is_long     = 0;
    i64  ln          = strlen(cs);
    i32  suffix      = 0;

    for (int i = 0; i < 2; i++) {
        int ii = ln - 1 - suffix;
        if (ii >= 0 && tolower(cs[ii]) == 'l') {
            is_long++;
            suffix++;
        }
    }

    int ii = ln - 1 - suffix;
    if (ii >= 0 && tolower(cs[ii]) == 'u') {
        is_unsigned++;
        suffix++;
    }

    if (is_long == 0)
        for (int i = 0; i < 2; i++) {
            int ii = ln - 1 - suffix;
            if (ii >= 0 && tolower(cs[ii]) == 'l') {
                is_long++;
                suffix++;
            }
        }
    
    bool has_dot = strstr(cs, ".") != 0;
    i64  val = 0;
    i32 digits = 0;
    bool is_base10 = false;

    if (is_base16) {
        // not supporting the float format at the moment, like rust
        if (ln <= 2 || ln > 28) return null;

        i32 nlen = 0;
        
        for (int i = 0; i < ln - suffix; i++) {
            i32 v = tolower(cs[i]);
            if (v == '_') continue;
            if (!((v >= 'a' && v <= 'f') || (v >= '0' && v <= '9')))
                return null;
            i32 n = (v >= 'a' && v <= 'f') ? (v - 'a' + 10) : (v - '0');
            val = (val << 4) | (n & 0xF);
            digits++;
        }
    } else if (!has_dot) {
        is_base10 = true;
        bool is_digit = cs[0] >= '0' && cs[0] <= '9';
        if (!is_digit && !has_dot)
            return null;
        char* e = null;
        val = is_unsigned ? strtoull(cs, &e, 10) : strtoll(cs, &e, 10);
        digits = (sz)e - (sz)cs - (sz)(cs[0] == '-');
    } else {
        char* e = null;
        f64 v = strtod(cs, &e);
        return primitive(typeid(f64), &v);
    }

    if (is_unsigned) {
        if (is_long == 0) {
            return (!a->cmode || (!is_base10 && digits > 8) || (val > 0xffffffff)) ?
                _u64((i64)val) : _u32((i32)val);
        } else if (is_long == 1) {
            return _u32((u32)val);
        } else if (is_long == 2) {
            return _u64((u64)val);
        }
    } else {
        if (is_long == 0) {
            return (!a->cmode || (!is_base10 && digits > 8) || (val > 0xffffffff)) ?
                _i64((i64)val) : _i32((i32)val);
        } else if (is_long == 1) {
            return _i32((i32)val);
        } else if (is_long == 2) {
            return _i64((i64)val);
        }
    }
    return null;
}

static Au             parser_target;
static callback_extra parser_ident;

AU_EXPORT void tokens_init(tokens a) {
    // lets not allow switching of parser functions for the time being
    verify (!parser_ident || a->parser == parser_ident,
        "invalid parser state");
    
    if (!parser_ident) {
         parser_ident = a->parser;
    }
    // the target will change in order, 
    // however its registration will be updated with an init
    // before ctr is ever called; with those, they are within the scope of the user
    parser_target = (Au)a->target;
    parser_ident(a->target, a->input, (Au)a);
}

// constructors have ability to return whatever data they want, and
// when doing so, the buffer is kept around for the next user (max of +1)
AU_EXPORT tokens tokens_with_cstr(tokens a, cstr cs) {
    a->parser = parser_ident;
    a->target = (Au)parser_target;
    a->input  = (Au)string(cs);
    return a;
}

AU_EXPORT string tokens_cast_string(tokens a) {
    string result = string(alloc, 1024);
    int n    = len(a);
    int line = 0;
    for (int i = 0; i < n; i++) {
        token t = (token)a->origin[i];
        if (i == 0) {
            line = t->line;
            for (int j = 0; j < t->indent; j++)
                append(result, " ");
        } else if (t->line > line) {
            while (line < t->line) {
                append(result, "\n");
                line++;
            }
            for (int j = 0; j < t->indent; j++)
                append(result, " ");
        } else {
            append(result, " ");
        }
        append(result, t->chars);
    }
    return result;
}

AU_EXPORT void token_init(token a) {
    cstr prev = a->chars;
    sz length = a->count ? a->count : strlen(prev);
    a->chars  = (cstr)calloc((a->alloc ? a->alloc : length) + 1, 1);
    a->count    = length;

    memcpy(a->chars, prev, length);
    if (!a->literal) {
        if (a->chars[0] == '\"' || a->chars[0] == '\'') {
            string crop = string(chars, &a->chars[1], ref_length, length - 2);
            a->literal = (Au)read_string(crop->chars, a->chars[0] == '\"');
        } else
            a->literal = read_numeric(a);
    }
}

AU_EXPORT string token_location(token a) {
    string f = form(string, "%o:%i:%i", a->source, a->line, a->column);
    return f;
}

AU_EXPORT Au_t token_get_type(token a) {
    return a->literal ? isa(a->literal) : null;
}

AU_EXPORT Au_t token_is_bool(token a) {
    string t = (string)a;
    return (cmp(t, "true") || cmp(t, "false")) ?
        (Au_t)typeid(bool) : null;
}

AU_EXPORT array read_arg_br(array tokens, int start, int* next_read, cstr open, cstr close) {
    int   level = 0;
    int   ln    = len(tokens);
    bool  count = ln - start;
    array res   = array(alloc, 32);
    int   next_level = 0;

    for (int i = start; i < ln; i++) {
        next_level = level;
        token t = (token)get(tokens, i);

        if (eq(t, open))
            next_level = level + 1;
        else if (eq(t, close) && level > 0)
            next_level = level - 1;

        if ((eq(t, ",") || eq(t, close)) && level == 0) {
            *next_read = i;
            return res;
        }

        push(res, (Au)t);
        level = next_level;
    }
    return count > 0 ? null : res;
}

AU_EXPORT array read_arg(array tokens, int start, int* next_read) {
    return read_arg_br(tokens, start, next_read, "(", ")");
}


AU_EXPORT none fdata_init(fdata f) {
    verify(!(f->read && f->write), "cannot open for both read and write");
    cstr src = (cstr)(f->src ? f->src->chars : null);
    if (!f->id && (f->read || f->write)) {
        verify (src || f->write, "can only create temporary files for write");

        if (!src) {
            i64    h      = 0;
            bool   exists = false;
            string r      = null;
            path   p      = null;
            do {
                h   = (i64)rand() << 32 | (i64)rand();
                r   = f(string, "/tmp/f%p", (none*)h);
                src = (cstr)r->chars;
                p   = path(r);
            } while (exists(p));
        }
        f->id = fopen(src, f->read ? "rb" : "wb");
        if (!f->src)
             f->src = path(src);
    }
}

AU_EXPORT bool fdata_cast_bool(fdata f) {
    return f->id != null;
}


AU_EXPORT bool fdata_seek(fdata f, i64 value, bool from_end) {
    fseek(f->id, value, from_end ? SEEK_END : SEEK_SET);
    return true;
}

AU_EXPORT string fdata_gets(fdata f) {
    char buf[2048];
    if (fgets(buf, 2048, f->id) > 0)
        return string(buf);
    return null;
}

AU_EXPORT bool fdata_file_write(fdata f, Au o) {
    Au_t type = isa(o);
    if (type == typeid(string)) {
        u16 nbytes    = ((string)o)->count;
        u16 le_nbytes = htole16(nbytes);
        fwrite(&le_nbytes, 2, 1, f->id);
        f->fsize += (num)nbytes;
        return fwrite(((string)o)->chars, 1, nbytes, f->id) == nbytes;
    }
    sz size = isa(o)->typesize;
    f->fsize += (num)size;
    verify(type->traits & AU_TRAIT_PRIMITIVE, "not a primitive type");
    return fwrite(o, size, 1, f->id) == 1;
}

// its very french -- ffin should certainly be standard C
AU_EXPORT bool fdata_fin(fdata f) {
    long cur = ftell(f->id);
    if (cur < 0) return true;
    long end;
    long saved = cur;

    if (fseek(f->id, 0, SEEK_END) != 0)
        return true;

    end = ftell(f->id);
    fseek(f->id, saved, SEEK_SET);
    return cur >= end;
}

AU_EXPORT Au fdata_file_read(fdata f, Au_t type) {
    if (fin(f)) return null;
    if (type == typeid(string)) {
        char bytes[65536];
        u16  nbytes;
        if (f->text_mode) {
            verify(fgets(bytes, sizeof(bytes), f->id), "could not read text");
            return (Au)string(bytes); 
        }
        verify(fread(&nbytes, 2, 1, f->id) == 1, "failed to read byte count");
        nbytes = le16toh(nbytes);
        f->location += nbytes;
        verify(nbytes < 1024, "overflow");
        verify(fread(bytes, 1, nbytes, f->id) == nbytes, "read fail");
        bytes[nbytes] = 0;
        return (Au)string(bytes); 
    }
    Au o = alloc(type, 1, null, null, null, __FILE__, __LINE__, 0);
    sz size = isa(o)->typesize;
    f->location += size;
    verify(type->traits & AU_TRAIT_PRIMITIVE, "not a primitive type");
    bool success = fread(o, size, 1, f->id) == 1;
    return success ? o : null;
}

AU_EXPORT none fdata_file_close(fdata f) {
    if (f->id) {
        fclose(f->id);
        f->id = null;
    }
}

AU_EXPORT none fdata_dealloc(fdata f) {
    file_close(f);
}

AU_EXPORT i64 fdata_total_bytes(fdata a) {
    FILE* f = fopen(a->src->chars, "rb");
    fseek(f, 0, SEEK_END);
    sz flen = ftell(f);
    fseek(f, 0, SEEK_SET);
    fclose(f);
    return (i64)flen;
}

AU_EXPORT u64 fdata_hash(fdata a) {
    const int sz = 2048;
    char buf[2048];
    u64 h = OFFSET_BASIS;

    //a->id = fopen(a->src->chars, "rb");
    //if (!a->handle)
    //    return 0;
    
    while (true) {
        int count = fread(buf, 1, sizeof(buf), a->id);
        if (count == 0)
            break;
        h = (u64)fnv1a_hash(buf, count, h);
    }
    //fclose(a->id);
    //a->id = null;
    return h;
}

/*

Au_t_f
*/

AU_EXPORT i32 app_run(app a) {
    return 0;
}

AU_EXPORT void live_app_run(live_app a)     { }
AU_EXPORT bool live_app_frame(live_app a)   { return false; }
AU_EXPORT void live_app_destroy(live_app a) { }

AU_EXPORT Au coverage_run(coverage a) {
    return null;
}

AU_EXPORT none app_init(app a) {
    puts("app init\n");
}


typedef struct _cov_module {
    uint64_t*  probes;
    uint32_t   probe_count;
    uint64_t*  timings;
    uint32_t   func_count;
    char**     func_names;
    uint32_t*  lines;        // file, first line, last line, column
    char**     files;
    uint32_t   file_count;
    struct _cov_module* next;
} cov_module;

static cov_module* __cov_modules = NULL;


AU_EXPORT void __coverage_report(void);
static void __coverage_sigint(int sig) {
    __coverage_report();
    au_leak_report();
    // a phone forwards stderr to logcat over a pipe thread: let it drain
    fflush(stderr);
    usleep(300000);
    signal(sig, SIG_DFL);
    raise(sig);
}
void __coverage_register(uint64_t* probes, uint32_t probe_count,
                         uint64_t* timings, uint32_t func_count,
                         char** func_names) {
    cov_module* m = calloc(1, sizeof(cov_module));
    m->probes      = probes;
    m->probe_count = probe_count;
    m->timings     = timings;
    m->func_count  = func_count;
    m->func_names  = func_names;
    m->next        = __cov_modules;
    __cov_modules  = m;
    // print the timing/coverage report on normal exit AND on ctrl-C (the app is a
    // GUI loop, so SIGINT is the usual way out). registered once, only when a module
    // actually has timing/coverage data.
    static int hooked = 0;
    if (!hooked) {
        hooked = 1;
        atexit(__coverage_report);
        signal(SIGINT, __coverage_sigint);
        // orbiter's stop is a SIGTERM
        signal(SIGTERM, __coverage_sigint);
    }
}

// the probe map arrives after the counters it describes
AU_EXPORT void __coverage_lines(uint64_t* probes, uint32_t* lines, uint32_t count,
                                char** files, uint32_t file_count) {
    for (cov_module* m = __cov_modules; m; m = m->next) {
        if (m->probes != probes) continue;
        m->lines       = lines;
        m->probe_count = count;
        m->files       = files;
        m->file_count  = file_count;
    }
}

static bool cov_line_blank(const char* s, const char* e) {
    while (s < e && (*s == ' ' || *s == '\t' || *s == '\r')) s++;
    return s == e || *s == '#';
}

// one lcov record per source file, to SILVER_COVERAGE_LCOV
static void cov_write_lcov(void) {
    const char* out = getenv("SILVER_COVERAGE_LCOV");
    if (!out || !*out) return;
    FILE* f = fopen(out, "w");
    if (!f) return;
    fprintf(f, "TN:\n");
    for (cov_module* m = __cov_modules; m; m = m->next) {
        if (!m->lines || !m->files) continue;
        for (uint32_t fi = 0; fi < m->file_count; fi++) {
            const char* src = m->files[fi];
            if (!src || !*src) continue;
            FILE* sf = fopen(src, "rb");
            if (!sf) continue;
            fseek(sf, 0, SEEK_END);
            long n = ftell(sf);
            fseek(sf, 0, SEEK_SET);
            char* text = malloc(n + 1);
            n = (long)fread(text, 1, n, sf);
            fclose(sf);
            text[n] = 0;
            uint32_t nlines = 1;
            for (long i = 0; i < n; i++) if (text[i] == '\n') nlines++;
            const char** starts = calloc(nlines + 2, sizeof(char*));
            uint32_t li = 1;
            starts[1] = text;
            for (long i = 0; i < n; i++) if (text[i] == '\n') starts[++li] = text + i + 1;
            starts[nlines + 1] = text + n + 1;
            // a line takes the count of the smallest block holding it
            uint64_t* hits = calloc(nlines + 1, sizeof(uint64_t));
            uint32_t* span = calloc(nlines + 1, sizeof(uint32_t));
            uint64_t* outer = calloc(nlines + 1, sizeof(uint64_t));
            uint32_t* ospan = calloc(nlines + 1, sizeof(uint32_t));
            uint8_t*  mid   = calloc(nlines + 1, 1);
            for (uint32_t p = 0; p < m->probe_count; p++) {
                uint32_t* e = m->lines + p * 4;
                if (e[0] != fi || !e[1]) continue;
                uint32_t len = e[2] - e[1] + 1;
                for (uint32_t l = e[1]; l <= e[2] && l <= nlines; l++) {
                    if (!span[l] || len <= span[l]) {
                        outer[l] = hits[l]; ospan[l] = span[l];
                        span[l]  = len;     hits[l]  = m->probes[p];
                        // a block starting past the indent shares the line
                        if (l == e[1] && e[1] <= nlines) {
                            uint32_t ind = 0;
                            while (starts[l] + ind < starts[l + 1] - 1 &&
                                   (starts[l][ind] == ' ' || starts[l][ind] == '\t')) ind++;
                            mid[l] = e[3] > ind;
                        } else mid[l] = 0;
                    } else if (!ospan[l] || len < ospan[l]) {
                        outer[l] = m->probes[p]; ospan[l] = len;
                    }
                }
            }
            // an inline body's line ran if its statement ran
            for (uint32_t l = 1; l <= nlines; l++)
                if (mid[l] && ospan[l] && outer[l] > hits[l]) hits[l] = outer[l];
            fprintf(f, "SF:%s\n", src);
            uint32_t lf = 0, lh = 0;
            for (uint32_t l = 1; l <= nlines; l++) {
                if (!span[l] || cov_line_blank(starts[l], starts[l + 1] - 1)) continue;
                fprintf(f, "DA:%u,%llu\n", l, (unsigned long long)hits[l]);
                lf++;
                if (hits[l]) lh++;
            }
            fprintf(f, "LF:%u\nLH:%u\nend_of_record\n", lf, lh);
            free(hits); free(span); free(outer); free(ospan); free(mid); free(starts); free(text);
        }
    }
    fclose(f);
}

AU_EXPORT void __coverage_report(void) {
    if (!__cov_modules) return;
    cov_write_lcov();
    uint32_t total_probes = 0, total_covered = 0;
    for (cov_module* m = __cov_modules; m; m = m->next) {
        for (uint32_t i = 0; i < m->probe_count; i++) {
            total_probes++;
            if (m->probes[i] > 0) total_covered++;
        }
    }
    float pct = total_probes > 0 ? (100.0f * total_covered / total_probes) : 100.0f;
    fprintf(stderr, "\n══════════════════════════════════════\n");
    fprintf(stderr, "  COVERAGE: %u/%u blocks (%.1f%%)\n",
            total_covered, total_probes, pct);
    
    // timing across all modules
    bool has_timing = false;
    for (cov_module* m = __cov_modules; m; m = m->next)
        if (m->timings && m->func_count > 0) { has_timing = true; break; }
    
    if (has_timing) {
        fprintf(stderr, "──────────────────────────────────────\n");
        fprintf(stderr, "  TIMING (top functions):\n");
        for (int shown = 0; shown < 40; shown++) {
            uint64_t max_ns = 0;
            cov_module* max_mod = NULL;
            uint32_t max_id = 0;
            for (cov_module* m = __cov_modules; m; m = m->next) {
                if (!m->timings) continue;
                for (uint32_t i = 0; i < m->func_count; i++) {
                    if (m->timings[i] > max_ns) {
                        max_ns = m->timings[i];
                        max_mod = m;
                        max_id = i;
                    }
                }
            }
            if (max_ns == 0) break;
            double ms = max_ns / 1000000.0;
            char* name = (max_mod->func_names && max_mod->func_names[max_id])
                ? max_mod->func_names[max_id] : "?";
            fprintf(stderr, "    %-22s %.3f ms\n", name, ms);
            max_mod->timings[max_id] = 0;
        }
    }
    fprintf(stderr, "══════════════════════════════════════\n\n");
}

__int64_t _epoch_millis();

__int64_t _epoch_millis() {
#ifdef _WIN32
    // _timeval_ is posix.h's own: windows has no public timeval that
    // does not collide with winsock's unguarded one
    struct _timeval_ tv;
#else
    struct timeval tv;
#endif
    gettimeofday(&tv, 0L);
    return (__int64_t)(tv.tv_sec) * 1000 + (__int64_t)(tv.tv_usec) / 1000;
}

AU_EXPORT i64 epoch_millis() {
    return _epoch_millis();
}

AU_EXPORT i64 epoch_micros() {
#ifdef _WIN32
    // _timeval_ is posix.h's own: windows has no public timeval that
    // does not collide with winsock's unguarded one
    struct _timeval_ tv;
#else
    struct timeval tv;
#endif
    gettimeofday(&tv, 0L);
    return (__int64_t)(tv.tv_sec) * 1000000 + (__int64_t)(tv.tv_usec);
}


define_arb(Au, Au, sizeof(struct _Au), AU_TRAIT_CLASS, null);

define_class(store, collective)

define_class(subscriber, Au)

define_class(fdata, Au)

define_class(subs, Au)

define_class(mutex, Au)

define_class(srcfile, Au);

define_class(app, Au)
define_class(live_app, Au)
define_class(ielement, Au)

define_class(coverage, Au)

define_class(watch,   Au)
define_class(msg,     Au)
define_class(async,   Au)
define_class(lambda,  Au, none, none, none, none, none, none, none, none)

define_abstract(numeric,        0, Au)
define_abstract(string_like,    0, Au)
define_abstract(nil,            0, Au)
define_abstract(raw,            0, Au)
define_abstract(ref,            0, Au)
define_abstract(imported,       0, Au)
define_abstract(weak,           0, Au)
define_abstract(functional,     0, Au)


define_primitive(ref_u8, numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED, u8)
define_primitive(ref_u16,    numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED,  u16)
define_primitive(ref_u32,    numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED,  u32)
define_primitive(ref_u64,    numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED,  u64)
define_primitive(ref_i8,     numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED,    i8)
define_primitive(ref_i16,    numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED,    i16)
define_primitive(ref_i32,    numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED,    i32)
define_primitive(ref_i64,    numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED,    i64)
define_primitive(ref_bool,   numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED,  bool)
//define_primitive(ref_num,    numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED,  num)
//define_primitive(ref_sz,     numeric, AU_TRAIT_POINTER | AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED,  sz)
define_primitive(ref_f32,    numeric, AU_TRAIT_POINTER | AU_TRAIT_REALISTIC, f32)
define_primitive(ref_f64,    numeric, AU_TRAIT_POINTER | AU_TRAIT_REALISTIC, f64)


define_primitive( u8,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED)
define_primitive(u16,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED)
define_primitive(u32,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED)
define_primitive(u64,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED)
define_primitive( i8,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED)
define_primitive(i16,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED)
define_primitive(i32,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED)
define_primitive(i64,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED)
define_primitive(bool,   numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED)
define_primitive(num,    numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED)
define_primitive(sz,     numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_SIGNED)
define_primitive(bf16,   numeric, AU_TRAIT_REALISTIC)
define_primitive(fp16,   numeric, AU_TRAIT_REALISTIC)
define_primitive(f32,    numeric, AU_TRAIT_REALISTIC)
define_primitive(f64,    numeric, AU_TRAIT_REALISTIC)
define_primitive(unichar, numeric, 0) // stricter type matching with this
define_primitive(AFlag,  numeric, AU_TRAIT_INTEGRAL | AU_TRAIT_UNSIGNED)
define_primitive(cstr,   string_like, AU_TRAIT_POINTER, i8)
define_primitive(symbol, string_like, AU_TRAIT_CONST | AU_TRAIT_POINTER, i8)
define_primitive(cereal, raw, 0)
//define_primitive(micro,  raw, 0)
//define_primitive(meta_t, raw, AU_TRAIT_STRUCT)
define_primitive(none,   nil, AU_TRAIT_VOID)

//define_primitive(Au_t,  raw, 0)
define_struct(micro, ARef, i32, i32)
define_struct(meta_t, Au_t, Au)

define_primitive(handle, raw, AU_TRAIT_POINTER, u8)
define_primitive(ARef,   ref, AU_TRAIT_POINTER, Au)
define_primitive(Au_ts, ref, AU_TRAIT_POINTER, Au_t)
define_primitive(floats_t, raw, AU_TRAIT_POINTER, f32)

define_func_ptr(func,           typeid(none))
define_func_ptr(hook,           typeid(Au), Au)
define_func_ptr(callback,       typeid(Au), Au, Au)
define_func_ptr(callback_extra, typeid(Au), Au, Au, Au)

define_primitive(cstrs, raw, AU_TRAIT_POINTER, cstr)

define_class(line, Au)

define_enum(OPType)
define_enum(Exists)
define_enum(FileType)
define_enum(level)
define_enum(Syntax)

define_class(path, string)
//define_class(file)
define_class(string,  Au)
define_class(const_string, string)
define_class(ipart,   Au)
define_class(command, string)

define_class(shape, Au, i64)

define_class(token, string)

// this is defining tokens as array <token> .. the shape, is something the user gives (hard coded in Au)
define_class(tokens, array, token)

define_class(const_tokens, tokens, token)

define_class(fmt_token, Au)
define_class(fmt_file, Au)

define_class(item, Au)

define_class(collective, Au)
define_class(list,    collective, Au)
define_class(array,   collective, Au)
define_class(map,     collective, Au, Au)
define_class(ctx,            map)
define_class(subprocedure,    Au)

//define_class(Au_ts,           array, Au_t)
//define_class(array_map,        array, map)
//define_class(array_string,     array, string)

define_enum  (interface)
define_enum  (comparison)

#undef bind

AU_EXPORT void Au_module_anchor(void) { }

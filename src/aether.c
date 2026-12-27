#define _GNU_SOURCE

#include <llvm-c/DebugInfo.h>
#include <llvm-c/Core.h>
#include <llvm-c/ExecutionEngine.h>
#include <llvm-c/Target.h>
#include <llvm-c/Analysis.h>
#include <llvm-c/TargetMachine.h>
#include <llvm-c/BitWriter.h>
#include <llvm-c/Transforms/PassBuilder.h>
#include <llvm-c/Error.h>
#include <posix.h>
#include <stddef.h>

typedef LLVMMetadataRef LLVMScope;

#include <aether/import>

// allvm.cc: objects put constructors in .init_array
void allvm_init_array(LLVMTargetMachineRef tm);

// Active codegen instance. During build_fn, codegen helpers resolve the
// emitting instance (its builder/lexical/stack) from here instead of
// operand->mod. A worker clone shares context/module/registry/autype with the
// original, so shared operands carry mod=original; without this they would emit
// through the original's (unpositioned) builder. Thread-local so each worker
// thread routes to its own instance. null outside build_fn -> fall back to ->mod.
__thread aether au_codegen_active = null;
AU_EXPORT aether au_codegen_active_get(void)     { return au_codegen_active; }
AU_EXPORT void   au_codegen_active_set(aether a) { au_codegen_active = a; }

static void restore_codegen_active(aether* prev) { au_codegen_active = *prev; }

// off-thread, a worker clone must resolve back to the root — following a
// node's mod into another core's context emits into the wrong module
AU_EXPORT aether au_active(aether from) {
    if (au_codegen_active) return au_codegen_active;
    return (from && from->root) ? from->root : from;
}

// emission locks only the context it touches, so cores never contend.
// a type mint writes every context, so it takes them all — after dropping
// its own, or a second minting thread would deadlock against it.
static pthread_mutex_t _ctx_mtx[AU_CORES];
static pthread_mutex_t _type_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t timing_id_mtx = PTHREAD_MUTEX_INITIALIZER;
static __thread int _ctx_depth  = 0;
static __thread int _ctx_core   = 0;
static __thread int _type_depth = 0;
static __thread int _ctx_saved  = 0;

__attribute__((constructor)) static void _ctx_mtx_init() {
    pthread_mutexattr_t at;
    pthread_mutexattr_init(&at);
    pthread_mutexattr_settype(&at, PTHREAD_MUTEX_RECURSIVE);
    for (int i = 0; i < AU_CORES; i++)
        pthread_mutex_init(&_ctx_mtx[i], &at);
}

static inline void emit_lock() {
    if (_ctx_depth++ == 0) {
        _ctx_core = au_codegen_active ? au_codegen_active->core : 0;
        pthread_mutex_lock(&_ctx_mtx[_ctx_core]);
    }
}
static inline void emit_unlock() {
    if (_ctx_depth > 0 && --_ctx_depth == 0)
        pthread_mutex_unlock(&_ctx_mtx[_ctx_core]);
}

static inline void type_lock() {
    if (_type_depth++ == 0) {
        _ctx_saved = _ctx_depth;
        if (_ctx_depth) { _ctx_depth = 0; pthread_mutex_unlock(&_ctx_mtx[_ctx_core]); }
        pthread_mutex_lock(&_type_mtx);
        for (int i = 0; i < AU_CORES; i++) pthread_mutex_lock(&_ctx_mtx[i]);
    }
}
static inline void type_unlock() {
    if (_type_depth > 0 && --_type_depth == 0) {
        for (int i = AU_CORES - 1; i >= 0; i--) pthread_mutex_unlock(&_ctx_mtx[i]);
        pthread_mutex_unlock(&_type_mtx);
        if (_ctx_saved) {
            pthread_mutex_lock(&_ctx_mtx[_ctx_core]);
            _ctx_depth = _ctx_saved;
        }
    }
}

// exported for lldb.c / coverage.c (same DSO)
void aether_emit_lock  () { emit_lock();   }
void aether_emit_unlock() { emit_unlock(); }
static void _emit_guard_end(char* g) { (void)g; emit_unlock(); }
static void _type_guard_end(char* g) { (void)g; type_unlock(); }
#define emit_guard __attribute__((cleanup(_emit_guard_end))) \
    char _emit_g_ = (emit_lock(), (char)0); (void)_emit_g_
#define type_guard __attribute__((cleanup(_type_guard_end))) \
    char _type_g_ = (type_lock(), (char)0); (void)_type_g_
// taken on first need: declare AFTER emit_guard so it unwinds first
static void _type_lazy_end(char* held) { if (*held) type_unlock(); }
#define type_lazy __attribute__((cleanup(_type_lazy_end))) char _type_l_ = 0
#define type_need do { if (!_type_l_) { type_lock(); _type_l_ = 1; } } while (0)

// parse callbacks re-enter the parser: drop the context lock across them
static inline int  emit_suspend() {
    int d = _ctx_depth;
    if (d) { _ctx_depth = 0; pthread_mutex_unlock(&_ctx_mtx[_ctx_core]); }
    return d;
}
static inline void emit_resume(int d) {
    if (d) { pthread_mutex_lock(&_ctx_mtx[_ctx_core]); _ctx_depth = d; }
}

// longjmp (halt) skips cleanup handlers: reset from catch sites
AU_EXPORT void aether_emit_recover() {
    while (_type_depth) type_unlock();
    if (_ctx_depth) { _ctx_depth = 1; emit_unlock(); }
}

AU_EXPORT Au subprocedure_invoke(subprocedure a, Au arg);

// deferred-parse builders run without the lock held
static Au sp_invoke(subprocedure s, Au arg) {
    int d = emit_suspend();
    Au  r = subprocedure_invoke(s, arg);
    emit_resume(d);
    return r;
}

// Parallel codegen core index (0 = main/serial). Each codegen worker is a clone
// with its own LLVMContext and its own `core` field; context-bound TYPE handles
// are cached per core in etype->types (indexed by `core`). The index comes off
// the *active* instance (au_active routes to the worker), so no thread-local is
// needed. Nothing keys off the LLVMTypeRef → the N slots are fully independent.
#define AU_MAX_WORKERS 64
#define AU_CORES       8
#define au_core(e) (au_active((e)->mod)->core)

AU_EXPORT void        _lltype_set(etype e, LLVMTypeRef v);
LLVMTypeRef _lltype_slot(etype e);
LLVMTypeRef _lltype_core(etype e, int core);

// one struct field, described so every context can build its own copy
typedef struct ll_field {
    etype        e;        // source type (unused when bits or percore is set)
    LLVMTypeRef* percore;  // pre-built type, one per core
    int          bits;     // integer width, when there is no etype
    int          elements; // array length, when arr is set
    bool         arr;      // wrap the field in an array of `elements`
    bool         raw;      // use the type's own slot (no class → ptr walk)
} ll_field;

AU_EXPORT LLVMTypeRef ll_field_at(aether a, ll_field* f, int core);

AU_EXPORT int               core_index(Au o);
AU_EXPORT LLVMTargetDataRef ll_td(aether a);
AU_EXPORT LLVMBasicBlockRef _llentry      (enode n);
AU_EXPORT void              ll_const_int (aether a, enode n, etype t, unsigned long long v, bool sext);
AU_EXPORT void              ll_const_real(aether a, enode n, etype t, double v);
AU_EXPORT void              ll_const_null(aether a, enode n, etype t);
AU_EXPORT void              ll_func      (aether a, enode n, etype ft, symbol name);
AU_EXPORT void              ll_param     (aether a, enode n, enode fn, int index);
AU_EXPORT void              ll_const_gep (aether a, enode n, etype st, enode base, int index);
AU_EXPORT void              ll_entry     (aether a, enode n, symbol label);
AU_EXPORT void              ll_linkage   (aether a, enode n, LLVMLinkage linkage);
void              ll_global    (aether a, enode n, etype t, symbol name,
                        bool external, bool reuse, bool set_init);
AU_EXPORT etype             etype_prep   (aether a, Au_t au);
AU_EXPORT void              lldebug_set  (etype e, LLVMMetadataRef v);
AU_EXPORT LLVMMetadataRef   _lldebug     (etype e);
AU_EXPORT void              llscope_set  (etype e, LLVMMetadataRef v);
LLVMMetadataRef   _llscope     (etype e);
AU_EXPORT void              lldbg_set    (enode n, LLVMMetadataRef v);
AU_EXPORT LLVMMetadataRef   _lldbg       (enode n);
AU_EXPORT void         _llvalue_set(enode n, LLVMValueRef v);
AU_EXPORT LLVMValueRef _llvalue(enode n);
AU_EXPORT string symbol_name(Au obj);

static symbol llvm_id(aether a, symbol id) {
    if (a->break_id && strcmp(a->break_id->chars, id) == 0) {
        raise(SIGTRAP);
    }
    return id;
}

static string module_identity(aether a) {
    bool system = !a->autype || a->is_Au_import ||
        a->autype->is_system || a->autype->is_au_native;
    if (!system && a->share_name && len(a->share_name))
        return a->share_name;
    if (a->name && len(a->name))
        return a->name;
    return string(a->autype->ident);
}

static cstr internal_symbol(aether a, symbol name) {
    string prefix = symbol_name((Au)a->share_name);
    string qualified = f(string, "%o__%s", prefix, name);
    return cstr_copy(qualified->chars);
}

static symbol storage_id(aether a, Au_t member, symbol name) {
    if (member->is_c || member->is_system) return llvm_id(a, name);
    Au_t owner = member->module;
    if (!owner && member->context) owner = member->context->module;
    if (a->internal_module && !a->is_Au_import && owner == a->autype &&
            (!member->alt || !strcmp(member->alt, name)))
        member->alt = internal_symbol(a, name);
    return llvm_id(a, member->alt ? member->alt : name);
}

static string module_initializer_symbol(string identity) {
    return f(string, "%o_initializer", symbol_name((Au)identity));
}

static bool has_scalable_vector(LLVMTypeRef ty) {
    emit_guard;
    LLVMTypeKind kind = LLVMGetTypeKind(ty);
    if (kind == LLVMScalableVectorTypeKind)
        return true;
    if (kind == LLVMStructTypeKind && !LLVMIsOpaqueStruct(ty)) {
        unsigned n = LLVMCountStructElementTypes(ty);
        for (unsigned i = 0; i < n; i++)
            if (has_scalable_vector(LLVMStructGetTypeAtIndex(ty, i)))
                return true;
    }
    if (kind == LLVMArrayTypeKind)
        return has_scalable_vector(LLVMGetElementType(ty));
    return false;
}

#define au_lookup(sym)    lexical(a->lexical, sym)

#define elookup(sym) ({ \
    Au_t au = lexical(a->lexical, sym); \
    (au ? (etype)u(etype, au) : (etype)null); \
})
#undef elookup

#define elookup(sym) ({ \
    (etype)rlookup((aether)a, string(sym)); \
})

AU_EXPORT void etype_register(aether a, Au key, Au value, bool overwrite) {
    type_guard;
    if (!overwrite) {
        Au existing = get(a->registry, key);
        verify(!existing, "duplicate registration for %s", ((Au_t)key)->ident);
    }
    set(a->registry, key, value);
}

static Au_t au_ancestor(Au_t au) {
    while (au && au->src && au->src != au && !au->is_enum)
        au = au->src;
    return au;
}

etype etype_create(aether a, Au_t m) { sequencer
    type_guard;
    emit_guard;
    if (m && m->src)
        etype_create(a, m->src);
    etype tm = u(etype, m);

    if (m && !tm) {
        int mt = m->member_type;

        if (mt == AU_MEMBER_ENUMV) {
            // lazily create enode for C enum values
            // enum value may not have is_c directly, check parent enum
            bool c_enum = m->is_c || (m->context && m->context->is_c) || (m->src && m->src->is_c);
            if (c_enum && m->value) {
                Au_t enum_type = m->src ? m->src : m->context;
                Au_t store_type = enum_type && enum_type->src ? enum_type->src : typeid(i32);
                Au lit = m->value ? primitive(store_type, m->value) : null;
                i32 ival = *(i32*)m->value;
                enode n = enode(mod, a, autype, m, literal, lit, loaded, true);
                ll_const_int(a, n, etype_prep(a, typeid(i32)), (unsigned long long)ival, true);
                etype_register(a, (Au)m, (Au)hold(n), false);
                return (etype)n;
            }
        }
        else if (is_func((Au)m) || is_func_ptr((Au)m)) {
            return (etype)efunc(mod, a, loaded, true, autype, m);
        }
        else if (mt == AU_MEMBER_VAR) {
            enode n = enode(mod, a, loaded, false, autype, m);
            etype_register(a, (Au)m, (Au)hold(n), false);
            return (etype)n;
        } else {
            etype t = etype(mod, a, autype, m); // this should be held in it's init
            return t;
        }
    }
    return tm;
}

AU_EXPORT etype etype_prep(aether a, Au_t au) { sequencer
    if (!au) return null;
    { // fast path: already created and implemented — no lock, no writes
        etype done = u(etype, au);
        // built: the locked path below acts only on a C enum with a slot
        if (done && done->is_implemented && !(au->is_alias && !au->src) &&
            !(au->is_c && _lltype_slot(done) && is_enum(done)))
            return done;
    }
    type_guard;
    if (au->is_alias && !au->src) { a->deferred_hit = true; return null; } // deferred alias — not resolved yet
    etype mdl = u(etype, au);
    if (!mdl || (!_lltype_slot(mdl))) {
        if (!mdl) {
            mdl = etype_create(a, au);
        }
        if (mdl && !mdl->is_implemented)
            etype_implement(mdl, false);
    } else if (au->is_c) {
        etype_implement(mdl, false);
    }
    return mdl;
}

// best source location for diagnostics: scan back from the cursor for the nearest
// token with a real line. at the point a member-lookup fails the cursor often sits
// on a line-0 sentinel, which suppressed the .ag location in errors.
AU_EXPORT token aether_loc(aether a) {
    emit_guard;
    if (!a->tokens || !len(a->tokens)) return token("[none]");
    // the fault is on what was read, not on the token after it
    i64 i = (i64)a->cursor - 1;
    if (i >= (i64)len(a->tokens)) i = (i64)len(a->tokens) - 1;
    if (i < 0) i = 0;
    while (i >= 0) {
        token t = (token)a->tokens->origin[i];
        if (t && t->line) return t;
        i--;
    }
    return (token)a->tokens->origin[0];
}

// silver sets this to clear its progress line before an error prints
AU_EXPORT void (*aether_error_prelude)(void) = NULL;

// fault/validate/verify: their branches live here once
AU_EXPORT bool aether_fail(aether a, symbol file, int line, int seq,
        bool trap, symbol t, ...) {
    va_list args;
    va_start(args, t);
    string msg = (string)vformatter((Au_t)null, false, null, (Au)false, seq, t, args);
    va_end(args);
    if (trap && aether_error_prelude) aether_error_prelude();
    token pk = aether_loc(a);
    if (pk->line == 0) {
        string s = (string)formatter((Au_t)null, false, stderr, (Au)true, seq,
            "\n%s:%i :: %o", file, line, msg);
        halt(s, null);
    }
    string s = (string)formatter((Au_t)null, false, stderr, (Au)true, seq,
        "\n%o:%i:%i (%s:%i%o) %o",
        (pk->source ? (Au)pk->source : (Au)a->module_file),
        pk->line, pk->column, file, line,
        seq ? f(string, "@%i", seq) : string(""), msg);
    if (level_err >= fault_level)
        halt(s, pk);
    if (trap) {
        fflush(stderr);
        raise(SIGTRAP);
    }
    return false;
}

#undef fault
#define fault(t, ...) aether_fail((aether)a, __FILE__, __LINE__, seq, \
    false, (symbol)t __VA_OPT__(,) __VA_ARGS__)

#define validate(cond, t, ...) ((cond) ? true : \
    aether_fail((aether)a, __FILE__, __LINE__, seq, false, \
        (symbol)t __VA_OPT__(,) __VA_ARGS__))

#undef verify
#define verify(cond, t, ...) ({ if (!(cond)) \
    aether_fail((aether)a, __FILE__, __LINE__, seq, true, \
        (symbol)t __VA_OPT__(,) __VA_ARGS__); true; })


AU_EXPORT LLVMTypeRef _lltype(etype);
#define lltype(a) _lltype((etype)(a))

// construct, then place the value in this core's slot
#define with_value(V, CTOR) ({ \
    enode _wv_ = (enode)(CTOR); \
    _llvalue_set(_wv_, (V)); \
    _wv_; \
})

#define int_value(b,l) \
    with_value(LLVMConstInt(lltype(etype_prep(a, typeid(i##b))), *(i##b*)l, 0), \
        enode(mod, a, literal, l, autype, typeid(i##b), loaded, true))

#define uint_value(b,l) \
    with_value(LLVMConstInt(lltype(etype_prep(a, typeid(u##b))), *(u##b*)l, 0), \
        enode(mod, a, literal, l, autype, typeid(u##b), loaded, true))

#define f32_value(b,l) \
    with_value(LLVMConstReal(lltype(etype_prep(a, typeid(f##b))), *(f##b*)l), \
        enode(mod, a, literal, l, autype, typeid(f##b), loaded, true))

#define f64_value(b,l) \
    with_value(LLVMConstReal(lltype(etype_prep(a, typeid(f##b))), *(f##b*)l), \
        enode(mod, a, literal, l, autype, typeid(f##b), loaded, true))

#define unichar_value(l) \
    with_value(LLVMConstInt(lltype(etype_prep(a, typeid(unichar))), *(unichar*)l, 0), \
        enode(mod, a, literal, l, autype, typeid(unichar), loaded, true))


#define value(m,vr) with_value(vr, enode(mod, a, autype, (m)->autype, loaded, true))

#define B a->builder

static void print_all(aether mod, symbol label, array list) {
}

AU_EXPORT string symbol_name(Au obj) {
    string n = copy(cast(string, obj));
    for (int i = 0; i < n->count; i++)
        if (n->chars[i] == '-')
            n->chars[i] = '_';
    return n;
}

// emit source location from current token (macro to reduce repetition)
#define debug_emit(a) do { \
    token __t = a->statement_origin; \
    if (!__t) __t = aether_peek(a); \
    if (__t) emit_debug_loc(a, null, __t->line, __t->column); \
} while(0)

// get the current debug scope: function subprogram or compile_unit fallback
AU_EXPORT LLVMMetadataRef debug_scope(aether a) {
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        etype ctx_u = u(etype, ctx);
        if (ctx_u && _llscope(ctx_u))
            return _llscope(ctx_u);
    }
    return a->compile_unit;
}

AU_EXPORT LLVMMetadataRef debug_type_for      (aether a, Au_t src);
AU_EXPORT LLVMMetadataRef debug_struct_type   (aether a, Au_t type_au);
AU_EXPORT LLVMMetadataRef debug_enum_type     (aether a, Au_t type_au);
AU_EXPORT LLVMMetadataRef debug_pointer_type  (aether a, Au_t type_au);
AU_EXPORT LLVMMetadataRef debug_funcptr_type  (aether a, Au_t type_au);
AU_EXPORT LLVMMetadataRef debug_subroutine_type(aether a, Au_t fn_au);
AU_EXPORT void            emit_debug_function (aether a, efunc fn, bool);
AU_EXPORT void            update_current_file (aether a, path source_file);
AU_EXPORT void            emit_debug_variable (aether a, enode var, u32 arg_no, u32 line);
AU_EXPORT LLVMMetadataRef debug_create_lexical_block(aether a, u32 line, u32 column);
AU_EXPORT LLVMMetadataRef debug_au_header_type(aether a, Au_t schema);
AU_EXPORT void emit_debug_params              (aether a, efunc fn);
AU_EXPORT void emit_debug_global              (aether a, Au_t var_au, LLVMValueRef global_val);

AU_EXPORT void aether_emit_block_probe(aether a, u32 probe_id);
AU_EXPORT u32  coverage_probe_open(aether a, token t);
AU_EXPORT void coverage_probe_close(aether a, u32 probe_id, u32 end_line);
AU_EXPORT void finalize_coverage_map(aether a);
AU_EXPORT LLVMValueRef coverage_seq_ref(aether a);
AU_EXPORT LLVMValueRef emit_clock_ns(aether a, cstr label);
AU_EXPORT LLVMValueRef emit_func_timing_start(aether a, u32 func_id);
AU_EXPORT void emit_func_timing_end(aether a, LLVMValueRef start_ns, u32 func_id);
AU_EXPORT void report_coverage(aether a);
AU_EXPORT void init_coverage(aether a);
AU_EXPORT void finalize_coverage(aether a);
AU_EXPORT void emit_coverage_register(aether);
AU_EXPORT void coverage_set_func_name(aether a, u32 func_id, char* name);
AU_EXPORT void finalize_timing_names(aether a);

// set debug source location on the IR builder
AU_EXPORT void alloc_origin_args(aether a, enode* out_src, Au* out_line, Au* out_seq);

AU_EXPORT void emit_debug_loc(aether a, cstr src, u32 line, u32 column) {
    emit_guard;
    if (!a->debug || !a->compile_unit || a->no_build) return;
    // synthetic functions (no parse origin_token) get no DISubprogram, so they must get
    // no instruction line entries either — debug_scope would fall back to the compile
    // unit, which is not a valid DILocation scope and would mislead the stepper anyway.
    efunc cf = context_func(a);
    if (cf && instanceof(cf, efunc) && !cf->origin_token) return;
    LLVMMetadataRef scope = debug_scope(a);
    if (!scope)
        return;
    LLVMMetadataRef loc = LLVMDIBuilderCreateDebugLocation(
        a->module_ctx, line, column, scope, null);
    LLVMSetCurrentDebugLocation2(B, loc);
}

AU_EXPORT LLVMValueRef LLVMFetchGlobal(LLVMModuleRef module_ref, LLVMTypeRef type, cstr name) {
    emit_guard;
    LLVMValueRef existing = LLVMGetNamedGlobal(module_ref, name);
    if (existing) return existing;
    LLVMValueRef g = LLVMAddGlobal(module_ref, type, name);
    LLVMSetLinkage(g, LLVMExternalLinkage);
    return g;
}

AU_EXPORT LLVMValueRef entry_alloca(aether a, LLVMTypeRef ty, cstr name) {
    emit_guard;
    LLVMBasicBlockRef current    = LLVMGetInsertBlock(B);
    LLVMBasicBlockRef entry      = LLVMGetEntryBasicBlock(LLVMGetBasicBlockParent(current));
    LLVMValueRef      first_inst = LLVMGetFirstInstruction(entry);
    if (first_inst)
        LLVMPositionBuilderBefore(B, first_inst);
    else
        LLVMPositionBuilderAtEnd(B, entry);
    LLVMMetadataRef saved_loc = LLVMGetCurrentDebugLocation2(B);
    LLVMSetCurrentDebugLocation2(B, null);
    LLVMValueRef v = LLVMBuildAlloca(B, ty, name);
    LLVMSetCurrentDebugLocation2(B, saved_loc);
    LLVMPositionBuilderAtEnd(B, current);
    return v;
}


AU_EXPORT etype etype_copy(etype mem) {
    Au_t au = isa(mem);
    etype n = (etype)alloc_new(au, 1, null, null, null, __FILE__, __LINE__, 0);
    memcpy(n, mem, au->typesize);
    hold_members((Au)n);
    return n;
}

AU_EXPORT enode enode_ref(aether a, enode expr, etype ref_type) {
    emit_guard;
    LLVMValueRef v = _llvalue(expr);
    if (is_func((Au)expr->autype)) {
        efunc fn = u(efunc, expr->autype);
        if (!fn) fn = (efunc)etype_prep(a, expr->autype);
        etype_implement((etype)fn, false);
        if (!_llvalue((enode)fn) && !a->no_build) {
            // extern C fn never called directly: declare it now
            cstr n = expr->autype->alt ? expr->autype->alt
                                       : expr->autype->ident;
            LLVMValueRef fv = LLVMGetNamedFunction(a->module_ref, n);
            if (!fv && _lltype_slot((etype)fn))
                fv = LLVMAddFunction(a->module_ref, n,
                    _lltype_slot((etype)fn));
            if (fv) _llvalue_set((enode)fn, fv);
        }
        v = _llvalue((enode)fn);
    }
    return with_value(v, enode(mod, a, loaded, true, autype, ref_type->autype));
}

// the vector class by identity, or by name up the class chain: a
// module that imports Au carries its own Au_t for the runtime class
AU_EXPORT bool au_is_vector(Au_t t) {
    if (!t) return false;
    if (inherits(t, typeid(vector))) return true;
    for (Au_t c = t; c; c = c->context) {
        if (c->is_class && c->ident && strcmp(c->ident, "vector") == 0) return true;
        if (c == c->context) break;
    }
    return false;
}

// a vector whose meta element is a packed primitive (element-wise ops)
static bool vec_prim_elem(enode n, Au_t* elem) {
    if (!n || !n->autype) return false;
    Au_t au = n->autype;
    while (au && au->member_type == AU_MEMBER_VAR) au = au->src;
    if (!au || !au_is_vector(au)) return false;
    Au_t m = n->autype->meta.a ? n->autype->meta.a : (n->meta_a ? (Au_t)n->meta_a :
        (n->autype->member_type == AU_MEMBER_VAR && n->autype->src ? n->autype->src->meta.a : null));
    if (!m || !m->is_primitive || m->is_pointer) return false;
    *elem = m;
    return true;
}

// a vector whose meta element is a class
static bool vec_class_elem(enode n, Au_t* elem) {
    if (!n || !n->autype) return false;
    Au_t au = n->autype;
    while (au && au->member_type == AU_MEMBER_VAR) au = au->src;
    if (!au || !au_is_vector(au)) return false;
    Au_t m = n->autype->meta.a ? n->autype->meta.a : (n->meta_a ? (Au_t)n->meta_a :
        (n->autype->member_type == AU_MEMBER_VAR && n->autype->src ? n->autype->src->meta.a : null));
    if (!m || !m->is_class || m->is_c || m == typeid(Au)) return false;
    *elem = m;
    return true;
}

AU_EXPORT enode enode_value(enode mem, bool force_load);
enode etype_access(etype target, string name);

// the vector's element memory and its count, loaded
static LLVMValueRef vec_origin(aether a, enode v) {
    enode obj = v->loaded ? v : enode_value(v, true);
    enode on  = etype_access((etype)obj, string("origin"));
    return LLVMBuildLoad2(B, LLVMPointerTypeInContext(a->module_ctx, 0), _llvalue((enode)on), "origin");
}

static LLVMValueRef vec_count(aether a, enode v) {
    enode obj = v->loaded ? v : enode_value(v, true);
    enode cn  = etype_access((etype)obj, string("count"));
    return LLVMBuildLoad2(B, LLVMInt32TypeInContext(a->module_ctx), _llvalue((enode)cn), "count");
}

AU_EXPORT enode enode_value(enode mem, bool force_load) { sequencer
    emit_guard;
    if (mem && mem->is_super)
        return mem->target;

    //aether a = mem->mod;
    //etype mdl = etype_prep(a, au_arg_type((Au)mem->autype));

    if (!mem->loaded && (force_load || !is_struct(canonical(mem)) || mem->autype->is_explicit_ref) &&
        !mem->autype->is_imethod && !mem->autype->is_smethod && (force_load || mem->autype->member_type != AU_MEMBER_TYPE) &&
       (!is_func((Au)mem) || is_func_ptr((Au)mem))) {
        aether a = au_active(mem->mod);
        a->is_const_op = false;
        if (a->no_build) return e_noop(a, (etype)mem);

        Au_t au = au_arg_type((Au)mem);
        LLVMValueRef mem_v = _llvalue(mem);
        if (!force_load && is_struct((Au)au) && !mem->autype->is_explicit_ref)
            return mem;
        if (au->elements > 0) {
            // direct stack array enode: value IS the array — return as-is.
            // variable holding a stack array pointer: value is alloca ptr — load it.
            if (mem_v && LLVMGetInstructionOpcode(mem_v) == LLVMAlloca &&
                LLVMGetTypeKind(LLVMGetAllocatedType(mem_v)) == LLVMPointerTypeKind) {
                LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
                LLVMValueRef loaded = LLVMBuildLoad2(B, ptr_ty, mem_v, "var_arr_load");
                return with_value(loaded, enode(mod, a, loaded, true, autype, au));
            }
            return mem;
        }

        string id = f(string, "load_%i_%s", seq, mem->autype->ident ? mem->autype->ident : "");
        Au info = head(mem);
        // explicit ref: the LLVM param IS the pointer (not a ptr-to-ptr).
        // When value is a raw function param, return it directly.
        // When value is an alloca (e.g. debug shadow), load through it.
        if (mem->autype->is_explicit_ref) {
            if (mem_v && LLVMGetValueKind(mem_v) == LLVMArgumentValueKind) {
                return with_value(mem_v, enode(mod, a, loaded, true, autype, au,
                    is_explicit_ref, true));
            }
            LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
            LLVMValueRef loaded_v = LLVMBuildLoad2(B, ptr_ty, mem_v, id->chars);
            return with_value(loaded_v, enode(mod, a, loaded, true, autype, au,
                is_explicit_ref, true));
        }
        etype type2 = u(etype, au);
        // registry miss is not absence: a worker core may not have the
        // element's etype yet — prepare it rather than null-deref
        if (!type2 || !_lltype_slot(type2)) type2 = etype_prep(a, au);
        LLVMValueRef loaded = LLVMBuildLoad2(
            B, lltype(type2), mem_v, id->chars);
        // a loaded value keeps the slot's meta (vec T stays a vector of T)
        enode  res = with_value(loaded, enode(mod, a, loaded, true, autype, au,
            meta_a, mem->meta_a ? mem->meta_a : (Au)mem->autype->meta.a,
            meta_b, mem->meta_b ? mem->meta_b : mem->autype->meta.b));
        return res;
    } else {
        return mem;
    }
}

static token aether_peek(aether a) {
    if (a->cursor == len(a->tokens))
        return null;
    return (token)a->tokens->origin[a->cursor];
}

AU_EXPORT token aether_peek_safe(aether a) {
    if (a->cursor == len(a->tokens)) {
        if (!a->cursor)
            return token("[none]");
        return (token)a->tokens->origin[a->cursor - 1];
    }
    return (token)a->tokens->origin[a->cursor];
}

static inline bool is_fp_value(LLVMValueRef v) {
    emit_guard;
    LLVMTypeRef t = LLVMTypeOf(v);
    if (LLVMGetTypeKind(t) == LLVMPointerTypeKind) t = LLVMGetElementType(t);
    LLVMTypeKind k = LLVMGetTypeKind(t);
    return k == LLVMFloatTypeKind || k == LLVMDoubleTypeKind || k == LLVMHalfTypeKind || k == LLVMBFloatTypeKind;
}

static inline bool is_fp_type(LLVMTypeRef t) {
    emit_guard;
    LLVMTypeKind k = LLVMGetTypeKind(t);
    return k == LLVMFloatTypeKind || k == LLVMDoubleTypeKind || k == LLVMHalfTypeKind || k == LLVMBFloatTypeKind;
}

static LLVMValueRef build_arith_op(
    aether a,
    LLVMBuilderRef b, OPType optype,
    LLVMValueRef L, LLVMValueRef R,
    symbol name, bool is_signed
) { sequencer
    emit_guard;
    LLVMTypeKind Lk = LLVMGetTypeKind(LLVMTypeOf(L));
    LLVMTypeKind Rk = LLVMGetTypeKind(LLVMTypeOf(R));
    bool L_ptr = Lk == LLVMPointerTypeKind;
    bool R_ptr = Rk == LLVMPointerTypeKind;

    // pointer arithmetic
    if (L_ptr || R_ptr) {
        LLVMTypeRef i64_ty = LLVMInt64TypeInContext(a->module_ctx);
        if (L_ptr && R_ptr && optype == OPType__sub) {
            // ptr - ptr = ptrdiff
            LLVMValueRef Li = LLVMBuildPtrToInt(b, L, i64_ty, "ptr2int_l");
            LLVMValueRef Ri = LLVMBuildPtrToInt(b, R, i64_ty, "ptr2int_r");
            return LLVMBuildSub(b, Li, Ri, name);
        }
        if (L_ptr && !R_ptr && (optype == OPType__add || optype == OPType__sub)) {
            // ptr +/- int = GEP
            LLVMTypeRef i8_ty = LLVMInt8TypeInContext(a->module_ctx);
            LLVMValueRef idx = R;
            if (Rk != LLVMIntegerTypeKind || LLVMGetIntTypeWidth(LLVMTypeOf(R)) != 64)
                idx = LLVMBuildIntCast2(b, R, i64_ty, is_signed, "idx_cast");
            if (optype == OPType__sub)
                idx = LLVMBuildNeg(b, idx, "neg_idx");
            return LLVMBuildGEP2(b, i8_ty, L, &idx, 1, name);
        }
        if (!L_ptr && R_ptr && optype == OPType__add) {
            // int + ptr = GEP
            LLVMTypeRef i8_ty = LLVMInt8TypeInContext(a->module_ctx);
            LLVMValueRef idx = L;
            if (Lk != LLVMIntegerTypeKind || LLVMGetIntTypeWidth(LLVMTypeOf(L)) != 64)
                idx = LLVMBuildIntCast2(b, L, i64_ty, is_signed, "idx_cast");
            return LLVMBuildGEP2(b, i8_ty, R, &idx, 1, name);
        }
        verify(false, "unsupported pointer arithmetic operation: %i", seq);
    }

    bool fp = is_fp_value(L) || is_fp_value(R);

    switch (optype) {
        case OPType__add:   return fp ? LLVMBuildFAdd(b, L, R, name) : LLVMBuildAdd(b, L, R, name);
        case OPType__sub:   return fp ? LLVMBuildFSub(b, L, R, name) : LLVMBuildSub(b, L, R, name);
        case OPType__mul:   return fp ? LLVMBuildFMul(b, L, R, name) : LLVMBuildMul(b, L, R, name);
        case OPType__div:
            return fp ? LLVMBuildFDiv(b, L, R, name) :
                is_signed ? LLVMBuildSDiv(b, L, R, name) : LLVMBuildUDiv(b, L, R, name);
        case OPType__mod:
            return fp ? LLVMBuildFRem(b, L, R, name) :
                is_signed ? LLVMBuildSRem(b, L, R, name) : LLVMBuildURem(b, L, R, name);
        // shifts/bitwise are integral only:
        case OPType__left:  return LLVMBuildShl(b, L, R, name);
        case OPType__right: return is_signed ? LLVMBuildAShr(b, L, R, name) : LLVMBuildLShr(b, L, R, name);
        case OPType__xor:   return LLVMBuildXor(b, L, R, name);
        case OPType__or:    return LLVMBuildOr(b, L, R, name);
        case OPType__and:   return LLVMBuildAnd(b, L, R, name);

        // bitwise (integral only)
        case OPType__bitwise_or:
            verify(!fp, "bitwise or on floating type");
            return LLVMBuildOr(b, L, R, name);

        case OPType__bitwise_and:
            verify(!fp, "bitwise and on floating type");
            return LLVMBuildAnd(b, L, R, name);

        default:
            verify(false, "build_arith_op: unsupported optype"); return NULL;
    }
}

AU_EXPORT etype pointer(aether mod, Au a);

#if 0
AU_EXPORT etype evar_type(evar aa) {
    aether a = au_active(aa->mod);
    if (aa->autype->member_type == AU_MEMBER_VAR)
        return u(etype, aa->autype->src);
    return u(etype, aa->autype);
}
#else
AU_EXPORT etype evar_type(evar aa) {
    aether a = au_active(aa->mod);
    if (aa->autype->member_type == AU_MEMBER_VAR)
        return u(etype, aa->autype->src);
    return u(etype, aa->autype);
}
#endif

static int ref_level(Au t) {
    Au_t a = au_arg(t);
    Au_t src = a;
    int  level = 0;
    while (src) {
        if (src->is_pointer)
            level++;
        if (src == src->src)
            break;
        src = src->src;
    }
    return level;
}


AU_EXPORT void aether_ensure_terminator(aether a, enode f) {
    emit_guard;
    if (_llvalue((enode)f)) {
        LLVMTypeRef tr = instanceof(f, efunc) ? _lltype_slot((etype)f) : (LLVMTypeRef)null;
        LLVMTypeRef ret_ty = LLVMGetReturnType(tr);
        bool is_void = LLVMGetTypeKind(ret_ty) == LLVMVoidTypeKind;
        LLVMBasicBlockRef bb = LLVMGetFirstBasicBlock(_llvalue((enode)f));
        while (bb) {
            LLVMBasicBlockRef next = LLVMGetNextBasicBlock(bb);
            LLVMValueRef term = LLVMGetBasicBlockTerminator(bb);
            if (!term) {
                LLVMPositionBuilderAtEnd(B, bb);
                if (is_void)
                    LLVMBuildRetVoid(B);
                else
                    LLVMBuildRet(B, LLVMConstNull(ret_ty));
            } else {
                // find first terminator and remove everything after it
                LLVMValueRef inst = LLVMGetFirstInstruction(bb);
                bool found_term = false;
                while (inst) {
                    LLVMValueRef next_inst = LLVMGetNextInstruction(inst);
                    if (found_term) {
                        LLVMInstructionEraseFromParent(inst);
                    } else if (LLVMIsATerminatorInst(inst)) {
                        found_term = true;
                    }
                    inst = next_inst;
                }
            }
            bb = next;
        }
    }
}

static int ref_level2(Au_t au) {
    int level = 0;
    while (au && au->is_pointer && au->src) {
        level++;
        au = au->src;
    }
    return level;
}


AU_EXPORT bool is_explicit_ref(enode arg) {
    return arg->is_explicit_ref;
}

static int fbits_index(Au_t type_au, Au_t member);
#define AF_WORDS 4
static void mark_set(enode n, u64* masks);

void aether_emit_listen_value(aether a, enode n); // defined below (debug listen trace)

AU_EXPORT enode e_convert_or_cast(aether a, etype output, enode input);
// a typedef may name a fixed array: its size is on the target
static Au_t fixed_array_of(Au_t t) {
    while (t && t->member_type == AU_MEMBER_VAR) t = t->src;
    while (t && t->is_alias && t->src && !(t->elements > 0)) t = t->src;
    return (t && t->elements > 0) ? t : null;
}

// the slot holds the array itself, not a pointer to one
static bool array_slot(LLVMValueRef v) {
    return v && LLVMIsAAllocaInst(v) &&
        LLVMGetTypeKind(LLVMGetAllocatedType(v)) == LLVMArrayTypeKind;
}

enode aether_e_assign(aether a, enode L, Au R, OPType op_val) { sequencer
    emit_guard;
    a->is_const_op = false;
    if (a->no_build)
        return e_noop(a, null);

    debug_emit(a);

    validate(op_val >= OPType__bind && op_val <= OPType__assign_left,
        "invalid assignment operator");

    /* ------------------------------------------------------------
     * Phase 1: normalize operands
     * ------------------------------------------------------------ */
    enode rR = e_operand(a, R, null);
    bool  is_init      = !L->autype;
    bool  is_reassign  = L->autype && L->autype->is_assigned;
    // unmanaged members are raw slots — the runtime must NOT participate in
    // their lifecycle. context members point at an enclosing/owning thing, so
    // a strong ref would either create cycles or extend lifetime upward; they
    // are weak by definition. Members whose literal type is `Au` (the generic
    // bag-of-anything base) also opt out — generics require manual hold/drop.
    // C types carry no Au header: holding one reads fake refcounts
    // a lambda slot holds a lambda object (a static one is unmanaged:
    // its hold and drop do nothing)
    bool  is_class_set = L->autype && L->autype->src &&
        (L->autype->src->is_class || L->autype->src->is_lambda) &&
        !L->autype->src->is_c &&
        !(L->autype->traits & AU_TRAIT_UNMANAGED) &&
        !L->autype->is_context &&
        L->autype->src != typeid(Au);

    // `member : new T [...]` slot — a managed buffer: assignment drops the
    // previous buffer and holds the new one, same lifecycle as class sets
    bool  is_shaped_slot = L->autype && (L->autype->traits & AU_TRAIT_SHAPED) &&
        !(L->autype->traits & AU_TRAIT_UNMANAGED) &&
        !L->autype->is_context;

    // hold/drop only on actual member slots, not local scope variables.
    // evar->is_local is set in silver.c when the variable is defined inside a function body.
    evar lv = instanceof(L, evar);
    bool is_member_slot = !lv || !lv->is_local;

    // `=` on a class member: hold the new value and drop the previous one.
    // `:` (first binding) has no previous value to drop — only the hold.
    bool is_reassign_op = op_val == OPType__assign && !is_init;
    LLVMValueRef prev_value = null;
    if ((is_class_set || is_shaped_slot) && is_member_slot && is_reassign_op) {
        LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
        prev_value = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)L), "prev_ref");
    }

    /* ------------------------------------------------------------
     * Phase 2: validate assignment legality
     * ------------------------------------------------------------ */
    verify(is_ptr(L) || !L->loaded, "L-value not a pointer (cannot assign to value)");

    if (is_reassign)
        verify(!a->is_const_op,
            "cannot perform constant assign after initial assignment");

    /* ------------------------------------------------------------
     * Phase 3: bind L on first assignment
     * ------------------------------------------------------------ */
    if (is_init) {
        L->autype = (Au_t)hold(rR->autype);
        L->autype->is_const = a->is_const_op;

        if (L->literal)
            drop(L->literal);
        L->literal = hold(rR->literal);
    }

    /* ------------------------------------------------------------
     * Phase 4: compute RHS value
     * ------------------------------------------------------------ */
    etype mem_type = evar_type((evar)L);

    LLVMValueRef store_target = _llvalue((enode)L);
    if (L->autype->is_explicit_ref && op_val > OPType__assign) {
        if (is_struct(L->autype->src)) {
            // struct refs: L->value is already the pointer to struct
            store_target = _llvalue((enode)L);
        } else {
            // compound operators (+=, -=, etc): dereference the ref to modify pointed-to data
            LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
            store_target = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)L), "ref_target");
        }
    }

    enode res = null;
    bool  no_store = false;

    if (op_val <= OPType__assign) {
        res = rR;
    } else {
        // load current value
        enode cur = enode_value(L, !is_struct(canonical(L)));

        // map assign op to base op (assign_add -> add, etc.)
        //OPType base_op = op_val - (OPType__assign_add - OPType__add);

        // check for operator overload
        Au_t rec_au = is_rec((Au)cur);
        
        if (rec_au) {
            do {
                for (int i = 0; i < rec_au->members.count; i++) {
                    Au_t mem = (Au_t)rec_au->members.origin[i];
                    if (mem->operator_type == op_val) {
                        etype Lt = u(etype, mem);
                        verify(Lt, "expected user structure for member %s", mem->ident);
                        verify(Lt->autype->args.count == 2,
                            "expected 2 arguments for operator method");
                        // a vector of numbers takes the value as its own
                        // element type: boxed as it came (a f64 literal),
                        // the vector copied only its element's bytes of it
                        Au_t pe9 = null;
                        if (vec_prim_elem(L, &pe9) && is_prim((Au)rR) &&
                                canonical(rR)->autype != pe9)
                            rR = e_create(a, etype_prep(a, pe9), (Au)rR, false);
                        res = e_fn_call(a, (efunc)Lt, a(cur, rR), false, true);
                        no_store = true;
                        break;
                    }
                }
                if (no_store || !is_class(rec_au)) break;
                rec_au = rec_au->context;
                if (rec_au == typeid(Au))
                    break;
            } while (rec_au);
        }

        if (!res) {
            // coerce RHS to match LHS type — but not for pointer arithmetic
            if (!is_ptr(canonical(L)))
                rR = e_create(a, (etype)canonical(L), (Au)rR, false);

            string op_name = (string)e_str(OPType, op_val);
            res = e_op(a, op_val, op_name, (Au)L, (Au)rR);
        }
    }

    if (!no_store) {
        /* ------------------------------------------------------------
        * Phase 5: type reconciliation
        * ------------------------------------------------------------ */
        // a vector of another element type converts element-wise
        Au_t le9 = null, re9 = null;
        bool vconv9 = op_val <= OPType__assign && vec_prim_elem(L, &le9) &&
            vec_prim_elem(res, &re9) && le9 != re9;
        // class elements too, unless the source's already are the target's
        if (!vconv9 && op_val <= OPType__assign && vec_class_elem(L, &le9) &&
                vec_class_elem(res, &re9) && le9 != re9 && !inherits(re9, le9))
            vconv9 = true;
        if (vconv9) {
            efunc f_cv = (efunc)u(efunc, find_member(typeid(vector), "vector_convert",
                AU_MEMBER_FUNC, 0, false));
            res = e_fn_call(a, f_cv, a(res, e_typeid(a, etype_prep(a, le9))), false, false);
        }
        // explicit-ref assignment is a pointer store (rebind), NOT a value
        // reconcile: e_operand routes through canonical(L), which resolves
        // THROUGH the ref to the pointee (ref u8 -> u8) and fails with
        // "ref none -> u8". the enode's is_explicit_ref flag isn't always
        // propagated from the member, so check the type directly — matching
        // the compound-assign branch above (L->autype->is_explicit_ref).
        // a vector assigned into a raw @T slot hands over its origin
        Au_t rv9 = res->autype ? au_arg_type((Au)res->autype) : null;
        if ((is_explicit_ref(L) || L->autype->is_explicit_ref) && rv9 && au_is_vector(rv9))
            res = e_convert_or_cast(a, pointer(a, (Au)mem_type), res);
        if (!is_explicit_ref(L) && !L->autype->is_explicit_ref) {
            if ((ref_level((Au)res) != ref_level((Au)mem_type)) ||
                resolve(res) != resolve(mem_type))
                res = e_operand(a, (Au)res, (etype)L);
        }

        /* ------------------------------------------------------------
        * Phase 6: store
        * ------------------------------------------------------------ */
        // load variables that hold a pointer (e.g. local stack array vars):
        // res->value is the alloca slot, but the store needs the stored pointer
        if (!res->loaded && res->autype && res->autype->member_type == AU_MEMBER_VAR &&
            res->autype->src && (res->autype->src->is_pointer || res->autype->src->elements > 0) &&
            _llvalue((enode)res) && LLVMGetInstructionOpcode(_llvalue((enode)res)) == LLVMAlloca) {
            LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
            LLVMValueRef ld = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)res), "store_ptr_load");
            res = with_value(ld, enode(mod, a, autype, res->autype, loaded, true));
        }

        // for struct construction results (unloaded alloca), alias the evar
        // to the struct alloca directly instead of storing a pointer.
        //
        // gate on is_struct() (the function) rather than res->autype->is_struct
        // (the field): a local struct var like `m: mat4f` has res->autype of
        // member_type=VAR with src=mat4f, so the field check is false but
        // au_arg_type resolves to the mat4f Au_t whose is_struct field is
        // true. without this resolve, `earth.model = m` falls into the
        // lower branch and bottoms out in a plain LLVMBuildStore that
        // writes 8 bytes of the alloca pointer into the destination.
        // a built fixed array into an array slot: copy its elements
        Au_t lfx9 = L->autype ? fixed_array_of(L->autype) : null;
        if (lfx9 && res->autype && !res->loaded && array_slot(_llvalue((enode)L)) &&
            _llvalue((enode)L) != _llvalue((enode)res) &&
            LLVMGetInstructionOpcode(_llvalue((enode)res)) == LLVMAlloca &&
            fixed_array_of(res->autype) == lfx9) {
            LLVMTypeRef  at9 = LLVMGetAllocatedType(_llvalue((enode)res));
            LLVMValueRef cp9 = LLVMBuildLoad2(B, at9, _llvalue((enode)res), "array_cp");
            LLVMBuildStore(B, cp9, _llvalue((enode)L));
        } else if (res->autype && !res->loaded &&
            LLVMGetInstructionOpcode(_llvalue((enode)res)) == LLVMAlloca &&
            is_struct((Au)res->autype)) {
            if (_llvalue((enode)L) && _llvalue((enode)L) != _llvalue((enode)res)) {
                // L already has destination storage (alloca, GEP, arg, etc.)
                // copy struct data instead of aliasing. follow ->src first
                // so a variable Au_t resolves to its underlying type's
                // etype, whose lltype is the struct (not a pointer slot).
                etype st = u(etype, res->autype->src ? res->autype->src : (Au_t)res->autype);
                if (!st || !_lltype_slot(st)) st = u(etype, res->autype);
                if (!st || !_lltype_slot(st)) st = etype_prep(a, au_arg_type((Au)res->autype));
                if (st && _lltype_slot(st)) {
                    LLVMValueRef loaded = LLVMBuildLoad2(B, _lltype_slot(st), _llvalue((enode)res), "struct_cp");
                    LLVMBuildStore(B, loaded, _llvalue((enode)L));
                } else {
                    _llvalue_set((enode)L, _llvalue((enode)res));
                }
            } else {
                _llvalue_set((enode)L, _llvalue((enode)res));
            }
        } else {
            LLVMValueRef store_val = _llvalue((enode)res);
            if (!res->loaded && LLVMGetInstructionOpcode(store_val) == LLVMGetElementPtr) {
                bool skip = res->autype->elements > 0 ||
                    (is_struct(res->autype) && is_opaque((Au)au_ancestor(au_arg_type((Au)res->autype))));
                // an ELEMENT read from a sized array into a scalar
                // slot is not array decay — the value must load, or
                // the pointer bits land in the scalar (vec4f[arr[i]])
                if (skip && res->autype->elements > 0 &&
                    res->autype->src && res->autype->src->is_primitive &&
                    L->autype && !L->autype->is_pointer &&
                    au_arg_type((Au)L->autype)->elements == 0)
                    skip = false;
                if (!skip) {
                    Au_t rau = (res->autype->elements > 0 && res->autype->src)
                        ? res->autype->src : res->autype;
                    etype rt = u(etype, rau);
                    if (!rt || !_lltype_slot(rt)) rt = u(etype, au_arg_type((Au)rau));
                    if (!rt || !_lltype_slot(rt)) rt = etype_prep(a, au_arg_type((Au)rau));
                    if (rt && _lltype_slot(rt)) {
                        LLVMTypeRef load_ty = _lltype_slot(rt);
                        // if L is a pointer-sized alloca but rt is a large struct,
                        // the source is an array of pointers — load ptr, not struct
                        if (L->autype && (L->autype->is_pointer || L->autype->is_class ||
                            (L->autype->src && (L->autype->src->is_pointer || L->autype->src->is_class)))) {
                            LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
                            if (load_ty != ptr_ty && LLVMGetTypeKind(load_ty) == LLVMStructTypeKind)
                                load_ty = ptr_ty;
                        }
                        store_val = LLVMBuildLoad2(B, load_ty, store_val, "assign_load");
                    }
                }
            }
            // pointer-to-struct source → struct alloca target: memcpy the
            // struct bytes. covers:
            //   (a) loaded pointer to struct (e.g. function return)
            //   (b) struct-typed function arg used as initializer for a
            //       local struct var (`t : a`). silver marks struct args
            //       as loaded=false, but the LLVM value IS a pointer, so
            //       a plain LLVMBuildStore writes sizeof(ptr)=8 bytes of
            //       the pointer into the first 8 bytes of the struct
            //       alloca, corrupting the local — every field read then
            //       returns garbage from the pointer bit pattern.
            // a member (GEP) target needs the same copy as a local.
            // an explicit-ref slot (@T member) holds a pointer: no copy
            bool dst_is_struct = L->autype && is_struct((Au)L) && !L->autype->is_pointer &&
                                 !L->autype->is_explicit_ref && !is_explicit_ref(L);
            bool val_is_ptr    = LLVMGetTypeKind(LLVMTypeOf(store_val)) == LLVMPointerTypeKind;
            if (dst_is_struct && val_is_ptr) {
                etype st = u(etype, L->autype->src ? L->autype->src : L->autype);
                if (!st || !_lltype_slot(st)) st = etype_prep(a, au_arg_type((Au)L->autype));
                if (st && _lltype_slot(st)) {
                    u64 sz = LLVMABISizeOfType(ll_td(a), _lltype_slot(st));
                    LLVMBuildMemCpy(B, store_target, 1, store_val, 1,
                        LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), sz, false));
                } else {
                    LLVMBuildStore(B, store_val, store_target);
                }
            } else {
                LLVMBuildStore(B, store_val, store_target);
            }
        }

        // sync load so LLDB sees stored value
        //if (a->debug) {
        //    debug_emit(a);
        //    LLVMBuildLoad2(B, LLVMTypeOf(res->value), store_target, "dbg.sync");
        //}
    }

    // listen value trace: an assignment is unique per line, so force the assigned
    // value out (is_assign bypasses the per-token dedupe in the emit). this is the
    // value enode_init can't catch, since assign reuses an existing node.
    if (res) { res->is_assign = true; aether_emit_listen_value(a, res); }

#ifndef NDEBUG
    // --listen 'Class.member': print every compiled store to that member
    if (a->watch_member && !a->no_build && res && _llvalue((enode)res) && L && L->autype &&
        L->autype->member_type == AU_MEMBER_VAR && L->autype->context &&
        L->autype->ident && strcmp(L->autype->ident, a->watch_member->chars) == 0 &&
        ((Au_t)L->autype->context)->ident &&
        strcmp(((Au_t)L->autype->context)->ident, a->watch_class->chars) == 0) {
        LLVMMetadataRef dloc = LLVMGetCurrentDebugLocation2(B);
        unsigned wline = dloc ? LLVMDILocationGetLine(dloc) : 0;
        LLVMTypeRef  vt = LLVMTypeOf(_llvalue((enode)res));
        LLVMTypeKind vk = LLVMGetTypeKind(vt);
        LLVMTypeRef  i32_ty = LLVMInt32TypeInContext(a->module_ctx);
        LLVMTypeRef  dbl_ty = LLVMDoubleTypeInContext(a->module_ctx);
        const char*  conv = "%p";
        LLVMValueRef arg  = _llvalue((enode)res);
        if (vk == LLVMIntegerTypeKind) {
            unsigned bits = LLVMGetIntTypeWidth(vt);
            if      (bits <  32) { arg = LLVMBuildZExt(B, _llvalue((enode)res), i32_ty, ""); conv = "%i"; }
            else if (bits == 32) { conv = "%i"; }
            else                 { conv = "%lli"; }
        } else if (vk == LLVMFloatTypeKind)  { arg = LLVMBuildFPExt(B, _llvalue((enode)res), dbl_ty, ""); conv = "%f"; }
        else if   (vk == LLVMDoubleTypeKind) { conv = "%f"; }
        char wmsg[256];
        snprintf(wmsg, sizeof(wmsg), "WATCH %s.%s = %s @%u\n",
            a->watch_class->chars, a->watch_member->chars, conv, wline);
        LLVMTypeRef  i8ptr     = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef gstr      = LLVMBuildGlobalStringPtr(B, wmsg, "");
        LLVMTypeRef  printf_ty = LLVMFunctionType(i32_ty, &i8ptr, 1, 1);
        LLVMValueRef printf_fn = LLVMGetNamedFunction(a->module_ref, "printf");
        if (!printf_fn)
            printf_fn = LLVMAddFunction(a->module_ref, "printf", printf_ty);
        LLVMValueRef wargs[] = { gstr, arg };
        LLVMBuildCall2(B, printf_ty, printf_fn, wargs, 2, "");
    }
#endif

    /* ------------------------------------------------------------
     * Phase 6.5: mark AF bit for direct member field assignment
     * skip inside init bodies — those are default values, not user-set prop-pairs
     * ------------------------------------------------------------ */
    efunc _p65_fn = context_func(a);
    bool  _in_init = _p65_fn && _p65_fn->autype && strcmp(_p65_fn->autype->ident, "init") == 0;
    if (!_in_init && !no_store && is_member_slot && _llvalue((enode)L) && L->autype &&
        L->autype->context && L->autype->member_type == AU_MEMBER_VAR &&
        LLVMGetInstructionOpcode(_llvalue((enode)L)) == LLVMGetElementPtr) {
        Au_t parent_type = (Au_t)L->autype->context;
        bool has_fbits = parent_type && parent_type->is_class &&
            !parent_type->is_system && !parent_type->is_c && !parent_type->is_au_native &&
            parent_type->module != typeid(Au)->module;
        if (has_fbits) {
            etype parent_etype = u(etype, parent_type);
            if (parent_etype && _lltype_slot(parent_etype)) {
                int idx = fbits_index(parent_type, L->autype);
                if (idx >= 0 && idx < AF_WORDS * 64) {
                    u64 masks[AF_WORDS] = { 0 };
                    masks[idx / 64] = 1ULL << (idx % 64);
                    LLVMValueRef base_ptr = LLVMGetOperand(_llvalue((enode)L), 0);
                    enode parent_node = with_value(base_ptr, enode(mod, a, autype, parent_type, loaded, false));
                    mark_set(parent_node, masks);
                }
            }
        }
    }

    /* ------------------------------------------------------------
     * Phase 7: lifetime management
     * ------------------------------------------------------------ */
    // aether rule: stores to THE INIT TARGET's own members are RAW —
    // hold_members owns them at construction end. any other object's
    // members (delegates, other instances of the same class) still retain.
    // self test = the store's GEP base is init's `a` (param 0), either
    // directly or loaded from param 0's shadow alloca.
    // deferred-init classes (is_user_init) already took ownership of their
    // members at construction — their init runs LATER, as a normal method,
    // so its stores must own what they assign like any other method's
    Au_t _p7_cls = (_p65_fn && _p65_fn->autype) ? _p65_fn->autype->context : null;
    bool _p7_deferred = _p7_cls && _p7_cls->is_user_init;
    bool _p7_self_init = false;
    // a construct runs in the same window: hold_members follows it too
    bool _p7_ctor = (_in_init && !_p7_deferred) || (_p65_fn && _p65_fn->autype &&
        _p65_fn->autype->member_type == AU_MEMBER_CONSTRUCT &&
        !_p65_fn->autype->is_default);
    if (_p7_ctor && is_member_slot && _llvalue((enode)L) &&
        LLVMGetInstructionOpcode(_llvalue((enode)L)) == LLVMGetElementPtr &&
        _p65_fn && _llvalue((enode)_p65_fn)) {
        LLVMValueRef _p7_base = LLVMGetOperand(_llvalue((enode)L), 0);
        LLVMValueRef _p7_self = LLVMGetParam(_llvalue((enode)_p65_fn), 0);
        if (_p7_base == _p7_self)
            _p7_self_init = true;
        else if (LLVMIsALoadInst(_p7_base)) {
            LLVMValueRef _p7_src = LLVMGetOperand(_p7_base, 0);
            if (LLVMIsAAllocaInst(_p7_src))
                for (LLVMUseRef _p7_u = LLVMGetFirstUse(_p7_self); _p7_u;
                     _p7_u = LLVMGetNextUse(_p7_u)) {
                    LLVMValueRef _p7_usr = LLVMGetUser(_p7_u);
                    if (LLVMIsAStoreInst(_p7_usr) &&
                        LLVMGetOperand(_p7_usr, 1) == _p7_src) {
                        _p7_self_init = true;
                        break;
                    }
                }
        }
    }
    if ((is_class_set || is_shaped_slot) && is_member_slot && !_p7_self_init) {
        if (is_class_set && is_reassign_op && !a->init_props_retain_skip) retain(L);
        // the old value goes to the pool, not freed here: a local
        // naming it (got : events, then events = new) keeps it a while
        if (prev_value) {
            LLVMTypeRef  ptr_t = LLVMPointerTypeInContext(a->module_ctx, 0);
            LLVMTypeRef  rel_t = LLVMFunctionType(ptr_t, &ptr_t, 1, 0);
            LLVMValueRef rel   = LLVMGetNamedFunction(a->module_ref, "au_release");
            if (!rel) rel = LLVMAddFunction(a->module_ref, "au_release", rel_t);
            LLVMBuildCall2(B, rel_t, rel, &prev_value, 1, "");
        }
    }

    // `new T[N]` vector allocations stored into a member field need a hold so
    // auto_free doesn't reclaim the backing buffer while the object lives.
    // the RES side must BE a managed allocation (shaped alloc or class) —
    // a raw pointer stored into a shaped slot has no Au header to hold
    // a GEP is an interior address: no Au header lives there
    bool res_is_interior = res && _llvalue((enode)res) &&
        LLVMIsAGetElementPtrInst(_llvalue((enode)res));
    bool res_is_vector = !no_store && is_member_slot && !a->no_build &&
        res && res->autype && !res_is_interior &&
        ((res->autype->traits & AU_TRAIT_SHAPED) ||
         (is_shaped_slot && res->autype->src && res->autype->src->is_class &&
          !res->autype->src->is_c));
    if (res_is_vector && !a->no_build) {
        efunc fn_hold = (efunc)u(efunc,
            find_member(etypeid(Au)->autype, "hold", AU_MEMBER_FUNC, 0, true));
        e_fn_call(a, fn_hold, a(res), false, false);
    }

    return res;
}


AU_EXPORT none etype_implement(etype t, bool);

etype etype_ptr(aether a, Au_t au, enode eshape) {
    type_guard;
    verify(au && (isa(au) == typeid(Au_t_f)), "ptr requires Au_t, given %s", isa(au)->ident);
    verify(isa(au) != typeid(etype), "etype_ptr unexpected type");
    // aliases share their ptr with the target — no separate ref wrapper
    while (au && au->is_alias && au->src && au->src != au)
        au = au->src;
    Au_t au_ptr = au->ptr;
    if (!eshape && !au_ptr) {
        au->ptr = def(null, null, AU_MEMBER_TYPE, 0);
        au->ptr->is_pointer  = true;
        au->ptr->src = au;
        au_ptr = au->ptr;
    } else if (eshape) {
        // we can use Au_t with enode as well as literal shape for data-shape
        // AU_TRAIT_SHAPED marks this as `new T[N]` (or similar shaped alloc),
        // so the indexing dispatch never tries to call T's getter on it —
        // shaped operands always use raw pointer arithmetic.
        au_ptr = def(null, null, AU_MEMBER_TYPE, AU_TRAIT_SHAPED);
        au_ptr->is_pointer  = true;
        au_ptr->src = au;
        // when the shape is a literal int or shape, propagate the element
        // count so this looks like a real fixed-size array (matches what
        // `local Type[N]` produces via e_stack_array). without this, `new T[N]`
        // is just a plain pointer and downstream code can't tell the size.
        if (eshape && eshape->literal) {
            Au_t lit_type = isa(eshape->literal);
            if (lit_type == typeid(i64))
                au_ptr->elements = (i32)*(i64*)eshape->literal;
            else if (lit_type == typeid(i32))
                au_ptr->elements = *(i32*)eshape->literal;
            else if (lit_type == typeid(shape))
                au_ptr->elements = (i32)shape_total((shape)eshape->literal);
        }
    }

    if (!u(etype, au_ptr)) {
        etype t = etype(mod, a, autype, au_ptr);
        if (eshape) {
            t->meta_b = (Au)hold(eshape);
        }
    }

    return u(etype, au_ptr);
}

AU_EXPORT etype shape_pointer(aether mod, Au a, enode eshape) {
    Au_t au = au_arg(a);
    if (au->member_type == AU_MEMBER_VAR)
        return etype_ptr(mod, au->src, eshape);
    
    return etype_ptr(mod, au, eshape);
}

AU_EXPORT etype pointer(aether mod, Au a) {
    type_guard;
    Au_t au = au_arg(a);
    if (au->member_type == AU_MEMBER_VAR)
        return etype_ptr(mod, au->src, null);

    return etype_ptr(mod, au, null);
}

etype _etype_traits(Au input, int traits, bool poly) {
    Au_t au;
    bool is_etype = false;
    aether a = null;
    if (isa(input) == typeid(etype)) {
        verify(lltype((etype)input), "no type found on %o 1", a);
        au = ((etype)input)->autype;
        a  = ((etype)input)->mod;
        is_etype = true;
    }
    else if (isa(input) == typeid(enode)) {
        au = ((enode)input)->autype;
        a  = ((enode)input)->mod;
    }
    else if (isa(input) == typeid(Au_t_f)) {
        verify(lltype(etypeid(Au_t_f)), "no type found on %o 2", input);
        au = (Au_t)input;
    }
    verify(au, "unhandled input");
    verify(a, "type context unknown");
    // aliases forward to their target's traits
    while (au && au->is_alias && au->src && au->src != au)
        au = au->src;
    if (poly) {
        Au_t walk = au;
        while (walk) {
            if ((walk->traits & traits) == traits)
                return u(etype, au);
            if (walk->context == walk || walk == typeid(Au)) break;
            walk = walk->context;
        }
        return null;
    }
    etype u = u(etype, au);
    return (u->autype->traits & traits) == traits ? u : null;
}

AU_EXPORT etype etype_traits(Au input, int traits) {
    return _etype_traits(input, traits, false);
}

/// C type rules implemented
AU_EXPORT etype determine_rtype(aether a, OPType optype, etype L, etype R) {
    if (optype >= OPType__bind && optype <= OPType__assign_left)
        return canonical(L);  // Assignment operations always return the type of the left operand

    // comparisons ALWAYS return bool
    switch (optype) {
        case OPType__equal:
        case OPType__not_equal:
        case OPType__less:
        case OPType__less_eq:
        case OPType__greater:
        case OPType__greater_eq:
            return etypeid(bool);

        default:
            break;
    }

    if (optype == OPType__value_default ||
        optype == OPType__cond_value    ||
        optype == OPType__or            ||
        optype == OPType__and           ||
        optype == OPType__xor) {
        if (is_bool(L) && is_bool(R))
            return etypeid(bool);  // Logical operations on booleans return boolean
        // For bitwise operations, fall through to numeric promotion
    }

    // Numeric type promotion
    if (is_realistic(L) || is_realistic(R)) {
        // If either operand is float, result is float
        if (is_double(L) || is_double(R))
            return etypeid(f64);
        else
            return etypeid(f32);
    }

    // Integer promotion
    // an argument's own entry has no size: its type's
    Au_t L_ty = au_arg_type((Au)L);
    Au_t R_ty = au_arg_type((Au)R);
    int L_size = L_ty ? L_ty->abi_size : L->autype->abi_size;
    int R_size = R_ty ? R_ty->abi_size : R->autype->abi_size;
    if (L_size > R_size)
        return canonical(L);
    else if (R_size > L_size)
        return canonical(R);

    bool L_signed = is_sign(L);
    bool R_signed = is_sign(R);
    if (L_signed && R_signed)
        return canonical(L);  // Both same size and signed
    else if (!L_signed && !R_signed)
        return canonical(L);  // Both same size and unsigned
    
    return canonical(L_signed ? R : L);  // Same size, one signed one unsigned
}

// one LLVM context per core; a type registers into every context at once
#define ll_n(a) ((a)->ncores ? (a)->ncores : 1)


AU_EXPORT LLVMTargetDataRef ll_td(aether a) {
    ARef td = a->target_datas[core_index((Au)a)];
    return td ? (LLVMTargetDataRef)td : ll_td(a);
}

AU_EXPORT LLVMContextRef ll_ctx(aether a, int core) {
    array c = a->ctxs;
    return (c && core < c->count && c->origin[core]) ?
        (LLVMContextRef)c->origin[core] : a->module_ctx;
}

AU_EXPORT LLVMModuleRef ll_mod(aether a, int core) {
    array m = a->mods;
    return (m && core < m->count && m->origin[core]) ?
        (LLVMModuleRef)m->origin[core] : a->module_ref;
}

// the slot belongs to the thread doing the emitting, never to whoever
// happened to create the node
AU_EXPORT int core_index(Au o) {
    return au_codegen_active ? au_codegen_active->core : 0;
}

AU_EXPORT void _lltype_set(etype e, LLVMTypeRef v) {
    emit_guard;
    e->lltypes[core_index((Au)e)] = (ARef)v;
}

LLVMTypeRef _lltype_slot(etype e) {
    return ((LLVMTypeRef)e->lltypes[core_index((Au)e)]);
}


// one Au_t, one set of LLVM types. a second etype for the same Au_t shares
// what the registered one already built instead of making a rival type
static bool ll_share_owner(aether a, etype t) {
    etype owner = u(etype, t->autype);
    if (!owner || owner == t || !owner->lltypes[0]) return false;
    for (int i = 0; i < ll_n(a); i++)
        t->lltypes[i] = owner->lltypes[i];
    return true;
}

// an owner with every core's slot built is shared with no lock taken
static bool ll_share_ready(aether a, etype t) {
    etype owner = u(etype, t->autype);
    if (!owner || owner == t) return false;
    for (int i = 0; i < ll_n(a); i++)
        if (!owner->lltypes[i]) return false;
    for (int i = 0; i < ll_n(a); i++)
        t->lltypes[i] = owner->lltypes[i];
    return true;
}

// every creator below writes one type per context, under the emit lock
#define ll_creator(NAME, EXPR) \
    LLVMTypeRef NAME(aether a, etype t) { \
        if (ll_share_ready(a, t)) return _lltype_slot(t); \
        type_guard; \
        if (ll_share_owner(a, t)) return _lltype_slot(t); \
        for (int i = 0; i < ll_n(a); i++) { \
            LLVMContextRef c = ll_ctx(a, i); (void)c; \
            t->lltypes[i] = (ARef)EXPR; \
        } \
        return _lltype_slot(t); \
    }

ll_creator(ll_ptr,  LLVMPointerTypeInContext(c, 0))
ll_creator(ll_f32,  LLVMFloatTypeInContext (c))
ll_creator(ll_f64,  LLVMDoubleTypeInContext(c))
ll_creator(ll_void, LLVMVoidTypeInContext  (c))
ll_creator(ll_bf16, LLVMBFloatTypeInContext(c))
ll_creator(ll_fp16, LLVMHalfTypeInContext  (c))
ll_creator(ll_sz,   LLVMIntPtrTypeInContext(c, ll_td(a)))

AU_EXPORT LLVMTypeRef ll_int(aether a, etype t, int bits) {
    if (ll_share_ready(a, t)) return _lltype_slot(t);
    type_guard;
    if (ll_share_owner(a, t)) return _lltype_slot(t);
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        t->lltypes[i] = (ARef)LLVMIntTypeInContext(ll_ctx(a, i), bits);
    return _lltype_slot(t);
}

AU_EXPORT LLVMTypeRef ll_named(aether a, etype t, symbol name) {
    type_guard;
    if (ll_share_owner(a, t)) return _lltype_slot(t);
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        t->lltypes[i] = (ARef)LLVMStructCreateNamed(ll_ctx(a, i), name);
    return _lltype_slot(t);
}

AU_EXPORT LLVMTypeRef ll_array(aether a, etype t, etype src, int elements) {
    type_guard;
    if (ll_share_owner(a, t)) return _lltype_slot(t);
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        t->lltypes[i] = (ARef)LLVMArrayType(_lltype_core(src, i), elements);
    return _lltype_slot(t);
}

// alias/enum: share the source type, per context
AU_EXPORT LLVMTypeRef ll_same(aether a, etype t, etype src) {
    type_guard;
    if (ll_share_owner(a, t)) return _lltype_slot(t);
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        t->lltypes[i] = (ARef)_lltype_core(src, i);
    return _lltype_slot(t);
}

// a struct's bytes by System V class: 1 float, 2 double, 3 integer
static bool abi_classify(LLVMTargetDataRef td, LLVMTypeRef t, u64 at,
                         int* cls) {
    LLVMTypeKind k = LLVMGetTypeKind(t);
    if (k == LLVMStructTypeKind) {
        unsigned n = LLVMCountStructElementTypes(t);
        for (unsigned i = 0; i < n; i++)
            if (!abi_classify(td, LLVMStructGetTypeAtIndex(t, i),
                    at + LLVMOffsetOfElement(td, t, i), cls))
                return false;
        return true;
    }
    if (k == LLVMArrayTypeKind) {
        LLVMTypeRef e  = LLVMGetElementType(t);
        u64         sz = LLVMABISizeOfType(td, e);
        for (unsigned i = 0; i < LLVMGetArrayLength(t); i++)
            if (!abi_classify(td, e, at + i * sz, cls)) return false;
        return true;
    }
    u64 sz = LLVMStoreSizeOfType(td, t);
    // a field across an eightbyte is memory class: left as declared
    if (sz == 0 || (at % 8) + sz > 8) return false;
    LLVMTypeKind ek = k == LLVMVectorTypeKind ?
        LLVMGetTypeKind(LLVMGetElementType(t)) : k;
    int c = ek == LLVMFloatTypeKind ? 1 : ek == LLVMDoubleTypeKind ? 2 : 3;
    int* e = &cls[at / 8];
    *e = (*e == 0 || *e == c) ? c : 3;
    return true;
}

// the same classes from silver's own fields, before the llvm body
// exists: silver structs are packed, a field follows the last
static bool abi_classify_au(Au_t t, u64* at, int* cls) {
    Au_t b = au_arg_type((Au)t);
    if (!b) return false;
    if (b->is_struct && !b->is_pointer) {
        for (int i = 0; i < b->members.count; i++) {
            Au_t m = (Au_t)b->members.origin[i];
            if (!m || m->member_type != AU_MEMBER_VAR || m->is_static)
                continue;
            int n = m->elements > 0 ? m->elements : 1;
            for (int e = 0; e < n; e++)
                if (!abi_classify_au(m->src, at, cls)) return false;
        }
        return true;
    }
    u64 sz = (b->is_pointer || b->is_class) ? 8 : (u64)b->typesize;
    if (sz == 0 || sz > 8 || (*at % 8) + sz > 8 || *at >= 16) return false;
    int c = b->is_realistic ? (sz == 8 ? 2 : 1) : 3;
    int* e = &cls[*at / 8];
    *e = (*e == 0 || *e == c) ? c : 3;
    *at += sz;
    return true;
}

// the register shape clang returns a small struct in on x86_64
static LLVMTypeRef abi_ret(aether a, LLVMContextRef ctx, LLVMTypeRef st,
                           etype rt) {
    if (!st || LLVMGetTypeKind(st) != LLVMStructTypeKind) return st;
    if (!a->target_triple || !strstr(a->target_triple, "x86_64") ||
            strstr(a->target_triple, "windows") ||
            strstr(a->target_triple, "mingw"))
        return st;
    int cls[2] = { 0, 0 };
    u64 size   = 0;
    // a body not built yet is never measured: llvm keeps the size
    if (LLVMIsOpaqueStruct(st)) {
        if (!rt || !abi_classify_au(rt->autype, &size, cls)) return st;
    } else {
        LLVMTargetDataRef td = ll_td(a);
        size = LLVMABISizeOfType(td, st);
        if (size == 0 || size > 16) return st;
        if (!abi_classify(td, st, 0, cls)) return st;
    }
    if (size == 0 || size > 16) return st;
    LLVMTypeRef parts[2];
    int         n = (int)((size + 7) / 8);
    for (int i = 0; i < n; i++) {
        u64 bytes = size - i * 8 < 8 ? size - i * 8 : 8;
        if (cls[i] == 2)
            parts[i] = LLVMDoubleTypeInContext(ctx);
        else if (cls[i] == 1)
            parts[i] = bytes > 4
                ? LLVMVectorType(LLVMFloatTypeInContext(ctx), 2)
                : LLVMFloatTypeInContext(ctx);
        else
            parts[i] = LLVMIntTypeInContext(ctx, (unsigned)(bytes * 8));
    }
    return n == 1 ? parts[0] : LLVMStructTypeInContext(ctx, parts, 2, 0);
}

AU_EXPORT LLVMTypeRef ll_fn(aether a, etype t, etype rtype, etype* args, int n_args, bool va) {
    type_guard;
    if (ll_share_owner(a, t)) return _lltype_slot(t);
    emit_guard;
    LLVMTypeRef* at = calloc(n_args + 1, sizeof(LLVMTypeRef));
    for (int i = 0; i < ll_n(a); i++) {
        for (int j = 0; j < n_args; j++)
            at[j] = _lltype_core(args[j], i);
        t->lltypes[i] = (ARef)LLVMFunctionType(
            rtype ? abi_ret(a, ll_ctx(a, i), _lltype_core(rtype, i), rtype)
                  : LLVMVoidTypeInContext(ll_ctx(a, i)),
            at, n_args, va);
    }
    free(at);
    return _lltype_slot(t);
}

AU_EXPORT LLVMTypeRef ll_wrap_array(aether a, etype t, int elements) {
    type_guard;
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        t->lltypes[i] = (ARef)LLVMArrayType((LLVMTypeRef)t->lltypes[i], elements);
    return _lltype_slot(t);
}

// a struct field, described so it can be rebuilt in every context
AU_EXPORT LLVMTypeRef ll_field_at(aether a, ll_field* f, int core) {
    LLVMTypeRef v = f->percore ? f->percore[core] :
                    f->bits    ? LLVMIntTypeInContext(ll_ctx(a, core), f->bits) :
                    f->raw     ? ((LLVMTypeRef)f->e->lltypes[core]) : _lltype_core(f->e, core);
    if (v && f->arr && LLVMGetTypeKind(v) != LLVMArrayTypeKind)
        v = LLVMArrayType(v, f->elements);
    return v;
}

AU_EXPORT void ll_body(aether a, etype t, ll_field* fields, int n, bool packed) {
    type_guard;
    emit_guard;
    // C records pad to the compiler-reported ABI size (unions, skipped fields)
    u64 want = t->autype && t->autype->is_c && t->autype->is_struct ?
        t->autype->typesize : 0;
    LLVMTypeRef* ft = calloc(n + 2, sizeof(LLVMTypeRef));
    for (int i = 0; i < ll_n(a); i++) {
        for (int j = 0; j < n; j++)
            ft[j] = ll_field_at(a, &fields[j], i);
        int nn = n;
        if (want) {
            LLVMTypeRef probe = LLVMStructTypeInContext(ll_ctx(a, i), ft, n, packed);
            u64 have = LLVMABISizeOfType(ll_td(a), probe);
            if (have < want)
                ft[nn++] = LLVMArrayType(LLVMInt8TypeInContext(ll_ctx(a, i)), want - have);
        }
        LLVMStructSetBody((LLVMTypeRef)t->lltypes[i], ft, nn, packed);
    }
    free(ft);
}

// a named struct with no etype of its own, one per context
AU_EXPORT LLVMTypeRef* ll_named_raw(aether a, symbol name, ll_field* fields, int n, bool packed) {
    type_guard;
    emit_guard;
    LLVMTypeRef* out = calloc(ll_n(a), sizeof(LLVMTypeRef));
    LLVMTypeRef* ft  = calloc(n + 1, sizeof(LLVMTypeRef));
    for (int i = 0; i < ll_n(a); i++) {
        out[i] = LLVMStructCreateNamed(ll_ctx(a, i), name);
        for (int j = 0; j < n; j++)
            ft[j] = ll_field_at(a, &fields[j], i);
        LLVMStructSetBody(out[i], ft, n, packed);
    }
    free(ft);
    return out;
}

// value, entry block and debug metadata: one slot per core on the node
AU_EXPORT void _llvalue_set(enode n, LLVMValueRef v) {
    n->values[core_index((Au)n)] = (ARef)v;
}

// a literal carries no context of its own — rebuild it for whichever
// core asks, so shared constant nodes work on every worker
AU_EXPORT LLVMValueRef _llvalue(enode n) {
    int          core = core_index((Au)n);
    LLVMValueRef v    = (LLVMValueRef)n->values[core];
    if (!v && n->literal && n->values[0]) {
        aether a     = au_active(n->mod);
        enode  fresh = e_operand(a, n->literal, canonical((etype)n));
        v = (LLVMValueRef)fresh->values[core];
        n->values[core] = (ARef)v;
    }
    return v;
}

// the entry block belongs to whichever core is emitting the body; create
// it on first use so a worker never positions the builder at null
AU_EXPORT LLVMBasicBlockRef _llentry(enode n) {
    int core = core_index((Au)n);
    LLVMBasicBlockRef bb = (LLVMBasicBlockRef)n->entries[core];
    if (!bb && n->values[core]) {
        aether a = au_active(n->mod);
        string label = f(string, "%s_entry",
            n->autype && n->autype->ident ? n->autype->ident : "fn");
        bb = LLVMAppendBasicBlockInContext(
            ll_ctx(a, core), (LLVMValueRef)n->values[core], label->chars);
        n->entries[core] = (ARef)bb;
    }
    return bb;
}

void lldebug_set(etype e, LLVMMetadataRef v) { e->lldebugs [core_index((Au)e)] = (ARef)v; }
void llscope_set(etype e, LLVMMetadataRef v) { e->llscopes [core_index((Au)e)] = (ARef)v; }
void lldbg_set  (enode n, LLVMMetadataRef v) { n->last_dbgs[core_index((Au)n)] = (ARef)v; }
LLVMMetadataRef _lldebug(etype e) { return (LLVMMetadataRef)e->lldebugs[core_index((Au)e)]; }
LLVMMetadataRef _llscope(etype e) { return (LLVMMetadataRef)e->llscopes[core_index((Au)e)]; }
LLVMMetadataRef _lldbg  (enode n) { return ((LLVMMetadataRef)n->last_dbgs[core_index((Au)n)]); }

// every creator below writes one value per module, under the emit lock
AU_EXPORT void ll_const_int(aether a, enode n, etype t, unsigned long long v, bool sext) {
    type_guard;
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        n->values[i] = (ARef)LLVMConstInt(_lltype_core(t, i), v, sext);
}

AU_EXPORT void ll_const_real(aether a, enode n, etype t, double v) {
    type_guard;
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        n->values[i] = (ARef)LLVMConstReal(_lltype_core(t, i), v);
}

AU_EXPORT void ll_const_null(aether a, enode n, etype t) {
    type_guard;
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        n->values[i] = (ARef)LLVMConstNull(_lltype_core(t, i));
}

// a type made while its return struct had no body gets the struct's
// C register shape now, before the function exists
static void ll_fn_retype(aether a, etype ft, etype rt) {
    for (int i = 0; i < ll_n(a); i++) {
        LLVMTypeRef f  = (LLVMTypeRef)ft->lltypes[i];
        LLVMTypeRef r  = f ? LLVMGetReturnType(f) : null;
        // only a named struct is still undecided; a shape is final
        if (!r || LLVMGetTypeKind(r) != LLVMStructTypeKind ||
                !LLVMGetStructName(r))
            continue;
        LLVMTypeRef sh = abi_ret(a, ll_ctx(a, i), r, rt);
        if (!sh || sh == r) continue;
        unsigned     n  = LLVMCountParamTypes(f);
        LLVMTypeRef* pt = calloc(n + 1, sizeof(LLVMTypeRef));
        LLVMGetParamTypes(f, pt);
        ft->lltypes[i] = (ARef)LLVMFunctionType(sh, pt, n,
            LLVMIsFunctionVarArg(f));
        free(pt);
    }
}

// function declaration, one per module; fn's own lltype is the signature
AU_EXPORT void ll_func(aether a, enode n, etype ft, symbol name) {
    type_guard;
    emit_guard;
    for (int i = 0; i < ll_n(a); i++) {
        LLVMModuleRef m = ll_mod(a, i);
        LLVMValueRef  f = LLVMGetNamedFunction(m, name);
        if (!f) f = LLVMAddFunction(m, name, ((LLVMTypeRef)ft->lltypes[i]));
        n->values[i] = (ARef)f;
    }
}

// constant field address inside a global — no builder, so every core can hold it
AU_EXPORT void ll_const_gep(aether a, enode n, etype st, enode base, int index) {
    type_guard;
    emit_guard;
    for (int i = 0; i < ll_n(a); i++) {
        LLVMTypeRef  i32_ty = LLVMInt32TypeInContext(ll_ctx(a, i));
        LLVMValueRef idx[2] = {
            LLVMConstInt(i32_ty, 0, 0),
            LLVMConstInt(i32_ty, index, 0) };
        n->values[i] = (ARef)LLVMConstInBoundsGEP2(
            _lltype_core(st, i), (LLVMValueRef)base->values[i], idx, 2);
    }
}

AU_EXPORT void ll_param(aether a, enode n, enode fn, int index) {
    emit_guard;
    for (int i = 0; i < ll_n(a); i++)
        n->values[i] = (ARef)LLVMGetParam((LLVMValueRef)fn->values[i], index);
}

// entry block: only the core building the body may define the function
AU_EXPORT void ll_entry(aether a, enode n, symbol label) {
    emit_guard;
    int core = core_index((Au)n);
    n->entries[core] = (ARef)LLVMAppendBasicBlockInContext(
        ll_ctx(a, core), (LLVMValueRef)n->values[core], label);
}

AU_EXPORT void ll_linkage(aether a, enode n, LLVMLinkage linkage) {
    emit_guard;
    int  core  = core_index((Au)n);
    bool split = ll_n(a) > 1 && linkage == LLVMInternalLinkage;
    LLVMValueRef v = (LLVMValueRef)n->values[core];
    LLVMSetLinkage(v, split ? LLVMExternalLinkage : linkage);
    if (split) LLVMSetVisibility(v, LLVMHiddenVisibility);
}

AU_EXPORT LLVMValueRef LLVMFetchGlobal(LLVMModuleRef module_ref, LLVMTypeRef type, cstr name);

// core 0 owns the storage; the other modules get a plain declaration.
// split builds cannot use internal linkage — it becomes external+hidden.
// PE is decided by the TARGET, not by the host we happen to run on: a
// cross build for windows needs the import/export storage classes too
// one process builds for one machine, and an imported model carries its own
// aether — so the target is recorded once rather than read per instance
static bool g_target_pe;

static bool target_is_pe(aether a) {
    if (g_target_pe) return true;
    return a->target_triple && (strstr(a->target_triple, "windows") ||
                                strstr(a->target_triple, "mingw"));
}

void ll_global(aether a, enode n, etype t, symbol name,
        bool external, bool reuse, bool set_init) {
    type_guard;
    emit_guard;
    bool split = ll_n(a) > 1;
    for (int i = 0; i < ll_n(a); i++) {
        LLVMModuleRef m  = ll_mod(a, i);
        LLVMTypeRef   ty = _lltype_core(t, i);
        LLVMValueRef  g  = reuse ? LLVMGetNamedGlobal(m, name) : null;
        if (!g) {
            g = (external || i > 0) ? LLVMFetchGlobal(m, ty, (cstr)name) :
                                      LLVMAddGlobal   (m, ty, (cstr)name);
            LLVMSetLinkage(g, (external || split) ?
                LLVMExternalLinkage : LLVMInternalLinkage);
            // elf-only: on pe the export table decides, and llvm rejects a
            // dllexport that is not default/protected visibility
            // a persist slot stays visible: the host finds it by dlsym
            bool persist = n && n->autype && n->autype->is_persist;
            if (!target_is_pe(a) && !external && split && !persist)
                LLVMSetVisibility(g, LLVMHiddenVisibility);
            if (target_is_pe(a)) {
            // pe reaches a global defined elsewhere through its import thunk;
            // one we initialize here is ours, so it stays a definition -- and
            // ours must be exported, or an importing module cannot bind it
            // set_init is what says we define it here: export those, import
            // the rest. both flags are set for a module's own type info
            // set_init marks it as ours. core 0 holds the storage and exports
            // it; the other cores of this module link into the same dll, so
            // they declare it plainly -- importing it there is LNK4217
            if (set_init)
                { if (i == 0) LLVMSetDLLStorageClass(g, LLVMDLLExportStorageClass); }
            else if (external)
                LLVMSetDLLStorageClass(g, LLVMDLLImportStorageClass);
            }
            if (set_init && i == 0) LLVMSetInitializer(g, LLVMConstNull(ty));
        }
        n->values[i] = (ARef)g;
    }
}

LLVMTypeRef _lltype_core(etype e, int core) {
    aether a = au_active(e->mod);
    Au_t  au = e->autype;

    if (e->autype->member_type == AU_MEMBER_VAR) {
        e = u(etype, e->autype->src);
        au = e->autype;
    }

    while (au && (!e || (e && !((LLVMTypeRef)e->lltypes[core])))) {
        au = au->src;
        e  = u(etype, au);
    }

    if (!e) e = u(etype, au);

    if (e->autype->is_class) {
        verify(e->autype->ptr, "expected ptr for class");
        e = u(etype, e->autype->ptr);
        verify(e, "resolution failure on %o", au);
    }

    verify((LLVMTypeRef)e->lltypes[core], "no type found on %o", e);
    return ((LLVMTypeRef)e->lltypes[core]);
}

AU_EXPORT LLVMTypeRef _lltype(etype e) {
    return _lltype_core(e, core_index((Au)e));
}

enode aether_e_or (aether a, Au L, Au R) { return e_op(a, OPType__or,  string("or"),  L, R); }
enode aether_e_xor(aether a, Au L, Au R) { return e_op(a, OPType__xor, string("xor"), L, R); }
enode aether_e_and(aether a, Au L, Au R) { return e_op(a, OPType__and, string("and"), L, R); }
AU_EXPORT enode aether_e_add(aether a, Au L, Au R) {
    return e_op(a, OPType__add, string("add"), L, R);
}
enode aether_e_sub(aether a, Au L, Au R) { return e_op(a, OPType__sub, string("sub"), L, R); }
enode aether_e_mul(aether a, Au L, Au R) { return e_op(a, OPType__mul, string("mul"), L, R); }

AU_EXPORT enode aether_e_div(aether a, Au L, Au R) {
    return e_op(a, OPType__div, string("div"), L, R);
}

AU_EXPORT enode aether_value_default(aether a, Au L, Au R) {
    return e_op(a, OPType__value_default, string("value_default"), L, R);
}

AU_EXPORT enode aether_cond_value   (aether a, Au L, Au R) {
    return e_op(a, OPType__cond_value, string("cond_value"), L, R);
}


AU_EXPORT enode aether_e_inherits(aether a, enode L, Au R) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(bool));

    // Get the type pointer for L
    enode L_type =  e_offset(a, L, _i64(-sizeof(Au)), false);
    enode L_ptr  =    e_load(a, L, null);
    enode R_ptr  = e_operand(a, R, null);

    // Create basic blocks for the loop
    LLVMBasicBlockRef block      = LLVMGetInsertBlock(B);
    LLVMValueRef      fn         = LLVMGetBasicBlockParent(block);
    LLVMBasicBlockRef loop_block = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "inherit_loop");
    LLVMBasicBlockRef exit_block = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "inherit_exit");

    // Branch to the loop block
    LLVMBuildBr(B, loop_block);

    // Loop block
    LLVMPositionBuilderAtEnd(B, loop_block);
    LLVMValueRef phi = LLVMBuildPhi(B, lltype(L_ptr), "current_type");
    LLVMAddIncoming(phi, &(LLVMValueRef){_llvalue((enode)L_ptr)}, &block, 1);

    // Compare current type with R_type
    enode cmp       = e_cmp_op(a, OPType__equal, value(L_ptr, phi), R_ptr);

    // Load the parent pointer (assuming it's the first member of the type struct)
    enode parent    = e_load(a, value(L_ptr, phi), null);

    // Check if parent is null
    enode is_null   = e_cmp_op(a, OPType__equal,
        parent, value(parent, LLVMConstNull(lltype(parent))));

    // Create the loop condition
    enode not_cmp   = e_not(a, cmp);
    enode not_null  = e_not(a, is_null);
    enode loop_cond = e_and(a, (Au)not_cmp, (Au)not_null);

    // Branch based on the loop condition
    LLVMBuildCondBr(B, _llvalue((enode)loop_cond), loop_block, exit_block);

    // Update the phi enode
    LLVMAddIncoming(phi, &(LLVMValueRef){_llvalue((enode)parent)}, &loop_block, 1);

    // Exit block
    LLVMPositionBuilderAtEnd(B, exit_block);
    LLVMValueRef result = LLVMBuildPhi(B, lltype(cmp), "inherit_result");
    LLVMAddIncoming(result, &(LLVMValueRef){_llvalue((enode)cmp)}, &loop_block, 1);
    LLVMAddIncoming(result, &(LLVMValueRef){LLVMConstInt(LLVMInt1TypeInContext(a->module_ctx), 0, 0)}, &block, 1);

    //enode(mod, a, value, vr, autype, m->autype, loaded, true)
    Au_t au = (etypeid(bool))->autype;

    return with_value(result, enode(mod, a, autype, au, loaded, true));
}


// Comparison operator table entry
struct cmp_entry {
    OPType       optype;
    LLVMRealPredicate  fp_pred;
    LLVMIntPredicate   si_pred;  // signed int
    LLVMIntPredicate   ui_pred;  // unsigned int
    symbol       name;
};

static struct cmp_entry cmp_table[] = {
    { OPType__equal,      LLVMRealOEQ, LLVMIntEQ,  LLVMIntEQ,  "eq"  },
    { OPType__not_equal,  LLVMRealONE, LLVMIntNE,  LLVMIntNE,  "ne"  },
    { OPType__greater,    LLVMRealOGT, LLVMIntSGT, LLVMIntUGT, "gt"  },
    { OPType__greater_eq, LLVMRealOGE, LLVMIntSGE, LLVMIntUGE, "gte" },
    { OPType__less,       LLVMRealOLT, LLVMIntSLT, LLVMIntULT, "lt"  },
    { OPType__less_eq,    LLVMRealOLE, LLVMIntSLE, LLVMIntULE, "lte" },
};

static struct cmp_entry* cmp_lookup(OPType op) {
    for (int i = 0; i < sizeof(cmp_table) / sizeof(cmp_table[0]); i++)
        if (cmp_table[i].optype == op)
            return &cmp_table[i];
    return null;
}

// a scalar is a struct wrapping one number; hand back that number
static enode scalar_value(aether a, enode n) {
    Au_t src = n ? n->autype : null;
    // a variable holds the scalar in src; a literal IS the scalar
    if (src && !src->is_scalar && src->src) src = src->src;
    if (!src || !src->is_scalar || a->no_build || !_llvalue((enode)n))
        return n;
    etype        vtype = u(etype, src->src);
    LLVMValueRef sv    = _llvalue((enode)n);
    LLVMValueRef val;
    // a scalar reaches us either as memory (alloca/GEP) or as the
    // aggregate itself, from a return or an argument
    if (LLVMGetTypeKind(LLVMTypeOf(sv)) == LLVMPointerTypeKind) {
        LLVMValueRef gep = LLVMBuildStructGEP2(B, lltype(u(etype, src)), sv, 0, "scalar_val");
        val = LLVMBuildLoad2(B, lltype(vtype), gep, "scalar_load");
    } else
        val = LLVMBuildExtractValue(B, sv, 0, "scalar_val");
    return with_value(val, enode(mod, a, autype, vtype->autype, loaded, true));
}

AU_EXPORT enode aether_e_cmp_op(aether a, OPType optype, enode L, enode R) {
    emit_guard;
    a->is_const_op = false;
    etype bool_t = etypeid(bool);

    if (a->no_build) return e_noop(a, bool_t);

    // pointer operands (e.g. typeid comparison for 'is') — compare directly
    if ((is_system((Au)L) || is_system((Au)R)) &&
        LLVMTypeOf(_llvalue((enode)L)) == LLVMTypeOf(_llvalue((enode)R))) {
        struct cmp_entry* cmp = cmp_lookup(optype);
        verify(cmp, "invalid comparison operator");
        char N[64];
        sprintf(N, "actual_op_%i_%s", seq, cmp->name);
        return value(bool_t, LLVMBuildICmp(B, cmp->ui_pred, _llvalue((enode)L), _llvalue((enode)R), N));
    }

    // load unloaded primitive slots (e.g. `scan[0]` indexer) before any
    // compare. without this, the slot pointer gets ptrtoint'd in the pointer
    // mismatch path below — comparing the address's low byte to the literal
    // (e.g. `scan[0] == '{'` becomes "is the slot pointer's low byte 123").
    // an ENUM slot is the same case: `modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR`
    // compared the element's ADDRESS, so it read false for every element.
    if (!L->loaded && (is_prim(L->autype) || is_enum(L->autype)))
        L = e_load(a, L, null);
    if (!R->loaded && (is_prim(R->autype) || is_enum(R->autype)))
        R = e_load(a, R, null);

    // a scalar (200px, 25.4cm) is a struct wrapping one number: compare
    // the numbers, as arithmetic does, not the struct's address
    L = scalar_value(a, L);
    R = scalar_value(a, R);

    // normalize operands to common arithmetic type BEFORE any comparison
    // result is always bool, but operands must match each other
    // enum operands: compare as the enum's declared backing type (f32/f64
    // for `: f32`-style enums, i32 otherwise) — otherwise float enum values
    // like 0.0/0.5/1.0 all truncate to 0 and comparisons collapse.
    if (is_enum(L) || is_enum(R)) {
        Au_t enum_au = is_enum(L) ? au_arg_type((Au)L) : au_arg_type((Au)R);
        Au_t back = enum_au ? enum_au->src : null;
        etype cmp_type = (back && back->is_realistic) ? u(etype, back) : etypeid(i32);
        L = e_create(a, cmp_type, (Au)L, false);
        R = e_create(a, cmp_type, (Au)R, false);
    } else {
        etype operand_type = determine_rtype(a, OPType__add, (etype)L, (etype)R);
        L = e_create(a, operand_type, (Au)L, false);
        R = e_create(a, operand_type, (Au)R, false);
    }
    
    struct cmp_entry* cmp = cmp_lookup(optype);
    verify(cmp, "invalid comparison operator");

    char N[64];
    sprintf(N, "actual_op_%i_%s", seq, cmp->name);

    // 1. Primitive → primitive fast path
    if (is_prim(L) && is_prim(R)) {
        LLVMValueRef Lv = _llvalue((enode)L), Rv = _llvalue((enode)R);
        LLVMTypeKind Lk = LLVMGetTypeKind(LLVMTypeOf(Lv));
        LLVMTypeKind Rk = LLVMGetTypeKind(LLVMTypeOf(Rv));
        // ensure matching types for ICmp
        if (Lk == LLVMPointerTypeKind && Rk != LLVMPointerTypeKind)
            Lv = LLVMBuildPtrToInt(B, Lv, LLVMTypeOf(Rv), "cmp_pti");
        else if (Rk == LLVMPointerTypeKind && Lk != LLVMPointerTypeKind)
            Rv = LLVMBuildPtrToInt(B, Rv, LLVMTypeOf(Lv), "cmp_pti");
        if (is_realistic(L) || is_realistic(R)) {
            return value(bool_t,
                LLVMBuildFCmp(B, cmp->fp_pred, Lv, Rv, N));
        }
        LLVMIntPredicate pred = (is_unsign(L) && is_unsign(R)) ? cmp->ui_pred : cmp->si_pred;
        return value(bool_t, LLVMBuildICmp(B, pred, Lv, Rv, N));
    }

    if (L->autype->is_system || R->autype->is_system) {
        // pointer check for system identities — ensure same LLVM type
        LLVMValueRef Lv = _llvalue((enode)L), Rv = _llvalue((enode)R);
        LLVMTypeKind Lk = LLVMGetTypeKind(LLVMTypeOf(Lv));
        LLVMTypeKind Rk = LLVMGetTypeKind(LLVMTypeOf(Rv));
        if (Lk == LLVMPointerTypeKind && Rk != LLVMPointerTypeKind)
            Lv = LLVMBuildPtrToInt(B, Lv, LLVMTypeOf(Rv), "cmp_pti");
        else if (Rk == LLVMPointerTypeKind && Lk != LLVMPointerTypeKind)
            Rv = LLVMBuildPtrToInt(B, Rv, LLVMTypeOf(Lv), "cmp_pti");
        return value(bool_t, LLVMBuildICmp(B, cmp->ui_pred, Lv, Rv, N));
    }

    // 2. If types differ, normalize the smaller to the larger
    if (L->autype != R->autype && (!L->autype->is_system && !R->autype->is_system)) {
        if (L->autype->abi_size >= R->autype->abi_size)
            R = e_create(a, (etype)L, (Au)R, false);
        else
            L = e_create(a, (etype)R, (Au)L, false);
    }

    // 3. Class → null check is pointer compare, otherwise use compare() method
    if (is_class(L) || is_class(R)) {
        if (!is_class(L)) {
            enode tmp = L; L = R; R = tmp;
        }

        // for == / != : use pointer identity (icmp) unless L declares its
        // OWN compare (context below Au) OR L is typeid(Au) itself (generic
        // operand, can't prove no-override at compile time). find_member
        // with search_inherited=true may surface Au.compare even when the
        // class doesn't override it, so check the member's context to tell
        // "truly owned" from "merely inherited".
        bool L_null = LLVMIsNull(_llvalue((enode)L));
        bool R_null = LLVMIsNull(_llvalue((enode)R));
        // the operand may be a var or an ARG slot: its record is the type
        // that declares compare, not the slot
        Au_t L_rec = au_arg_type((Au)L->autype);
        if (L_null || R_null || optype == OPType__equal || optype == OPType__not_equal) {
            Au_t own_cmp = find_member(L_rec, "compare", 0, 0, true);
            bool has_own = own_cmp && own_cmp->context != typeid(Au);
            if (L_null || R_null || !has_own || own_cmp->context == typeid(Au)) {
                return value(bool_t,
                    LLVMBuildICmp(B, cmp->ui_pred, _llvalue((enode)L), _llvalue((enode)R), N));
            }
        }

        if (L_null || R_null) {
            return value(bool_t,
                LLVMBuildICmp(B, cmp->ui_pred, _llvalue((enode)L), _llvalue((enode)R), N));
        }

        Au_t fn = find_member(L_rec, "compare", 0, 0, true);
        verify(fn, "class %s has no compare() method", L_rec->ident);

        // runtime null guard: if L is null at runtime, use pointer compare
        LLVMValueRef null_ptr  = LLVMConstPointerNull(LLVMPointerTypeInContext(a->module_ctx, 0));
        LLVMValueRef l_is_null = LLVMBuildICmp(B, LLVMIntEQ, _llvalue((enode)L), null_ptr, "cmp_l_null");
        LLVMBasicBlockRef cur_bb  = LLVMGetInsertBlock(B);
        LLVMValueRef cur_fn       = LLVMGetBasicBlockParent(cur_bb);
        LLVMBasicBlockRef cmp_bb  = LLVMAppendBasicBlockInContext(a->module_ctx, cur_fn, "cmp_nonnull");
        LLVMBasicBlockRef merge_bb = LLVMAppendBasicBlockInContext(a->module_ctx, cur_fn, "cmp_merge");
        LLVMValueRef ptr_eq = LLVMBuildICmp(B, cmp->ui_pred, _llvalue((enode)L), _llvalue((enode)R), "ptr_eq");
        LLVMBuildCondBr(B, l_is_null, merge_bb, cmp_bb);

        LLVMPositionBuilderAtEnd(B, cmp_bb);
        enode cmp_result = e_fn_call(a, (efunc)u(enode, fn), a(L, R), false, true);
        LLVMValueRef zero = LLVMConstInt(lltype(cmp_result), 0, false);
        LLVMValueRef cmp_bool = LLVMBuildICmp(B, cmp->si_pred, _llvalue((enode)cmp_result), zero, "cmp_bool");
        LLVMBasicBlockRef cmp_end_bb = LLVMGetInsertBlock(B);
        LLVMBuildBr(B, merge_bb);

        LLVMPositionBuilderAtEnd(B, merge_bb);
        LLVMValueRef phi = LLVMBuildPhi(B, LLVMInt1TypeInContext(a->module_ctx), "cmp_result");
        LLVMValueRef    phi_vals[] = { ptr_eq,  cmp_bool  };
        LLVMBasicBlockRef phi_bbs[] = { cur_bb, cmp_end_bb };
        LLVMAddIncoming(phi, phi_vals, phi_bbs, 2);

        return value(bool_t, phi);
    }

    // 4. Struct → recursively compare members (only for eq/ne)
    // Q is this the only case we can handle loaded:false structs?  also one may be and one may not be!
    if (is_struct(L) && is_struct(R) && (optype == OPType__equal || optype == OPType__not_equal)) {
        verify(au_arg_type((Au)L) == au_arg_type((Au)R), "struct type mismatch");
        bool L_ptr = !L->loaded;
        bool R_ptr = !R->loaded;
        etype L_type = canonical(L);
        etype R_type = canonical(R);
        LLVMValueRef accum = LLVMConstInt(LLVMInt1TypeInContext(a->module_ctx), 1, false);

        for (int i = 0; i < L->autype->members.count; i++) {
            Au_t m = (Au_t)L->autype->members.origin[i];
            if (m->member_type != AU_MEMBER_VAR)
                continue;
            evar mem = u(evar, m);
            etype mt = u(etype, mem->autype->src);

            LLVMValueRef lv = L_ptr ?
                LLVMBuildLoad2(B, lltype(mt),
                    LLVMBuildStructGEP2(B, lltype(L_type), _llvalue((enode)L), m->member_index, "l_gep"), "l_mem") :
                LLVMBuildExtractValue(B, _llvalue((enode)L), m->member_index, "");
            
            LLVMValueRef rv = R_ptr ?
                LLVMBuildLoad2(B, lltype(mt),
                    LLVMBuildStructGEP2(B, lltype(R_type), _llvalue((enode)R), m->member_index, "r_gep"), "r_mem") :
                LLVMBuildExtractValue(B, _llvalue((enode)R), m->member_index, "");

            enode le = value(u(etype, m), lv);
            enode re = value(u(etype, m), rv);

            enode sub = aether_e_cmp_op(a, OPType__equal, le, re);
            accum = LLVMBuildAnd(B, accum, _llvalue((enode)sub), "and");
        }

        // For not_equal, invert the result
        if (optype == OPType__not_equal)
            accum = LLVMBuildNot(B, accum, "not");

        return value(bool_t, accum);
    }

    // 5. Fallback for primitives
    if (is_realistic(L)) {
        return value(bool_t,
            LLVMBuildFCmp(B, cmp->fp_pred,
                          _llvalue((enode)L), _llvalue((enode)R), N));
    }

    LLVMIntPredicate pred = (is_unsign(L) && is_unsign(R)) ? cmp->ui_pred : cmp->si_pred;
    return value(bool_t,
        LLVMBuildICmp(B, pred, _llvalue((enode)L), _llvalue((enode)R), N));
}

enode aether_e_eq(aether a, enode L, enode R) {
    emit_guard;
    a->is_const_op = false;
    etype bool_t = etypeid(bool);

    if (a->no_build) return e_noop(a, bool_t);

    // 1. Primitive → primitive fast path
    if (is_prim(L) && is_prim(R)) {
        if (is_realistic(L) || is_realistic(R)) {
            // floating compare
            return value(bool_t,
                LLVMBuildFCmp(B, LLVMRealOEQ,
                              _llvalue((enode)L), _llvalue((enode)R), "eq-f"));
        }

        return value(bool_t,
            LLVMBuildICmp(B, LLVMIntEQ,
                          _llvalue((enode)L), _llvalue((enode)R), "eq-i"));
    }

    // 2. If types differ, normalize the smaller to the larger
    if (L->autype != R->autype) {
        if (L->autype->abi_size >= R->autype->abi_size)
            R = e_create(a, (etype)L, (Au)R, false);
        else
            L = e_create(a, (etype)R, (Au)L, false);
    }

    // 3. Class → use compare() method
    if (is_class(L) || is_class(R)) {
        // reorder so L is the class (if needed)
        if (!is_class(L)) {
            enode tmp = L; L = R; R = tmp;
        }

        Au_t fn = find_member(L->autype, "compare", AU_MEMBER_FUNC, 0, true);
        verify(fn, "class %s has no compare() method", L->autype->ident);

        enode cmp = e_fn_call(a, u(efunc, fn), a(L, R), false, true);

        // compare result against zero (i64 or i32)
        LLVMValueRef zero = LLVMConstInt(lltype(cmp), 0, false);

        return value(bool_t,
            LLVMBuildICmp(B, LLVMIntEQ,
                          _llvalue((enode)cmp), zero, "cmp-zero"));
    }

    // 4. Struct → recursively compare members
    if (is_struct(L) && is_struct(R)) {
        verify(au_arg_type((Au)L) == au_arg_type((Au)R), "struct type mismatch");

        LLVMValueRef accum =
            LLVMConstInt(LLVMInt1TypeInContext(a->module_ctx), 1, false);

        for (int i = 0; i < L->autype->members.count; i++) {
            Au_t m = (Au_t)L->autype->members.origin[i];
            if (m->member_type != AU_MEMBER_VAR)
                continue;

            LLVMValueRef lv =
                LLVMBuildExtractValue(B, _llvalue((enode)L), m->member_index, "");
            LLVMValueRef rv =
                LLVMBuildExtractValue(B, _llvalue((enode)R), m->member_index, "");

            enode le = value(u(etype, m), lv);
            enode re = value(u(etype, m), rv);

            enode sub = aether_e_cmp_op(a, OPType__equal, le, re);

            accum = LLVMBuildAnd(B, accum, _llvalue((enode)sub), "and");
        }

        return value(bool_t, accum);
    }

    // 5. Fallback for all primitives
    if (is_realistic(L))
        return with_value(LLVMBuildFCmp(B, LLVMRealOEQ,
                          _llvalue((enode)L), _llvalue((enode)R), "eq-f"), enode(mod, a, autype, bool_t->autype, loaded, true));

    LLVMValueRef nv = LLVMBuildICmp(B, LLVMIntEQ, _llvalue((enode)L), _llvalue((enode)R), "eq-i");
    return with_value(nv, enode(mod, a, loaded, true, autype, bool_t->autype));
}

AU_EXPORT etype etype_test(aether a) {
    etype str = etypeid(string);
    return str;
}


AU_EXPORT enode aether_e_eq_prev(aether a, enode L, enode R) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(bool));

    if (is_prim(L) && is_prim(R)) {
        // needs reality check
        enode        cmp = e_cmp(a, L, R);
        LLVMValueRef z   = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0);
        return value(etypeid(bool), LLVMBuildICmp(B, LLVMIntEQ, _llvalue((enode)cmp), z, "cmp-i"));
    }

    // todo: bring this back in of course
    Au_t Lt = isa(L->literal);
    Au_t Rt = isa(R->literal);
    bool  Lc = is_class(L);
    bool  Rc = is_class(R);
    bool  Ls = is_struct(L);
    bool  Rs = is_struct(R);
    bool  Lr = is_realistic(L);
    bool  Rr = is_realistic(R);

    if (Lt && Rt) { // ifdef functionality
        bool Lr = (Lt->traits & AU_TRAIT_REALISTIC) != 0;
        bool Rr = (Rt->traits & AU_TRAIT_REALISTIC) != 0;
        bool is_eq = false;

        if (Lr || Rr) {
            f64 L_64;
            f64 R_64;

            if      (Lt == typeid(f32)) L_64 = *(f32*)L->literal;
            else if (Lt == typeid(f64)) L_64 = *(f64*)L->literal;
            else fault("unexpected float format");

            if      (Rt == typeid(f32)) R_64 = *(f32*)R->literal;
            else if (Rt == typeid(f64)) R_64 = *(f64*)R->literal;
            else fault("unexpected float format");

            is_eq = L_64 == R_64;

        } else
            is_eq = compare(L->literal, R->literal) == 0;
        
        Au literal = _bool(is_eq);
        enode res = value(etypeid(bool), LLVMConstInt(LLVMInt1TypeInContext(a->module_ctx), is_eq, 0));
        res->literal = hold(literal);
        return res;
    }

    if (Lc || Rc) {
        if (!Lc) {
            enode t = L;
            L = R;
            R = t;
        }
        Au_t au_f = find_member(L->autype, "eq", AU_MEMBER_FUNC, 0, true);
        if (au_f) {
            efunc eq = (efunc)u(efunc, au_f);
            // check if R is compatible with argument
            // if users want to allow different data types, we need to make the argument more generic
            // this is better than overloads since the code is in one place
            return e_fn_call(a, eq, a(L, R), false, true);
        }
    } else if (Ls || Rs) {
        // iterate through struct members, checking against each with recursion
        LLVMValueRef result = LLVMConstInt(LLVMInt1TypeInContext(a->module_ctx), 1, 0);

        verify(Ls && Rs && (L->autype == R->autype),
            "struct type mismatch %o != %o", L->autype, R->autype);
        
        for (int i = 0; i < L->autype->members.count; i++) {
            Au_t mem = (Au_t)L->autype->members.origin[i];
            if (mem->member_type != AU_MEMBER_VAR)
                continue;

            LLVMValueRef lv  = LLVMBuildExtractValue(B, _llvalue((enode)L), mem->member_index, "lv");
            LLVMValueRef rv  = LLVMBuildExtractValue(B, _llvalue((enode)R), mem->member_index, "rv");
            enode        le  = value(u(etype, mem), lv);
            enode        re  = value(u(etype, mem), rv);
            enode        cmp = e_cmp_op(a, OPType__equal, le, re);
            result = LLVMBuildAnd(B, result, _llvalue((enode)cmp), "eq-struct-and");
        }
        return value(etypeid(bool), result);

    } else if (L->autype != R->autype) {
        if (Lr && Rr) {
            // convert to highest bit width
            if (L->autype->abi_size > R->autype->abi_size) {
                R = e_create(a, (etype)L, (Au)R, false);
            } else {
                L = e_create(a, (etype)R, (Au)L, false);
            }
        } else if (Lr) {
            R = e_create(a, (etype)L, (Au)R, false);
        } else if (Rr) {
            L = e_create(a, (etype)L, (Au)R, false);
        } else {
            if (L->autype->abi_size > R->autype->abi_size) {
                R = e_create(a, (etype)L, (Au)R, false);
            } else {
                L = e_create(a, (etype)R, (Au)L, false);
            }
        }
    }

    if (Lr || Rr)
        return value(etypeid(bool), LLVMBuildFCmp(B, LLVMRealOEQ, _llvalue((enode)L), _llvalue((enode)R), "eq-f"));
    
    return value(etypeid(bool), LLVMBuildICmp(B, LLVMIntEQ, _llvalue((enode)L), _llvalue((enode)R), "eq-i"));
}

static void print_all(aether mod, symbol label, array list);

enode aether_e_eval(aether a, string value) { sequencer
    array t = (array)tokens(target, (Au)a, parser, a->parse_f, input, (Au)value);
    // stamp each token with the origin source/line/column so errors report the
    // actual location of the puts/string expression, not line 1 of the mini-stream
    token origin = a->statement_origin;
    if (origin) {
        for (int i = 0; i < len(t); i++) {
            token tk = (token)get(t, i);
            if (tk) {
                tk->source = origin->source;
                tk->line   = origin->line;
                tk->column = origin->column;
            }
        }
    }
    push_tokens(a, (tokens)t, 0);
    enode n = (enode)a->parse_expr((Au)a, null); // this should not output i32 (2nd time)
    // an unloaded primitive GEP converts as a cstr, not as its value
    if (n && !n->loaded && is_prim(n->autype))
        n = e_load(a, n, null);
    enode s = e_create(a, etypeid(string), (Au)n, false);
    pop_tokens(a, false);
    return s;
}


AU_EXPORT enode e_convert_or_cast(aether a, etype output, enode input);

enode aether_e_interpolate(aether a, string str) { sequencer
    enode accum = null;
    array sp    = split_parts(str);
    verify(sp, "unterminated interpolation in string: %o", str);
    etype mdl   = etypeid(string);

    a->is_const_op = false;
    if (a->no_build) return e_noop(a, mdl);

    token statement = a->statement_origin;

    a->expr_level++;
    each (sp, ipart, s) {
        enode val;
        if (s->is_expr) {
            a->statement_origin = statement;
            enode expr = e_eval(a, s->content);
            a->statement_origin = statement;
            val = e_create(a, mdl, (Au)expr, false);
        } else {
            const_string cs = const_string(chars, s->content->chars, ref_length, s->content->count);
            val = e_create(a, mdl, (Au)cs, false);
        }
        if (!accum && !s->is_expr)
            accum = val;
        else if (!accum) {
            enode fresh = e_create(a, mdl, (Au)const_string(chars, ""), false);
            accum = e_add(a, (Au)fresh, (Au)val);
        } else
            accum = e_add(a, (Au)accum, (Au)val);
    }
    a->expr_level--;
    a->statement_origin = statement;
    if (!accum)
        accum = e_create(a, mdl, (Au)const_string(chars, ""), false);
    return accum;
}



static LLVMValueRef const_cstr(aether a, cstr value, i32 len) { sequencer
    emit_guard;
    // 1. make a constant array from the raw bytes (null-terminated!)
    LLVMValueRef strConst = LLVMConstStringInContext(a->module_ctx, value, len, /*DontNullTerminate=*/0);

    // 2. create a global variable of that array type
    char id[256];
    
    sprintf(id, "const_cstr_%i", seq);
    LLVMValueRef gv = LLVMAddGlobal(a->module_ref, LLVMTypeOf(strConst), llvm_id(a, id));
    LLVMSetInitializer(gv, strConst);
    LLVMSetGlobalConstant(gv, 1);
    LLVMSetLinkage(gv, LLVMPrivateLinkage);

    // 3. build a GEP to point at element [0,0] (first char)
    LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0);
    LLVMValueRef idxs[] = {zero, zero};
    LLVMValueRef cast_i8 = LLVMConstGEP2(LLVMTypeOf(strConst), gv, idxs, 2);

    return cast_i8;
}

AU_EXPORT enode e_operand_primitive(aether a, Au op) {
    emit_guard;
    if (a->no_build) {
        // generate the type back: a node's own type, a literal's primitive
        enode n = (enode)instanceof(op, enode);
        if (n) return e_noop(a, (etype)n);
        return e_noop(a, u(etype, isa(op)));
    }

    Au_t t = isa(op);
         if (instanceof(op, enode) || instanceof(op, efunc)) return (enode)op;
    else if (instanceof(op, etype)) return e_typeid(a, (etype)op);
    else if (instanceof(op, handle)) {
        uintptr_t v = (uintptr_t)*(void**)op; // these should be 0x00, infact we may want to assert for this

        // create an i64 constant with that address
        LLVMValueRef ci = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), v, 0);

        // cast to a generic void* (i8*) pointer type
        LLVMTypeRef  hty = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef cp  = LLVMConstIntToPtr(ci, hty);
        return with_value(cp, enode(
            mod,     a,
            loaded,  true,
            autype,      typeid(handle),
            literal, op
        ));
    }
    else if (Au_instance_of(op, typeid(bool))) return uint_value(8,  op);
    else if (Au_instance_of(op, typeid(u8)))  return uint_value(8,  op);
    else if (Au_instance_of(op, typeid(u16))) return uint_value(16, op);
    else if (Au_instance_of(op, typeid(u32))) return uint_value(32, op);
    else if (Au_instance_of(op, typeid(u64))) return uint_value(64, op);
    else if (Au_instance_of(op, typeid(i8)))  return  int_value(8,  op);
    else if (Au_instance_of(op, typeid(i16))) return  int_value(16, op);
    else if (Au_instance_of(op, typeid(i32))) return  int_value(32, op);
    else if (Au_instance_of(op, typeid(i64))) return  int_value(64, op);
    else if (Au_instance_of(op, typeid(sz)))  return  int_value(64, op); // instanceof is a bit broken here and we could fix the generic; its not working with aliases
    else if (Au_instance_of(op, typeid(f32))) return  f32_value(32, op);
    else if (Au_instance_of(op, typeid(f64))) return  f64_value(64, op);
    else if (Au_instance_of(op, typeid(unichar))) return  unichar_value(op);
    else if (Au_instance_of(op, typeid(symbol))) {
        return with_value(const_cstr(a, (cstr)op, strlen((symbol)op)), enode(mod, a, loaded, true,
            autype, typeid(symbol), literal, op));
    }
    else if (instanceof(op, string)) { // this works for const_string too
        string str = string(((string)op)->chars);
        return with_value(const_cstr(a, str->chars, str->count), enode(
            mod,     a,
            loaded,  true,
            autype,      typeid(symbol),
            literal, op));
    }
    validate(false, "unsupported type in aether_operand %s", t->ident);
    return NULL;
}


enode aether_e_op(aether a, OPType optype, string op_name, Au L, Au R) { sequencer
    emit_guard;
    a->is_const_op = false; // we can be granular about this, but its just not worth the complexity for now
    enode mL = (enode)instanceof(L, enode);
    Au mL_info = head(mL);

    enode LV = e_operand(a, L, null);
    enode RV = e_operand(a, R, null);

    // check for R-side first (depends on where our object is)
    if (op_name && instanceof(R, enode) && is_rec(R)) {
        // try reverse operator: lmul, ldiv, etc.
        OPType reverse_op = 0;
        if      (optype == OPType__mul) reverse_op = OPType__lmul;
        else if (optype == OPType__div) reverse_op = OPType__ldiv;
        else if (optype == OPType__left) reverse_op = OPType__lleft;
        else if (optype == OPType__right) reverse_op = OPType__lright;

        if (reverse_op) {
            etype rec_r = u(etype, is_rec(R));
            if (rec_r) {
                etype Rt = null;
                for (int i = 0; i < rec_r->autype->members.count; i++) {
                    Au_t mem = (Au_t)rec_r->autype->members.origin[i];
                    if (mem->operator_type == reverse_op) {
                        Rt = u(etype, mem);
                        break;
                    }
                }
                if (Rt) {
                    verify(Rt->autype->args.count == 2,
                        "expected 2 arguments for reverse operator method");
                    return e_fn_call(a, (efunc)Rt, a(RV, LV), false, true);  // note: R is self, L is the arg
                }
            }
        }
    }

    // check for overload
    if (op_name && instanceof(L, enode) && is_rec(L)) {
        enode Ln = (enode)L;
        etype rec  = u(etype, is_rec(L));
        if (rec) {
            etype Lt = null;
            for (int i = 0; i < rec->autype->members.count; i++) {
                Au_t mem = (Au_t)rec->autype->members.origin[i];
                if (mem->operator_type == optype) {
                    verify(u(etype, mem), "expected user structure for member %s", mem->ident);
                    Lt = u(etype, mem);
                    break;
                }
            }
            if  (Lt) {
                verify(Lt->autype->args.count == 2,
                    "expected 2 argument for operator method");
                return e_fn_call(a, (efunc)Lt, a(mL, RV), false, true);
            }
        }
    }

    // generic Au operands have no compile-time operator: emitting a runtime
    // dispatch (__op) faults at app runtime with no source location when the
    // boxed value is a primitive. reject HERE with the module file:line so the
    // author converts to a concrete type (e.g. f32[ x ]) at the call site.
    if (optype >= OPType__add && optype <= OPType__mod) {
        bool L_is_au = LV && canonical(LV) && canonical(LV)->autype == typeid(Au);
        bool R_is_au = RV && canonical(RV) && canonical(RV)->autype == typeid(Au);
        if (L_is_au || R_is_au) {
            token tk = a->statement_origin ? a->statement_origin : aether_peek_safe(a);
            fault("%o:%i:%i: operator '%o' on a generic Au %s operand — "
                  "convert to a concrete type first (e.g. f32[ x ])",
                (tk && tk->source) ? (Au)tk->source : (Au)a->module_file,
                tk ? (i32)tk->line : 0, tk ? (i32)tk->column : 0,
                op_name, L_is_au ? "left" : "right");
        }
    }

    // unwrap scalar structs to their primitive value for arithmetic
    if (!a->no_build) {
        LV = (enode)scalar_value(a, (enode)LV);
        RV = (enode)scalar_value(a, (enode)RV);
    }

    /// LV cannot change its type if it is a emember and we are assigning
    enode Lnode = (enode)L;
    etype rtype = determine_rtype(a, optype, (etype)LV, (etype)RV); // todo: return bool for equal/not_equal/gt/lt/etc, i64 for compare; there are other ones too

    // every assignment below is gated on !no_build, so a speculative
    // read_expression pass would store this slot uninitialized
    LLVMValueRef RES = null;
    enode LL = (enode)LV; // optype <= OPType__assign ? LV : e_create(a, rtype, (Au)LV, false); // we dont need the 'load' in here, or convert even
    enode RL = (enode)RV; // e_create(a, rtype, (Au)RV, false);
    symbol N = cstring(f(string, "%i_%o", seq, op_name));
    Au literal = null;

    // element-wise ops on primitive arrays and vectors of primitives
    // (no operator override found); a vector result is a new vector
    Au_t Lve = null, Rve = null;
    bool L_vec = vec_prim_elem(LL, &Lve);
    bool R_vec = vec_prim_elem(RL, &Rve);
    bool L_arr = L_vec || (LL->autype->elements > 0 && LL->autype->src && LL->autype->src->is_primitive);
    bool R_arr = R_vec || (RL->autype->elements > 0 && RL->autype->src && RL->autype->src->is_primitive);
    if ((L_arr || R_arr) && optype >= OPType__add && optype <= OPType__mod && !a->no_build) {
        Au_t L_elem   = L_vec ? Lve : (L_arr ? LL->autype->src : LL->autype);
        Au_t R_elem   = R_vec ? Rve : (R_arr ? RL->autype->src : RL->autype);
        etype L_ety   = u(etype, L_elem);
        etype R_ety   = u(etype, R_elem);
        etype elem_ty = determine_rtype(a, optype, L_ety, R_ety);
        Au_t elem_au  = elem_ty->autype;
        bool sgn      = is_sign(elem_ty);
        LLVMTypeRef i32t = LLVMInt32TypeInContext(a->module_ctx);

        // element count and element bases: a vector reads its count and
        // origin; a sized array is its own pointer with a static count
        LLVMValueRef cnt, Lbase = null, Rbase = null;
        if (L_vec) Lbase = vec_origin(a, LL);
        else if (L_arr) Lbase = _llvalue((enode)LL);
        if (R_vec) Rbase = vec_origin(a, RL);
        else if (R_arr) Rbase = _llvalue((enode)RL);
        if (L_vec || R_vec)
            cnt = vec_count(a, L_vec ? LL : RL);
        else
            cnt = LLVMConstInt(i32t, L_arr ? LL->autype->elements : RL->autype->elements, 0);

        // result storage: a vector of the element type, or a stack array
        LLVMTypeRef  lt = lltype(elem_ty);
        LLVMValueRef result, res_obj = null;
        if (L_vec || R_vec) {
            etype vt  = etype_prep(a, typeid(vector));
            etype vm  = etype(mod, a, autype, vt->autype, meta_a, (Au)elem_au);
            enode vn  = e_create(a, vm, null, false);
            vn->meta_a = (Au)elem_au;
            efunc f_rs = (efunc)u(efunc, find_member(typeid(vector), "resize",
                AU_MEMBER_FUNC, 0, true));
            enode cn  = with_value(LLVMBuildSExt(B, cnt, LLVMInt64TypeInContext(a->module_ctx), "cnt64"),
                enode(mod, a, autype, typeid(i64), loaded, true));
            e_fn_call(a, f_rs, a(vn, cn), false, false);
            res_obj = _llvalue((enode)vn);
            result  = vec_origin(a, vn);
            rtype   = vm;
        } else {
            i32 count = L_arr ? LL->autype->elements : RL->autype->elements;
            result = entry_alloca(a, LLVMArrayType(lt, count), "arr_op_result");
            Au_t res_au = def(a->autype, null, AU_MEMBER_TYPE, 0);
            res_au->src = elem_au;
            res_au->elements = count;
            res_au->is_pointer = true;
            rtype = etype(mod, a, autype, res_au);
        }

        // loop: for i = 0; i < count; i++
        LLVMBasicBlockRef entry_bb = LLVMGetInsertBlock(B);
        LLVMValueRef fn = LLVMGetBasicBlockParent(entry_bb);
        LLVMBasicBlockRef loop_bb = LLVMAppendBasicBlock(fn, "arr_loop");
        LLVMBasicBlockRef done_bb = LLVMAppendBasicBlock(fn, "arr_done");
        LLVMValueRef zero = LLVMConstInt(i32t, 0, 0);
        // an empty vector runs zero iterations
        LLVMValueRef nz = LLVMBuildICmp(B, LLVMIntUGT, cnt, zero, "arr_nz");
        LLVMBuildCondBr(B, nz, loop_bb, done_bb);
        LLVMPositionBuilderAtEnd(B, loop_bb);
        LLVMValueRef idx = LLVMBuildPhi(B, i32t, "idx");

        // load elements (using source types, then promote)
        LLVMTypeRef L_lt = lltype(L_ety);
        LLVMTypeRef R_lt = lltype(R_ety);
        LLVMValueRef Lval, Rval;
        if (L_arr) {
            LLVMValueRef gep_l = LLVMBuildGEP2(B, L_lt, Lbase, &idx, 1, "l_elem_ptr");
            Lval = LLVMBuildLoad2(B, L_lt, gep_l, "l_elem");
        } else {
            Lval = _llvalue((enode)LL);
        }
        if (R_arr) {
            LLVMValueRef gep_r = LLVMBuildGEP2(B, R_lt, Rbase, &idx, 1, "r_elem_ptr");
            Rval = LLVMBuildLoad2(B, R_lt, gep_r, "r_elem");
        } else {
            Rval = _llvalue((enode)RL);
        }
        // promote to common type using e_create
        if (L_elem != elem_au) {
            enode tmp = with_value(Lval, enode(mod, a, autype, L_elem, loaded, true));
            Lval = _llvalue((enode)((enode)e_create(a, elem_ty, (Au)tmp, false)));
        }
        if (R_elem != elem_au) {
            enode tmp = with_value(Rval, enode(mod, a, autype, R_elem, loaded, true));
            Rval = _llvalue((enode)((enode)e_create(a, elem_ty, (Au)tmp, false)));
        }

        // perform op
        LLVMValueRef res_val = build_arith_op(a, B, optype, Lval, Rval, "elem_op", sgn);

        // store result
        LLVMValueRef gep_dst = LLVMBuildGEP2(B, lt, result, &idx, 1, "dst_elem_ptr");
        LLVMBuildStore(B, res_val, gep_dst);

        // increment and branch
        LLVMValueRef one = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 1, 0);
        LLVMValueRef next = LLVMBuildAdd(B, idx, one, "next_idx");
        LLVMValueRef cond = LLVMBuildICmp(B, LLVMIntULT, next, cnt, "loop_cond");
        LLVMBuildCondBr(B, cond, loop_bb, done_bb);

        // phi incoming
        LLVMAddIncoming(idx, &zero, &entry_bb, 1);
        LLVMAddIncoming(idx, &next, &loop_bb, 1);

        LLVMPositionBuilderAtEnd(B, done_bb);
        RES = res_obj ? res_obj : result;
    } else if (optype >= OPType__add && optype <= OPType__xor) { // logical operators
        // ensure both operands are i1
        if (optype == OPType__or || optype == OPType__and) {
            rtype = etypeid(bool);
        }
        // load unloaded values for arithmetic (primitives and pointers)
        if (!LL->loaded && (is_prim(LL->autype) || is_ptr(LL)))
            LL = e_load(a, LL, null);
        if (!RL->loaded && (is_prim(RL->autype) || is_ptr(RL)))
            RL = e_load(a, RL, null);
        bool ptr_arith = is_ptr(LL) || is_ptr(RL);
        if (!ptr_arith) {
            LL = e_create(a, rtype, (Au)LL, false);
            RL = e_create(a, rtype, (Au)RL, false);
        }
        if (!a->no_build) {
            RES = build_arith_op(a, B, optype, _llvalue((enode)LL), _llvalue((enode)RL), N, is_sign(rtype));
        }
        if (ptr_arith) {
            // ptr - ptr returns i64; ptr +/- int returns ptr type
            if (is_ptr(LL) && is_ptr(RL))
                rtype = etypeid(i64);
            else
                rtype = is_ptr(LL) ? (etype)LL : (etype)RL;
        }

    } else if (optype >= OPType__add && optype <= OPType__left) {
        // load unloaded values (vector-member subscripts arrive as GEPs)
        if (!LL->loaded && (is_prim(LL->autype) || is_ptr(LL)))
            LL = e_load(a, LL, null);
        if (!RL->loaded && (is_prim(RL->autype) || is_ptr(RL)))
            RL = e_load(a, RL, null);
        LL = e_create(a, rtype, (Au)LL, false); // generate compare != 0 if not already i1
        RL = e_create(a, rtype, (Au)RL, false);

        if (!a->no_build) {
            RES = build_arith_op(a, B, optype, _llvalue((enode)LL), _llvalue((enode)RL), N, is_sign(rtype));
        }
 
    } else if (optype >= OPType__bind && optype <= OPType__assign_left) {

        // assignments perform a store
        verify(mL, "left-hand operator must be a emember");
        if (!a->no_build) {
            
            // already computed in R-value
            if (optype <= OPType__assign) {
                RES = a->no_build ? null : _llvalue((enode)RL);
                literal = RL->literal;
            } else {
                // map compound assign op to its base arithmetic op
                OPType base_op;
                switch (optype) {
                    case OPType__assign_add:   base_op = OPType__add;         break;
                    case OPType__assign_sub:   base_op = OPType__sub;         break;
                    case OPType__assign_mul:   base_op = OPType__mul;         break;
                    case OPType__assign_div:   base_op = OPType__div;         break;
                    case OPType__assign_or:    base_op = OPType__bitwise_or;  break;
                    case OPType__assign_and:   base_op = OPType__bitwise_and; break;
                    case OPType__assign_xor:   base_op = OPType__xor;         break;
                    case OPType__assign_mod:   base_op = OPType__mod;         break;
                    case OPType__assign_right: base_op = OPType__right;       break;
                    case OPType__assign_left:  base_op = OPType__left;        break;
                    default: verify(false, "invalid compound assignment"); base_op = 0;
                }
                // load values for compound assign (e.g. ptr += 1)
                enode LL_val = !LL->loaded ? e_load(a, LL, null) : LL;
                enode RL_val = !RL->loaded ? e_load(a, RL, null) : RL;
                RES = a->no_build ? null :
                    build_arith_op(a, B, base_op, _llvalue((enode)LL_val), _llvalue((enode)RL_val), N, is_sign(rtype));
            }
            LLVMBuildStore(B, RES, _llvalue((enode)mL));
        } else {
            if (optype <= OPType__assign)
                literal = RL->literal;
        }
    } else if (optype == OPType__compare) {
        return e_cmp(a, LL, RL);
    } else {
        verify(optype >= OPType__equal && optype <= OPType__less_eq, "invalid comparison operation");
        return e_cmp_op(a, optype, LL, RL);
    }
    return with_value(RES, enode(
        mod,        a,
        autype,         rtype->autype,
        meta_a,     rtype->meta_a,
        literal,    literal,
        loaded,     true));
}

#define evar_is(n, id) (n->autype && n->autype->ident && strcmp(n->autype->ident, id) == 0)

static enode lookup_by_unique_type(aether a, Au_t required_type) {
    // walk innermost scope first; first match wins. previously this
    // counted all matches and errored on ambiguity, but in practice the
    // innermost scope is the right answer and forcing the user to
    // disambiguate every time was friction without benefit.
    efunc enc_fn = context_func(a);
    enode self   = enc_fn ? enc_fn->target : null;

    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];

        // walk the inheritance chain for class scopes (per inherits() in
        // Au.c, parent classes are reached via au->context). without this
        // walk, inherited members of the enclosing class are invisible to
        // context resolution and the user has to redeclare them locally.
        Au_t walk = ctx;
        bool walk_is_record = false;
        while (walk && walk != typeid(Au)) {
            walk_is_record = (walk->member_type == AU_MEMBER_TYPE) &&
                             (walk->is_class || walk->is_struct);

            members(walk, mem) {
                if (mem->member_type != AU_MEMBER_VAR) continue;
                Au_t var_type = au_arg_type((Au)mem);
                if (var_type != required_type && !inherits(var_type, required_type))
                    continue;
                // class/struct scopes: materialize via self.member access so
                // the value is properly fetched (LLVMGetParam, GEP, etc.)
                // instead of grabbing a possibly-stale cached evar.
                if (walk_is_record && self) {
                    Au_t self_au = au_arg_type((Au)self->autype);
                    if (self_au && (self_au == walk || inherits(self_au, walk)))
                        return access(self, string(mem->ident));
                }
                // an instance member with no self has no storage to read
                if (walk_is_record && !mem->is_static) continue;
                evar v = u(evar, mem);
                if (v) return (enode)v;
            }
            arg_list(walk, mem) {
                if (mem->member_type != AU_MEMBER_VAR) continue;
                Au_t var_type = au_arg_type((Au)mem);
                if (var_type != required_type && !inherits(var_type, required_type))
                    continue;
                evar v = u(evar, mem);
                if (v) return (enode)v;
            }
            // only walk parent chain for class/struct scopes; non-record
            // lexical scopes (functions, statements, modules) don't have
            // a meaningful inheritance chain to walk via ->context.
            if (walk->member_type != AU_MEMBER_TYPE) break;
            if (!walk->is_class && !walk->is_struct) break;
            if (walk->context == walk) break;
            walk = walk->context;
        }
    }

    return null;
}

// resolve all context members on a newly allocated instance 
// (before our post-init (init; the complexity of this term 
// ambiguates it as an actual solution to component programming 
// with the least amount of complexity))
// in short i think i am a fan of this since 
// its the one thing i am not moving away from after years-of-fiddling..

AU_EXPORT void aether_e_assign_if_null(aether a, enode prop, Au value) {
    emit_guard;
    LLVMValueRef      fn        = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    LLVMBasicBlockRef assign_bb = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "assign_if");
    LLVMBasicBlockRef merge_bb  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "assign_merge");
    enode loaded   = enode_value(prop, false);
    LLVMValueRef is_null = LLVMBuildICmp(B, LLVMIntEQ,
        _llvalue((enode)loaded), LLVMConstNull(LLVMTypeOf(_llvalue((enode)loaded))), "is_null");
    LLVMBuildCondBr(B, is_null, assign_bb, merge_bb);
    LLVMPositionBuilderAtEnd(B, assign_bb);
    e_assign(a, prop, value, OPType__assign);
    LLVMBuildBr(B, merge_bb);
    LLVMPositionBuilderAtEnd(B, merge_bb);
}

AU_EXPORT bool etype_inherits(etype mdl, etype base);

static void resolve_context_members(enode target, map user_provides) {
    aether a = au_active(target->mod);
    if (a->no_build)
        return;
    // entrypoint allocation: the module is responsible for wiring its own
    // context (it owns the lifecycle), so the auto-resolver would just
    // fail or pick the wrong slot. build_entrypoint sets this flag.
    if (a->skip_context_resolve)
        return;

    // canonical resolves types from enode, as well as dissolves any aliases
    Au_t type = canonical(target)->autype;

    if (!is_rec(target->autype))
        return;
    
    do {
        members(type, mem) {
            if (mem->member_type != AU_MEMBER_VAR || !mem->is_context)
                continue;

            enode found     = user_provides ? (enode)get(user_provides, (Au)string(mem->ident)) : null;
            enode scope_var = null;
            Au_t  required_type = mem->src;

            if (!found) {
                // self-context: if the just-allocated `target` already
                // satisfies the requirement (its type IS or inherits from
                // required_type), bind the context to target itself. Covers
                // cases like `Window : Display` where Texture wants `w :
                // Display` — the Window we're constructing IS the Display.
                etype target_t = canonical(target);
                etype req_t    = u(etype, required_type);
                if (target_t && req_t &&
                    (target_t->autype == required_type ||
                     etype_inherits(target_t, req_t))) {
                    scope_var = target;
                } else {
                    // context members may be unresolved at construction time —
                    // a context is a weak (non-holding) slot, so leaving it null
                    // is valid. it gets wired up later (e.g. Model.r set in
                    // finish[]). not finding it in scope is not an error.
                    scope_var = lookup_by_unique_type(a, required_type);
                }
            } else {
                etype ctx = u(etype, required_type);
                verify(etype_inherits(canonical(found), canonical(ctx)),
                    "user provided context %o not compatible with %o", canonical(found), canonical(ctx));
            }

            // if prop is already set, we should not overwrite it!.. this means some form of branching here
            enode prop = access(target, string(mem->ident));
            enode selected = found ? found : scope_var;

            if (selected)
                e_assign_if_null(a, prop, (Au)selected);
        }
        type = type->context;

    } while (type && type != typeid(Au));
}

AU_EXPORT enode aether_e_operand(aether a, Au op, etype src_model) {
    emit_guard;
    if (instanceof(op, efunc)) {
        // efuncs are already resolved — don't load
    } else if (instanceof(op, enode)) {
        op = (Au)enode_value((enode)op, false);
    }
    if (!op) {
        if (is_ptr(src_model) || !src_model)
            return e_null(a, src_model);

        return with_value(LLVMConstNull(lltype(src_model)), enode(mod, a, autype, src_model->autype,
            loaded, true));
    }
    
    if (isa(op) == typeid(string))
        return e_create(a, src_model,
            (Au)e_interpolate(a, (string)op), false);
    
    if (isa(op) == typeid(const_string))
        return e_create(a, src_model, (Au)e_operand_primitive(a, op), false); //e_create(a, src_model, (Au)e_operand_primitive(a, op), false);
    
    if (isa(op) == typeid(map)) {
        return e_create(a, src_model, op, false);
    }

    //if (src_model == etypeid(i64)) {
    //    return e_create(a, src_model, op, false);
    //}
    Au_t op_isa = isa(op);
    if (instanceof(op, array)) {
        verify(src_model != null, "expected src_model with array data");
        return e_create(a, src_model, op, false);
    }

    enode r = e_operand_primitive(a, op);
    return src_model ? e_create(a, src_model, (Au)r, false) : r;
}

AU_EXPORT enode aether_e_null(aether a, etype mdl) {
    emit_guard;
    if (!mdl) mdl = etypeid(handle);
    verify(is_ptr(mdl) || is_func_ptr(mdl), "%o not compatible with null value", mdl);
    return with_value(LLVMConstNull(lltype(mdl)), enode(mod, a, loaded, true, autype, mdl->autype,
        meta_a, mdl->meta_a, meta_b, mdl->meta_b));
}

enode aether_e_primitive_convert(aether a, enode expr, etype rtype);

/// copy constant primitive data into a vector allocated by e_vector
/// vec is the result of e_vector (points to data area), const_data is a global constant array
AU_EXPORT none aether_e_vector_init(aether a, etype element_type, enode vec, array nodes) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return;
 
    int ln = len(nodes);
    if (ln == 0) return;
 
    /// check if all elements are constant
    bool all_const = true;
    for (int i = 0; i < ln; i++) {
        enode node = (enode)nodes->origin[i];
        if (!node->literal) { all_const = false; break; }
    }
 
    if (all_const) {
        /// build a global constant array and memcpy into the vector
        LLVMValueRef *elems = malloc(sizeof(LLVMValueRef) * ln);
        for (int i = 0; i < ln; i++) {
            enode node = (enode)nodes->origin[i];
            elems[i] = _llvalue((enode)node);
        }
        LLVMValueRef const_arr = LLVMConstArray(lltype(element_type), elems, ln);
        free(elems);
 
        static int ident = 0;
        char gname[32];
        sprintf(gname, "new_const_%i", ident++);
        LLVMValueRef G = LLVMAddGlobal(a->module_ref, LLVMTypeOf(const_arr), llvm_id(a, gname));
        LLVMSetLinkage(G, LLVMInternalLinkage);
        LLVMSetGlobalConstant(G, 1);
        LLVMSetInitializer(G, const_arr);
 
        /// memcpy from constant global into allocated vector data
        LLVMTypeRef i8ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef dst  = LLVMBuildBitCast(B, _llvalue((enode)vec), i8ptr, "vec.dst");
        LLVMValueRef src  = LLVMBuildBitCast(B, G, i8ptr, "const.src");
        u64 byte_size = (u64)ln * (element_type->autype->abi_size / 8);
        LLVMValueRef sz   = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), byte_size, 0);
        LLVMBuildMemCpy(B, dst, 1, src, 1, sz);
    } else {
        /// store each element individually
        for (int i = 0; i < ln; i++) {
            enode node = (enode)nodes->origin[i];
            LLVMValueRef idx = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), i, 0);
            LLVMValueRef gep = LLVMBuildGEP2(B, lltype(element_type), _llvalue((enode)vec), &idx, 1, "elem.ptr");
            LLVMValueRef val = _llvalue((enode)node);
            if (!node->loaded)
                val = LLVMBuildLoad2(B, lltype(element_type), val, "struct_cp");
            LLVMBuildStore(B, val, gep);
        }
    }
}

AU_EXPORT none aether_e_setenv(aether a, symbol key, symbol val) {
    emit_guard;
    if (a->no_build) return;
    LLVMValueRef fn = LLVMGetNamedFunction(a->module_ref, "setenv");
    if (!fn) {
        LLVMTypeRef args[] = { LLVMPointerTypeInContext(a->module_ctx, 0),
                               LLVMPointerTypeInContext(a->module_ctx, 0),
                               LLVMInt32TypeInContext(a->module_ctx) };
        LLVMTypeRef fn_ty = LLVMFunctionType(LLVMInt32TypeInContext(a->module_ctx), args, 3, 0);
        fn = LLVMAddFunction(a->module_ref, "setenv", fn_ty);
    }
    LLVMTypeRef args_ty[] = { LLVMPointerTypeInContext(a->module_ctx, 0),
                              LLVMPointerTypeInContext(a->module_ctx, 0),
                              LLVMInt32TypeInContext(a->module_ctx) };
    LLVMTypeRef fn_ty = LLVMFunctionType(LLVMInt32TypeInContext(a->module_ctx), args_ty, 3, 0);
    LLVMValueRef k  = LLVMBuildGlobalStringPtr(B, key, "env_key");
    LLVMValueRef v  = LLVMBuildGlobalStringPtr(B, val, "env_val");
    LLVMValueRef ow = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0);
    LLVMValueRef call_args[] = { k, v, ow };
    LLVMBuildCall2(B, fn_ty, fn, call_args, 3, "");
}

static enode e_meta_a_node(aether a, Au meta_a) {
    if (!meta_a) return e_null(a, etypeid(Au_t));
    if (instanceof(meta_a, enode)) return (enode)meta_a;
    // the runtime sees what an alias names (a vec of names holds
    // vectors); the alias itself is the compiler's alone
    Au_t mt = instanceof(meta_a, etype) ? ((etype)meta_a)->autype
                                        : (Au_t)meta_a;
    if (mt && mt->is_alias && !mt->is_pointer) {
        Au_t real = au_arg_type((Au)mt);
        if (real && real != mt) return e_typeid(a, etype_prep(a, real));
    }
    if (instanceof(meta_a, etype)) return e_typeid(a, (etype)meta_a);
    return e_typeid(a, u(etype, (Au_t)meta_a));
}

static enode e_meta_b_node(aether a, Au meta_b) {
    if (!meta_b) return e_null(a, etypeid(Au));
    if (instanceof(meta_b, enode)) return (enode)meta_b;
    if (instanceof(meta_b, etype)) return e_typeid(a, (etype)meta_b);
    if (instanceof(meta_b, shape)) {
        shape s = (shape)meta_b;
        array ar = array(alloc, s->count);
        for (int ii = 0; ii < s->count; ii++)
            push(ar, _i64(s->data[ii]));
        return e_create(a, etypeid(shape), (Au)m(
            "count", _i64(s->count),
            "data",  e_const_array(a, etypeid(i64), ar)), false);
    }
    return e_typeid(a, u(etype, (Au_t)meta_b));
}

AU_EXPORT enode aether_e_meta_ids(aether a, Au meta_a, Au meta_b) {
    emit_guard;
    Au_t atype = au_lookup("Au_t");
    etype atype_vector = etype_ptr(a, atype, null);

    a->is_const_op = false;
    if (a->no_build) return e_noop(a, atype_vector);

    if (!meta_a && !meta_b)
        return e_null(a, atype_vector);

    // convert meta_a to enode (Au_t or etype -> typeid enode)
    enode meta_a_node = null;
    if (meta_a) {
        if (instanceof(meta_a, enode))
            meta_a_node = (enode)meta_a;
        else if (instanceof(meta_a, etype))
            meta_a_node = e_typeid(a, (etype)meta_a);
        else
            meta_a_node = e_typeid(a, u(etype, (Au_t)meta_a));
    }

    // convert meta_b to enode (shape, etype, Au_t -> enode)
    enode meta_b_node = null;
    if (meta_b) {
        if (instanceof(meta_b, enode)) {
            meta_b_node = (enode)meta_b;
        } else if (instanceof(meta_b, shape)) {
            shape s = (shape)meta_b;
            array ar = array(alloc, s->count);
            for (int ii = 0; ii < s->count; ii++)
                push(ar, _i64(s->data[ii]));
            meta_b_node = e_create(a, etypeid(shape), (Au)m(
                "count", _i64(s->count),
                "data",  e_const_array(a, etypeid(i64), ar)
            ), false);
        } else if (instanceof(meta_b, etype)) {
            meta_b_node = e_typeid(a, (etype)meta_b);
        } else {
            meta_b_node = e_typeid(a, u(etype, (Au_t)meta_b));
        }
    }

    enode metas[] = { meta_a_node, meta_b_node };
    LLVMTypeRef elemTy = lltype(atype_vector);
    LLVMTypeRef arrTy  = LLVMArrayType(elemTy, 2);
    LLVMValueRef arr_alloc = entry_alloca(a, arrTy, "meta_ids");
    LLVMBuildStore(B, LLVMConstNull(arrTy), arr_alloc);

    for (int i = 0; i < 2; i++) {
        if (!metas[i]) continue;
        LLVMValueRef idxs[] = {
            LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0),
            LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), i, 0)
        };
        LLVMValueRef gep = LLVMBuildGEP2(B, arrTy, arr_alloc, idxs, 2, "");
        LLVMBuildStore(B, _llvalue((enode)metas[i]), gep);
    }

    return with_value(arr_alloc, enode(mod, a, loaded, true, autype, etype_ptr(a, atype, null)->autype));
}

AU_EXPORT none aether_e_cond_return(aether a, enode cond, Au value) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return;

    LLVMBasicBlockRef entry = LLVMGetInsertBlock(B);
    LLVMValueRef      fn    = LLVMGetBasicBlockParent(entry);
    LLVMBasicBlockRef ret   = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "cond.ret");
    LLVMBasicBlockRef cont  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "cond.cont");

    // branch: if cond is true, return; otherwise continue
    LLVMValueRef test = _llvalue((enode)e_create(a, etypeid(bool), (Au)cond, false));
    LLVMBuildCondBr(B, test, ret, cont);

    // ---- return block ----
    LLVMPositionBuilderAtEnd(B, ret);
    e_fn_return(a, value);

    // ---- continue block ----
    LLVMPositionBuilderAtEnd(B, cont);
    // builder is now positioned here, execution continues
}

AU_EXPORT enode aether_e_expect_begin(aether a, enode cond) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(bool));

    // convert condition to bool
    LLVMValueRef test = _llvalue((enode)e_create(a, etypeid(bool), (Au)cond, false));

    // store result in a debug-visible variable
    static int expect_seq = 0;
    char name[64];
    snprintf(name, sizeof(name), "_expect_%d", expect_seq++);
    LLVMValueRef alloc = entry_alloca(a, LLVMInt1TypeInContext(a->module_ctx), name);
    LLVMBuildStore(B, test, alloc);

    // branch: if false, trap; otherwise continue
    LLVMBasicBlockRef entry = LLVMGetInsertBlock(B);
    LLVMValueRef      fn    = LLVMGetBasicBlockParent(entry);
    LLVMBasicBlockRef fail  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "expect.fail");
    LLVMBasicBlockRef cont  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "expect.cont");
    LLVMBuildCondBr(B, test, cont, fail);

    // leave the builder in the fail block: the CALLER parses the message
    // next, so its string only ever builds on the failing path
    LLVMPositionBuilderAtEnd(B, fail);
    return with_value(LLVMBasicBlockAsValue(cont), enode(mod, a, autype, etypeid(bool)->autype, loaded, true));
}

AU_EXPORT enode aether_e_expect_end(aether a, enode ctx, enode msg) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(bool));

    if (msg) {
        enode str_msg = e_create(a, etypeid(string), (Au)msg, false);
        // extract ->chars from string object for fputs
        Au_t chars_mem = find_member(typeid(string), "chars", AU_MEMBER_VAR, 0, false);
        enode chars_node = chars_mem ? etype_access((etype)str_msg, string("chars")) : str_msg;
        enode cstr_val = enode_value(chars_node, true);

        LLVMTypeRef i8ptr  = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMTypeRef i32_ty = LLVMInt32TypeInContext(a->module_ctx);
        // fputs to stderr
        LLVMTypeRef  fputs_args[] = { i8ptr, i8ptr };
        LLVMTypeRef  fputs_ty = LLVMFunctionType(i32_ty, fputs_args, 2, 0);
        LLVMValueRef fputs_fn = LLVMGetNamedFunction(a->module_ref, "fputs");
        if (!fputs_fn)
            fputs_fn = LLVMAddFunction(a->module_ref, "fputs", fputs_ty);
    #ifdef __APPLE__
        cstr stderr_sym = "__stderrp";
    #else
        cstr stderr_sym = "stderr";
    #endif
        LLVMValueRef stderr_fn = LLVMGetNamedGlobal(a->module_ref, stderr_sym);
        if (!stderr_fn)
            stderr_fn = LLVMAddGlobal(a->module_ref, i8ptr, llvm_id(a, stderr_sym));
#ifdef _WIN32
            // the ucrt has no such symbol of its own; posix.cc exports one
            LLVMSetDLLStorageClass(stderr_fn, LLVMDLLImportStorageClass);
#endif
        LLVMValueRef stderr_val = LLVMBuildLoad2(B, i8ptr, stderr_fn, "stderr_val");
        LLVMValueRef args[] = { _llvalue((enode)cstr_val), stderr_val };
        LLVMBuildCall2(B, fputs_ty, fputs_fn, args, 2, "");
        LLVMValueRef nl = LLVMBuildGlobalStringPtr(B, "\n", "expect_nl");
        LLVMValueRef args_nl[] = { nl, stderr_val };
        LLVMBuildCall2(B, fputs_ty, fputs_fn, args_nl, 2, "");
        LLVMTypeRef  fflush_ty = LLVMFunctionType(i32_ty, &i8ptr, 1, 0);
        LLVMValueRef fflush_fn = LLVMGetNamedFunction(a->module_ref, "fflush");
        if (!fflush_fn)
            fflush_fn = LLVMAddFunction(a->module_ref, "fflush", fflush_ty);
        LLVMValueRef nullp = LLVMConstNull(i8ptr);
        LLVMBuildCall2(B, fflush_ty, fflush_fn, &nullp, 1, "");
    }
    // a failed expect is a runtime error, not a crash: exit(1)
    LLVMTypeRef  i32_ty2  = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef  void_ty  = LLVMVoidTypeInContext(a->module_ctx);
    LLVMTypeRef  exit_ty  = LLVMFunctionType(void_ty, &i32_ty2, 1, 0);
    LLVMValueRef exit_fn  = LLVMGetNamedFunction(a->module_ref, "exit");
    if (!exit_fn)
        exit_fn = LLVMAddFunction(a->module_ref, "exit", exit_ty);
    LLVMValueRef one = LLVMConstInt(i32_ty2, 1, 0);
    LLVMBuildCall2(B, exit_ty, exit_fn, &one, 1, "");
    LLVMBuildUnreachable(B);

    // ---- continue block ----
    LLVMPositionBuilderAtEnd(B, LLVMValueAsBasicBlock(_llvalue((enode)ctx)));

    // past the branch the condition held: expect reads as true
    return e_operand(a, (Au)_bool(true), etypeid(bool));
}

AU_EXPORT enode aether_e_expect(aether a, enode cond, enode msg) {
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(bool));
    enode ctx = e_expect_begin(a, cond);
    return e_expect_end(a, ctx, msg);
}

// log: Au.log prints the message under the object's binding stamp
AU_EXPORT enode aether_e_log(aether a, enode self, enode msg) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(none));
    // a release keeps its log statements in the source, not in the binary: --logging keeps them
    if (a->release && !a->logging) return e_noop(a, etypeid(none));
    debug_emit(a);
    efunc f_log = (efunc)u(efunc,
        find_member(etypeid(Au)->autype, "log", AU_MEMBER_FUNC, 0, false));
    verify(f_log, "Au.log not found");
    enode str_msg  = e_create(a, etypeid(string), (Au)msg, false);
    enode cstr_msg = e_create(a, etypeid(cstr), (Au)str_msg, false);
    enode target   = self ? self : e_null(a, etypeid(Au));
    return e_fn_call(a, f_log, a(target, cstr_msg), false, false);
}

AU_EXPORT enode aether_e_fault(aether a, enode msg) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(none));

    enode str_msg = e_create(a, etypeid(string), (Au)msg, false);
    LLVMTypeRef ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef args_t[] = {ptr, ptr};
    LLVMTypeRef fn_t = LLVMFunctionType(
        LLVMVoidTypeInContext(a->module_ctx), args_t, 2, 0);
    LLVMValueRef fn = LLVMGetNamedFunction(a->module_ref,
        "au_error_raise");
    if (!fn) fn = LLVMAddFunction(a->module_ref,
        "au_error_raise", fn_t);
    LLVMValueRef args[] = {
        _llvalue((enode)str_msg), LLVMConstNull(ptr)
    };
    LLVMBuildCall2(B, fn_t, fn, args, 2, "");
    LLVMBuildUnreachable(B);

    // create dead block so subsequent code doesn't append to terminated block
    LLVMBasicBlockRef dead = LLVMAppendBasicBlockInContext(a->module_ctx,
        LLVMGetBasicBlockParent(LLVMGetInsertBlock(B)), "post_fault");
    LLVMPositionBuilderAtEnd(B, dead);

    return e_noop(a, etypeid(none));
}

static LLVMValueRef error_runtime_fn(aether a, cstr name,
        LLVMTypeRef result, LLVMTypeRef* args, unsigned count) {
    LLVMTypeRef type = LLVMFunctionType(result, args, count, 0);
    LLVMValueRef fn = LLVMGetNamedFunction(a->module_ref, name);
    return fn ? fn : LLVMAddFunction(a->module_ref, name, type);
}

static LLVMValueRef error_call(aether a, cstr name,
        LLVMTypeRef result, LLVMTypeRef* arg_types,
        LLVMValueRef* args, unsigned count) {
    LLVMValueRef fn = error_runtime_fn(a, name, result,
        arg_types, count);
    LLVMTypeRef type = LLVMFunctionType(result, arg_types, count, 0);
    return LLVMBuildCall2(B, type, fn, args, count,
        result == LLVMVoidTypeInContext(a->module_ctx) ? "" : name);
}

static LLVMValueRef error_setjmp(aether a, LLVMValueRef frame) {
    LLVMTypeRef ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef i32t = LLVMInt32TypeInContext(a->module_ctx);
    LLVMValueRef env = error_call(a, "au_error_frame_env", ptr,
        &ptr, &frame, 1);
    LLVMTypeRef args_t[2] = {ptr, ptr};
    unsigned count = target_is_pe(a) ? 2 : 1;
    cstr name = target_is_pe(a) ? "_setjmp" : "setjmp";
    LLVMValueRef fn = error_runtime_fn(a, name, i32t,
        args_t, count);
    unsigned kind = LLVMGetEnumAttributeKindForName(
        "returns_twice", 13);
    if (kind) {
        LLVMAttributeRef attr = LLVMCreateEnumAttribute(
            a->module_ctx, kind, 0);
        LLVMAddAttributeAtIndex(fn, LLVMAttributeFunctionIndex,
            attr);
    }
    LLVMValueRef args[2] = {env, null};
    if (count == 2) {
        LLVMTypeRef ov[] = {ptr};
        unsigned iid = LLVMLookupIntrinsicID("llvm.frameaddress", 17);
        LLVMValueRef intr = LLVMGetIntrinsicDeclaration(
            a->module_ref, iid, ov, 1);
        LLVMTypeRef fa_t = LLVMFunctionType(ptr, &i32t, 1, 0);
        LLVMValueRef zero = LLVMConstInt(i32t, 0, false);
        args[1] = LLVMBuildCall2(B, fa_t, intr, &zero, 1,
            "frameaddr");
    }
    LLVMTypeRef type = LLVMFunctionType(i32t, args_t, count, 0);
    return LLVMBuildCall2(B, type, fn, args, count, "try_status");
}

static LLVMValueRef error_frame_new(aether a) {
    LLVMTypeRef ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    return error_call(a, "au_error_frame_new", ptr,
        null, null, 0);
}

static void error_frame_action(aether a, cstr name,
        LLVMValueRef frame) {
    LLVMTypeRef ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef none = LLVMVoidTypeInContext(a->module_ctx);
    error_call(a, name, none, &ptr, &frame, 1);
}

static void error_build_finally(subprocedure builder,
        array tokens) {
    if (builder && tokens) sp_invoke(builder, (Au)tokens);
}

AU_EXPORT enode aether_e_try(aether a, array try_tokens,
        array catch_tokens, array finally_tokens, evar catch_var,
        subprocedure try_builder, subprocedure catch_builder,
        subprocedure finally_builder) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) {
        sp_invoke(try_builder, (Au)try_tokens);
        if (catch_tokens)
            sp_invoke(catch_builder, (Au)catch_tokens);
        error_build_finally(finally_builder, finally_tokens);
        return e_noop(a, etypeid(none));
    }

    LLVMTypeRef ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef i32t = LLVMInt32TypeInContext(a->module_ctx);
    LLVMValueRef parent = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    LLVMBasicBlockRef body = LLVMAppendBasicBlockInContext(
        a->module_ctx, parent, "try_body");
    LLVMBasicBlockRef caught = LLVMAppendBasicBlockInContext(
        a->module_ctx, parent, "try_caught");
    LLVMBasicBlockRef final = LLVMAppendBasicBlockInContext(
        a->module_ctx, parent, "try_finally");
    LLVMBasicBlockRef merge = LLVMAppendBasicBlockInContext(
        a->module_ctx, parent, "try_merge");
    LLVMValueRef reasons[4];
    LLVMValueRef frames[4];
    LLVMBasicBlockRef incoming[4];
    unsigned incoming_count = 0;

    LLVMValueRef frame = error_frame_new(a);
    error_frame_action(a, "au_error_frame_push", frame);
    LLVMValueRef status = error_setjmp(a, frame);
    LLVMValueRef normal = LLVMBuildICmp(B, LLVMIntEQ, status,
        LLVMConstNull(i32t), "try_normal");
    LLVMBuildCondBr(B, normal, body, caught);

    LLVMPositionBuilderAtEnd(B, body);
    sp_invoke(try_builder, (Au)try_tokens);
    if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B))) {
        error_frame_action(a, "au_error_frame_pop", frame);
        error_frame_action(a, "au_error_frame_drop", frame);
        reasons[incoming_count] = LLVMConstInt(
            LLVMInt1TypeInContext(a->module_ctx), 0, false);
        frames[incoming_count] = LLVMConstNull(ptr);
        incoming[incoming_count++] = LLVMGetInsertBlock(B);
        LLVMBuildBr(B, final);
    }

    LLVMPositionBuilderAtEnd(B, caught);
    error_frame_action(a, "au_error_frame_pop", frame);
    if (!catch_tokens) {
        reasons[incoming_count] = LLVMConstInt(
            LLVMInt1TypeInContext(a->module_ctx), 1, false);
        frames[incoming_count] = frame;
        incoming[incoming_count++] = LLVMGetInsertBlock(B);
        LLVMBuildBr(B, final);
    } else {
        if (catch_var) {
            LLVMValueRef msg = error_call(a,
                "au_error_frame_message", ptr, &ptr, &frame, 1);
            LLVMBuildStore(B, msg, _llvalue((enode)catch_var));
        }
        LLVMValueRef catch_frame = error_frame_new(a);
        error_frame_action(a, "au_error_frame_push", catch_frame);
        LLVMValueRef catch_status = error_setjmp(a, catch_frame);
        LLVMValueRef catch_normal = LLVMBuildICmp(B, LLVMIntEQ,
            catch_status, LLVMConstNull(i32t), "catch_normal");
        LLVMBasicBlockRef catch_body = LLVMAppendBasicBlockInContext(
            a->module_ctx, parent, "catch_body");
        LLVMBasicBlockRef catch_failed = LLVMAppendBasicBlockInContext(
            a->module_ctx, parent, "catch_failed");
        LLVMBuildCondBr(B, catch_normal, catch_body, catch_failed);

        LLVMPositionBuilderAtEnd(B, catch_body);
        sp_invoke(catch_builder, (Au)catch_tokens);
        if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B))) {
            error_frame_action(a, "au_error_frame_pop", catch_frame);
            error_frame_action(a, "au_error_frame_drop", catch_frame);
            error_frame_action(a, "au_error_frame_drop", frame);
            reasons[incoming_count] = LLVMConstInt(
                LLVMInt1TypeInContext(a->module_ctx), 0, false);
            frames[incoming_count] = LLVMConstNull(ptr);
            incoming[incoming_count++] = LLVMGetInsertBlock(B);
            LLVMBuildBr(B, final);
        }

        LLVMPositionBuilderAtEnd(B, catch_failed);
        error_frame_action(a, "au_error_frame_pop", catch_frame);
        error_frame_action(a, "au_error_frame_drop", frame);
        reasons[incoming_count] = LLVMConstInt(
            LLVMInt1TypeInContext(a->module_ctx), 1, false);
        frames[incoming_count] = catch_frame;
        incoming[incoming_count++] = LLVMGetInsertBlock(B);
        LLVMBuildBr(B, final);
    }

    LLVMPositionBuilderAtEnd(B, final);
    LLVMValueRef rethrow = LLVMBuildPhi(B,
        LLVMInt1TypeInContext(a->module_ctx), "try_rethrow");
    LLVMValueRef failed_frame = LLVMBuildPhi(B, ptr,
        "try_failed_frame");
    LLVMAddIncoming(rethrow, reasons, incoming, incoming_count);
    LLVMAddIncoming(failed_frame, frames, incoming, incoming_count);
    error_build_finally(finally_builder, finally_tokens);
    LLVMBasicBlockRef rethrow_block = LLVMAppendBasicBlockInContext(
        a->module_ctx, parent, "try_rethrow");
    if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B)))
        LLVMBuildCondBr(B, rethrow, rethrow_block, merge);

    LLVMPositionBuilderAtEnd(B, rethrow_block);
    error_frame_action(a, "au_error_frame_rethrow", failed_frame);
    LLVMBuildUnreachable(B);

    LLVMPositionBuilderAtEnd(B, merge);
    return e_noop(a, etypeid(none));
}

AU_EXPORT catcher context_catcher(aether a);


AU_EXPORT enode enode_super(etype n, enode efn) {
    aether a = au_active(n->mod);
    return enode(
        mod, (aether)a, autype, n->autype->context, avoid_ftable, true, target, efn, is_super, true, loaded, true);
}

AU_EXPORT bool aether_e_fn_return(aether a, Au o) {
    emit_guard;
    efunc f = context_func(a);
    verify (f, "function not found in context");

    a->is_const_op = false;
    catcher cat = context_catcher(a);

    if (a->no_build) return cat && cat->rtype;

    // set debug location for return statement
    debug_emit(a);

    if (cat && cat->rtype) {
        enode conv = e_create(a, cat->rtype, o, false);
        LLVMAddIncoming(_llvalue((enode)cat->phi), &(LLVMValueRef){_llvalue((enode)conv)},
            &(LLVMBasicBlockRef){LLVMGetInsertBlock(B)}, 1);
        LLVMBuildBr(B, cat->block);
        return true;
    } else {
        f->autype->has_return = true;

        if (cat)
            cat->last_return = true;
        
        if (a->timing && f->timing_start_value) {
            // use last statement's debug loc for epilogue, not stale peek
            debug_emit(a);
            emit_func_timing_end(a, f->timing_start_value, f->timing_func_id);
        }

        if (is_void(f->autype->rtype))
            LLVMBuildRetVoid(B);
        else {
            enode conv = e_create(a, (etype)u(etype, f->autype->rtype), o, false);
            enode ret_val = enode_value(conv, true);
            etype rtype = (etype)u(etype, f->autype->rtype);
            LLVMValueRef rv = _llvalue((enode)ret_val);
            // the function returns the struct's register shape: read the
            // struct's memory as that shape
            LLVMTypeRef  rs = LLVMGetReturnType(_lltype_slot((etype)f));
            bool as_ptr = LLVMGetTypeKind(LLVMTypeOf(rv)) == LLVMPointerTypeKind;
            if (rtype && rtype->autype->is_struct && (as_ptr ||
                    rs != LLVMTypeOf(rv))) {
                if (!as_ptr) {
                    LLVMValueRef tmp = entry_alloca(a, LLVMTypeOf(rv), "ret_spill");
                    LLVMBuildStore(B, rv, tmp);
                    rv = tmp;
                }
                LLVMBuildRet(B, LLVMBuildLoad2(B, rs, rv, "struct_ret"));
            } else
                LLVMBuildRet(B, rv);
        }
        return false;
    }
}

AU_EXPORT etype formatter_type(aether a, cstr input) {
    cstr p = input;
    // skip flags/width/precision
    while (*p && strchr("-+ #0123456789.", *p)) p++;
    if (strncmp(p, "lld", 3) == 0 ||
        strncmp(p, "lli", 3) == 0) return etypeid(i64);
    if (strncmp(p, "llu", 3) == 0) return etypeid(u64);
    if (strncmp(p, "llx", 3) == 0 ||
        strncmp(p, "llX", 3) == 0) return etypeid(u64);

    // single-l and z modifiers (long / size_t) — u64 on Linux x86-64
    if (strncmp(p, "ld", 2) == 0 ||
        strncmp(p, "li", 2) == 0) return etypeid(i64);
    if (strncmp(p, "lu", 2) == 0) return etypeid(u64);
    if (strncmp(p, "lx", 2) == 0 ||
        strncmp(p, "lX", 2) == 0) return etypeid(u64);
    if (strncmp(p, "zd", 2) == 0 ||
        strncmp(p, "zi", 2) == 0) return etypeid(i64);
    if (strncmp(p, "zu", 2) == 0) return etypeid(u64);
    if (strncmp(p, "zx", 2) == 0 ||
        strncmp(p, "zX", 2) == 0) return etypeid(u64);

    switch (*p) {
        case 'd': case 'i':
                  return etypeid(i32); 
        case 'u': return etypeid(u32);
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
                  return etypeid(f64);
        case 'x': case 'X':
                  return etypeid(u32);
        case 's': return etypeid(symbol);
        case 'p': return u(etype, etypeid(symbol)->autype->ptr);
    }
    fault("formatter implementation needed");
    return null;
}

static etype func_target(etype fn) {
    aether a = au_active(fn->mod);
    if (fn->autype->is_imethod)
        return u(etype, fn->autype->context);
    
    return null;
}

// often we have either a struct or a class* 
// and we want to ensure a pointer to either one, in-order to make a target
static etype ensure_pointer(etype t) {
    if (!t || t->autype->is_pointer || t->autype->is_class) return t;
    return etype_ptr(t->mod, t->autype, null);
}

AU_EXPORT enode aether_e_is(aether a, enode L, Au R) {
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(bool));

    enode L_type =  e_offset(a, L, _i64(-sizeof(struct _Au)), false);
    enode L_ptr  =    e_load(a, L_type, null); /// must override the mdl type to a ptr, but offset should not perform a unit translation but rather byte-based
    enode R_ptr  = e_operand(a, R, null);
    return aether_e_eq(a, L_ptr, R_ptr);
}


// short-circuit two already-evaluated bool enodes
// combine: OPType__or  -> if L true, skip R  (returns true early)
//          OPType__and -> if L false, skip R  (returns false early)
AU_EXPORT enode e_short_circuit_pair(aether a, OPType combine, enode L, enode R) {
    emit_guard;
    etype m_bool = etypeid(bool);
    if (a->no_build) return e_noop(a, m_bool);
    
    enode L_bool = e_create(a, m_bool, (Au)L, false);
    enode R_bool = e_create(a, m_bool, (Au)R, false);
    
    LLVMValueRef func = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    
    LLVMBasicBlockRef eval_block  = LLVMAppendBasicBlockInContext(a->module_ctx, func, "hat_eval");
    LLVMBasicBlockRef merge_block = LLVMAppendBasicBlockInContext(a->module_ctx, func, "hat_merge");
    LLVMBasicBlockRef L_block     = LLVMGetInsertBlock(B);
    
    if (combine == OPType__or) {
        LLVMBuildCondBr(B, _llvalue((enode)L_bool), merge_block, eval_block);
    } else {
        LLVMBuildCondBr(B, _llvalue((enode)L_bool), eval_block, merge_block);
    }
    
    // R side - re-emit R_bool in the eval block
    LLVMPositionBuilderAtEnd(B, eval_block);
    LLVMBasicBlockRef R_block = LLVMGetInsertBlock(B);
    LLVMBuildBr(B, merge_block);
    
    // merge
    LLVMPositionBuilderAtEnd(B, merge_block);
    LLVMValueRef phi = LLVMBuildPhi(B, LLVMInt1TypeInContext(a->module_ctx), "hat_result");
    LLVMValueRef      vals[] = { _llvalue((enode)L_bool), _llvalue((enode)R_bool) };
    LLVMBasicBlockRef bbs[]  = { L_block,       R_block };
    LLVMAddIncoming(phi, vals, bbs, 2);
    
    return with_value(phi, enode(mod, a, autype, m_bool->autype, loaded, true));
}

AU_EXPORT enode convertible(etype fr, etype to);

// no disassemble!
AU_EXPORT enode aether_e_short_circuit(aether a, OPType optype, enode L) {
    emit_guard;
    if (a->no_build) {
        enode R = (enode)a->parse_expr((Au)a, null);
        return e_noop(a, (etype)evar_type((evar)L));
    }
    LLVMValueRef func = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));

    // load unloaded primitive/enum values before short-circuit
    if (!L->loaded && !is_ptr(L) && !is_class(L))
        L = enode_value(L, true);

    // explicit-ref member || fallback (`floats = floats || new f32[shape]`):
    // evar_type resolves to the ELEMENT type (f32 — numeric, which degrades
    // the result to bool). the value here is the POINTER — phi it raw
    bool L_ref = (L->autype->member_type == AU_MEMBER_VAR && L->autype->is_explicit_ref) ||
                 L->is_explicit_ref;
    if (L_ref) {
        if (!L->loaded) L = enode_value(L, false);
        enode L_bool = e_create(a, etypeid(bool), (Au)L, false);
        LLVMBasicBlockRef eval_r_block = LLVMAppendBasicBlockInContext(a->module_ctx, func, "eval_r");
        LLVMBasicBlockRef merge_block  = LLVMAppendBasicBlockInContext(a->module_ctx, func, "merge");
        LLVMBasicBlockRef L_final      = LLVMGetInsertBlock(B);
        if (optype == OPType__or)
            LLVMBuildCondBr(B, _llvalue((enode)L_bool), merge_block, eval_r_block);
        else
            LLVMBuildCondBr(B, _llvalue((enode)L_bool), eval_r_block, merge_block);
        LLVMPositionBuilderAtEnd(B, eval_r_block);
        enode R = (enode)a->parse_expr((Au)a, null);
        if (!R->loaded) R = enode_value(R, false);
        // R not a pointer (`ref && flag`): degrade result to bool
        if (LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)R))) != LLVMPointerTypeKind) {
            enode R_bool = e_create(a, etypeid(bool), (Au)R, false);
            LLVMBasicBlockRef R_block = LLVMGetInsertBlock(B);
            LLVMBuildBr(B, merge_block);
            LLVMPositionBuilderAtEnd(B, merge_block);
            LLVMValueRef phi = LLVMBuildPhi(B, lltype(etypeid(bool)), "sc_result");
            LLVMValueRef      vals[] = { _llvalue((enode)L_bool), _llvalue((enode)R_bool) };
            LLVMBasicBlockRef bbs[]  = { L_final,       R_block };
            LLVMAddIncoming(phi, vals, bbs, 2);
            return with_value(phi, enode(mod, a, autype, etypeid(bool)->autype, loaded, true));
        }
        verify(LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)L))) == LLVMPointerTypeKind,
            "short-circuit on ref member requires pointer operands");
        LLVMBasicBlockRef R_block = LLVMGetInsertBlock(B);
        LLVMBuildBr(B, merge_block);
        LLVMPositionBuilderAtEnd(B, merge_block);
        LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef phi = LLVMBuildPhi(B, ptr_ty, "sc_ref_result");
        LLVMValueRef      vals[] = { _llvalue((enode)L), _llvalue((enode)R) };
        LLVMBasicBlockRef bbs[]  = { L_final,  R_block };
        LLVMAddIncoming(phi, vals, bbs, 2);
        return with_value(phi, enode(mod, a, autype, au_arg_type((Au)L), loaded, true,
            is_explicit_ref, true));
    }

    // convert L to both its own type and bool before branching
    etype rtype = (etype)evar_type((evar)L);
    etype m_bool = etypeid(bool);
    enode L_conv = e_create(a, rtype, (Au)L, false);
    enode L_bool = e_create(a, m_bool, (Au)L, false);

    LLVMBasicBlockRef eval_r_block = LLVMAppendBasicBlockInContext(a->module_ctx, func, "eval_r");
    LLVMBasicBlockRef merge_block  = LLVMAppendBasicBlockInContext(a->module_ctx, func, "merge");
    LLVMBasicBlockRef L_final      = LLVMGetInsertBlock(B);

    if (optype == OPType__or) {
        LLVMBuildCondBr(B, _llvalue((enode)L_bool), merge_block, eval_r_block);
    } else {
        LLVMBuildCondBr(B, _llvalue((enode)L_bool), eval_r_block, merge_block);
    }

    // eval R block
    LLVMPositionBuilderAtEnd(B, eval_r_block);
    enode R = (enode)a->parse_expr((Au)a, null);

    // if R can't convert to L's type, fall back to bool for both.
    // numeric primitives (i32, f32, etc.) have no "missing value" —
    // value-preservation via constructor-based conversion silently allocates
    // (e.g. array_with_i32 wraps a count as a new array). only preserve when
    // both sides are non-numeric AND convertible without a ctor detour.
    // pointer-shaped primitives (ARef, handle, cstr) keep value semantics —
    // they compare against null naturally, just like class/pointer types.
    Au_t L_au = L_conv->autype;
    Au_t R_au = R->autype;
    bool ln = L_au->is_integral || L_au->is_realistic || L_au == typeid(bool);
    bool rn = R_au->is_integral || R_au->is_realistic || R_au == typeid(bool);
    // an object of another class is never converted to keep its
    // value: a string && an object ran the object's cast, null too
    Au_t la = au_arg_type((Au)L_au);
    Au_t ra = au_arg_type((Au)R_au);
    bool foreign = la && ra && la != ra && ra->is_class &&
        !inherits(ra, la) && !inherits(la, ra);
    if (ln || rn || foreign || !convertible((etype)R, rtype)) {
        rtype = m_bool;
        L_conv = L_bool;
    }

    enode R_conv = e_create(a, rtype, (Au)R, false);
    LLVMBasicBlockRef R_block = LLVMGetInsertBlock(B);
    LLVMBuildBr(B, merge_block);

    // merge block with PHI
    LLVMPositionBuilderAtEnd(B, merge_block);
    LLVMValueRef phi = LLVMBuildPhi(B, lltype(rtype), "sc_result");

    LLVMValueRef      vals[] = { _llvalue((enode)L_conv), _llvalue((enode)R_conv) };
    LLVMBasicBlockRef bbs[]  = { L_final,       R_block };
    LLVMAddIncoming(phi, vals, bbs, 2);

    return with_value(phi, enode(
        mod,    a,
        autype,     rtype->autype,
        loaded, true));
}

bool inherits(Au_t src, Au_t check);

AU_EXPORT none enode_inspect(enode a) {
}

AU_EXPORT enode aether_lambda_fcall(aether a, efunc mem, array user_args) {
    // a variable holding a lambda carries `fn` on its TYPE, not on the var
    Au_t mem_type = au_arg_type((Au)mem->autype);
    Au_t decl_lam = null;
    if (!find_member(mem_type, "vfn", AU_MEMBER_VAR, 0, false)) {
        // a slot DECLARED `lambda R [ A ]` holds an instance of the lambda
        // class: its own type has the signature but no members, so retype
        // the value to lambda and keep the signature for the args
        if (mem_type && mem_type->is_lambda) {
            decl_lam = mem_type;
            // a class member is a SLOT holding the instance; an argument
            // already is the instance. only the slot needs loading
            bool slot = mem->autype->member_type == AU_MEMBER_VAR &&
                        mem->autype->context && is_rec(mem->autype->context);
            LLVMValueRef lv = _llvalue((enode)mem);
            if (slot)
                lv = LLVMBuildLoad2(B, LLVMPointerTypeInContext(a->module_ctx, 0),
                        lv, "lambda_slot");
            mem = (efunc)with_value(lv,
                enode(mod, a, autype, typeid(lambda), loaded, true));
        } else {
            // a plain function pointer: call it directly
            mem->autype->is_funcptr = true;
            return e_fn_call(a, mem, user_args, false, false);
        }
    }

    // declared lambda instance — access fn and ctx. lambda is a class, so a
    // variable holding one is a slot: load the object before reaching in
    enode inst       = mem->loaded ? (enode)mem : enode_value((enode)mem, false);
    efunc fn_ptr     = (efunc)enode_value(access(inst, string("vfn")), false);
    enode ctx_ptr    = enode_value(access(inst, string("context")), false);
    etype rtype      = u(etype, decl_lam ? (Au)decl_lam->rtype : mem->meta_a);
    enode lambda_fn  = u(enode, mem->autype->src);
    if (rtype) mem->meta_a = hold((Au)rtype->autype);

    array args = array(alloc, 32, assorted, true);

    push(args, (Au)ctx_ptr);
    // vfn is an untyped callback: coerce each arg to the func's own
    // parameter type, or it boxes and the callee reads a pointer
    // a declared slot carries the signature on its own type
    Au_t lfn = decl_lam ? decl_lam :
               lambda_fn ? lambda_fn->autype : (Au_t)mem->meta_b;
    int  ai  = 0;
    each(user_args, Au, arg) {
        enode n = (enode)arg;
        if (lfn && ai < lfn->args.count) {
            etype pt = u(etype, au_arg_type(lfn->args.origin[ai]));
            if (pt) n = e_create(a, pt, (Au)n, false);
        }
        push(args, (Au)n);
        ai++;
    }

    fn_ptr->meta_a = hold(mem->meta_a);
    fn_ptr->meta_b = hold(mem->meta_b);
    return e_fn_call(a, fn_ptr, args, false, false);
}

// a method on a typed vector that returns Au returns its element type
// the number element type of a vector receiver (args[0]), else null
static Au_t call_vector_number(efunc fn, array args) {
    if (!fn || !fn->target) return null;
    enode t = (args && len(args)) ? (enode)instanceof(args->origin[0], enode) : null;
    if (!t) t = (enode)fn->target;
    Au_t  tau = t->autype ? au_arg_type((Au)t->autype) : null;
    if (!tau || !au_is_vector(tau)) return null;
    Au_t m = t->autype->meta.a ? t->autype->meta.a : (Au_t)t->meta_a;
    if (!m && t->autype->member_type == AU_MEMBER_VAR && t->autype->src)
        m = t->autype->src->meta.a;
    if (!m || m->is_pointer || !(m->is_integral || m->is_realistic))
        return null;
    return m;
}

static Au_t call_elem_type(efunc fn, etype rtype, array args) {
    if (!fn || !fn->target || !rtype) return null;
    aether a   = au_active(fn->mod);
    etype  aue = etypeid(Au);
    if (rtype != aue && rtype->autype != aue->autype && rtype->autype != typeid(Au))
        return null;
    // the receiver rides as args[0]; fn->target is the self parameter
    enode t = (args && len(args)) ? (enode)instanceof(args->origin[0], enode) : null;
    if (!t) t = (enode)fn->target;
    Au_t  tau = t->autype ? au_arg_type((Au)t->autype) : null;
    if (!tau || !au_is_vector(tau)) return null;
    Au_t m = t->autype->meta.a ? t->autype->meta.a : (Au_t)t->meta_a;
    if (!m && t->autype->member_type == AU_MEMBER_VAR && t->autype->src)
        m = t->autype->src->meta.a;
    return m;
}

enode aether_e_fn_call(aether a, efunc fn, array args, bool is_super, bool is_poly) { sequencer
    emit_guard;
    static i64 test = 0;
    test++;
    bool funcptr = is_func_ptr((Au)fn);
    if (!funcptr && !fn->used)
         fn->used = true;



    Au_t au = fn->autype;

    a->is_const_op = false;
    if (a->no_build) {
        Au_t rtype_au = fn->autype->rtype;
        if (fn->autype->member_type == AU_MEMBER_VAR) {
            // funcptr variable: walk src until funcptr, then rtype is return type
            Au_t fp = fn->autype;
            while (fp && !fp->is_funcptr && fp->src) fp = fp->src;
            rtype_au = fp->rtype;
        }
        etype rt9 = u(etype, rtype_au);
        Au_t  e9  = call_elem_type(fn, rt9, args);
        return e_noop(a, e9 ? etype_prep(a, e9) : rt9);
    }
    // before the target is re-typed to the method's self parameter
    Au_t elem9 = call_elem_type(fn, u(etype, fn->autype->rtype), args);
    // a vector of numbers copies an element's bytes from the value
    // it is handed: a number goes as the address of a stack slot,
    // never a boxed object made per call (a push a value was an
    // allocation: millions of them filling a mesh)
    Au_t vnum9 = call_vector_number(fn, args);
    // a push onto a vector of numbers, inline: the value at
    // origin[count] while there is room, else the call (it grows)
    if (vnum9 && args && len(args) == 2 && !funcptr &&
            strcmp(fn->autype->ident, "push") == 0) {
        enode recv9 = (enode)instanceof(args->origin[0], enode);
        enode val9  = (enode)instanceof(args->origin[1], enode);
        etype ve9   = val9 ? canonical(val9) : null;
        if (recv9 && ve9 && au_arg_type((Au)ve9->autype) == vnum9) {
            enode obj9  = recv9->loaded ? recv9 : enode_value(recv9, true);
            enode vv9   = enode_value(val9, true);
            LLVMTypeRef i32t = LLVMInt32TypeInContext(a->module_ctx);
            LLVMTypeRef pt   = LLVMPointerTypeInContext(a->module_ctx, 0);
            LLVMTypeRef et9  = lltype(ve9);
            LLVMValueRef slot9 = entry_alloca(a, et9, "push_value");
            LLVMBuildStore(B, _llvalue((enode)vv9), slot9);
            enode cnt_p = etype_access((etype)obj9, string("count"));
            enode alc_p = etype_access((etype)obj9, string("alloc"));
            enode org_p = etype_access((etype)obj9, string("origin"));
            LLVMValueRef cnt = LLVMBuildLoad2(B, i32t, _llvalue((enode)cnt_p), "count");
            LLVMValueRef alc = LLVMBuildLoad2(B, i32t, _llvalue((enode)alc_p), "alloc");
            LLVMValueRef room = LLVMBuildICmp(B, LLVMIntSLT, cnt, alc, "room");
            LLVMValueRef fnv9 = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
            LLVMBasicBlockRef fast = LLVMAppendBasicBlockInContext(a->module_ctx, fnv9, "push.fast");
            LLVMBasicBlockRef slow = LLVMAppendBasicBlockInContext(a->module_ctx, fnv9, "push.grow");
            LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(a->module_ctx, fnv9, "push.done");
            LLVMBuildCondBr(B, room, fast, slow);
            LLVMPositionBuilderAtEnd(B, fast);
            LLVMValueRef org = LLVMBuildLoad2(B, pt, _llvalue((enode)org_p), "origin");
            LLVMValueRef at  = LLVMBuildGEP2(B, et9, org, &cnt, 1, "at");
            LLVMBuildStore(B, _llvalue((enode)vv9), at);
            LLVMBuildStore(B, LLVMBuildAdd(B, cnt, LLVMConstInt(i32t, 1, 0), ""),
                _llvalue((enode)cnt_p));
            LLVMBuildBr(B, done);
            LLVMPositionBuilderAtEnd(B, slow);
            LLVMValueRef vp_fn = LLVMGetNamedFunction(a->module_ref, "vector_push");
            LLVMTypeRef  vp_ty = LLVMFunctionType(pt, (LLVMTypeRef[]){ pt, pt }, 2, 0);
            if (!vp_fn) vp_fn = LLVMAddFunction(a->module_ref, "vector_push", vp_ty);
            LLVMBuildCall2(B, vp_ty, vp_fn,
                (LLVMValueRef[]){ _llvalue((enode)obj9), slot9 }, 2, "");
            LLVMBuildBr(B, done);
            LLVMPositionBuilderAtEnd(B, done);
            // the pushed value comes back as the element, as the
            // call's result does
            etype pe9 = u(etype, vnum9);
            if (!pe9) pe9 = etype_prep(a, vnum9);
            enode r9 = value(pe9, LLVMBuildLoad2(B, lltype(pe9), slot9, "elem"));
            r9->from_call = true;
            return r9;
        }
    }

    // set debug location for call site
    debug_emit(a);

    etype_implement((etype)fn, false);
    
    Au    arg0        = args ? get(args, 0) : null;
    enode first_arg   = arg0 ? e_operand(a, arg0, null) : null;
    enode target_type = (!funcptr && fn->target) ? (enode)fn->target : null;
    bool  first_is_alloc = first_arg && first_arg->is_alloc && !is_super && !first_arg->is_super;

    if (target_type && first_arg) {
        // only check needed: is first_arg's pointer state compatible with target
        Au info_target_instance = head(arg0);
        bool direct_Au     = au_arg_type((Au)target_type->autype) == typeid(Au);
        bool arg_is_ptr    = is_ptr((Au)first_arg) || !first_arg->loaded;
        bool target_is_ptr = is_ptr((Au)target_type) || !target_type->loaded || target_type->autype->is_target;
        if (direct_Au) {
            // an Au target takes any pointer; only a plain value is wrong
            bool value_is_ptr = _llvalue((enode)first_arg) &&
                LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)first_arg))) == LLVMPointerTypeKind;
            verify(arg_is_ptr || value_is_ptr,
                "cannot pass primitive value as Au on %o %i", fn, seq);
        } else {
            // prim methods take self by pointer (f64*); a self that arrived
            // as a loaded value spills to a slot and passes its address
            if (!arg_is_ptr && target_is_ptr && first_arg->loaded &&
                is_prim(au_arg_type((Au)first_arg->autype))) {
                LLVMValueRef slot = entry_alloca(a,
                    LLVMTypeOf(_llvalue((enode)first_arg)), "self_addr");
                LLVMBuildStore(B, _llvalue((enode)first_arg), slot);
                first_arg = with_value(slot, enode(mod, a,
                    autype, first_arg->autype, loaded, false));
                Au old0 = args->origin[0];
                args->origin[0] = hold((Au)first_arg);
                drop(old0);
                arg_is_ptr = true;
            }
            verify(arg_is_ptr == target_is_ptr, "target pointer mismatch on %o %i", fn, seq);
        }
    }

    bool is_Au = !target_type || inherits(au_arg_type((Au)target_type->autype), typeid(Au));

    int n_args = args ? len(args) : 0;
    
    verify(funcptr || n_args == fn->autype->args.count ||
        (n_args > fn->autype->args.count && fn->autype->is_vargs),
        "arg count mismatch on %s.%s (given %i, expected %i)",
        fn->autype->context ? fn->autype->context->ident : "?", fn->autype->ident, n_args, fn->autype->args.count);
    
    Au_t type_id = isa(fn);
    LLVMValueRef* arg_values = calloc(n_args, sizeof(LLVMValueRef));
    LLVMTypeRef*  arg_types  = calloc(n_args, sizeof(LLVMValueRef));
    LLVMTypeRef   F          = funcptr ? null : lltype(fn);
    LLVMValueRef  V          = _llvalue((enode)fn);

    // function pointer members need loading — V is the slot address, not the pointer value
    if (funcptr && V && !fn->loaded)
        V = LLVMBuildLoad2(B, LLVMPointerTypeInContext(a->module_ctx, 0), V, "fptr_load");

    bool is_abstract = fn->autype->is_abstract;
    Au_t ctx = fn->autype->context;
    while (ctx) {
        Au_t m = find_member(ctx, fn->autype->ident, 0, 0, false);
        if (m && m->is_abstract) {
            is_abstract = true;
            break;
        }
        if (ctx == typeid(Au))
            break;
        ctx = ctx->context;
    }

    // -----------------------------------------------------------------------
    // Dynamic Dispatch Logic                           ( hold onto your butts )
    // -----------------------------------------------------------------------
    // If this is an instance method, we must look up the implementation 
    // in the runtime type's vtable (ft) rather than using the static symbol.

    bool extra_qualifiers = !fn->is_super && !is_super && fn->autype->access_type != interface_intern &&
        (is_abstract || (((!a->direct && first_arg) || (first_arg && first_arg->is_any)) && !first_is_alloc &&
         fn->autype->is_imethod && !funcptr &&
         !(target_type && target_type->target && target_type->target->avoid_ftable))) &&
         (!target_type || (!is_struct((Au)target_type->autype->src) && !is_struct((Au)target_type)));
        
    if ((is_poly || (first_arg && first_arg->is_any)) && extra_qualifiers) {

        verify(n_args > 0, "instance method %o requires 'this' argument", fn);
        
        // 1. Get the instance pointer ('this' is always the first argument)
        // We need the raw value to perform pointer arithmetic
        Au    arg0       = get(args, 0);
        enode first_arg  = e_operand(a, arg0, null);
        LLVMValueRef instance = _llvalue((enode)first_arg);

        // 2. Get the Object Header
        // The ABI defines the header as residing immediately before the object pointer.
        // header = ((struct _Au*)instance) - 1
        char name[256];
        sprintf(name, "this_%i", seq);
        LLVMTypeRef  i8_ptr_ty  = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef i8_this    = LLVMBuildBitCast(B, instance, i8_ptr_ty, name);
        
        // Calculate offset: -sizeof(struct _Au)
        // We use the compiler's knowledge of the struct size to burn the constant into IR
        LLVMValueRef offset_neg = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), -(int)sizeof(struct _Au), true);
        LLVMValueRef header_ptr = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), i8_this, &offset_neg, 1, "header_ptr");

        // 3. Load the Runtime Type (Au_t)
        // The 'type' is the first member of struct _Au
        LLVMTypeRef  Au_t_ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0); // void** (pointer to type pointer)
        LLVMValueRef header_cast = LLVMBuildBitCast(B, header_ptr, Au_t_ptr_ty, "header_cast");
        LLVMValueRef type_ptr    = LLVMBuildLoad2(B, i8_ptr_ty, header_cast, "type_ptr");

        // 4. Access the Function Table (ft)
        // The function table is located at `offsetof(struct _Au_f, ft)` within the type object.
        LLVMValueRef type_i8     = LLVMBuildBitCast(B, type_ptr, i8_ptr_ty, "type_i8");
        LLVMValueRef ft_offset   = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), offsetof(struct _Au_f, ft), false);
        LLVMValueRef ft_base     = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), type_i8, &ft_offset, 1, "ft_base");

        // 5. Index into the Function Table
        // Retrieve the specific method index assigned during schema creation
        int method_index = fn->autype->member_index; 
        Au f_info = head(fn);
        verify(method_index >= 0, "method %o has invalid vtable index", fn);

        LLVMValueRef ft_array      = LLVMBuildBitCast(B, ft_base, Au_t_ptr_ty, "ft_array");
        LLVMValueRef method_idx    = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), method_index, false);
        LLVMValueRef func_ptr_addr = LLVMBuildGEP2(B, i8_ptr_ty, ft_array, &method_idx, 1, "func_ptr_addr");
        
        // 6. Load and Cast the Function Pointer
        LLVMValueRef func_ptr_void = LLVMBuildLoad2(B, i8_ptr_ty, func_ptr_addr, "func_ptr_void");

        // debug: print vtable dispatch info
#if 0
        if (a->debug) {
            LLVMTypeRef  printf_args[] = { i8_ptr_ty };
            LLVMTypeRef  printf_ty     = LLVMFunctionType(LLVMInt32TypeInContext(a->module_ctx), printf_args, 1, true);
            LLVMValueRef printf_fn     = LLVMGetNamedFunction(a->module_ref, "printf");
            if (!printf_fn)
                printf_fn = LLVMAddFunction(a->module_ref, "printf", printf_ty);
            char fmt_str[256];
            sprintf(fmt_str, "vtable dispatch: %%s.%s [%%d] type=%%p ft=%%p fn=%%p\n\n", fn->autype->ident);
            LLVMValueRef fmt = LLVMBuildGlobalStringPtr(B, fmt_str, "vtable_fmt");
            // load type->ident (first field of Au_t after header is ident at offset 8)
            LLVMValueRef ident_ptr = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), type_ptr,
                &(LLVMValueRef){LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), offsetof(struct _Au_f, ident), false)}, 1, "ident_ptr");
            LLVMValueRef ident_val = LLVMBuildLoad2(B, i8_ptr_ty, ident_ptr, "ident_val");
            LLVMValueRef printf_call_args[] = { fmt, ident_val, method_idx, type_ptr, ft_base, func_ptr_void };
            LLVMBuildCall2(B, printf_ty, printf_fn, printf_call_args, 6, "");
        }
#endif

        // Cast the generic void* from vtable to the specific function signature we expect
        V = LLVMBuildBitCast(B, func_ptr_void, LLVMTypeOf(_llvalue((enode)fn)), "vmethod");
    }

    int index = 0;
    if (target_type) {
        // we do not 'need' target so we dont have it.
        // we get instance from the fact that its within a class/struct context and is_imethod
        Au_t au_type = target_type->autype;
        if (au_type->member_type == AU_MEMBER_VAR) au_type = au_type->src;

        etype cast_to = u(etype, au_type);
        enode r = e_create(a, cast_to, (Au)first_arg, false);
        arg_values[index++] = _llvalue((enode)r);
    }

    int fmt_idx = -1;
    int arg_idx = -1;
    for (int i = target_type ? 1 : 0; i < fn->autype->args.count; i++) {
        Au_t arg = (Au_t)fn->autype->args.origin[i];
        if (arg->is_formatter) {
            fmt_idx = i;
            arg_idx = i + 1;
            break;
        }
    }

    if (args) {
        int i = 0;
        each (args, Au, arg_value) {
            if (target_type && i == 0) {
                i++;
                continue;
            }
            if (fmt_idx >= 0 && i > fmt_idx)
                break;
 
            // a lambda's vfn is an untyped callback: its args arrive already
            // coerced to the func's own types, so never re-coerce them here
            if (is_lambda(fn) || (funcptr && fn->meta_a)) {
                verify(instanceof(arg_value, enode), "expected enode for runtime function call");
                enode n = (enode)arg_value;
                verify(_llvalue((enode)n), "expected enode value for arg %i", index);
                arg_values[index] = _llvalue((enode)n);
                // the value's own type is the truth here: a context pointer
                // has no registered etype on a worker core
                arg_types[index] = LLVMTypeOf(arg_values[index]);
            } else {
                Au_t  fn_decl = funcptr ? au_arg_type((Au)fn->autype) : fn->autype;
                // for declared args, coerce to the arg's type. for varargs past
                // the declared count, arg_mem is null and we pass the argument
                // through with its own type (vargs have no fixed shape).
                int   decl_count = fn_decl->args.count;
                Au_t  arg_mem    = (i < decl_count) ? (Au_t) micro_get(&fn_decl->args, i) : null;
                evar  arg     = arg_mem ? (evar) u(evar, arg_mem) : null;
                enode n       = (enode)instanceof(arg_value, enode);
                if (index == fmt_idx) {
                    Au_t au_str = isa(n->literal);
                    Au fmt = n ? (Au)instanceof(n->literal, const_string) : null;
                    verify(fmt, "formatter functions require literal, constant strings");
                }
                enode conv;
                etype arg_t = null;
                if (arg_mem) {
                    arg_t = arg_mem->is_explicit_ref ?
                        pointer(a, (Au)u(etype, au_arg_type((Au)arg_mem))) :
                        u(etype, au_arg_type((Au)arg_mem));
                    // an anonymous C pointer type (void*) may have no etype yet
                    if (!arg_t && !arg_mem->is_explicit_ref && au_arg_type((Au)arg_mem))
                        arg_t = etype_prep(a, au_arg_type((Au)arg_mem));
                    etype cn9 = (vnum9 && n) ? canonical(n) : null;
                    if (cn9 && !arg_mem->is_explicit_ref &&
                            au_arg_type((Au)arg_mem) == typeid(Au) &&
                            au_arg_type((Au)cn9->autype) == vnum9) {
                        enode nv9 = enode_value(n, true);
                        LLVMValueRef slot9 = entry_alloca(a,
                            lltype(cn9), "elem_slot");
                        LLVMBuildStore(B, _llvalue((enode)nv9), slot9);
                        conv = value(arg_t, slot9);
                    } else
                        conv = arg_mem->is_explicit_ref ?
                        (enode)instanceof(arg_value, enode) :
                        e_create(a, arg_t, arg_value, false);
                    // a vector handed to a @T param passes its origin
                    if (arg_mem->is_explicit_ref && conv && conv->autype &&
                            au_arg_type((Au)conv->autype) &&
                            au_is_vector(au_arg_type((Au)conv->autype)) &&
                            !au_arg_type((Au)arg_mem)->is_class)
                        conv = e_convert_or_cast(a, arg_t, conv);
                    // a value into a @T primitive param (C++ const T&): give it an address
                    if (arg_mem->is_explicit_ref && conv && conv->loaded && _llvalue((enode)conv) &&
                            is_prim(au_arg_type((Au)arg_mem)) && !au_arg_type((Au)arg_mem)->is_class &&
                            LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)conv))) != LLVMPointerTypeKind) {
                        etype et = u(etype, au_arg_type((Au)arg_mem));
                        enode v  = enode_value(e_create(a, et, (Au)conv, false), true);
                        LLVMValueRef slot = LLVMBuildAlloca(B, _lltype_slot(et), "ref_spill");
                        LLVMBuildStore(B, _llvalue(v), slot);
                        conv = with_value(slot, enode(mod, a, autype, arg_t->autype, loaded, true));
                    }
                    if (arg_mem->is_inlay)
                        conv = enode_value(conv, true);
                    if (!conv->loaded && !arg_mem->is_explicit_ref && !arg_mem->is_pointer &&
                        !arg_mem->is_target && is_prim(au_arg_type((Au)arg_mem)))
                        conv = enode_value(conv, true);
                } else {
                    // vararg: pass through; load unloaded primitives so varargs
                    // get values, not slot pointers.
                    conv = (enode)instanceof(arg_value, enode);
                    if (conv && !conv->loaded && is_prim(conv->autype))
                        conv = enode_value(conv, true);
                    arg_t = (etype)conv->autype ? u(etype, conv->autype) : null;
                }

                // load variables that hold a pointer (e.g. local stack array vars):
                // the function expects a pointer value, but conv->value is the alloca slot
                bool not_ref = !arg_mem || !arg_mem->is_explicit_ref;
                if (!conv->loaded && not_ref &&
                    conv->autype && conv->autype->member_type == AU_MEMBER_VAR &&
                    conv->autype->src && (conv->autype->src->is_pointer || conv->autype->src->elements > 0)) {
                    LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
                    LLVMValueRef ld = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)conv), "arg_ptr_load");
                    conv = with_value(ld, enode(mod, a, autype, conv->autype, loaded, true));
                }
                // a struct param goes by pointer: a struct VALUE (a ternary's
                // choice, a call's result) is put in a slot and its address passed
                if (arg_mem && arg_t && is_struct(arg_t) && !arg_mem->is_inlay &&
                        _llvalue((enode)conv) &&
                        LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)conv))) == LLVMStructTypeKind) {
                    LLVMValueRef sv   = _llvalue((enode)conv);
                    LLVMValueRef slot = entry_alloca(a, LLVMTypeOf(sv), "struct_arg");
                    LLVMBuildStore(B, sv, slot);
                    conv = with_value(slot, enode(mod, a, autype, conv->autype, loaded, false));
                }
                arg_values[index] = _llvalue((enode)conv);
                // a struct goes by pointer, as the callee's own type says
                if (funcptr && arg_t)
                    arg_types[index] = (arg_mem && is_struct(arg_t) &&
                        !arg_mem->is_inlay) ?
                        LLVMPointerTypeInContext(a->module_ctx, 0) : lltype(arg_t);
            }
            i++;
            index++;
        }
    }
    int istart = index;
    
    if (fmt_idx >= 0) {
        Au_t   src_type = isa(args->origin[fmt_idx]);
        enode  fmt_node = instanceof(args->origin[fmt_idx], enode);
        string fmt_str  = (string)instanceof(fmt_node->literal, const_string);
        verify(fmt_str, "expected string literal at index %i for format-function: %o",
            fmt_idx, fn->autype->ident);
        arg_values[fmt_idx] = _llvalue((enode)fmt_node);
        int soft_args = 0;
        symbol p = fmt_str->chars;
        while  (p[0]) {
            if (p[0] == '%' && p[1] != '%') {
                etype arg_type  = formatter_type(a, (cstr)&p[1]);
                Au    o_arg     = args->origin[arg_idx + soft_args];
                enode n_arg     = e_operand(a, o_arg, null);
                enode conv      = e_create(a, arg_type, (Au)n_arg, false);
                arg_values[arg_idx + soft_args] = _llvalue((enode)conv);
                soft_args++;
                index    ++;
                p += 2;
            } else
                p++;

        }
        verify((istart + soft_args) == len(args), "%o: formatter args mismatch", fn->autype->ident);
    }
    
    Au_t rtype_au = fn->autype->rtype;
    if (funcptr && fn->autype->member_type == AU_MEMBER_VAR) {
        Au_t fp = fn->autype;
        while (fp && !fp->is_funcptr && fp->src) fp = fp->src;
        rtype_au = fp->rtype;
    }
    char call_seq[256];
    sprintf(call_seq, "call_%i_%s", seq, fn->autype->ident);
    // a call through a lambda's vfn carries its return type in meta_a
    etype rtype = (is_lambda(fn) || (funcptr && fn->meta_a)) ?
        u(etype, fn->meta_a) : null;
    if (!rtype) rtype = u(etype, rtype_au);
    // void-ness must come from the type the call is BUILT with, or a
    // void call gets a result name and fails the verifier
    bool is_void_ = is_void(rtype ? rtype->autype : rtype_au);
    if (rtype && fn->autype->meta.a)
        rtype = etype(mod, a, autype, rtype->autype,
            meta_a, (Au)fn->autype->meta.a);

    if (funcptr) F = LLVMFunctionType(
        abi_ret(a, a->module_ctx, lltype(rtype), rtype), arg_types,
        n_args, false);

    // C++ virtual: word 0 of the object is the vtable; index the slot
    if (fn->autype->is_cpp_virtual && index > 0 && arg_values[0]) {
        LLVMTypeRef  pt   = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef vptr = LLVMBuildLoad2(B, pt, arg_values[0], "vptr");
        LLVMValueRef vidx = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx),
            fn->autype->member_index, false);
        LLVMValueRef slot = LLVMBuildGEP2(B, pt, vptr, &vidx, 1, "vslot");
        V = LLVMBuildLoad2(B, pt, slot, "vfn");
    }

    // sret thunk: the struct comes back through an out pointer at arg 0
    LLVMValueRef sret = null;
    LLVMValueRef R;
    if (fn->autype->is_sret_thunk) {
        LLVMBasicBlockRef cur = LLVMGetInsertBlock(B);
        LLVMValueRef      fi  = LLVMGetFirstInstruction(
            LLVMGetEntryBasicBlock(LLVMGetBasicBlockParent(cur)));
        if (fi) LLVMPositionBuilderBefore(B, fi);
        else    LLVMPositionBuilderAtEnd(B, LLVMGetEntryBasicBlock(LLVMGetBasicBlockParent(cur)));
        sret = entry_alloca(a, lltype(rtype), "sret");
        LLVMPositionBuilderAtEnd(B, cur);
        LLVMValueRef* sv = calloc(index + 1, sizeof(LLVMValueRef));
        sv[0] = sret;
        memcpy(&sv[1], arg_values, index * sizeof(LLVMValueRef));
        LLVMBuildCall2(B, F, V, sv, index + 1, "");
        free(sv);
        R = null;
    } else
        R = LLVMBuildCall2(B, F, V, arg_values, index, is_void_ ? "" : call_seq);
    free(arg_values);
    free(arg_types);
    // a C++ function returning `const T&` to a primitive: load the value
    if (!is_void_ && fn->autype->is_explicit_ref && rtype_au && rtype_au->is_pointer &&
            rtype_au->src && is_prim(rtype_au->src) && !rtype_au->src->is_class) {
        rtype = u(etype, rtype_au->src);
        R = LLVMBuildLoad2(B, _lltype_slot(rtype), R, "ref_ret");
    }

    // the method's target type IS the return's meta_a (e.g. string.split
    // on a string returns array<string>; qq.split → result_meta_a = string).
    Au result_meta_a = target_type ? (Au)target_type->autype : null;

    enode result;
    if (is_struct(rtype) && !is_void_) {
        // alloca in entry block so it dominates all uses (e.g. across if/else branches)
        LLVMBasicBlockRef current   = LLVMGetInsertBlock(B);
        LLVMValueRef      func      = LLVMGetBasicBlockParent(current);
        LLVMBasicBlockRef entry     = LLVMGetEntryBasicBlock(func);
        LLVMValueRef      first_inst = LLVMGetFirstInstruction(entry);
        if (first_inst)
            LLVMPositionBuilderBefore(B, first_inst);
        else
            LLVMPositionBuilderAtEnd(B, entry);
        LLVMValueRef tmp = sret ? sret : entry_alloca(a, lltype(rtype), "struct-ret");
        LLVMPositionBuilderAtEnd(B, current);
        if (!sret) LLVMBuildStore(B, R, tmp);
        result = with_value(tmp, enode(mod, a, autype, rtype->autype, meta_a, (rtype->meta_a ? rtype->meta_a : result_meta_a), loaded, false));
    } else {
        result = with_value(R, enode(mod, a, autype, rtype->autype, meta_a, (rtype->meta_a ? rtype->meta_a : result_meta_a), loaded, true));
    }
    // an Au out of a vector method is its element: a class element is
    // the object; any other comes back as a pointer at the packed value
    if (elem9) {
        result->autype = elem9;
        if (elem9->is_primitive && !elem9->is_pointer) {
            etype et9 = u(etype, elem9);
            if (!et9) et9 = etype_prep(a, elem9);
            _llvalue_set((enode)result, LLVMBuildLoad2(B, lltype(et9), R, "elem"));
        } else if (!elem9->is_class)
            result->loaded = false;
    }
    result->from_call = true;
    return result;
}

static bool is_same(etype a, etype b) {
    return resolve(a) == resolve(b) && ref_level((Au)a) == ref_level((Au)b);
}

AU_EXPORT enode constructable(etype fr, etype to);

AU_EXPORT enode castable(etype fr, etype to) {
    aether a = au_active(fr->mod);
    bool fr_ptr = is_ptr(fr);
    bool distinct_scalars = fr->autype->is_scalar &&
        to->autype->is_scalar && fr->autype != to->autype;
    if (((fr_ptr && !is_class(fr)) || is_prim(fr)) && is_bool(to))
        return (enode)true;

    /// compatible by match, or with basic integral/real types
    if ((fr == to) || (!distinct_scalars &&
        ((is_realistic(fr) && is_realistic(to)) ||
         (is_integral (fr) && is_integral (to)))))
        return (enode)true;
    
    if (is_generic(fr) && is_class(to))
        return (enode)true;

    // class ↔ class on the same inheritance chain: pointer cast (unless an
    // explicit constructor exists for this pair — those take precedence)
    if (fr->autype && to->autype && fr->autype->is_class && to->autype->is_class &&
        (inherits(fr->autype, to->autype) || inherits(to->autype, fr->autype)) &&
        !constructable(fr, to))
        return (enode)true;
    
    /// primitives may be converted to Au-type Au
    if (is_prim(fr) && is_generic(to))
        return (enode)true;

    /// check cast methods on from (strict match first, then loose)
    Au_t ctx = fr->autype;
    enode loose = null;
    while (ctx) {
        for (int i = 0; i < ctx->members.count; i++) {
            Au_t mem = (Au_t)ctx->members.origin[i];
            if (mem->member_type != AU_MEMBER_CAST) continue;
            bool scalar_match = distinct_scalars &&
                mem->rtype == to->autype;
            if (scalar_match ||
                    (!distinct_scalars &&
                     is_same(u(etype, mem->rtype), to)))
                return (enode)u(enode, mem);
            if (!loose && mem->rtype->is_pointer && to->autype->is_pointer &&
                mem->rtype->src == to->autype->src)
                loose = (enode)u(enode, mem);
        }
        if (ctx->context == ctx) break;
        ctx = ctx->context;
    }
    return loose ? loose : (enode)false;
}


AU_EXPORT enode constructable(etype fr, etype to) {
    if (fr == to)
        return (enode)true;

    
    // if its a primitive, and we want to convert to string -> Au_cast_string
    aether a = au_active(fr->mod);
    bool fr_cstr = canonical(fr) == etypeid(cstr)   ||
                   (is_ptr(fr) && fr->autype->src == typeid(i8));
    bool fr_sym  = canonical(fr) == etypeid(symbol);
    if (to == etypeid(Au) && (fr_cstr || fr_sym)) {
        to = etypeid(string); // string is Au, so we are not lying here; Au is effectively always shiny
    }

    Au_t integral        = null;
    int  integral_count  = 0;
    Au_t realistic       = null;
    int  realistic_count = 0;

    Au_t ctx             = to->autype;
    while (ctx) {
        enode loose_goose = null;
        for (int ii = 0; ii < ctx->members.count; ii++) {
            Au_t mem = (Au_t)ctx->members.origin[ii];
            etype fn = mem->member_type == AU_MEMBER_CONSTRUCT ? u(etype, mem) : null;
            if  (!fn) continue;
            if (fn->autype->args.count != 2) {
                fn->autype->args.count = fn->autype->args.count;
            }
            verify(fn->autype->args.count == 2, "unexpected argument count for constructor"); // target + with-type
            Au_t with_arg = (Au_t)fn->autype->args.origin[1];
            if (with_arg->rtype->is_realistic) {
                if (!realistic) realistic = mem;
                realistic_count++;
            }
            if (with_arg->rtype->is_integral) {
                if (!integral) integral = mem;
                integral_count++;
            }
            Au_t with_src = with_arg->is_explicit_ref ? with_arg->src : with_arg->src;
            Au_t fr_src   = fr->autype->is_pointer      ? fr->autype->src   : fr->autype;
            if ((with_arg->src == typeid(cstr) && fr_cstr) || (with_arg->src == typeid(symbol) && fr_sym) ||
                 with_arg->src == fr->autype || (with_arg->is_explicit_ref && with_src == fr_src))
                return (enode)u(enode, mem);
            else if (with_arg->src == typeid(symbol) && fr_cstr) {
                if (!loose_goose) loose_goose = u(enode, mem);
            }
            else if (with_arg->src == typeid(cstr) && fr_sym) {
                if (!loose_goose) loose_goose = u(enode, mem);
            }
        }
        if (loose_goose) return loose_goose;
        if (ctx == ctx->context) break;
        ctx = ctx->context;
    }

    if (realistic_count == 1 && fr->autype->is_realistic)
        return (enode)u(enode, realistic);

    if (integral_count == 1 && fr->autype->is_integral)
        return (enode)u(enode, integral);

    return (enode)false;
}

static enode scalar_compatible(LLVMTypeRef ea, LLVMTypeRef eb) {
    emit_guard;
    LLVMTypeKind ka = LLVMGetTypeKind(ea);
    LLVMTypeKind kb = LLVMGetTypeKind(eb);

    if (ka == kb) {
        switch (ka) {
            case LLVMIntegerTypeKind:
                if (LLVMGetIntTypeWidth(ea) == LLVMGetIntTypeWidth(eb))
                    return (enode)true;
                else
                    return (enode)false;
            case LLVMFloatTypeKind:   // 32-bit float
            case LLVMDoubleTypeKind:  // 64-bit float
            case LLVMHalfTypeKind:    // 16-bit float
            case LLVMBFloatTypeKind:  // 16-bit bfloat
                return (enode)true; // same kind → compatible
            default:
                return (enode)false;
        }
    }
    return (enode)false;
}

AU_EXPORT bool etype_inherits(etype mdl, etype base) {
    aether a = au_active(mdl->mod);
    if (mdl == base) return true;
    bool inherits = false;
    etype m = mdl;
    if (!is_class(mdl)) return false;
    while (m) {
        if (m == base)
            return true;
        
        if (!m->autype->context) break;
        if (u(etype, m->autype->context) == m) break;
        m = u(etype, m->autype->context);
    }
    return false;
}

static bool is_subclass(Au a0, Au b0) {
    if (is_prim(a0) || is_prim(b0))
        return false;
    Au_t a = au_arg((Au)a0);
    Au_t b = au_arg((Au)b0);
    while (a) {
        if (a == b) return true;
        if (a->context == a) break;
        a = a->context;
    }
    return false;
}

// returns null, true, or the member function used for conversion
AU_EXPORT enode convertible(etype fr, etype to) {
    emit_guard;
    aether a = au_active(fr->mod);
    etype  ma = canonical(fr);
    etype  mb = canonical(to);

    if (ma == mb)
        return (enode)true;

    // a vector hands a raw pointer (or @T slot) its packed elements (origin)
    if (ma->autype && au_is_vector(ma->autype) && !mb->autype->is_class &&
        (mb->autype->is_pointer || (mb->autype->traits & AU_TRAIT_POINTER) ||
         mb->is_explicit_ref || mb->autype->is_explicit_ref ||
         to->autype->is_pointer || (to->autype->traits & AU_TRAIT_POINTER) ||
         to->is_explicit_ref || to->autype->is_explicit_ref))
        return (enode)true;

    // two scalars share a storage type but are DISTINCT types: mm and cm
    // both resolve to f32, and letting that alias skips the user's cast
    // member, handing back the number unconverted
    if (ma->autype->is_scalar && mb->autype->is_scalar &&
            ma->autype != mb->autype) {
        enode ctr = constructable(ma, mb);
        return ctr ? ctr : castable(ma, mb);
    }

    // NOTE: same-size struct → struct is intentionally NOT a free
    // bitcast. distinct struct types (e.g. vec4f and quatf, both four
    // f32s) often need a real conversion via a registered constructor
    // (`quatf_with_vec4f` does the axis-angle → quaternion math). letting
    // them alias here short-circuits past the records branch below where
    // constructable() finds the ctor — silently producing a verbatim
    // copy of the bytes instead of a meaningful conversion. fall through
    // and let constructable() do its job; if no ctor exists e_create's
    // verify will fault loudly rather than emitting a wrong bitcast.
    if (ma->autype->is_pointer && ma->autype->src && ma->autype->src->is_struct && mb->autype->is_struct &&
        ma->autype->src->typesize == mb->autype->typesize && mb->autype->typesize > 0)
        return (enode)true;
    if (ma->autype->is_struct && mb->autype->is_pointer && mb->autype->src && mb->autype->src->is_struct &&
        ma->autype->typesize == mb->autype->src->typesize && ma->autype->typesize > 0)
        return (enode)true;
    if (ma->autype->is_pointer && ma->autype->src == mb->autype)
        return (enode)true;
    if (mb->autype->is_pointer && mb->autype->src == ma->autype)
        return (enode)true;
    // C ABI eightbyte coercion: 8-byte struct passes as one packed scalar
    if (ma->autype->is_struct && !ma->autype->is_pointer && ma->autype->typesize == 8 &&
        (mb->autype == typeid(u64) || mb->autype == typeid(f64)))
        return (enode)true;
    if (ma->autype->is_pointer && mb->autype->is_pointer &&
        au_ancestor(ma->autype) == au_ancestor(mb->autype))
        return (enode)true;

    if (ma->autype->is_enum && (mb->autype->is_integral || mb->autype->is_realistic))
        return (enode)true;
    if (mb->autype->is_enum && (ma->autype->is_integral || ma->autype->is_realistic))
        return (enode)true;
    
    if (ma->autype->is_lambda && mb->autype == typeid(callback))
        return (enode)true;
    if ((!ma->autype->is_class && is_ptr(ma)) && ma->autype->src->is_struct && mb->autype == typeid(Au))
        return (enode)true;

    if (is_func(ma) && (mb == etypeid(ARef) || mb == etypeid(handle)))
        return (enode)true;
    if (ma->autype == typeid(Au_t) && mb->autype == typeid(ARef))
        return (enode)true;
    if (ma->autype->is_class && mb->autype->is_pointer) {
        enode mcast = castable(ma, mb);
        return mcast ? mcast : (enode)true;
    }
    // class ↔ class on the same inheritance chain: pointer cast, unless an
    // explicit constructor exists for this pair.
    if (ma->autype->is_class && mb->autype->is_class &&
        (inherits(ma->autype, mb->autype) || inherits(mb->autype, ma->autype)) &&
        !constructable(ma, mb))
        return (enode)true;
    if (is_ptr(ma->autype) && mb->autype == typeid(Au))
        return (enode)true;
    if ((is_func(ma) || is_func(resolve(ma)) || ma->autype->is_funcptr) && mb->autype->is_funcptr)
        return (enode)true;
    if (ma->autype->is_funcptr && mb->autype == typeid(bool))
        return (enode)true;
    if ((is_class(ma->autype) || ma->autype->is_pointer) && mb->autype == typeid(bool))
        return (enode)true;

    // pointer to i8/u8 is cstr-compatible (converts to string, cstr, symbol).
    // an aarch64 target imports `char` as u8 (its char is unsigned), so a
    // char[] field like VkExtensionProperties.extensionName arrives as u8[]
    if ((ma->autype->is_pointer || ma->autype->elements > 0) &&
        (ma->autype->src == typeid(i8) || ma->autype->src == typeid(u8)) &&
        (mb->autype == typeid(cstr) || mb->autype == typeid(symbol)))
        return (enode)true;

    // allow Au/handle to convert to primitive/struct/class
    if ((ma->autype == typeid(Au) || ma->autype == typeid(handle)) &&
        (mb->autype->is_struct || mb->autype->is_primitive || mb->autype->is_pointer || mb->autype->is_class))
        return (enode)true;

    // handle/Au into explicit ref targets (pointer storage)
    if ((ma->autype == typeid(handle) || ma->autype == typeid(Au)) && to->is_explicit_ref)
        return (enode)true;


    // trust the engineer to use their types in normal ways
    if (ma == etypeid(handle) && (is_class(mb) || mb->autype->is_pointer))
        return (enode)true;

    // schema table conversion
    if (ma->autype->is_schema && mb->autype->is_pointer)
        return (enode)true;
    if (mb->autype->is_schema && ma->autype->is_pointer)
        return (enode)true;
    if (ma->autype->is_schema && mb->autype == typeid(Au_t))
        return (enode)true;
    if (mb->autype->is_schema && ma->autype == typeid(Au_t))
        return (enode)true;

    // unloaded enodes are the same as reference enodes of pointer type
    enode fr_node = instanceof(fr, enode);
    if (fr_node && !fr_node->loaded && (pointer(a, (Au)fr_node->autype) == u(etype, mb->autype) || mb->autype == typeid(Au)))
        return (enode)true;

    // allow pointers of any sort, to boolean
    if  (is_ptr(ma) && mb->autype == typeid(bool)) return (enode)true;

    // todo: ref depth must be the same too
    // todo: ref depth must be the same too
    if (resolve(ma) == resolve(mb) && ref_level((Au)ma) == ref_level((Au)mb)) return (enode)true;

    // more robust conversion is, they are both pointer and not user-created
    if (ma->autype->is_system || mb->autype == typeid(handle))
        return (enode)true;

    if (ma == mb)
        return (enode)true;

    if (is_prim(ma) && is_prim(mb))
        return (enode)true;

    if (!constructable(ma, mb) && is_prim(ma) && inherits(mb->autype, typeid(string)))
        return (enode)true;

    if (is_rec(ma) || is_rec(mb)) {
        Au_t au_type = au_lookup("Au_t");
        if (is_ptr(ma) && ma->autype->src == au_type && mb->autype == au_type)
            return (enode)true;
        if (!is_prim(ma) && !is_prim(mb) && is_subclass((Au)ma, (Au)mb))
            return (enode)true;
        enode mcons = is_rec(mb) ? constructable(ma, mb) : null;
        if (mcons)
            return mcons;
        enode mcast = castable(ma, mb);
        if (!mcast && !is_prim(ma) && !is_prim(mb) && is_subclass((Au)mb, (Au)ma))
            return (enode)true;

        // can only do this if there are no other conversion
        if (!mcast && ma->autype->is_integral && ma->autype->is_pointer && (mb->autype->is_pointer || mb->autype->is_class))
            return (enode)true;

        return mcast;
    } else {
        // the following check should be made redundant by the code below it
        etype sym = etypeid(symbol);
        etype ri8 = etypeid(ref_i8);

        if ((ma == sym && mb == ri8) || (ma == ri8 && mb == sym))
            return (enode)true;

        if (ma->autype->is_pointer && mb->autype->is_pointer)
            return (enode)true;

        LLVMTypeKind ka = LLVMGetTypeKind(lltype(ma));
        LLVMTypeKind kb = LLVMGetTypeKind(lltype(mb));

        // pointers → compare element types
        if (ka == LLVMPointerTypeKind && kb == LLVMPointerTypeKind) {
            // return true if one is of an opaque type
            // return false if the scalar units are different size
            return (enode)true;
        }

        // primitive check should find all other valid ones above this
        return scalar_compatible(lltype(ma), lltype(mb));
    }

    return (enode)false;
}

static bool is_addressable(enode e) {
    emit_guard;
    Au_t au = au_arg((Au)e);
    if (au->member_type == AU_MEMBER_VAR) au = au->src;
    if (is_ptr(au) || is_class(au)) return true;
    if (_llvalue((enode)e) && LLVMIsAGlobalValue(_llvalue((enode)e))) return true;
    return false;
}

AU_EXPORT enode eshape_from_indices(aether a, array indices) {
    emit_guard;
    etype shape_t = etypeid(shape);
    i32 count = len(indices);
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, shape_t);

    // Allocate stack space for the i64 array (data field)
    LLVMTypeRef arr_t = LLVMArrayType(lltype(etypeid(i64)), count);
    LLVMValueRef data_alloc = entry_alloca(a, arr_t, "shape_data");

    // Store each index expression into the data array
    for (i32 i = 0; i < count; i++) {
        enode idx = (enode)indices->origin[i];
        // Convert index to i64 if needed
        enode idx_i64 = e_create(a, etypeid(i64), (Au)idx, false);
        
        LLVMValueRef gep_idxs[] = {
            LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0),
            LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), i, 0)
        };
        LLVMValueRef elem_ptr = LLVMBuildGEP2(B, arr_t, data_alloc, gep_idxs, 2, "");
        LLVMBuildStore(B, _llvalue((enode)idx_i64), elem_ptr);
    }

    // Get pointer to first element (ref_i64 / i64*)
    LLVMValueRef zero = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0);
    LLVMValueRef data_ptr_idxs[] = { zero, zero };
    LLVMValueRef data_ptr = LLVMBuildGEP2(B, arr_t, data_alloc, data_ptr_idxs, 2, "data_ptr");

    enode count_node = e_operand(a, _i64(count), etypeid(i64));
    enode data_node = with_value(data_ptr, enode(mod, a, loaded, true, autype, etypeid(ref_i64)->autype));

    // Lookup shape_from function: shape_from(i64 count, ref_i64 values)
    Au_t shape_from_fn = find_member(typeid(shape), "shape_from", AU_MEMBER_FUNC, 0, false);
    verify(shape_from_fn, "shape_from function not found");

    // Call shape_from(count, data)
    return e_fn_call(a, (efunc)u(efunc, shape_from_fn), a(count_node, data_node), false, false);
}

AU_EXPORT void aether_eputs(aether a, string output) {
    if (a->no_build) return;

    //efunc  fn_puts = (efunc)elookup("puts");
    //e_fn_call(a, fn_puts, a(const_string(chars, output->chars)), false);
}

#ifndef NDEBUG

static void emit_puts_str(aether a, const char* msg) {
    emit_guard;
    LLVMTypeRef i8ptr  = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef i32_ty = LLVMInt32TypeInContext(a->module_ctx);
    LLVMValueRef gstr  = LLVMBuildGlobalStringPtr(B, msg, "");
    LLVMTypeRef  puts_args[] = { i8ptr };
    LLVMTypeRef  puts_ty = LLVMFunctionType(i32_ty, puts_args, 1, 0);
    LLVMValueRef puts_fn = LLVMGetNamedFunction(a->module_ref, "puts");
    if (!puts_fn)
        puts_fn = LLVMAddFunction(a->module_ref, "puts", puts_ty);
    LLVMValueRef args[] = { gstr };
    LLVMBuildCall2(B, puts_ty, puts_fn, args, 1, "");
}

void aether_init_listen(aether a) { }

void aether_emit_listen_entry(aether a, const char* func_name) { }

// query gate: an i1 slot the listen query stores into each statement;
// prints branch on it so only matching scopes emit
AU_EXPORT void aether_listen_gate_create(aether a) {
    emit_guard;
    if (a->no_build || a->listen_gate) return;
    if (!LLVMGetInsertBlock(B)) return;
    LLVMTypeRef  i1 = LLVMInt1TypeInContext(a->module_ctx);
    LLVMValueRef g  = LLVMBuildAlloca(B, i1, "listen_gate");
    LLVMBuildStore(B, LLVMConstInt(i1, 0, 0), g);
    a->listen_gate = g;
}

AU_EXPORT void aether_listen_gate_store(aether a, enode cond) {
    emit_guard;
    if (a->no_build || !a->listen_gate || !cond || !_llvalue((enode)cond)) return;
    LLVMValueRef v  = _llvalue((enode)cond);
    LLVMTypeRef  vt = LLVMTypeOf(v);
    if (LLVMGetTypeKind(vt) == LLVMIntegerTypeKind && LLVMGetIntTypeWidth(vt) != 1)
        v = LLVMBuildICmp(B, LLVMIntNE, v, LLVMConstInt(vt, 0, 0), "");
    else if (LLVMGetTypeKind(vt) == LLVMPointerTypeKind)
        v = LLVMBuildIsNotNull(B, v, "");
    else if (LLVMGetTypeKind(vt) != LLVMIntegerTypeKind)
        return;
    LLVMBuildStore(B, v, (LLVMValueRef)a->listen_gate);
}

static LLVMBasicBlockRef listen_gate_open(aether a) {
    emit_guard;
    if (!a->listen_gate) return null;
    LLVMBasicBlockRef cur = LLVMGetInsertBlock(B);
    if (!cur) return null;
    LLVMValueRef      fn  = LLVMGetBasicBlockParent(cur);
    LLVMBasicBlockRef pb  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "listen_do");
    LLVMBasicBlockRef mb  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "listen_done");
    LLVMTypeRef       i1  = LLVMInt1TypeInContext(a->module_ctx);
    LLVMValueRef      g   = LLVMBuildLoad2(B, i1, (LLVMValueRef)a->listen_gate, "");
    LLVMBuildCondBr(B, g, pb, mb);
    LLVMPositionBuilderAtEnd(B, pb);
    return mb;
}

static void listen_gate_close(aether a, LLVMBasicBlockRef mb) {
    emit_guard;
    if (!mb) return;
    LLVMBuildBr(B, mb);
    LLVMPositionBuilderAtEnd(B, mb);
}

AU_EXPORT void aether_emit_listen_line(aether a, const char* msg) {
    if (!a->listen_active || a->no_build || a->listen_emitting) return;
    LLVMBasicBlockRef mb = listen_gate_open(a);
    emit_puts_str(a, msg);
    listen_gate_close(a, mb);
}

// per-enode value trace (any listen_values target, including '*' now that the
// user wants the full thing). associates the value with the CURRENT source token
// and emits one line
// per token ("    <token-text> = <value>") — if the token hasn't advanced since
// the last emit, skip (so a statement's many internal enodes collapse to one line
// per source token). RAW printf (no e_fn_call -> dodges the formatter validation,
// no enodes -> no enode_init recursion). loaded int/float scalars only, with the
// C-vararg promotions printf needs (small ints -> i32, f32 -> double).
void aether_emit_listen_value(aether a, enode n) {
    emit_guard;
    if (!a->listen_values || a->no_build)       return;
    if (a->listen_emitting)                     return; // query eval must not trace itself
    if (!n || !_llvalue((enode)n) || !n->loaded)          return; // need the scalar value, not an address
    LLVMBasicBlockRef _ibb = LLVMGetInsertBlock(B);
    if (!_ibb)                                  return; // must be inside a function body
    // n->value must belong to the CURRENT function (or be a module constant) — a
    // param/instruction from another function can't be referenced here, or LLVM
    // fails with "argument in another function". surfaces under '*', where param
    // enodes for other functions get init'd while we're positioned elsewhere.
    {
        LLVMValueRef _cf = LLVMGetBasicBlockParent(_ibb), _vf = null, _v = _llvalue((enode)n);
        if (LLVMIsAArgument(_v))         _vf = LLVMGetParamParent(_v);
        else if (LLVMIsAInstruction(_v)) {
            LLVMBasicBlockRef _vb = LLVMGetInstructionParent(_v);
            _vf = _vb ? LLVMGetBasicBlockParent(_vb) : null;
        }
        if (_vf && _vf != _cf) return; // value lives in another function
    }
    LLVMTypeRef  vt     = LLVMTypeOf(_llvalue((enode)n));
    LLVMTypeKind vk     = LLVMGetTypeKind(vt);
    LLVMTypeRef  i32_ty = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef  dbl_ty = LLVMDoubleTypeInContext(a->module_ctx);
    const char*  conv   = null;
    LLVMValueRef arg    = null;
    if (vk == LLVMIntegerTypeKind) {
        unsigned bits = LLVMGetIntTypeWidth(vt);
        if      (bits <  32) { arg = LLVMBuildZExt(B, _llvalue((enode)n), i32_ty, ""); conv = "%i";   }
        else if (bits == 32) { arg = _llvalue((enode)n);                              conv = "%i";   }
        else                 { arg = _llvalue((enode)n);                              conv = "%lli"; }
    } else if (vk == LLVMFloatTypeKind)  { arg = LLVMBuildFPExt(B, _llvalue((enode)n), dbl_ty, ""); conv = "%f"; }
    else if   (vk == LLVMDoubleTypeKind) { arg = _llvalue((enode)n);                              conv = "%f"; }
    if (!conv) return; // pointers / structs / strings: skip for now
    // associate with the current source token; one emit per token — except an
    // assignment result (is_assign), which is unique per line and always forced.
    token tk = aether_peek_safe(a);
    if (!n->is_assign && (!tk || tk == a->listen_last_token)) return;
    a->listen_last_token = tk;
    const char* nm = (tk->chars && tk->chars[0]) ? tk->chars : "(value)";
    char full[300];
    snprintf(full, sizeof(full), "    %s = %s\n", nm, conv); // nm is token text (no '%'); conv is the spec
    LLVMBasicBlockRef mb   = listen_gate_open(a);
    LLVMTypeRef  i8ptr     = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMValueRef gstr      = LLVMBuildGlobalStringPtr(B, full, "");
    LLVMTypeRef  printf_ty = LLVMFunctionType(i32_ty, &i8ptr, 1, /*variadic*/1);
    LLVMValueRef printf_fn = LLVMGetNamedFunction(a->module_ref, "printf");
    if (!printf_fn)
        printf_fn = LLVMAddFunction(a->module_ref, "printf", printf_ty);
    LLVMValueRef args[] = { gstr, arg };
    LLVMBuildCall2(B, printf_ty, printf_fn, args, 2, "");
    listen_gate_close(a, mb);
}

AU_EXPORT bool aether_has_listen(aether a) { return a->listen_active; }
AU_EXPORT void aether_clear_listen(aether a) {
    a->listen_active = false;
    a->listen_values = false;
    a->listen_gate   = null;
}

#else

AU_EXPORT bool aether_has_listen(aether a) { return false; }
void aether_clear_listen(aether a) { }
void aether_emit_listen_value(aether a, enode n) { }
void aether_listen_gate_create(aether a) { }
void aether_listen_gate_store(aether a, enode cond) { }

#endif

AU_EXPORT bool is_accessible(aether a, Au_t m);

enode etype_access(etype target, string name) { sequencer
    emit_guard;
    aether a = au_active(target->mod);
    Au_t target_src = target->autype->member_type == AU_MEMBER_VAR ? target->autype->src : target->autype;
    bool is_typeid = (target_src && (target_src->is_schema || target_src == typeid(Au_t) ||
        (target_src->ident && strcmp(target_src->ident, "Au_t") == 0)));
    Au_t rel = is_typeid ? typeid(Au_t) :
        au_ancestor(target->autype->member_type == AU_MEMBER_VAR ? target->autype->src : target->autype);
    if (!is_typeid && rel && rel->is_c)
        etype_prep(a, rel);
    Au_t   m = find_member(rel, name->chars, 0, 0, true);
    if (!m) {
        printf("access: looking for '%s' on '%s' (is_ptr=%d is_struct=%d is_c=%d members=%d src=%s)\n",
            name->chars, rel->ident ? rel->ident : "?",
            rel->is_pointer, rel->is_struct, rel->is_c, rel->members.count,
            rel->src ? (rel->src->ident ? rel->src->ident : "(no ident)") : "(null)");
        fflush(stdout);
    }
    verify(m, "failed to find member %o on type %o", name, rel);
    bool is_enode = instanceof(target, enode) != null;

    etype t = canonical(target); // resolves to non-alias type
    if (is_ptr(t) && !is_class(t)) t = u(etype, t->autype->src); // check source; t must always be a is_class or is_struct

    // for functions, we return directly with target passed along
    if (is_func((Au)m)) {
        bool  is_super_target = instanceof(target, enode) && ((enode)target)->is_super;
        enode n = enode_value((enode)target, false);


        // primitive method receiver must be addressable
        if (is_prim(n->autype->src) && !is_addressable(n)) {
            etype res = resolve(n);
            LLVMValueRef temp = entry_alloca(a, lltype(res), "prim.recv.addr");
            LLVMBuildStore(B, _llvalue((enode)n), temp);
            n = value(pointer(a, (Au)n->autype->src), temp);
        }
        
        // if primitive, we need to make a temp on stack (reserving Au header space), and obtain pointer to it
        efunc result = efunc(mod, a, autype, m, loaded, true, is_super, is_super_target, target,
            m->is_static ? null : n);

        return (enode)result;
    }

    // enum values should already be created
    if (m->member_type == AU_MEMBER_ENUMV) {
        // for C enum values registered in parent scope, redirect to the actual enum type
        Au_t enum_ctx = m->context;
        Au_t real_m   = m;
        if (enum_ctx && !(enum_ctx->traits & AU_TRAIT_ENUM) && m->type && (m->type->traits & AU_TRAIT_ENUM)) {
            enum_ctx = m->type;
            Au_t found = find_member(enum_ctx, m->ident, AU_MEMBER_ENUMV, 0, false);
            if (found) real_m = found;
        }
        etype_implement(u(etype, enum_ctx), false);
        verify(u(enode, real_m), "expected enode for enum value");
        enode ev = u(enode, real_m);
        if (a->core > 0)
            return with_value(_llvalue(ev), enode(mod, a, autype, real_m, loaded, true));
        return ev;
    }

    enode n = u(enode, m);
    if (n && _llvalue((enode)n) && !n->loaded) {
        // cached node only stands for globals/statics; instance members GEP
        bool inst_member = m->context && !m->is_static &&
            (m->context->is_struct || m->context->is_class);
        if (!inst_member)
            return n;
    }

    // signal we're doing something non-const
    a->is_const_op = false;
    if (a->no_build) {
        // match the normal-path return: use `m` (the member descriptor) as
        // au so downstream mem->autype->meta.a reads the member's declared meta
        // (e.g. `array Model` → Model), not the resolved type's default.
        return enode(mod, a, loaded, false,
            autype, m,
            meta_a, m->meta.a ? (Au)m->meta.a : null,
            meta_b, m->meta.b ? m->meta.b      : null);
    }

    enode tnode = (enode)target;
    LLVMValueRef tnode_v = tnode ? _llvalue(tnode) : null;
    string id = f(string, "enode_access_%i", seq);
    if (m->context == (Au)typeid(Au)) {
        etype           au       = etypeid(Au);
        bool direct_au = (target_src == typeid(Au));
        LLVMValueRef    base;
        if (direct_au) {
            // a static Au is a header pointer (Au.header[x]), as in C
            base = tnode_v;
        } else {
            // a class instance data pointer steps back to its Au header
            LLVMValueRef i8ptr  = LLVMBuildBitCast(B, tnode_v, LLVMPointerTypeInContext(a->module_ctx, 0), "i8ptr");
            LLVMValueRef offset = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), -(int64_t)sizeof(struct _Au), true);
            base = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), i8ptr, &offset, 1, "au.base");
        }
        LLVMValueRef au_typed = LLVMBuildBitCast(B, base, LLVMPointerType(_lltype_slot(au), 0), "au.typed");
        return with_value(LLVMBuildStructGEP2(B, _lltype_slot(au), au_typed, m->member_index, id->chars), enode(
            mod,    a, autype,       m,
            loaded, false, debug_id, id));
    }

    if (is_typeid && m->offset >= 0) {
        // byte-offset GEP for Au_t member access
        LLVMTypeRef i8_ty = LLVMInt8TypeInContext(a->module_ctx);
        LLVMValueRef offset_val = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), m->offset, 0);
        LLVMValueRef byte_ptr = LLVMBuildGEP2(B, i8_ty, tnode_v, &offset_val, 1, id->chars);
        return with_value(byte_ptr, enode(mod, a, autype, m, loaded, false, debug_id, id));
    }
    if (_lltype_slot(t) && has_scalable_vector(_lltype_slot(t)) && m->offset >= 0) {
        LLVMTypeRef  i8_ty      = LLVMInt8TypeInContext(a->module_ctx);
        LLVMValueRef offset_val = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), m->offset, 0);
        LLVMValueRef byte_ptr   = LLVMBuildGEP2(B, i8_ty, tnode_v, &offset_val, 1, id->chars);
        return with_value(byte_ptr, enode(mod, a, autype, m, loaded, false, debug_id, id));
    }
    etype_implement(t, false);
    // for C structs, m->member_index may be stale; recompute from member ordinal
    int gep_index = m->member_index;
    if (_lltype_slot(t) && LLVMGetTypeKind(_lltype_slot(t)) == LLVMStructTypeKind) {
        unsigned num_elements = LLVMCountStructElementTypes(_lltype_slot(t));
        if (gep_index >= (int)num_elements) {
            Au_t parent = m->context ? m->context : t->autype;
            int ordinal = 0;
            for (int di = 0; di < parent->members.count; di++) {
                Au_t dm = (Au_t)parent->members.origin[di];
                if (dm == m) { gep_index = ordinal; break; }
                if (dm->member_type == AU_MEMBER_VAR && !dm->is_static)
                    ordinal++;
            }
        }
    }
    LLVMValueRef base = tnode_v;
    // loaded struct value (not pointer) — need alloca for GEP or extractvalue.
    // BUT: if the LLVM value is already a pointer (e.g. returned from an array
    // getter like `states[i]`), use it directly. Silver's `loaded` flag and
    // the silver-side canonical type both say "struct value" in that case,
    // but the underlying LLVM value is a pointer — allocating + storing
    // would copy the pointer's bytes into a local struct and field writes
    // would land in a throwaway alloca instead of the real array element.
    bool is_loaded_struct = tnode->loaded && !is_ptr(canonical((enode)target));
    if (is_loaded_struct) {
        LLVMTypeRef base_llty = LLVMTypeOf(base);
        if (LLVMGetTypeKind(base_llty) == LLVMPointerTypeKind) {
            is_loaded_struct = false;
        }
    }
    if (is_loaded_struct) {
        if (_lltype_slot(t) && !LLVMIsOpaqueStruct(_lltype_slot(t))) {
            LLVMValueRef tmp = entry_alloca(a, _lltype_slot(t), "tmp.val");
            LLVMBuildStore(B, base, tmp);
            base = tmp;
        } else {
            LLVMValueRef extracted = LLVMBuildExtractValue(B, base, gep_index, id->chars);
            return with_value(extracted, enode(mod, a, autype, m, loaded, true, debug_id, id));
        }
    }
    // meta propagation: prefer the member's declared meta (e.g. `array Model`
    // stores meta.a = Model on the member descriptor). fall back to the
    // target enode's instance meta so accesses through a typed parent carry
    // its generic params forward.
    Au inst_meta_a = m->meta.a ? (Au)m->meta.a :
        (instanceof(target, enode) ? ((enode)target)->meta_a : null);
    Au inst_meta_b = m->meta.b ? m->meta.b :
        (instanceof(target, enode) ? ((enode)target)->meta_b : null);
    return with_value(LLVMBuildStructGEP2(
            B, _lltype_slot(t), base,
            gep_index, id->chars), enode(
        mod,    a,
        autype,     m,
        meta_a, inst_meta_a,
        meta_b, inst_meta_b,
        loaded, false,
        debug_id, id));
}

// return an enode addressing the base-class slot that `override_member`
// shadows. `override_member` is a derived-class member with is_override=true;
// its inherited twin lives somewhere in the context chain above. we view the
// instance as the base class (same pointer, narrower static type) so that
// find_member/GEP resolves to the inherited slot instead of the derived
// shadow (which has the same name but a different index).
AU_EXPORT enode aether_e_inherited_access(aether a, enode instance, Au_t override_member) {
    if (!override_member || !override_member->context || !override_member->context->context)
        return access(instance, string(override_member ? override_member->ident : ""));
    Au_t inherited = find_member(override_member->context->context,
        (cstr)override_member->ident, AU_MEMBER_VAR, 0, true);
    if (!inherited) return access(instance, string(override_member->ident));
    etype base_et = u(etype, inherited->context);
    if (!base_et || !_lltype_slot(base_et)) base_et = etype_prep(a, inherited->context);
    // direct GEP against the base class's lltype using the inherited member's
    // index. the derived instance's struct begins with the base class layout,
    // so Canvas* + _lltype_slot(base_et) + inherited->member_index targets the right slot.
    string id = f(string, "override_access_%s", inherited->ident);
    LLVMValueRef gep = LLVMBuildStructGEP2(B, _lltype_slot(base_et),
        _llvalue((enode)instance), inherited->member_index, id->chars);
    return with_value(gep, enode(mod, a, autype, inherited, loaded, false));
}

AU_EXPORT enode resolve_typeid(aether a, Au mdl) {
    Au_t au = au_arg(mdl);
    if (au->is_pointer && !au->ident && au->src && au->src->is_class) {
        return u(etype, au->src) ? u(etype, au->src)->type_id : null;
    }
    return u(etype, au) ? u(etype, au)->type_id : null;
}

AU_EXPORT etype implement_type_id(etype t);

enode e_runtime_type(enode instance) {
    emit_guard;
    aether a = au_active(instance->mod);

    if (a->no_build)
        return e_noop(a, etypeid(Au_t));

    LLVMTypeRef  i8_ptr_ty  = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMValueRef i8_this    = LLVMBuildBitCast(B, _llvalue((enode)instance), i8_ptr_ty, "this_i8");
    
    LLVMValueRef offset_neg = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), -(int)sizeof(struct _Au), true);
    LLVMValueRef header_ptr = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), i8_this, &offset_neg, 1, "header_ptr");
    
    LLVMTypeRef  Au_t_ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMValueRef header_cast = LLVMBuildBitCast(B, header_ptr, Au_t_ptr_ty, "header_cast");
    return value(etypeid(Au_t), LLVMBuildLoad2(B, i8_ptr_ty, header_cast, "runtime_type"));
}

static bool au_is_c(Au_t au) {
    while (au) {
        if (au->is_c) return true;
        au = au->src;
    }
    return false;
}

enode aether_e_typeid(aether a, etype mdl) { sequencer
    type_guard;
    etype original = mdl;

    // don't canonicalize funcptr/lambda types — canonical follows src to return type (none/void)
    if (!mdl || (!mdl->autype->is_funcptr && !mdl->autype->is_lambda))
        mdl = canonical(mdl);

    if (a->debug_typeid) {
        fprintf(stderr, "  e_typeid[quants]: mdl=%s(%p) module=%s ptr=%d is_ptr=%d is_rec=%d\n",
             mdl->autype->ident, (void*)mdl->autype,
            mdl->autype->module ? mdl->autype->module->ident : "(null)",
            mdl->autype->is_pointer, is_ptr(mdl), (int)(uintptr_t)is_rec(mdl));
        a->debug_typeid = false;
    }

    // pointer types with their shapes need registration
    // for this we merely need to def() them
    if (is_ptr(mdl) && !is_rec(mdl) && mdl->autype->src->is_primitive && mdl->autype->src->ptr) {
        char ref_primitive[64];
        sprintf(ref_primitive, "ref_%s", mdl->autype->src->ident);
        etype t = elookup(ref_primitive);
        if (t) {
            mdl = t;
            implement_type_id(mdl);
        }
    }

    if (a->no_build)
        return e_noop(a, etypeid(Au_t));

    if (!mdl)
        return e_null(a, etypeid(Au_t));

    // canonical() above replaces an enode input with its STATIC etype, which
    // folded `x is T` to a constant typeid compare — check the original node.
    // classes only: primitives have no Au header to read a runtime type from
    if (instanceof(original, enode) && _llvalue((enode)((enode)original)) &&
        mdl && mdl->autype && mdl->autype->is_class) {
        enode inst = (enode)original;
        if (!inst->loaded) inst = enode_value(inst, false);
        return e_runtime_type(inst);
    }
    if (instanceof(mdl, enode) && _llvalue((enode)((enode)mdl))) { // so we can take in member variables
        return e_runtime_type((enode)mdl);
    }

    // for alias types (e.g. VkImage, VkFramebuffer), register type_id on the
    // alias itself so the ident is preserved (canonical strips it away)
    etype to_register = (original->autype->is_alias && original->autype->ident) ? original : mdl;

    // anonymous pointer to named opaque struct (e.g. VmaAllocator_T*):
    // use the src type for registration since the pointer wrapper has no ident
    if (!to_register->autype->ident && to_register->autype->is_pointer && to_register->autype->src) {
        etype src_e = u(etype, to_register->autype->src);
        if (src_e && src_e->autype->ident)
            to_register = src_e;
    }

    if (!to_register->type_id) {
        bool is_c = au_is_c(to_register->autype);
        // Au_t is no class, so Au's import made no id for it: without
        // one it read as Au (a method returning Au_t registered so)
        bool au_t = to_register->autype == typeid(Au_t);
        if (is_c || au_t || (is_module(to_register->autype) || !to_register->autype->module->is_au)) {
            implement_type_id(to_register);
        }
    }

    if (mdl->autype->is_alias && !mdl->type_id)
        implement_type_id(mdl);


    a->is_const_op = false;
    // try the original alias first, then canonical, then the resolved to_register
    enode n = resolve_typeid(a, (Au)original);
    if (!n && original != mdl)
        n = resolve_typeid(a, (Au)mdl);
    if (!n && to_register != mdl && to_register != original)
        n = resolve_typeid(a, (Au)to_register);
    if (!n) {
        // only Au-family types (Au, Au_t, schema) may fall back to Au's type_id
        bool is_au_family = mdl->autype == typeid(Au) || mdl->autype == typeid(Au_t) ||
                            mdl->autype->is_schema || is_au_type((Au)mdl->autype);
        verify(is_au_family, "no type_id registered for %s",
               original->autype->ident ? original->autype->ident :
               (to_register->autype->ident ? to_register->autype->ident : "(anonymous)"));
        n = resolve_typeid(a, (Au)etypeid(Au));
    }
    verify(n, "schema instance not found for %o [%i]", mdl, seq);
    return n;
}

AU_EXPORT bool is_au_t(Au a) {
    Au_t au = au_arg(a);
    if (au && au->is_pointer) {
        au = au->src;
    }
    return au == typeid(Au_t);
}

AU_EXPORT bool is_map(etype t) {
    if (!instanceof(t, etype) || !t->autype) return false;
    return inherits(t->autype, typeid(map));
}


// no one will ever use more than 128 props -not gates
// compute sequential bit position for a member across the inheritance chain
// walks base-first, publics then interns per level — matches etype_implement ordering
static int fbits_index(Au_t type_au, Au_t member) {
    return member->af_index - 1;   // af_index is 1-based (0=unset); the af-bit position is index-1
}

AU_EXPORT enode is_set(enode n, evar prop) {
    emit_guard;
    int index  = fbits_index(canonical((etype)n)->autype, prop->autype);
    aether a = au_active(n->mod);
    // interns have no af slot (af_index 0 -> -1): callers can never set
    // them, so their default always applies. the -1 previously shifted
    // into bit 63 and aliased every intern onto one phantom flag
    if (index < 0)
        return with_value(LLVMConstInt(LLVMInt1TypeInContext(a->module_ctx), 0, 0), enode(mod, a, autype, etypeid(bool)->autype));
    int word   = index / 64;
    int index0 = index % 64;
    etype i64_type = etypeid(i64);
    etype t = canonical((etype)n);
    Au_t au = t->autype;

    // only Silver user classes have fbits at index 0
    bool has_fbits = au->is_class && !au->is_system && !au->is_c && !au->is_au_native &&
        au->module != typeid(Au)->module;

    LLVMTypeRef fbits_ty = has_fbits ? LLVMStructGetTypeAtIndex(_lltype_slot(t), 1) : NULL;
    if (!has_fbits || word >= (int)LLVMCountStructElementTypes(fbits_ty)) {
        // no fbits, or member beyond the tracked flag bits — always return
        // i1 false (default always applies). returning the raw i64 zero here made
        // LLVMBuildCondBr receive a non-i1 condition ("br i64 0") and verify failed
        // as soon as a class crossed the tracked member count.
        return with_value(LLVMConstInt(LLVMInt1TypeInContext(a->module_ctx), 0, 0), enode(mod, a, autype, etypeid(bool)->autype));
    }

    LLVMValueRef fbits_struct = LLVMBuildStructGEP2(B, _lltype_slot(t), _llvalue((enode)n), 1, "fbits");
    LLVMValueRef gep = LLVMBuildStructGEP2(B, fbits_ty, fbits_struct, word, "fbits_word");
    LLVMValueRef fbits = LLVMBuildLoad2(B, _lltype_slot(i64_type), gep, "fbits_load");
    LLVMValueRef mask  = LLVMConstInt(_lltype_slot(i64_type), 1ULL << index0, 0);
    LLVMValueRef zero  = LLVMConstInt(_lltype_slot(i64_type), 0, 0);
    LLVMValueRef chk   = LLVMBuildAnd(B, fbits, mask, "ftest");
    return with_value(LLVMBuildICmp(B, LLVMIntNE, chk, zero, "fset"), enode(mod, a, autype, etypeid(bool)->autype));
}


// mark props as set in the __f bitfield — takes pre-built masks
void mark_set(enode n, u64* masks) {
    emit_guard;
    aether a = au_active(n->mod);
    etype i64_type = etypeid(i64);
    etype t = canonical((etype)n);
    Au_t au = t->autype;

    bool has_fbits = au->is_class && !au->is_system && !au->is_c && !au->is_au_native &&
        au->module != typeid(Au)->module;
    
    if (!has_fbits) return;

    LLVMValueRef fbits_struct = LLVMBuildStructGEP2(B, _lltype_slot(t), _llvalue((enode)n), 1, "fbits");
    LLVMTypeRef  fbits_ty = LLVMStructGetTypeAtIndex(_lltype_slot(t), 1);
    unsigned     nwords   = LLVMCountStructElementTypes(fbits_ty);

    for (unsigned w = 0; w < nwords && w < AF_WORDS; w++) {
        if (!masks[w]) continue;
        LLVMValueRef gep   = LLVMBuildStructGEP2(B, fbits_ty, fbits_struct, w, "fbits_word");
        LLVMValueRef fbits = LLVMBuildLoad2(B, _lltype_slot(i64_type), gep, "fbits_load");
        LLVMValueRef ored  = LLVMBuildOr(B, fbits, LLVMConstInt(_lltype_slot(i64_type), masks[w], 0), "fbits_set");
        LLVMBuildStore(B, ored, gep);
    }
}

// set the af-bit field to EXACTLY masks[] in one store per word (overwrite,
// not OR). called after init to reset the bits to only the programmer-passed
// args — discarding the override/default bits that mark_set flipped during
// construction purely to suppress base-class defaults. apply_args then reconciles
// only what the renderer actually wrote, never inherited override defaults.
AU_EXPORT void set_fbits_exact(enode n, u64* masks) {
    emit_guard;
    aether a = au_active(n->mod);
    etype i64_type = etypeid(i64);
    etype t  = canonical((etype)n);
    Au_t  au = t->autype;

    bool has_fbits = au->is_class && !au->is_system && !au->is_c && !au->is_au_native &&
        au->module != typeid(Au)->module;
    if (!has_fbits) return;

    LLVMValueRef fbits_struct = LLVMBuildStructGEP2(B, _lltype_slot(t), _llvalue((enode)n), 1, "fbits");
    LLVMTypeRef  fbits_ty     = LLVMStructGetTypeAtIndex(_lltype_slot(t), 1);
    unsigned     nwords       = LLVMCountStructElementTypes(fbits_ty);

    for (unsigned w = 0; w < nwords && w < AF_WORDS; w++) {
        LLVMValueRef gep = LLVMBuildStructGEP2(B, fbits_ty, fbits_struct, w, "fbits_word");
        LLVMBuildStore(B, LLVMConstInt(_lltype_slot(i64_type), masks[w], 0), gep);
    }
}



// emit override-member assignments for a class. called from e_init (the
// normal path) AND from e_create when e_init is skipped because the class
// is is_user_init — without this, the override values declared in a subclass
// body (e.g. Button's `focusable : true`) are silently dropped.
// walk the class chain and mark the fbits for inherited slots that have
// overrides. the actual store is emitted inside each class's own init[]
// preamble (see silver.c build_init_preamble) so cross-module construction
// sites don't need to resolve the originating module's evar registry.
AU_EXPORT void aether_apply_overrides(aether a, enode alloc) {
    Au_t alloc_type = alloc->autype;
    if (!alloc_type || !alloc_type->is_class) return;
    // IMPORTED classes: our af_index view of another module's members may not
    // match the member indexing its own inits were compiled with — marking
    // override bits here can suppress an UNRELATED member's default in the
    // foreign init (unallocated `new` members → null-deref). the marks are
    // redundant anyway: each class's init preamble stores its override values
    // itself (build_init_preamble), and set_fbits_exact resets the bits to
    // only programmer args after init.
    if (alloc_type->module && (Au_t)alloc_type->module != a->autype) return;
    u64 ov_masks[AF_WORDS] = { 0 };
    bool ov_any = false;
    Au_t cur = alloc_type;
    while (cur && cur != typeid(Au)) {
        // an imported class stores its overrides in its own init, after
        // the base init: marked here, the base default went unset
        bool here = !cur->module || (Au_t)cur->module == a->autype;
        if (here && cur->context && cur->context != typeid(Au)) {
            for (int i = 0; i < cur->members.count; i++) {
                Au_t mb = (Au_t)cur->members.origin[i];
                if (mb->member_type != AU_MEMBER_VAR || !mb->is_override) continue;
                Au_t inherited = find_member(cur->context,
                    (cstr)mb->ident, AU_MEMBER_VAR, 0, true);
                if (!inherited) continue;
                int idx = fbits_index(alloc_type, inherited);
                if (idx >= 0 && idx < AF_WORDS * 64) {
                    ov_masks[idx / 64] |= 1ULL << (idx % 64);
                    ov_any = true;
                }
            }
        }
        if (cur->context == cur) break;
        cur = cur->context;
    }
    // stores FIRST: each is gated on is_set of its own bit, so marking
    // before emitting suppressed every override default (black canvas —
    // Canvas.load_existing [ true ] never landed, passes cleared per paint).
    // the marks only need to precede the BASE init chain, which runs later.
    if (a->emit_overrides) {
        // construction-site stores are raw: hold_members owns them
        bool saved = a->init_props_retain_skip;
        a->init_props_retain_skip = true;
        { int _sd = emit_suspend();
          ((void(*)(Au, Au))a->emit_overrides)((Au)a, (Au)alloc);
          emit_resume(_sd); }
        a->init_props_retain_skip = saved;
    }
    if (ov_any) mark_set(alloc, ov_masks);
}

// assign default only if prop was not set by constructor
AU_EXPORT void assign_if_cond(aether a, enode targ, enode cond, subprocedure expr_builder) {
    emit_guard;
    LLVMBasicBlockRef cur = LLVMGetInsertBlock(B);
    LLVMValueRef fn = LLVMGetBasicBlockParent(cur);
    LLVMBasicBlockRef apply_bb = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "default_apply");
    LLVMBasicBlockRef merge_bb = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "default_merge");
    LLVMBuildCondBr(B, _llvalue((enode)cond), merge_bb, apply_bb);
    LLVMPositionBuilderAtEnd(B, apply_bb);
    Au expr = sp_invoke((subprocedure)expr_builder, (Au)targ);
    e_assign(a, targ, expr, OPType__assign);
    LLVMBuildBr(B, merge_bb);
    LLVMPositionBuilderAtEnd(B, merge_bb);
}


// ============================================================================
// e_init: unified object initialization
//
// Handles the full init sequence for class objects:
//   1. Call constructor (ctr) with ctr_input if provided
//   2. Set map properties on the allocated object
//   3. Resolve context members from scope
//   4. Call f_initialize (or emit direct init chain when a->direct)
//
// This replaces the duplicated alloc→ctr→resolve→initialize patterns
// that were scattered across e_create, e_create_from_map, e_create_from_array.
//
// Add to aether header:
//   M(X, Y, i, method, public, enode, e_init, enode, map, efunc, enode)
// ============================================================================

AU_EXPORT enode aether_e_init(aether a, enode alloc, map props, efunc ctr, enode ctr_input) {
    if (a->no_build) return alloc;

    efunc f_initialize = (efunc)u(efunc,
        find_member(etypeid(Au)->autype, "initialize", AU_MEMBER_FUNC, 0, false));

    // mask of the props the PROGRAMMER passed at this call site (Type [ x: … ]).
    // marked before init (so user-set props suppress their own defaults), then
    // re-stored exactly after init so the af-bits reflect ONLY these — not the
    // override/default bits flipped during construction.
    u64 masks[AF_WORDS] = { 0 };
    bool masks_any = false;

    // 1. call constructor if provided.
    // `post construct` (flagged via is_default on the ctr au) defers to after
    // the init chain — so skip here and call at the tail.
    bool is_post_ctr = ctr && ctr->autype->is_default;
    if (ctr && ctr_input && !is_post_ctr)
        e_fn_call(a, ctr, a(alloc, ctr_input), false, false);

    // 2. set ALL props BEFORE init and mark fbits
    bool saved_retain_skip = a->init_props_retain_skip;
    if (props) {
        a->init_props_retain_skip = true;
        pairs(props, i) {
            Au k = i->key;
            if (instanceof(k, enode)) {
                efunc f_set_prop = (efunc)u(efunc,
                    find_member(etypeid(Au)->autype, "set_property", AU_MEMBER_FUNC, 0, false));
                e_fn_call(a, f_set_prop, a(alloc, k, i->value), false, false);
            } else {
                enode prop = access(alloc, (string)k);
                e_assign(a, prop, i->value, OPType__assign);
                // find member for fbits index
                cstr key_name = ((string)k)->chars;
                Au_t mem = find_member(alloc->autype, key_name, AU_MEMBER_VAR, 0, true);
                if (mem) {
                    int idx = fbits_index(alloc->autype, mem);
                    /*
                    static bool ctor_fbits_printed = false;
                    if (!ctor_fbits_printed && key_name && strcmp(key_name, "selected") == 0) {
                        ctor_fbits_printed = true;
                        printf("[CTOR fbits] %s.selected af_index=%d member_index=%d bit(idx)=%d word=%d bit=%d\n",
                            alloc->autype && alloc->autype->ident ? alloc->autype->ident : "?",
                            (int)mem->af_index, (int)mem->member_index, idx, idx / 64, idx % 64);
                        fflush(stdout);
                    }*/
                    if (idx >= 0 && idx < AF_WORDS * 64) {
                        masks[idx / 64] |= 1ULL << (idx % 64);
                        masks_any = true;
                    }
                }
            }
        }
        if (masks_any) mark_set(alloc, masks);
        a->init_props_retain_skip = saved_retain_skip;
    }

    // 2b. verify required members were provided
    Au_t alloc_type = alloc->autype;
    if (alloc_type && is_class(alloc_type) &&
        !inherits(alloc_type, typeid(map)) &&
        !inherits(alloc_type, typeid(array))) {
        Au_t ctx = alloc_type;
        while (ctx && ctx != typeid(Au)) {
            for (int i = 0; i < ctx->members.count; i++) {
                Au_t mb = (Au_t)ctx->members.origin[i];
                if (mb->member_type == AU_MEMBER_VAR && mb->is_required && !mb->is_context) {
                    bool provided = ctr_input != null;
                    if (!provided && props) {
                        pairs(props, p) {
                            string k = (string)instanceof(p->key, string);
                            if (k && strcmp(k->chars, mb->ident) == 0) {
                                provided = true; break;
                            }
                        }
                    }
                    verify(provided, "required member '%s' not provided for %s",
                        mb->ident, alloc_type->ident);
                }
            }
            if (ctx->context == ctx) break;
            ctx = ctx->context;
        }
    }

    // 3. resolve context members from scope
    resolve_context_members(alloc, props);

    // 3b. apply override initializers BEFORE any class init runs — a derived
    // class can redeclare an inherited member with a different default (e.g.
    // Canvas overrides Render's `load_existing : bool`). The override must
    // land on the INHERITED slot so a base class init that reads it sees the
    // overridden value.
    aether_apply_overrides(a, alloc);

    // 4. call init chain — direct for concrete types, Au_initialize for polymorphic
    map saved_init_props = a->init_props;
    a->init_props = props;
    enode res = alloc;
    if (a->direct || !alloc->is_any) {
        // walk context chain, collect init functions, call base-first (direct calls)
        bool saved_direct = a->direct;
        a->direct = true;
        array chain = etype_class_list(canonical((etype)alloc));
        if (!alloc->autype->is_user_init)
        each(chain, etype, mdl) {
            if (mdl->autype == typeid(Au)) continue;
            Au_t init_mem = find_member(mdl->autype, "init", AU_MEMBER_FUNC, 0, false);
            efunc  init_f = u(efunc, init_mem);
            if (init_f) e_fn_call(a, init_f, a(alloc), false, false);
        }
        a->direct = saved_direct;
        // is_user_init only defers WHO calls init (the user, after mount) —
        // it says nothing about ownership: every class owns its members from
        // construction, or a discarded instance orphans everything it built
        if (alloc->autype && alloc->autype->is_class) {
            efunc f_hold_members = (efunc)u(efunc,
                find_member(etypeid(Au)->autype, "hold_members", AU_MEMBER_FUNC, 0, false));
            e_fn_call(a, f_hold_members, a(alloc), false, false);
        }

    } else if (!alloc->autype->is_user_init) {
        res = e_fn_call(a, f_initialize, a(alloc), false, false);
    } else if (alloc->autype->is_class) {
        // deferred init still owns its members from construction
        efunc f_hold_members = (efunc)u(efunc,
            find_member(etypeid(Au)->autype, "hold_members", AU_MEMBER_FUNC, 0, false));
        e_fn_call(a, f_hold_members, a(alloc), false, false);
    }
    a->init_props = saved_init_props;

    // post construct runs AFTER init chain
    if (is_post_ctr && ctr_input)
        e_fn_call(a, ctr, a(alloc, ctr_input), false, false);

    // reset af-bits to EXACTLY the programmer-passed args, in one store per word.
    // overrides/defaults flipped bits during init only to suppress base defaults;
    // they must not appear as "set by the renderer" or apply_args will reconcile
    // (overwrite) the live instance from the template every frame.
    set_fbits_exact(alloc, masks);

    res->autype     = alloc->autype;
    res->meta_a = hold(alloc->meta_a);
    res->meta_b = hold(alloc->meta_b);
    return res;
}


// ============================================================================
// revised e_create_from_map — now uses e_init
// ============================================================================
enode e_create_from_map(aether a, etype t, map m) {
    bool  is_m = is_map(t);
    efunc f_mset     = (efunc)u(efunc, find_member(etypeid(map)->autype, "set",       AU_MEMBER_FUNC, 0, false));
    enode res = e_alloc(a, t, false);
    res->autype   = t->autype;
    res->meta_a = hold(t->meta_a);
    res->meta_b = hold(t->meta_b);

    if (is_m && t->meta_props) {
        // its settings (map V [ K, hsize: n ]) set before its init
        res->is_alloc = !a->building_initializer;
        res = e_init(a, res, t->meta_props, null, null);
        pairs(m, i) {
            e_fn_call(a, f_mset, a(res, i->key, i->value), false, false);
        }
    } else if (is_m) {
        // map type: initialize first, then populate entries
        efunc f_initialize = (efunc)u(efunc,
            find_member(etypeid(Au)->autype, "initialize", AU_MEMBER_FUNC, 0, false));
        e_fn_call(a, f_initialize, a(res), false, false);
        pairs(m, i) {
            e_fn_call(a, f_mset, a(res, i->key, i->value), false, false);
        }
    } else {
        // class type: use e_init with the property map
        res->is_alloc = !a->building_initializer;
        res = e_init(a, res, m, null, null);
    }
    return res;
}


enode e_create_from_array(aether a, etype t, array ar) {
    emit_guard;
    if (a->no_build) return e_noop(a, t);

    efunc f_alloc      = (efunc)u(efunc, find_member(etypeid(Au)->autype, "alloc_new",  AU_MEMBER_FUNC, 0, false));
    efunc f_push       = (efunc)u(efunc, find_member(etypeid(array)->autype, "push",       AU_MEMBER_FUNC, 0, true));
    efunc f_push_vdata = (efunc)u(efunc, find_member(etypeid(array)->autype, "push_vdata", AU_MEMBER_FUNC, 0, true));

    enode n_src; Au n_line, n_seq;
    alloc_origin_args(a, &n_src, &n_line, &n_seq);
    enode res = e_fn_call(a, f_alloc, a(
        e_typeid(a, t), _i32(1), e_null(a, etypeid(shape)),
        e_meta_a_node(a, t->meta_a), e_meta_b_node(a, t->meta_b),
        (Au)n_src, n_line, n_seq), false, false);
    res->autype = t->autype;

    bool  all_const = t->autype == typeid(array) && !a->building_initializer;
    int   ln = len(ar);
    enode array_len = e_operand(a, _i64(ln), etypeid(i64));
    
    enode const_vector = null;

    if (all_const)
        for (int i = 0; i < ln; i++) {
            enode node = (enode)instanceof(ar->origin[i], enode);
            if (node && node->literal && _llvalue((enode)node) && LLVMIsConstant(_llvalue((enode)node)))
                continue;
            all_const = false;
            break;
        }

    // read meta args
    etype element_type = u(etype, t->meta_a);
    shape dims         = instanceof(t->meta_b, shape);
    if (!element_type) element_type = etypeid(Au);
    int max_items = dims ? shape_total(dims) : -1;

    verify(max_items == -1 || ln <= max_items, "too many elements given to array");
    
    if (all_const) {
        etype ptr = pointer(a, (Au)element_type);
        LLVMTypeRef ety = lltype(element_type);
        LLVMValueRef *elems = malloc(sizeof(LLVMValueRef) * ln);
        for (int i = 0; i < ln; i++) {
            enode node = (enode)ar->origin[i];
            LLVMValueRef v  = _llvalue((enode)node);
            LLVMTypeKind ek = LLVMGetTypeKind(ety);
            LLVMTypeKind vk = LLVMGetTypeKind(LLVMTypeOf(v));
            // literals default to i64/f64 — remake as the element type
            if (LLVMTypeOf(v) != ety) {
                bool e_int = ek == LLVMIntegerTypeKind;
                bool v_int = vk == LLVMIntegerTypeKind;
                bool e_fp  = ek == LLVMFloatTypeKind || ek == LLVMDoubleTypeKind || ek == LLVMHalfTypeKind || ek == LLVMBFloatTypeKind;
                bool v_fp  = vk == LLVMFloatTypeKind || vk == LLVMDoubleTypeKind || vk == LLVMHalfTypeKind || vk == LLVMBFloatTypeKind;
                LLVMBool loses = false;
                if      (e_int && v_int) v = LLVMConstInt (ety, LLVMConstIntGetSExtValue(v), true);
                else if (e_fp  && v_int) v = LLVMConstReal(ety, (double)LLVMConstIntGetSExtValue(v));
                else if (e_fp  && v_fp)  v = LLVMConstReal(ety, LLVMConstRealGetDouble(v, &loses));
                else if (e_int && v_fp)  v = LLVMConstInt (ety, (long long)LLVMConstRealGetDouble(v, &loses), true);
            }
            elems[i] = v;
        }
        LLVMValueRef const_arr = LLVMConstArray(ety, elems, ln);
        free(elems);
        static int ident = 0;
        char vname[32];
        sprintf(vname, "const_vector_%i", ident++);
        LLVMValueRef glob = LLVMAddGlobal(a->module_ref, LLVMTypeOf(const_arr), llvm_id(a, vname));
        LLVMSetLinkage(glob, LLVMInternalLinkage);
        LLVMSetGlobalConstant(glob, 1);
        LLVMSetInitializer(glob, const_arr);
        const_vector = with_value(glob, enode(mod, a, autype, ptr->autype, loaded, false));
    }
 
    if (t->autype == typeid(array)) {
        // set alloc size, unmanaged, and assorted flags before init
        enode prop_alloc     = etype_access((etype)res, string("alloc"));
        enode prop_unmanaged = etype_access((etype)res, string("unmanaged"));
        e_assign(a, prop_alloc, (Au)array_len, OPType__assign);
        // mark assorted if element type is a class (subtypes may differ)
        if (element_type && element_type->autype &&
            (element_type->autype->traits & AU_TRAIT_CLASS)) {
            enode prop_assorted = etype_access((etype)res, string("assorted"));
            enode tru = e_operand(a, _bool(true), etypeid(bool));
            e_assign(a, prop_assorted, (Au)tru, OPType__assign);
        }
        if (const_vector) {
            enode tru = e_operand(a, _bool(ln), etypeid(bool));
            e_assign(a, prop_unmanaged, (Au)tru, OPType__assign);
        }

        // use e_init — no ctr, no prop map (we set props directly above)
        res->is_alloc = !a->building_initializer;
        res = e_init(a, res, null, null, null);

        // populate after init
        if (const_vector) {
            e_fn_call(a, f_push_vdata, a(res, const_vector, array_len, e_typeid(a, element_type)), false, false);
        } else {
            for (int i = 0; i < ln; i++) {
                Au element = ar->origin[i];
                enode n = instanceof(element, enode);
                if (!t->meta_a) {
                    t->meta_a = t->meta_a;
                }
                validate(t->meta_a, "expected meta type on array");
                enode conv = e_create(a, u(etype, t->meta_a), element, false);
                e_fn_call(a, f_push, a(res, conv), false, false);
            }
        }
    } else if (au_is_vector(t->autype)) {
        // a vector literal: init with its meta, then push each element
        res->meta_a   = t->meta_a;
        res->is_alloc = !a->building_initializer;
        res = e_init(a, res, null, null, null);
        efunc f_vpush = (efunc)u(efunc, find_member(typeid(vector), "push",
            AU_MEMBER_FUNC, 0, true));
        for (int i = 0; i < ln; i++) {
            enode conv = e_create(a, element_type, ar->origin[i], false);
            e_fn_call(a, f_vpush, a(res, conv), false, false);
        }
    } else if (ln == 0) {
        return e_create(a, t, (Au)null, false);
    } else if (ln == 1) {
        return e_create(a, t, ar->origin[0], false);
    } else {
        fault("e_create_from_array for %o (non-array, %i elements) not implemented", t, ln);
    }

    return res;
}

AU_EXPORT enode e_convert_or_cast(aether a, etype output, enode input) {
    emit_guard;
    if (a->no_build) return e_noop(a, output);

    // a value of any type to string: Au's cast_string (a string
    // comes back as itself; a boxed number is written as its number).
    // a pointer cast here read a boxed f64 as text (strlen faulted)
    {
        etype ci9 = canonical(input);
        etype co9 = canonical(output);
        if (ci9 && co9 && ci9->autype == typeid(Au) &&
                co9->autype == typeid(string)) {
            Au_t fn_cast = find_member(typeid(Au), "cast_string",
                AU_MEMBER_CAST, 0, false);
            verify(u(efunc, fn_cast), "Au_cast_string not found");
            enode av9 = input->loaded ? input : enode_value(input, true);
            enode au9 = with_value(_llvalue((enode)av9),
                enode(mod, a, loaded, false, autype, typeid(Au)));
            return e_fn_call(a, u(efunc, fn_cast), a(au9), false, false);
        }
        // a value of any type to a number: Au's au_real_of / au_int_of
        // read the box by its own type (a boxed f64 read as f32 was junk)
        Au_t on9 = co9 ? au_arg_type((Au)co9->autype) : null;
        if (ci9 && on9 && ci9->autype == typeid(Au) &&
                (on9->traits & AU_TRAIT_PRIMITIVE) && !on9->is_pointer &&
                !(on9->traits & AU_TRAIT_POINTER) && on9 != typeid(bool)) {
            bool real9 = on9 == typeid(f32) || on9 == typeid(f64);
            enode av9 = input->loaded ? input : enode_value(input, true);
            LLVMTypeRef  pt9 = LLVMPointerTypeInContext(a->module_ctx, 0);
            LLVMTypeRef  rt9 = real9 ? LLVMDoubleTypeInContext(a->module_ctx)
                                     : LLVMInt64TypeInContext(a->module_ctx);
            LLVMValueRef ar9 = _llvalue((enode)av9);
            LLVMValueRef nl9 = error_call(a, real9 ? "au_real_of" : "au_int_of",
                rt9, &pt9, &ar9, 1);
            enode nv9 = value(real9 ? etypeid(f64) : etypeid(i64), nl9);
            return e_create(a, output, (Au)nv9, false);
        }
    }

    // a vector hands a raw pointer its packed elements: origin
    Au_t iau9 = input->autype ? au_arg_type((Au)input->autype) : null;
    Au_t og9 = output->autype ? au_arg_type((Au)output->autype) : null;
    if (iau9 && og9 && au_is_vector(iau9) && !og9->is_class &&
            (og9->is_pointer || (og9->traits & AU_TRAIT_POINTER) ||
             output->is_explicit_ref || output->autype->is_explicit_ref)) {
        enode obj9 = input->loaded ? input : enode_value(input, true);
        enode on9  = etype_access((etype)obj9, string("origin"));
        LLVMValueRef op9 = LLVMBuildLoad2(B, LLVMPointerTypeInContext(a->module_ctx, 0),
            _llvalue((enode)on9), "origin");
        return value(output, op9);
    }

    // if input is an unloaded primitive, load it first so we can do proper conversion
    // a scalar converting to a primitive is its base value: a slot loads
    // as the base type (self is a pointer inside the scalar's own methods),
    // a loaded { base } struct value extracts it
    bool in_scalar = input->autype && (input->autype->is_scalar ||
        (canonical(input) && canonical(input)->autype->is_scalar));
    if (in_scalar && is_prim(output) && !a->no_build) {
        Au_t sc = input->autype->is_scalar ? input->autype : canonical(input)->autype;
        if (sc && sc->src) {
            etype base = u(etype, sc->src);
            LLVMValueRef V = _llvalue((enode)input);
            if (!input->loaded)
                V = LLVMBuildLoad2(B, _lltype_slot(base), V, "scalar_load");
            else if (LLVMGetTypeKind(LLVMTypeOf(V)) == LLVMStructTypeKind)
                V = LLVMBuildExtractValue(B, V, 0, "scalar_val");
            input = with_value(V, enode(mod, a, autype, sc->src, loaded, true));
        }
    }
    if (!input->loaded && is_prim(canonical(input)) && is_prim(output)) {
        input = enode_value(input, true);  // load it
    }

    Au_t itype = isa(input);
    LLVMTypeRef typ = LLVMTypeOf(_llvalue((enode)input));
    LLVMTypeKind k = LLVMGetTypeKind(typ);

    // check if these are either Au_t class typeids, or actual compatible instances
    if (k == LLVMPointerTypeKind || input->autype->is_funcptr) {
        a->is_const_op = false;
        if (a->no_build) return e_noop(a, output);
        // C array types: ptr is already correct, just retype
        if (output->autype->elements > 0)
            return with_value(_llvalue((enode)input), enode(mod, a, loaded, input->loaded, autype, output->autype));
        if (output->autype == typeid(bool)) {
            // unloaded indexer/alloca slot (e.g. `arr[i]` where arr is
            // a numeric/handle array): input->value is the *slot address*,
            // not the element. comparing the address to null always
            // returns true ("ptr_to_bool" against an alloca/GEP). load
            // the element first, then compare against zero of the
            // element's actual type. this is what makes `if [arr[i]]`
            // work for null handles inside arrays.
            if (!input->loaded) {
                etype elem = canonical(input);
                LLVMTypeRef et = elem && _lltype_slot(elem)
                    ? lltype(elem)
                    : LLVMPointerTypeInContext(a->module_ctx, 0);
                LLVMValueRef loaded_v = LLVMBuildLoad2(B, et, _llvalue((enode)input), "slot_to_bool_load");
                return value(output,
                    LLVMBuildICmp(B, LLVMIntNE, loaded_v,
                        LLVMConstNull(et), "slot_to_bool"));
            }
            return value(output,
                LLVMBuildICmp(B, LLVMIntNE, _llvalue((enode)input),
                    LLVMConstNull(LLVMPointerTypeInContext(a->module_ctx, 0)), "ptr_to_bool"));
        }
        if ((is_prim(output) || output->autype->is_enum) && !output->autype->is_pointer && !is_ptr(output) &&
            input->autype->is_class && !input->autype->is_pointer) {
            // class object → primitive/enum: load primitive from object memory (e.g. __convert result)
            LLVMValueRef loaded_val = LLVMBuildLoad2(B, lltype(output), _llvalue((enode)input), "prim_from_ptr");
            return value(output, loaded_val);
        }
        bool loaded = !(!(is_ptr(output) || is_func_ptr(output)) && (is_struct(output) || is_prim(output)));
        enode res = value(output,
            LLVMBuildBitCast(B, _llvalue((enode)input), loaded ? lltype(output) : lltype(pointer(a, (Au)output)), "class_ref_cast"));
        res->loaded = loaded;
        return res;
    }

    // fallback to primitive conversion rules
    return aether_e_primitive_convert(a, input, output);
}

AU_EXPORT etype base_model(etype m) {
    if (!m) return null;
    aether a  = au_active(m->mod);
    Au_t   au = m->autype;
    while (au && au->src) {
        if (au == au->src)
            break;
        au = au->src;
    }
    return u(etype, au);
}

AU_EXPORT etype get_etype(enode n) {
    aether a = au_active(n->mod);
    if (n->autype->member_type == AU_MEMBER_VAR && !n->is_explicit_ref)
        return u(etype, n->autype->src);
    return (etype)n;
}


// no_pool: the instance is allocated OUT of the auto-free vector. the pool
// frees what it holds at refs==0 with Au_free, not a drop -- so an object
// nothing owns at birth is reaped behind the refcount unless it opts out
enode aether_e_create(aether a, etype mdl, Au args, bool no_pool) { sequencer
    emit_guard;

    enode input = (enode)instanceof(args, enode);

    // a function input to u64 can mean one thing: its token hash
    Au_t fau = input && input->autype ? input->autype : null;
    if (fau && fau->is_pointer && fau->src && fau->src->member_type == AU_MEMBER_FUNC)
        fau = fau->src;   // @func arrives as a pointer to the func
    if (input && fau && fau->member_type == AU_MEMBER_FUNC &&
        mdl && mdl->autype == typeid(u64)) {
        efunc ef = (efunc)u(efunc, fau);
        u64 h = 0xcbf29ce484222325ull;
        if (ef && ef->body) each(ef->body, token, t)
            for (symbol c = t->chars; c && *c; c++) { h ^= (u8)*c; h *= 0x100000001b3ull; }
        return e_operand(a, _u64(h), etypeid(u64));
    }


    etype base = base_model(mdl);
    etype og_mdl = mdl;
    // a vector handed to a raw pointer type (void* included) passes its
    // origin; read before canonical() strips the pointer to its pointee
    if (input && input->autype && mdl && mdl->autype) {
        Au_t tg9 = au_arg_type((Au)mdl->autype);
        bool raw9 = tg9 && !tg9->is_class &&
            (tg9->is_pointer || (tg9->traits & AU_TRAIT_POINTER) ||
             mdl->is_explicit_ref || mdl->autype->is_explicit_ref);
        Au_t iv9 = raw9 ? au_arg_type((Au)input->autype) : null;
        if (iv9 && au_is_vector(iv9))
            return e_convert_or_cast(a, mdl, input);
    }
    mdl = mdl ? canonical(mdl) : null;
    if (!mdl || (base == etypeid(none) && input)) {
        // never perform any conversion for any level of none, if we already have enode data
        // strings and other operands may convert, though
        verify(input, "unsupported conversion");
        return input;
    }

 
    string  str      = (string)instanceof(args, string);
    map     imap     = (map)instanceof(args, map);
    array   ar       = (array)instanceof(args, array);
    static_array static_a = (static_array)instanceof(args, static_array);
    enode   n        = null;
    efunc   ctr      = null;

    // pointer identity: both are pointers to the same source type at the same ref level
    if (input && is_ptr(mdl) && is_ptr(canonical(input)) &&
        mdl->autype->src && mdl->autype->src == canonical(input)->autype->src &&
        ref_level2(mdl->autype) == ref_level2(canonical(input)->autype))
        return input;

    // C array decay: type with elements > 0 is already a pointer to its element type
    if (input && is_ptr(mdl) && canonical(input)->autype->elements > 0 &&
        canonical(input)->autype->src == mdl->autype->src) {
        // if input is an unloaded variable holding a pointer (e.g. local stack array var),
        // load the alloca slot to get the actual array pointer
        if (!input->loaded && input->autype && input->autype->member_type == AU_MEMBER_VAR &&
            _llvalue((enode)input) && LLVMGetInstructionOpcode(_llvalue((enode)input)) == LLVMAlloca) {
            LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
            LLVMValueRef ld = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)input), "decay_load");
            return with_value(ld, enode(mod, a, autype, input->autype, loaded, true));
        }
        return input;
    }

    // Raw scalar arithmetic still needs wrapping.
    if (input && canonical(input) == canonical(mdl)) {
        // an element read (`v[ i ]`) is its address until loaded: a
        // same-type primitive or enum hands back the value, or a
        // condition branches on the pointer
        if (!a->no_build && !input->loaded &&
            (is_prim((Au)mdl) || is_enum((Au)mdl)) &&
            !is_struct((Au)mdl) && _llvalue((enode)input) &&
            LLVMIsAGetElementPtrInst(_llvalue((enode)input)))
            return enode_value(input, true);
        bool raw_scalar = !a->no_build && mdl->autype->is_scalar &&
            _llvalue((enode)input) &&
            LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)input))) !=
                LLVMPointerTypeKind &&
            LLVMTypeOf(_llvalue((enode)input)) != lltype(mdl);
        if (!raw_scalar)
            return input;
        input = with_value(_llvalue((enode)input),
            enode(mod, a, autype, mdl->autype->src, loaded, true));
        args = (Au)input;
    }

    // a quoted literal handed to a generic Au parameter becomes a real
    // string object — a raw symbol hashes by pointer and breaks map keys
    if (input && mdl == etypeid(Au) && input->literal) {
        etype ci = canonical(input);
        if (ci == etypeid(symbol) || ci == etypeid(cstr))
            return e_create(a, etypeid(string), (Au)input, false);
        // a single-quoted single char parses as unichar; same contract
        if (ci == etypeid(unichar) && *(u32*)input->literal < 128) {
            char one[2] = { (char)*(u32*)input->literal, 0 };
            return e_create(a, etypeid(string), (Au)const_string(chars, one), false);
        }
    }

    // type identity cast
    if (is_au_t((Au)mdl) && is_au_t(args)) {
        enode n = instanceof(args, enode);
        return value(mdl,
            LLVMBuildBitCast(B, _llvalue((enode)n), lltype(mdl), "is_au_t_cast"));
    }

    //if (!args && is_ptr(mdl) && !is_class(mdl))
    //    return e_null(a, mdl);

    // lambda creation (unchanged)
    if (is_lambda((Au)mdl)) {
        verify(isa(args) == typeid(array), "expected args for lambda");

        efunc n_mdl = instanceof(mdl, efunc);
        verify(n_mdl, "expected enode for lambda function");
        
        efunc f_create = (efunc)u(efunc, find_member(etypeid(lambda)->autype,
            "lambda_instance", AU_MEMBER_FUNC, 0, false));
        
        etype ctx_type = u(etype, n_mdl->context_node->autype->src);
        // a context made during codegen has no type id: allocate its
        // bytes, typed as the struct for the stores below
        enode ctx_alloc;
        bool  ctx_bytes = !resolve_typeid(a, (Au)ctx_type);
        if (!ctx_bytes)
            ctx_alloc = e_alloc(a, ctx_type, false);
        else {
            a->alloc_count = _i32((i32)LLVMABISizeOfType(ll_td(a), _lltype_slot(ctx_type)));
            ctx_alloc = e_alloc(a, etypeid(u8), false);
            ctx_alloc->autype = pointer(a, (Au)ctx_type)->autype;
        }
        
        int ctx_index = 0;
        verify(len((array)args) == n_mdl->autype->members.count,
            "lambda initialization member-count (%i) != user-provided args (%i)",
            n_mdl->autype->members.count, len((array)args));
        
        members(n_mdl->autype, mem) {
            if (mem->member_type != AU_MEMBER_VAR) continue;
            enode ctx_val = (enode)array_get((array)args, ctx_index);
            enode field_ref = access(ctx_alloc, string(mem->ident));
            e_assign(a, field_ref, (Au)ctx_val, OPType__assign);
            ctx_index++;
        }
        
        // module-level lambdas bind no object; a method's target param has no
        // value at the creation site — only inside its own body
        enode targ = (n_mdl->target && _llvalue((enode)n_mdl->target))
            ? (enode)n_mdl->target : e_null(a, etypeid(Au));
        array args = a(n_mdl->published_type, n_mdl, targ, ctx_alloc);
        enode res = e_fn_call(a, f_create, args, false, false);
        // untyped context: the lambda names the object slots it drops
        if (ctx_bytes) {
            u64 mask = 0;
            members(n_mdl->autype, cm) {
                if (cm->member_type != AU_MEMBER_VAR) continue;
                // a capture's src is the outer variable: take its type
                Au_t ct = cm->src;
                while (ct && ct->member_type == AU_MEMBER_VAR && ct->src) ct = ct->src;
                ct = ct ? au_arg_type((Au)ct) : null;
                if (!ct || !ct->is_class || ct->is_c) continue;
                Au_t fm = find_member(ctx_type->autype, cm->ident, AU_MEMBER_VAR, 0, false);
                if (!fm) continue;
                u64 off = LLVMOffsetOfElement(ll_td(a), _lltype_slot(ctx_type), fm->member_index);
                if (off % 8 == 0 && off / 8 < 64) mask |= (u64)1 << (off / 8);
            }
            if (mask)
                e_assign(a, access(res, string("ctx_objs")),
                    (Au)e_operand(a, _u64(mask), etypeid(u64)), OPType__assign);
        }
        // meta_a is the lambda's return type, meta_b the func it came from:
        // a variable holding the instance needs both to call through it
        res->meta_a = hold(n_mdl->meta_a ? (Au)n_mdl->meta_a :
                           (Au)n_mdl->autype->rtype);
        res->meta_b = hold(n_mdl->meta_b ? (Au)n_mdl->meta_b :
                           (Au)n_mdl->autype);
        return res;
    }

    // number -> scalar (200px, and a cast body's `a / 10.0` result):
    // wrap it in the one-field struct. must precede both the conversion
    // lookup and record construction, or the value is dropped
    if (!a->no_build) {
        etype st = canonical(mdl);
        enode sin = input;
        // a scalar has no member list, so an initializer arrives as a
        // one-element array the record path cannot place
        if (!sin) {
            array sa = instanceof(args, array);
            if (sa && len(sa) == 1) sin = instanceof(sa->origin[0], enode);
        }
        etype sin_type = sin ? canonical(sin) : null;
        if (st && st->autype->is_scalar && st->autype->src && sin &&
                is_prim(sin_type) && !sin_type->autype->is_scalar &&
                st != sin_type) {
            enode input = sin;
            enode prim = e_create(a, u(etype, st->autype->src), (Au)input, false);
            LLVMValueRef slot = entry_alloca(a, lltype(st), "scalar_wrap");
            LLVMValueRef gep  = LLVMBuildStructGEP2(B, lltype(st), slot, 0, "scalar_field");
            LLVMBuildStore(B, _llvalue((enode)prim), gep);
            enode sres = value(st, slot);
            sres->loaded = false; // scalars live in memory: methods take a ptr
            return sres;
        }
    }

    // construct / cast lookup
    if (input && !input->loaded && !convertible((etype)input, mdl)) {
        Au info = head(input);
        input = enode_value(input, false);
    }

    if (!input && instanceof(args, string)) {
        input = e_operand(a, args, mdl);
        args  = (Au)input;
    }

    if (input) {
        verify(!imap, "unexpected data");



        // boxing: struct/prim to Au
        etype input_type = canonical(input);
        etype canon     = canonical(input);
        bool  input_estr = canon == etypeid(symbol) || canon == etypeid(cstr);
        if (!is_system(input) && (!is_ptr(input) || input_estr) && mdl->autype == typeid(Au) &&
                (is_enum(canonical(input)) || is_struct(input) || is_prim(input) || input_estr)) {
            a->is_const_op = false;
            if (a->no_build) return e_noop(a, mdl);
            
            // llvm reads the value's class id, so a null one faults
            if (_llvalue((enode)input) &&
                    LLVMIsAConstantPointerNull(_llvalue((enode)input)))
                return value(mdl, LLVMConstPointerNull(lltype(mdl)));

            // an element read is its address until loaded: box the value
            if (!input->loaded && !is_struct(input) && !input_estr)
                input = enode_value(input, true);

            // a loaded POINTER value typed as a prim is a ref-member
            // read: pass it through — boxing would store 8 bytes into
            // a prim-sized alloc and hand the callee the box
            if (!input_estr && input->loaded && _llvalue((enode)input) &&
                    LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)input))) == LLVMPointerTypeKind)
                return value(canonical(mdl),
                    LLVMBuildBitCast(B, _llvalue((enode)input), lltype(canonical(mdl)), "ref_to_au"));

            efunc f_alloc    = (efunc)u(efunc,
                find_member(etypeid(Au)->autype, "alloc_new", AU_MEMBER_FUNC, 0, false));
            enode bxn_src; Au bxn_line, bxn_seq;
            alloc_origin_args(a, &bxn_src, &bxn_line, &bxn_seq);
            enode boxed      = e_fn_call(a, f_alloc, a(
                e_typeid(a, input_type),
                _i32(1),
                e_null(a, etypeid(shape)),
                e_meta_a_node(a, input_type->meta_a),
                e_meta_b_node(a, input_type->meta_b),
                (Au)bxn_src, bxn_line, bxn_seq
            ), false, false);
            bool is_enumerable = is_enum(input_type);
            if (is_enumerable) {
                etype_implement(input_type, false);
            }
            boxed->autype = is_enumerable ?
                u(etype, input_type->autype->src)->autype : canonical(input_type)->autype;
            if (!input->loaded && is_struct(input) && _lltype_slot(input_type)) {
                // struct boxing: memcpy from alloca into boxed data
                u64 sz = LLVMABISizeOfType(ll_td(a), _lltype_slot(input_type));
                LLVMBuildMemCpy(B, _llvalue((enode)boxed), 1, _llvalue((enode)input), 1,
                    LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), sz, false));
            } else {
                LLVMBuildStore(B, _llvalue((enode)input), _llvalue((enode)boxed));
            }
            return value(canonical(mdl), 
                LLVMBuildBitCast(B, _llvalue((enode)boxed), lltype(canonical(mdl)), "box_to_au"));
        }


        // a byte vector (vec i8 [ n ]) constructs a string-taking type
        // through its chars, never by casting the vector object
        {
            Au_t iv9 = canonical(input) ? au_arg_type((Au)canonical(input)->autype) : null;
            Au_t tm9 = canonical(mdl) ? canonical(mdl)->autype : null;
            // a list as a string: Au_cast_string writes its elements
            // (a byte list stays its text)
            if (iv9 && au_is_vector(iv9) && tm9 == typeid(string)) {
                Au_t fn_cast = find_member(typeid(Au), "cast_string",
                    AU_MEMBER_CAST, 0, false);
                verify(u(efunc, fn_cast), "Au_cast_string not found");
                enode lv9 = input->loaded ? input : enode_value(input, true);
                enode au9 = with_value(_llvalue((enode)lv9),
                    enode(mod, a, loaded, false, autype, typeid(Au)));
                return e_fn_call(a, u(efunc, fn_cast), a(au9), false, false);
            }
            if (iv9 && tm9 && au_is_vector(iv9) && tm9->is_class &&
                    !au_is_vector(tm9) && !inherits(iv9, tm9) &&
                    (constructs_with(tm9, typeid(cstr)) || constructs_with(tm9, typeid(symbol)))) {
                enode cs9 = e_convert_or_cast(a, etypeid(cstr), input);
                return e_create(a, mdl, (Au)cs9, false);
            }
            // a byte pointer (@u8, ref i8) is text here, never an object
            Au_t ip9 = canonical(input) ? canonical(input)->autype : null;
            Au_t pe9 = (ip9 && (ip9->is_pointer || ip9->is_explicit_ref) && ip9->src) ?
                au_arg_type((Au)ip9->src) : null;
            // one lookup, not two: the slot is read once here
            LLVMValueRef v9 = _llvalue((enode)input);
            bool tx9 = canonical(input) == etypeid(cstr) || canonical(input) == etypeid(symbol) ||
                (v9 && LLVMIsAConstantPointerNull(v9));
            if (pe9 && !tx9 && (pe9 == typeid(u8) || pe9 == typeid(i8)) && tm9 && tm9->is_class &&
                    tm9 != typeid(Au) && !au_is_vector(tm9) &&
                    (constructs_with(tm9, typeid(cstr)) || constructs_with(tm9, typeid(symbol)))) {
                enode cs9 = e_convert_or_cast(a, etypeid(cstr), input);
                return e_create(a, mdl, (Au)cs9, false);
            }
        }
        enode fmem  = convertible((etype)input, mdl);
        // unichar literal ('8') -> any type with a string ctr: synthesize the
        // one-char string at compile time and construct the target from it
        if (!fmem && input->literal && isa(input->literal) == typeid(unichar) &&
            canonical(mdl) &&
            (constructs_with(canonical(mdl)->autype, typeid(string)) ||
             constructs_with(canonical(mdl)->autype, typeid(cstr))   ||
             constructs_with(canonical(mdl)->autype, typeid(symbol)))) {
            extern string unicode_char(i32);
            string s = unicode_char(*(i32*)input->literal);
            Au s_lit = (Au)const_string(chars, (cstr)s->chars);
            enode s_node = e_operand(a, s_lit, etypeid(string));
            return e_create(a, mdl, (Au)s_node, false);
        }
        // tokens literal -> any type with a string ctr: the tokens cast to
        // string (joined), then the target constructs from it (Region, Glow)
        if (!fmem && canonical(input) && canonical(input)->autype == typeid(tokens) &&
            canonical(mdl) &&
            (constructs_with(canonical(mdl)->autype, typeid(string)) ||
             constructs_with(canonical(mdl)->autype, typeid(cstr))   ||
             constructs_with(canonical(mdl)->autype, typeid(symbol)))) {
            enode joined = e_create(a, etypeid(string), (Au)input, false);
            return e_create(a, mdl, (Au)joined, false);
        }
        // runtime conversion fallback via __convert (e.g. string -> enum)
        if (!fmem && canonical(input) && canonical(input)->autype == typeid(string)) {
            Au_t f_convert = find_member(typeid(Au), "__convert", AU_MEMBER_FUNC, 0, false);
            if (f_convert) {
                enode type_node = e_typeid(a, mdl);
                enode result = e_fn_call(a, u(efunc, f_convert), a(type_node, input), false, false);
                return e_convert_or_cast(a, canonical(mdl), result);
            }
        }
        verify(fmem, "no suitable conversion found for %o -> %o (%i)",
            canonical(input), mdl, seq);
        
        if (fmem == (void*)true) {
            return e_convert_or_cast(a, canonical(mdl), input);
        }
        
        efunc fn = (efunc)instanceof(fmem, efunc);
        if (fn && fn->autype->member_type == AU_MEMBER_CONSTRUCT) {
            ctr = (efunc)fmem;
        } else if (fn && fn->autype->member_type == AU_MEMBER_CAST) {
            return e_fn_call(a, fn, a(input), false, true);
        } else
            fault("unknown error");
    }

    // primitives (including enum values)
    if (is_prim(mdl))
        return e_operand(a, args, mdl);

    a->is_const_op = false;
    if (a->no_build) return e_noop(a, mdl);

    etype cmdl = etype_traits((Au)mdl, AU_TRAIT_CLASS);
    etype smdl = etype_traits((Au)mdl, AU_TRAIT_STRUCT);
    enode res;

    // static array of structs (global constant)
    if (is_ptr(mdl) && is_struct(mdl->autype->src) && static_a) {
        static int ident = 0;
        char name[32];
        sprintf(name, "static_arr_%i", ident++);

        i64          ln     = len(static_a);
        etype        emdl   = (etype)u(etype, mdl->autype->src);
        LLVMTypeRef  arrTy  = LLVMArrayType(lltype(emdl), ln);
        LLVMValueRef G      = LLVMAddGlobal(a->module_ref, arrTy, llvm_id(a, name));
        LLVMValueRef *elems = calloc(ln, sizeof(LLVMValueRef));
        LLVMSetLinkage(G, LLVMInternalLinkage);

        for (i32 i = 0; i < ln; i++) {
            enode n = e_operand(a, static_a->origin[i], null);
            verify(LLVMIsConstant(_llvalue((enode)n)), "static_array must contain constant statements");
            verify(n->autype == mdl->autype->src, "type mismatch");
            elems[i] = _llvalue((enode)n);
        }
        LLVMValueRef init = LLVMConstArray(lltype(emdl), elems, ln);
        LLVMSetInitializer(G, init);
        LLVMSetGlobalConstant(G, 1);
        free(elems);
        res = with_value(G, enode(mod, a, loaded, false, autype, mdl->autype));

    } else if (!ctr && cmdl) {
        // ---- class without constructor ----
        if (instanceof(args, array)) {
            return e_create_from_array(a, og_mdl ? og_mdl : mdl, (array)args);
        } else if (instanceof(args, map)) {
            return e_create_from_map(a, og_mdl ? og_mdl : mdl, (map)args);
        } else if (instanceof(args, shape)) {
            shape sh = (shape)args;
            array indices = array(alloc, 32);
            for (int i = 0; i < sh->count; i++)
                push(indices, _i64(sh->data[i]));
            res = eshape_from_indices(a, indices);
            res->literal = (Au)hold(sh);
        } else {
            // default class creation: alloc + e_init. for is_user_init types
            // (element subclasses etc.) we skip the init chain, but still emit
            // override-member assignments so subclass declarations like
            // `focusable : true` actually land on the instance.
            etype m = og_mdl ? og_mdl : mdl;
            enode alloc = e_alloc(a, m, no_pool);
            alloc->is_alloc = !a->building_initializer;
            alloc->meta_a   = hold(m->meta_a);
            alloc->meta_b   = hold(m->meta_b);
            if (alloc->autype->is_user_init) {
                aether_apply_overrides(a, alloc);
                // sweep owns raw override stores; marks drop_members
                efunc f_hold_members = (efunc)u(efunc,
                    find_member(etypeid(Au)->autype, "hold_members", AU_MEMBER_FUNC, 0, false));
                e_fn_call(a, f_hold_members, a(alloc), false, false);
                res = alloc;
            } else {
                // a collection's settings from its type (map V [ K, hsize: n ])
                res = e_init(a, alloc, m->meta_props, null, null);
            }
        }

    } else if (ctr) {
        // ---- class with constructor ----
        verify(is_rec(mdl), "expected record");

        if (canonical(mdl) == etypeid(Au) && u(etype, ctr->autype->context) != canonical(mdl)) {
            mdl = u(etype, ctr->autype->context);
        }

        if (is_struct(mdl)) {
            res = with_value(entry_alloca(a, lltype(mdl), "alloca-ptr"), enode(mod, a, loaded, false, autype, mdl->autype));
            // we have to call the constructor on this one..
            // the value is the pointer though since its not loaded
            LLVMBuildStore(B, LLVMConstNull(lltype(mdl)), _llvalue((enode)res));
            e_fn_call(a, ctr, a(res, input), false, false);

        } else {
            enode alloc = e_alloc(a, mdl, no_pool);
            alloc->is_alloc = !a->building_initializer;
            alloc->meta_a   = hold(mdl->meta_a);
            alloc->meta_b   = hold(mdl->meta_b);
            if (alloc->autype->is_user_init) {
                aether_apply_overrides(a, alloc);
                efunc f_hold_members = (efunc)u(efunc,
                    find_member(etypeid(Au)->autype, "hold_members", AU_MEMBER_FUNC, 0, false));
                e_fn_call(a, f_hold_members, a(alloc), false, false);
                res = alloc;
            } else {
                res = e_init(a, alloc, null, ctr, input);
            }
        }


    } else {
        // ---- C fixed-size array (elements > 0) ----
        array is_arr        = (array)instanceof(args, array);
        if (is_arr && mdl->autype->elements > 0 && mdl->autype->src) {
            array ar = (array)args;
            int ln = len(ar);
            etype elem_type = u(etype, mdl->autype->src);
            if (!elem_type) elem_type = etype_prep(a, mdl->autype->src);
            LLVMTypeRef elem_lltype = lltype(elem_type);
            int elems = mdl->autype->elements;
            verify(ln <= elems, "too many elements (%i) for C array[%i]", ln, elems);
            LLVMValueRef alloc = entry_alloca(a, lltype(mdl), "c_array");
            for (int i = 0; i < ln; i++) {
                enode val = (enode)ar->origin[i];
                val = e_create(a, elem_type, (Au)val, false);
                LLVMValueRef idx[] = {
                    LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, false),
                    LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), i, false)
                };
                LLVMValueRef gep = LLVMBuildGEP2(B, lltype(mdl), alloc, idx, 2, "c_arr_elem");
                // for struct element types, val->value is an alloca pointer —
                // memcpy the bytes through. a plain `store ptr` would write
                // the 8-byte alloca address into a 12+ byte struct slot and
                // downstream memcpy would pull garbage (VkOffset3D offsets
                // ending up as stack addresses was the triggering case).
                if (is_struct(elem_type) && !val->loaded) {
                    u64 sz = LLVMABISizeOfType(ll_td(a), elem_lltype);
                    LLVMBuildMemCpy(B, gep, 0, _llvalue((enode)val), 0,
                        LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), sz, 0));
                } else {
                    LLVMBuildStore(B, _llvalue((enode)val), gep);
                }
            }
            res = with_value(alloc, enode(mod, a, loaded, false, autype, mdl->autype));
            return res;
        }

        // ---- struct / ref-struct / other ----
        bool  is_ref_struct = is_ptr(mdl) && is_struct(resolve(mdl));
        etype rmdl = resolve(mdl);
        etype_prep(a, resolve(rmdl)->autype);

        if (is_struct(mdl) || is_ref_struct) {
            int field_count = LLVMCountStructElementTypes(_lltype_slot(rmdl));
            LLVMValueRef *fields = calloc(field_count, sizeof(LLVMValueRef));
            bool all_const = a->no_const ? false : true;
            if (is_arr) {
                array ar = (array)args;
                int ln = len(ar);

                // if arg count != field count, treat as single-value construction
                if (ln != field_count && ln == 1) {
                    enode single = (enode)ar->origin[0];
                    if (single) {
                        enode result = e_create(a, rmdl, (Au)single, false);
                        free(fields);
                        return result;
                    }
                }

                verify(ln <= field_count, "too many fields given (%i) for %o", len(ar), mdl);

                for (int i = 0; i < field_count; i++) {
                    if (i >= len(ar))
                        break;
                    etype field_type = null;
                    int current_index = 0;
                    for (int ri = 0; ri < rmdl->autype->members.count; ri++) {
                        Au_t smem = (Au_t)rmdl->autype->members.origin[ri];
                        if (smem->member_type == AU_MEMBER_VAR && smem->is_iprop) {
                            if (current_index++ == i) {
                                field_type = u(etype, smem);
                                if (!field_type && smem->src)
                                    field_type = etype_prep(a, smem->src);
                                break;
                            }
                        }
                    }
                    Au val = get(ar, i);
                    enode op = val ? e_operand(a, val, field_type) :
                                     e_create(a, field_type, null, false);
                    if (!op->literal) all_const = false;
                    fields[i] = _llvalue((enode)op);
                }
                if (ln < field_count)
                    field_count = ln;
                
            } else if (imap) {
                array field_indices = array(field_count);
                array field_names   = array(field_count);
                array field_values  = array(field_count);

                pairs(imap, i) {
                    string  k = (string)i->key;
                    Au_t   t = isa(i->value);
                    Au_t   m = find_member(rmdl->autype, k->chars, AU_MEMBER_VAR, 0, true);
                    i32 index = m->member_index;

                    enode value = (m->elements > 0) ?
                        (enode)instanceof(i->value, enode) :
                        e_operand(a, i->value, u(etype, m->src));
                    // unloaded pointer variable used as struct pointer field: load the pointer
                    // ref expressions produce loaded=true, so they skip this
                    if (!value->loaded && m->src && m->src->is_pointer)
                        value = e_load(a, value, null);
                    // unloaded stack-array variable assigned to pointer field: load the alloca slot
                    // (var has au->src = arr_au with is_pointer + elements > 0)
                    if (!value->loaded && value->autype && value->autype->member_type == AU_MEMBER_VAR &&
                        value->autype->src && (value->autype->src->is_pointer || value->autype->src->elements > 0) &&
                        _llvalue((enode)value) && LLVMGetInstructionOpcode(_llvalue((enode)value)) == LLVMAlloca &&
                        LLVMGetTypeKind(LLVMGetAllocatedType(_llvalue((enode)value))) == LLVMPointerTypeKind) {
                        LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
                        LLVMValueRef ld = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)value), "field_ptr_load");
                        value = with_value(ld, enode(mod, a, autype, value->autype, loaded, true));
                    }
                    // unloaded element GEP (`vec3f [ m.m[12], ... ]`) feeding a primitive field: load it, or the pointer bits land in the field
                    if (!value->loaded && m->elements == 0 && m->src && m->src->is_primitive && !m->src->is_pointer && !m->is_pointer &&
                        LLVMGetTypeKind(LLVMStructGetTypeAtIndex(_lltype_slot(rmdl), index)) != LLVMPointerTypeKind &&
                        _llvalue((enode)value) &&
                        LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)value))) == LLVMPointerTypeKind) {
                        Au_t ea = au_arg_type((Au)value);
                        while (ea && (ea->is_pointer || ea->elements > 0) && ea->src) ea = ea->src;
                        if (!ea || !ea->is_primitive || ea->is_pointer) ea = m->src;
                        etype et = u(etype, ea);
                        if (!et) et = etype_prep(a, ea);
                        LLVMValueRef ld = LLVMBuildLoad2(B, _lltype_slot(et),
                            _llvalue((enode)value), "field_elem_load");
                        value = with_value(ld, enode(mod, a, autype, ea, loaded, true));
                    }
                    if (all_const && !LLVMIsConstant(_llvalue((enode)value)))
                        all_const = false;

                    push(field_indices, _i32(index));
                    push(field_names,   (Au)string(m->ident));
                    push(field_values,  (Au)value);
                }

                for (int i = 0; i < field_count; i++) {
                    enode value = null;
                    etype field_type = null;
                    for (int our_index = 0; our_index < field_count; our_index++) {
                        i32* f_index = (i32*)field_indices->origin[our_index];
                        if  (f_index && *f_index == i) {
                            value = (enode)field_values->origin[our_index];
                            break;
                        }
                    }
                    int current_index = 0;
                    for (int ri = 0; ri < rmdl->autype->members.count; ri++) {
                        Au_t smem = (Au_t)rmdl->autype->members.origin[ri];
                        if (smem->member_type == AU_MEMBER_VAR && !smem->is_static) {
                            if (current_index++ == i) {
                                field_type = u(etype, smem);
                                if (!field_type && smem->src)
                                    field_type = etype_prep(a, smem->src);
                                break;
                            }
                        }
                    }
                    verify(field_type, "field type lookup failed for %o (index = %i)", mdl, i);

                    LLVMTypeRef tr = LLVMStructGetTypeAtIndex(_lltype_slot(rmdl), i);
                    fields[i] = value ? _llvalue((enode)value) : LLVMConstNull(tr);
                }
            }

            // struct alloca + field stores
            res = with_value(entry_alloca(a, lltype(mdl), "alloca-mdl"), enode(mod, a, loaded, false, autype, mdl->autype));
            res = e_zero(a, res);
            int mem_idx = 0;
            for (int i = 0; i < field_count; i++) {
                if (fields[i] && !LLVMIsNull(fields[i])) {
                    LLVMValueRef gep = LLVMBuildStructGEP2(B, lltype(mdl), _llvalue((enode)res), i, "");
                    // find the member to check for C array fields
                    Au_t smem = null;
                    int ci = 0;
                    for (int ri = 0; ri < rmdl->autype->members.count; ri++) {
                        Au_t m = (Au_t)rmdl->autype->members.origin[ri];
                        if (m->member_type == AU_MEMBER_VAR && !m->is_static) {
                            if (ci++ == i) { smem = m; break; }
                        }
                    }
                    if (smem && smem->elements > 0) {
                        // C array field: memcpy from alloca into struct field
                        LLVMTypeRef arr_ty = LLVMStructGetTypeAtIndex(lltype(mdl), i);
                        u64 sz = LLVMABISizeOfType(ll_td(a), arr_ty);
                        // fields[i] may be bitcasted; get the underlying operand if so
                        LLVMValueRef src_ptr = fields[i];
                        if (LLVMIsABitCastInst(src_ptr))
                            src_ptr = LLVMGetOperand(src_ptr, 0);
                        LLVMBuildMemCpy(B, gep, 4, src_ptr, 4, LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), sz, false));
                    } else {
                        LLVMValueRef store_val = fields[i];
                        LLVMTypeRef field_ty = LLVMStructGetTypeAtIndex(lltype(mdl), i);
                        LLVMTypeKind kind = LLVMGetTypeKind(field_ty);
                        if (kind == LLVMStructTypeKind &&
                            LLVMGetTypeKind(LLVMTypeOf(store_val)) == LLVMPointerTypeKind) {
                            store_val = LLVMBuildLoad2(B, field_ty, store_val, "struct_val");
                        } else if (LLVMIsAAllocaInst(store_val) &&
                                   LLVMGetTypeKind(LLVMGetAllocatedType(store_val)) == LLVMArrayTypeKind) {
                            store_val = LLVMBuildLoad2(B, field_ty, store_val, "field_deref");
                        }
                        LLVMBuildStore(B, store_val, gep);
                    }
                }
            }
            free(fields);
        } else if (is_ptr(mdl) && !args) {
            res = with_value(entry_alloca(a, lltype(mdl), "alloca-ptr"), enode(mod, a, loaded, false, autype, mdl->autype));
            LLVMBuildStore(B, LLVMConstNull(lltype(mdl)), _llvalue((enode)res));
        } else 
            res = e_operand(a, args, mdl);
    }
    return res;
}


AU_EXPORT none copy_lambda_info(enode mem, enode lambda_fn) {
    mem->context_node = hold(lambda_fn->context_node); // would be nice to do this earlier
    mem->published_type = hold(lambda_fn->published_type);
    _llvalue_set((enode)mem, _llvalue((enode)lambda_fn));
}


AU_EXPORT enode aether_e_vector(aether a, etype t, enode shape_data) {
    etype tc = canonical(t);

    efunc f_alloc    = (efunc)u(efunc,
        find_member(etypeid(Au)->autype, "alloc_vector", AU_MEMBER_FUNC, 0, false));
    enode ma = e_meta_a_node(a, t->meta_a ? t->meta_a : (tc ? tc->meta_a : null));
    enode mb = e_meta_b_node(a, t->meta_b ? t->meta_b : (tc ? tc->meta_b : null));
    bool is_shape = shape_data && canonical(shape_data) && canonical(shape_data)->autype == typeid(shape);
    enode n_src; Au n_line, n_seq;
    alloc_origin_args(a, &n_src, &n_line, &n_seq);
    if (is_shape)
        return e_fn_call(a, f_alloc, a( e_typeid(a, t), _i32(0), shape_data, ma, mb,
            (Au)n_src, n_line, n_seq ), false, false);
    enode count = shape_data ? shape_data : (enode)_i32(0);
    return e_fn_call(a, f_alloc, a( e_typeid(a, t), count, e_null(a, etypeid(shape)), ma, mb,
        (Au)n_src, n_line, n_seq ), false, false);
}

AU_EXPORT void alloc_origin_args(aether a, enode* out_src, Au* out_line, Au* out_seq) {
    // prefer statement_origin — set by the parser for the current statement
    // and is the right "allocation hint" for deep aether paths.
    token tk   = a->statement_origin ? a->statement_origin : aether_peek_safe(a);
    static int orphan_count = 0;
    if (!tk || !tk->source || !tk->line) {
        ++orphan_count;
    }
    cstr  src  = (tk && tk->source) ? ((string)tk->source)->chars : "";
    i32   sln  = (tk) ? (i32)tk->line : 0;
    *out_src   = with_value(const_cstr(a, src, (i32)strlen(src)), enode(mod, a, autype, etypeid(symbol)->autype, loaded, true));
    *out_line  = (Au)_i32(sln);
    LLVMValueRef seq9 = (a->coverage && !a->no_build) ? coverage_seq_ref(a) : null;
    if (seq9) {
        LLVMTypeRef i64t = LLVMInt64TypeInContext(a->module_ctx);
        LLVMValueRef v = LLVMBuildLoad2(B, i64t, seq9, "alloc_seq");
        *out_seq = (Au)with_value(v, enode(mod, a, autype, etypeid(i64)->autype, loaded, true));
    } else {
        *out_seq = _i64(0);
    }
}

AU_EXPORT enode aether_e_alloc(aether a, etype mdl, bool no_pool) {
    // an attrib's value is the type's, made once: it never enters the pool
    if (a->attrib_build) no_pool = true;
    // no_pool: allocate out of the auto-free vector. the pool frees anything
    // it holds at refs==0 with Au_free, behind the refcount's back
    // binding stamp: the declaration names this construction for au_log
    etype holder_t = a->bind_holder ? u(etype, a->bind_holder) : null;
    bool  stamped  = !no_pool && a->bind_name && a->bind_au && holder_t &&
        au_arg_type((Au)mdl->autype) == au_arg_type((Au)a->bind_au);
    efunc f_alloc = (efunc)u(efunc,
        find_member(etypeid(Au)->autype,
            stamped ? "alloc_object" : (no_pool ? "alloc_new_np" : "alloc_new"),
            AU_MEMBER_FUNC, 0, false));
    enode n_src; Au n_line, n_seq;
    alloc_origin_args(a, &n_src, &n_line, &n_seq);
    // a sized vec hands its count in so the elements land inline
    Au cnt = a->alloc_count ? a->alloc_count : _i32(0);
    Au shp = a->alloc_shape ? (Au)a->alloc_shape : (Au)e_null(a, etypeid(shape));
    a->alloc_count = null;
    a->alloc_shape = null;
    array alloc_args = a(
        e_typeid(a, mdl), cnt, shp,
        e_meta_a_node(a, mdl->meta_a), e_meta_b_node(a, mdl->meta_b),
        (Au)n_src, n_line, n_seq );
    if (stamped) {
        push(alloc_args, (Au)e_operand(a,
            (Au)const_string(chars, a->bind_name), null));
        push(alloc_args, (Au)e_typeid(a, holder_t));
        a->bind_name = null; // one construction per declaration
    }
    enode res = e_fn_call(a, f_alloc, alloc_args, false, false);
    res->autype = is_class(mdl) ? au_arg_type((Au)mdl->autype) : pointer(a, (Au)mdl)->autype;
    return res;
}


AU_EXPORT enode aether_e_const_array(aether a, etype mdl, array arg) {
    emit_guard;
    etype atype = etypeid(Au_t);
    etype vector_type = etype_ptr(a, mdl->autype, null);
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, vector_type);

    if (!arg || !len(arg))
        return e_null(a, vector_type);

    i32 ln = len(arg);
    LLVMTypeRef arrTy = LLVMArrayType(lltype(mdl), ln);
    LLVMValueRef *elems = calloc(ln, sizeof(LLVMValueRef));

    for (i32 i = 0; i < ln; i++) {
        Au m = arg->origin[i];
        enode n = e_operand(a, m, mdl);
        elems[i] = _llvalue((enode)n);  // each is an Au_t*
    }

    LLVMValueRef arr_init = LLVMConstArray(lltype(mdl), elems, ln);
    free(elems);

    static int ident = 0;
    char gname[32];
    sprintf(gname, "static_array_%i", ident++);
    LLVMValueRef G = LLVMAddGlobal(a->module_ref, arrTy, llvm_id(a, gname));
    LLVMSetLinkage(G, LLVMInternalLinkage);
    LLVMSetGlobalConstant(G, 1);
    LLVMSetInitializer(G, arr_init);
    return with_value(G, enode(mod, a, loaded, true, autype, vector_type->autype));
}

AU_EXPORT enode aether_e_default_value(aether a, etype mdl) {
    return aether_e_create(a, mdl, null, false);
}


AU_EXPORT enode aether_e_zero(aether a, enode n) {
    emit_guard;
    etype      mdl = (etype)n;
    LLVMValueRef v = _llvalue((enode)n);
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, mdl);
    LLVMValueRef zero   = LLVMConstInt(LLVMInt8TypeInContext(a->module_ctx), 0, 0);          // value for memset (0)
    LLVMValueRef size   = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), mdl->autype->abi_size / 8, 0); // size of alloc
    LLVMValueRef memset = LLVMBuildMemSet(B, v, zero, size, 1);
    return n;
}


AU_EXPORT etype prefer_mdl(etype m0, etype m1) {
    aether a = au_active(m0->mod);
    if (m0 == m1)
        return m0;
    
    etype g = elookup("any");
    if (m0 == g)
        return m1;
    
    if (m1 == g)
        return m0;
    
    if (inherits(m0->autype, m1->autype))
        return m1;
    
    return m0;
}

// coerce any scalar condition value to an i1 for use as a branch predicate:
//   integer (width != 1) -> (v != 0)
//   pointer              -> (v != null)
//   float/double/half    -> (v != 0.0)
//   i1                   -> passthrough
// centralizes the boolean cast so branch sites (ternary, ??, if, loops) don't
// each have to pre-cast — a raw i64/ptr condition was reaching CondBr and
// failing LLVM verify ("Branch condition is not 'i1' type").
static LLVMValueRef cond_to_i1(aether a, LLVMValueRef v) {
    emit_guard;
    LLVMTypeRef  t = LLVMTypeOf(v);
    LLVMTypeKind k = LLVMGetTypeKind(t);
    if (k == LLVMIntegerTypeKind)
        return LLVMGetIntTypeWidth(t) == 1 ? v
            : LLVMBuildICmp(B, LLVMIntNE, v, LLVMConstInt(t, 0, false), "to_i1");
    if (k == LLVMPointerTypeKind)
        return LLVMBuildICmp(B, LLVMIntNE, v, LLVMConstNull(t), "to_i1");
    if (k == LLVMFloatTypeKind || k == LLVMDoubleTypeKind || k == LLVMHalfTypeKind)
        return LLVMBuildFCmp(B, LLVMRealONE, v, LLVMConstReal(t, 0.0), "to_i1");
    return v;
}

// an element read (`v[ i ]`) is its address until loaded: a condition
// tests the value, not the pointer
static enode cond_loaded(enode c) {
    if (c && !c->loaded && !is_struct((Au)canonical(c)) && _llvalue(c) &&
        LLVMIsAGetElementPtrInst(_llvalue(c)))
        return enode_value(c, true);
    return c;
}

AU_EXPORT enode aether_e_ternary(aether a, enode cond_expr, enode true_expr, enode false_expr) {
    emit_guard;
    aether mod = a;
    etype rmdl  = false_expr ? (etype)prefer_mdl((etype)true_expr, (etype)false_expr) :  (etype)cond_expr;

    a->is_const_op = false;
    if (a->no_build) return e_noop(a, rmdl);

    // Step 1: Create the blocks for the ternary structure
    LLVMBasicBlockRef current_block = LLVMGetInsertBlock(mod->builder);
    LLVMValueRef pb = LLVMGetBasicBlockParent(current_block);
    LLVMBasicBlockRef then_block    = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "ternary_then");
    LLVMBasicBlockRef else_block    = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "ternary_else");
    LLVMBasicBlockRef merge_block   = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "ternary_merge");

    // Step 2: Build the conditional branch based on the condition.
    // cond_to_i1 handles every scalar shape (int != 0, ptr != null, float != 0),
    // covering both the ?? coalesce (yield cond, branch on truthiness) and the
    // plain ternary (branch on the condition).
    cond_expr = cond_loaded(cond_expr);
    LLVMValueRef condition_value = cond_to_i1(a, _llvalue((enode)cond_expr));
    LLVMBuildCondBr(mod->builder, condition_value, then_block, else_block);

    // Step 3: Handle the "then" (true) branch
    LLVMPositionBuilderAtEnd(mod->builder, then_block);
    // load unloaded member GEPs in-branch — the phi needs the field VALUE.
    // structs stay as addresses; fixed arrays decay (the GEP is the value).
    if (false_expr && !true_expr->loaded &&
        LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)true_expr))) == LLVMPointerTypeKind) {
        Au_t tau = au_arg_type((Au)true_expr);
        if (tau && !tau->is_struct && !(tau->elements > 0) &&
            (tau->is_primitive || tau->is_pointer || tau->is_class))
            true_expr = e_load(a, true_expr, null);
    }
    LLVMValueRef true_value = !false_expr ? _llvalue((enode)cond_expr) : _llvalue((enode)true_expr);
    LLVMBuildBr(mod->builder, merge_block);  // Jump to merge block after the "then" block

    // Step 4: Handle the "else" (false) branch
    LLVMPositionBuilderAtEnd(mod->builder, else_block);
    if (false_expr && !false_expr->loaded &&
        LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)false_expr))) == LLVMPointerTypeKind) {
        Au_t fau = au_arg_type((Au)false_expr);
        if (fau && !fau->is_struct && !(fau->elements > 0) &&
            (fau->is_primitive || fau->is_pointer || fau->is_class))
            false_expr = e_load(a, false_expr, null);
    }
    enode default_expr = !false_expr ? e_create(a, (etype)rmdl, (Au)true_expr, false) : null;
    if (false_expr) false_expr = e_create(a, (etype)rmdl, (Au)false_expr, false);
    LLVMValueRef false_value = !false_expr ? _llvalue((enode)default_expr) : _llvalue((enode)false_expr);
    LLVMBuildBr(mod->builder, merge_block);  // Jump to merge block after the "else" block

    // Step 5: Build the "merge" block and add a phi enode to unify values
    LLVMPositionBuilderAtEnd(mod->builder, merge_block);
    LLVMTypeRef result_type = LLVMTypeOf(true_value);
    LLVMValueRef phi_node = LLVMBuildPhi(mod->builder, result_type, "ternary_result");
    LLVMAddIncoming(phi_node, &true_value, &then_block, 1);
    LLVMAddIncoming(phi_node, &false_value, &else_block, 1);

    // For a by-value aggregate (vec4f/struct/array) the branch values are
    // POINTERS to each branch's storage, so the phi is `phi ptr`. LOAD the value
    // from it so a direct field assign stores the whole 16-byte value, not the
    // 8-byte pointer (the truncation → garbage/black). Resolve the value lltype
    // the way e_assign does (the var-wrapping etype may have no lltype), and skip
    // classes/pointers (their value IS the pointer). is_struct() can't be used —
    // vec4f isn't flagged is_struct.
    LLVMValueRef result_val = phi_node;
    if (LLVMGetTypeKind(result_type) == LLVMPointerTypeKind) {
        Au_t  rau  = rmdl->autype;
        Au_t  term = au_arg_type((Au)rau);
        bool  is_cls = term && (term->is_class || term->is_pointer);
        etype st = u(etype, (rau && rau->src) ? rau->src : (Au_t)rau);
        if (!st || !_lltype_slot(st)) st = u(etype, rau);
        if (!st || !_lltype_slot(st)) st = etype_prep(a, term);
        LLVMTypeRef rt = st ? _lltype_slot(st) : NULL;
        if (rt && !is_cls) {
            LLVMTypeKind k = LLVMGetTypeKind(rt);
            if (k == LLVMStructTypeKind || k == LLVMArrayTypeKind || k == LLVMVectorTypeKind)
                result_val = LLVMBuildLoad2(mod->builder, rt, phi_node, "ternary_struct");
            else if (k == LLVMIntegerTypeKind || k == LLVMFloatTypeKind ||
                     k == LLVMDoubleTypeKind  || k == LLVMHalfTypeKind)
                // primitive result but the branch values are pointers (unloaded GEPs from
                // array subscripts / member access): load the element out of the phi'd
                // pointer, else the raw pointer is stored into the primitive's alloca
                // (an 8-byte store into e.g. a 1-byte slot clobbers adjacent locals)
                result_val = LLVMBuildLoad2(mod->builder, rt, phi_node, "ternary_prim");
        }
    }
    return with_value(result_val, enode(mod, mod, loaded, true, autype, rmdl->autype));
}

AU_EXPORT enode aether_e_coalesce_deferred(aether a, enode cond_expr, array true_tokens, subprocedure expr_builder) {
    emit_guard;
    // (cond) ?? expr — short-circuit: if cond is non-null, return expr; else
    // return the zero/null of typeof(expr). The true branch is evaluated INSIDE
    // the then_block so a null cond doesn't trigger a null-dereference.
    if (a->no_build) {
        enode true_node = (enode)sp_invoke((subprocedure)expr_builder, (Au)true_tokens);
        return e_noop(a, (etype)true_node);
    }

    LLVMBasicBlockRef current_block = LLVMGetInsertBlock(B);
    LLVMValueRef      pb         = LLVMGetBasicBlockParent(current_block);
    LLVMBasicBlockRef then_block  = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "coalesce_then");
    LLVMBasicBlockRef else_block  = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "coalesce_else");
    LLVMBasicBlockRef merge_block = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "coalesce_merge");

    // branch on cond truthiness (int != 0, ptr != null, float != 0.0)
    LLVMValueRef condition_value = cond_to_i1(a, _llvalue((enode)cond_expr));
    LLVMBuildCondBr(B, condition_value, then_block, else_block);

    // then block: parse + codegen true expression inside the guarded branch
    LLVMPositionBuilderAtEnd(B, then_block);
    enode true_node = (enode)sp_invoke((subprocedure)expr_builder, (Au)true_tokens);
    LLVMValueRef true_value = _llvalue((enode)true_node);
    LLVMBasicBlockRef true_final = LLVMGetInsertBlock(B);
    LLVMBuildBr(B, merge_block);

    // else block: zero/null of the true expression's type
    LLVMPositionBuilderAtEnd(B, else_block);
    LLVMValueRef false_value = LLVMConstNull(LLVMTypeOf(true_value));
    LLVMBasicBlockRef false_final = LLVMGetInsertBlock(B);
    LLVMBuildBr(B, merge_block);

    // merge with phi
    LLVMPositionBuilderAtEnd(B, merge_block);
    LLVMValueRef phi_node = LLVMBuildPhi(B, LLVMTypeOf(true_value), "coalesce_result");
    LLVMAddIncoming(phi_node, &true_value,  &true_final,  1);
    LLVMAddIncoming(phi_node, &false_value, &false_final, 1);

    // struct result → phi is a pointer (unloaded); mark it so e_assign copies.
    return with_value(phi_node, enode(mod, a, loaded, !is_struct((Au)true_node->autype), autype, true_node->autype));
}

AU_EXPORT enode aether_e_ternary_deferred(aether a, enode cond_expr, array true_tokens, array false_tokens, subprocedure expr_builder) {
    emit_guard;
    // build both branches deferred so member accesses don't happen before the null check
    if (a->no_build) {
        sp_invoke((subprocedure)expr_builder, (Au)true_tokens);
        enode false_node = (enode)sp_invoke((subprocedure)expr_builder, (Au)false_tokens);
        return e_noop(a, (etype)false_node);
    }

    LLVMBasicBlockRef current_block = LLVMGetInsertBlock(B);
    LLVMValueRef      pb         = LLVMGetBasicBlockParent(current_block);
    LLVMBasicBlockRef then_block  = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "ternary_then");
    LLVMBasicBlockRef else_block  = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "ternary_else");
    LLVMBasicBlockRef merge_block = LLVMAppendBasicBlockInContext(a->module_ctx, pb, "ternary_merge");

    // branch on condition — coerce any scalar (int/ptr/float) to i1
    cond_expr = cond_loaded(cond_expr);
    LLVMValueRef condition_value = cond_to_i1(a, _llvalue((enode)cond_expr));
    LLVMBuildCondBr(B, condition_value, then_block, else_block);

    // then block: parse + codegen true expression
    LLVMPositionBuilderAtEnd(B, then_block);
    enode true_node = (enode)sp_invoke((subprocedure)expr_builder, (Au)true_tokens);
    // an unloaded prim GEP (array subscript) must load IN-BRANCH: the other
    // branch may be a prim constant, and a ptr/prim phi is invalid IR
    if (!true_node->loaded &&
        LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)true_node))) == LLVMPointerTypeKind) {
        Au_t tau = au_arg_type((Au)true_node);
        if (tau && tau->is_primitive && !tau->is_pointer)
            true_node = e_load(a, true_node, null);
    }
    LLVMValueRef true_value = _llvalue((enode)true_node);
    LLVMBasicBlockRef true_final = LLVMGetInsertBlock(B);
    LLVMBuildBr(B, merge_block);

    // else block: parse + codegen false expression
    LLVMPositionBuilderAtEnd(B, else_block);
    enode false_node = (enode)sp_invoke((subprocedure)expr_builder, (Au)false_tokens);
    if (!false_node->loaded &&
        LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)false_node))) == LLVMPointerTypeKind) {
        Au_t fau = au_arg_type((Au)false_node);
        if (fau && fau->is_primitive && !fau->is_pointer)
            false_node = e_load(a, false_node, null);
    }

    // determine result type
    etype rmdl = (etype)prefer_mdl((etype)true_node, (etype)false_node);
    false_node = e_create(a, rmdl, (Au)false_node, false);
    LLVMValueRef false_value = _llvalue((enode)false_node);
    LLVMBasicBlockRef false_final = LLVMGetInsertBlock(B);
    LLVMBuildBr(B, merge_block);

    // merge with phi
    LLVMPositionBuilderAtEnd(B, merge_block);
    LLVMTypeRef result_type = LLVMTypeOf(true_value);
    LLVMValueRef phi_node = LLVMBuildPhi(B, result_type, "ternary_result");
    LLVMAddIncoming(phi_node, &true_value,  &true_final,  1);
    LLVMAddIncoming(phi_node, &false_value, &false_final, 1);

    // by-value aggregate result → phi is a pointer to storage; load the value so
    // a field assign stores the whole struct, not the 8-byte pointer (truncation).
    // resolve the value lltype like e_assign; skip classes/pointers.
    LLVMValueRef result_val = phi_node;
    if (LLVMGetTypeKind(result_type) == LLVMPointerTypeKind) {
        Au_t  rau  = rmdl->autype;
        Au_t  term = au_arg_type((Au)rau);
        bool  is_cls = term && (term->is_class || term->is_pointer);
        etype st = u(etype, (rau && rau->src) ? rau->src : (Au_t)rau);
        if (!st || !_lltype_slot(st)) st = u(etype, rau);
        if (!st || !_lltype_slot(st)) st = etype_prep(a, term);
        LLVMTypeRef rt = st ? _lltype_slot(st) : NULL;
        if (rt && !is_cls) {
            LLVMTypeKind k = LLVMGetTypeKind(rt);
            if (k == LLVMStructTypeKind || k == LLVMArrayTypeKind || k == LLVMVectorTypeKind)
                result_val = LLVMBuildLoad2(B, rt, phi_node, "ternary_struct");
            else if (k == LLVMIntegerTypeKind || k == LLVMFloatTypeKind ||
                     k == LLVMDoubleTypeKind  || k == LLVMHalfTypeKind)
                // primitive result but the branch values are pointers (unloaded GEPs from
                // array subscripts / member access): load the element out of the phi'd
                // pointer, else the raw pointer is stored into the primitive's alloca
                // (an 8-byte store into e.g. a 1-byte slot clobbers adjacent locals)
                result_val = LLVMBuildLoad2(B, rt, phi_node, "ternary_prim");
        }
    }
    // build the enode, then force the value field directly in case the
    // prop-pair constructor silently loses LLVMValueRef in specific shapes
    enode result = enode(mod, a, loaded, true, autype, rmdl->autype);
    _llvalue_set((enode)result, result_val);
    return result;
}

AU_EXPORT enode aether_e_builder(aether a, subprocedure cond_builder) {
    emit_guard;
    if (!a->no_build) {
        LLVMBasicBlockRef block = LLVMGetInsertBlock(B);
        LLVMPositionBuilderAtEnd(B, block);
    }
    enode n = (enode)sp_invoke((subprocedure)cond_builder, null);
    return n;
}

enode aether_e_native_switch(
        aether          a,
        enode           switch_val,
        map             cases,
        array           def_block,
        subprocedure    expr_builder,
        subprocedure    body_builder)
{
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, null);

    // set debug location for switch
    debug_emit(a);

    LLVMTypeRef       Ty    = LLVMTypeOf(_llvalue((enode)switch_val));
    LLVMBasicBlockRef entry = LLVMGetInsertBlock(B);
    LLVMValueRef      fn    = LLVMGetBasicBlockParent(entry);

    catcher switch_cat = catcher(mod, a,
        block, LLVMAppendBasicBlockInContext(a->module_ctx, fn, "switch.end"));
    push_scope(a, (Au)switch_cat, 6);

    LLVMBasicBlockRef default_block =
        def_block
            ? LLVMAppendBasicBlockInContext(a->module_ctx, fn, "default")
            : switch_cat->block;

    // create switch instruction
    LLVMValueRef SW =
        LLVMBuildSwitch(B, _llvalue((enode)switch_val), default_block, cases->count);

    // allocate blocks for each case BEFORE emitting bodies
    map case_blocks = map(hsize, 16, unmanaged, true);

    Au_t common_type = null;
    pairs(cases, i) {
        LLVMBasicBlockRef case_block =
            LLVMAppendBasicBlockInContext(a->module_ctx, fn, "case");

        set(case_blocks, i->key, (Au)case_block);

        // evaluate key to literal
        enode key_node = (enode)sp_invoke((subprocedure)expr_builder, i->key);
        Au   au_value = key_node->literal;
        Au_t au_type  = null;

        if (!au_value && (is_enum(key_node->autype) || key_node->autype->member_type == AU_MEMBER_ENUMV)) {
            au_value = (Au)key_node->autype->value;
            au_type  = canonical(key_node)->autype->src;
        }

        verify(au_value, "expression not evaluating as constant (%o)", i->key);
        if (!au_type) au_type = isa(au_value);
        if (common_type && common_type != au_type) {
            fault("type %s differs from common type of %s", au_type->ident, common_type->ident);
        }
        verify(!(au_type->traits & AU_TRAIT_REALISTIC), "realistic types not supported in switch");

        i64 key_val;
             if (au_type == typeid(bool)) key_val = *(bool*)au_value;
        else if (au_type == typeid(i8))   key_val = *(i8*) au_value;
        else if (au_type == typeid(u8))   key_val = *(u8*) au_value;
        else if (au_type == typeid(i16))  key_val = *(i16*)au_value;
        else if (au_type == typeid(u16))  key_val = *(u16*)au_value;
        else if (au_type == typeid(i32))  key_val = *(i32*)au_value;
        else if (au_type == typeid(u32))  key_val = *(u32*)au_value;
        else if (au_type == typeid(i64))  key_val = *(i64*)au_value;
        else if (au_type == typeid(u64))  key_val = *(u64*)au_value;
        else {
            fault("type not supported in native switch: %s", au_type->ident);
        }

        LLVMValueRef KeyConst =
            LLVMConstInt(Ty, key_val, false);
        
        LLVMAddCase(SW, KeyConst, case_block);
    }

    // emit each case body
    bool has_merge = !def_block; // no explicit default → switch default targets switch.end
    int idx = 0;
    pairs(case_blocks, p) {
        LLVMBasicBlockRef case_block = (LLVMBasicBlockRef)p->value;
        LLVMPositionBuilderAtEnd(B, case_block);

        array body_tokens = (array)value_by_index(cases, idx++);
        sp_invoke((subprocedure)body_builder, (Au)body_tokens);

        // terminator check only: a->last_return is sticky from a return
        // nested inside an if within the body — the current block (the if's
        // merge) is then unterminated and MUST branch to switch.end, or the
        // function-end pass fills it with a default return
        if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B))) {
            LLVMBuildBr(B, switch_cat->block);
            has_merge = true;
        }
    }

    // default body
    if (def_block) {
        LLVMPositionBuilderAtEnd(B, default_block);
        sp_invoke((subprocedure)body_builder, (Au)def_block);
        if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B))) {
            LLVMBuildBr(B, switch_cat->block);
            has_merge = true;
        }
    }

    // merge
    LLVMPositionBuilderAtEnd(B, switch_cat->block);
    if (!has_merge)
        LLVMBuildUnreachable(B);
    pop_scope(a);
    return e_noop(a, null);
}

enode aether_e_switch(
        aether          a,
        enode           e_expr,        // switch expression tokens
        map             cases,       // map: array_of_tokens → array_of_tokens
        array           def_block,   // null or body array
        subprocedure    expr_builder,
        subprocedure    body_builder)
{
    emit_guard;
    // set debug location for switch
    debug_emit(a);

    LLVMValueRef entry = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    //LLVMBasicBlockRef entry = LLVMGetInsertBlock(B);

    // invoke expression for switch, and push switch cat
    enode   switch_val = e_expr; // sp_invoke((subprocedure)expr_builder, expr);
    catcher switch_cat = catcher(mod, a,
        block, LLVMAppendBasicBlockInContext(a->module_ctx, entry, "switch.end"));
    push_scope(a, (Au)switch_cat, 7);

    // allocate cats for each case, do NOT build the body yet
    // wrap in cat, store the catcher, not an enode
    map case_blocks = map(hsize, 16);
    pairs(cases, i)
        set(case_blocks, i->key, (Au)catcher(mod, a, team, case_blocks, block, LLVMAppendBasicBlockInContext(a->module_ctx, entry, "case")));

    // default block, and obtain insertion block for first case
    catcher def_cat = def_block ? catcher(mod, a, block, LLVMAppendBasicBlockInContext(a->module_ctx, entry, "default")) : null;
    LLVMBasicBlockRef cur = LLVMGetInsertBlock(B);

    pairs(case_blocks, i) {
        array   key_expr = (array)  i->key;
        catcher case_cat = (catcher)i->value;

        // position at current end & compare
        LLVMPositionBuilderAtEnd(B, cur);
        // enode aether_e_cmp(aether a, enode L, enode R)
        enode case_val = (enode)sp_invoke((subprocedure)expr_builder, (Au)key_expr);
        enode cmp = e_cmp(a, switch_val, case_val);
        LLVMValueRef cv = _llvalue((enode)cmp);
        LLVMValueRef eq = LLVMBuildICmp(B, LLVMIntEQ, cv,
            LLVMConstNull(LLVMTypeOf(cv)), "case.eq");

        // next block in chain
        LLVMBasicBlockRef next =
            (i->next)
                ? LLVMAppendBasicBlockInContext(a->module_ctx, entry, "case.next")
                : (def_cat ? def_cat->block : switch_cat->block);

        if (!a->last_return)
            LLVMBuildCondBr(B, eq, case_cat->block, next); // never emit a break when you have a return prior
        else {
            a->last_return = a->last_return;
        }
        cur = next;
    }

    // ---- CASE bodies ----
    int i = 0;
    pairs(case_blocks, p) {
        catcher case_cat = (catcher)p->value;

        LLVMPositionBuilderAtEnd(B, case_cat->block);
        array body_tokens = (array)value_by_index(cases, i++);
        sp_invoke((subprocedure)body_builder, (Au)body_tokens);

        // if the case didn’t terminate (break/return), jump to merge
        if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B)))
            LLVMBuildBr(B, switch_cat->block);
    }

    // ---- DEFAULT body ----
    if (def_cat) {
        LLVMPositionBuilderAtEnd(B, def_cat->block);
        sp_invoke((subprocedure)body_builder, (Au)def_block);
        LLVMBuildBr(B, switch_cat->block);
    }

    // ---- MERGE ----
    LLVMPositionBuilderAtEnd(B, switch_cat->block);
    pop_scope(a);
    return e_noop(a, null);
}

// the iterator requires abi compatibility with the types, and will not call conversion in the loop
// its important we don't unknowingly create performance liabilities
enode aether_e_for(aether a,
                   array init_exprs,
                   array cond_exprs,
                   array body_exprs,
                   array step_exprs,
                   subprocedure init_builder,
                   subprocedure cond_builder,
                   subprocedure body_builder,
                   subprocedure step_builder,
                   bool do_while,
                   enode in_expr,
                   evar val_var,
                   evar key_var,
                   bool reverse)
{
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, null);

    // set debug location for loop entry
    debug_emit(a);

    LLVMBasicBlockRef entry = LLVMGetInsertBlock(B);
    LLVMValueRef      fn    = LLVMGetBasicBlockParent(entry);
    LLVMBasicBlockRef cond  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "for.cond");
    LLVMBasicBlockRef body  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "for.body");
    LLVMBasicBlockRef step  = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "for.step");
    LLVMBasicBlockRef merge = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "for.end");

    catcher cat = catcher(mod, a, block, merge, continue_block, step);
    bool saved_cov = a->coverage;
    a->coverage = false;
    push_scope(a, (Au)cat, 8);
    a->coverage = saved_cov;

    // a plain Au walked by value and key is a map (parse_agi's result);
    // anything else comes back null and the loop is skipped
    if (in_expr && key_var && au_arg_type((Au)in_expr->autype) == typeid(Au)) {
        LLVMTypeRef  ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMTypeRef  io_ty  = LLVMFunctionType(ptr_ty,
            (LLVMTypeRef[]){ ptr_ty, ptr_ty }, 2, false);
        LLVMValueRef io     = LLVMGetNamedFunction(a->module_ref, "Au_instance_of");
        if (!io) io = LLVMAddFunction(a->module_ref, "Au_instance_of", io_ty);
        enode        v      = in_expr->loaded ? in_expr : enode_value(in_expr, false);
        LLVMValueRef got    = LLVMBuildCall2(B, io_ty, io, (LLVMValueRef[]){
            _llvalue((enode)v), _llvalue(e_typeid(a, etypeid(map))) }, 2, "as_map");
        in_expr = value(etypeid(map), got);
    }

    if (in_expr && (inherits(in_expr->autype, typeid(map)) || inherits(in_expr->autype, typeid(list)) || inherits(in_expr->autype, typeid(array)))) {
        debug_emit(a);
        {   // ---- null guard: skip loop if collection is null ----
            LLVMValueRef coll_ptr = _llvalue((enode)in_expr);
            LLVMValueRef is_null  = LLVMBuildICmp(B, LLVMIntEQ, coll_ptr,
                LLVMConstNull(LLVMTypeOf(coll_ptr)), "coll.null");
            LLVMBasicBlockRef not_null = LLVMAppendBasicBlockInContext(
                a->module_ctx, fn, "for.not_null");
            LLVMBuildCondBr(B, is_null, merge, not_null);
            LLVMPositionBuilderAtEnd(B, not_null);
        }
    }

    statements st = context_code(a);

    if (in_expr && (inherits(in_expr->autype, typeid(map)) || inherits(in_expr->autype, typeid(list)))) {
        // ---- map/list iteration via item linked list (first→next or last→prev).
        // both store elements as `item`s off the collective's first/last; map
        // items carry a key, list items only a value. ----
        bool  is_list   = inherits(in_expr->autype, typeid(list));
        etype item_type = etypeid(item);

        enode start_node = etype_access((etype)in_expr, string(reverse ? "last" : "first"));

        LLVMTypeRef  cursor_type = LLVMPointerType(_lltype_slot(item_type), 0);
        LLVMValueRef cursor      = entry_alloca(a, cursor_type, "cursor");
        LLVMValueRef start_val   = start_node->loaded ? _llvalue((enode)start_node) :
            LLVMBuildLoad2(B, cursor_type, _llvalue((enode)start_node), "start.val");
        LLVMBuildStore(B, start_val, cursor);
        LLVMBuildBr(B, cond);

        // ---- cond: cursor != null ----
        LLVMPositionBuilderAtEnd(B, cond);
        LLVMValueRef cur_val  = LLVMBuildLoad2(B, cursor_type, cursor, "cur");
        LLVMValueRef null_val = LLVMConstNull(cursor_type);
        LLVMValueRef cmp      = LLVMBuildICmp(B, LLVMIntNE, cur_val, null_val, "has_item");
        LLVMBuildCondBr(B, cmp, body, merge);

        // ---- body: extract key/value, bind, run user body ----
        LLVMPositionBuilderAtEnd(B, body);

        enode cur_enode = value(pointer(a, (Au)item_type->autype),
            LLVMBuildLoad2(B, cursor_type, cursor, "cur.body"));

        if (val_var) {
            enode val_node = etype_access((etype)cur_enode, string("value"));
            val_node = enode_value(val_node, false);
            enode val_cast = e_create(a, canonical(val_var), (Au)val_node, false);
            LLVMBuildStore(B, _llvalue((enode)val_cast), _llvalue((enode)val_var));
        }

        if (key_var) {
            validate(!is_list, "for-in over a list has no key (list items carry only a value)");
            enode key_node = etype_access((etype)cur_enode, string("key"));
            key_node = enode_value(key_node, false);
            enode key_cast = e_create(a, canonical(key_var), (Au)key_node, false);
            LLVMBuildStore(B, _llvalue((enode)key_cast), _llvalue((enode)key_var));
        }

        if (st && a->coverage) aether_emit_block_probe(a, st->probe_id);

        token saved_origin = a->statement_origin;
        sp_invoke((subprocedure)body_builder, (Au)body_exprs);
        a->statement_origin = saved_origin;
        LLVMBuildBr(B, step);

        // ---- step: cursor = cursor->next / cursor->prev ----
        LLVMPositionBuilderAtEnd(B, step);
        debug_emit(a);
        enode step_enode = value(pointer(a, (Au)item_type->autype),
            LLVMBuildLoad2(B, cursor_type, cursor, "cur.step"));
        enode adv_node = etype_access((etype)step_enode, string(reverse ? "prev" : "next"));
        LLVMValueRef adv_val = adv_node->loaded ? _llvalue((enode)adv_node) :
            LLVMBuildLoad2(B, cursor_type, _llvalue((enode)adv_node), "adv.val");
        LLVMBuildStore(B, adv_val, cursor);
        LLVMBuildBr(B, cond);

    } else if (in_expr && au_is_vector(in_expr->autype)) {

        // ---- vector: index loop over count/origin, packed by element ----
        Au_t elem_au = in_expr->autype->meta.a ? in_expr->autype->meta.a :
            (in_expr->meta_a ? (Au_t)in_expr->meta_a : typeid(Au));
        etype elem_t = u(etype, elem_au);
        if (!elem_t) elem_t = etype_prep(a, elem_au);
        bool  managed = elem_au->is_class && !elem_au->is_c;
        LLVMTypeRef  ptr_ty   = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMTypeRef  i32_type = LLVMInt32TypeInContext(a->module_ctx);
        // a null vector iterates zero times — guard before any field read
        LLVMValueRef obj9 = _llvalue((enode)in_expr);
        if (!in_expr->loaded) obj9 = LLVMBuildLoad2(B, ptr_ty, obj9, "vec_obj");
        LLVMValueRef      fn9  = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
        LLVMBasicBlockRef hdr9 = LLVMAppendBasicBlockInContext(a->module_ctx, fn9, "for.vec.hdr");
        LLVMBuildCondBr(B, LLVMBuildICmp(B, LLVMIntNE, obj9,
            LLVMConstPointerNull(ptr_ty), "vec.nn"), hdr9, merge);
        LLVMPositionBuilderAtEnd(B, hdr9);
        enode count_node  = etype_access((etype)in_expr, string("count"));
        enode origin_node = etype_access((etype)in_expr, string("origin"));
        LLVMTypeRef  slot_ty  = managed ? ptr_ty : lltype(elem_t);
        LLVMValueRef idx       = entry_alloca(a, i32_type, "for.idx");
        LLVMValueRef count_val = LLVMBuildLoad2(B, i32_type, _llvalue((enode)count_node), "count");
        if (reverse)
            LLVMBuildStore(B, LLVMBuildSub(B, count_val,
                LLVMConstInt(i32_type, 1, false), "idx.init"), idx);
        else
            LLVMBuildStore(B, LLVMConstInt(i32_type, 0, false), idx);
        LLVMBuildBr(B, cond);

        LLVMPositionBuilderAtEnd(B, cond);
        LLVMValueRef iv  = LLVMBuildLoad2(B, i32_type, idx, "idx");
        LLVMValueRef cmp = reverse
            ? LLVMBuildICmp(B, LLVMIntSGE, iv, LLVMConstInt(i32_type, 0, false), "idx.ge.0")
            : LLVMBuildICmp(B, LLVMIntSLT, iv, count_val, "idx.lt.count");
        LLVMBuildCondBr(B, cmp, body, merge);

        LLVMPositionBuilderAtEnd(B, body);
        if (st && a->coverage) aether_emit_block_probe(a, st->probe_id);
        LLVMValueRef ib = LLVMBuildLoad2(B, i32_type, idx, "idx.body");
        LLVMValueRef origin = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)origin_node), "origin");
        LLVMValueRef ep = LLVMBuildGEP2(B, slot_ty, origin, &ib, 1, "elem.ptr");
        if (val_var) {
            LLVMValueRef ev = LLVMBuildLoad2(B, slot_ty, ep, "elem");
            enode en = with_value(ev, enode(mod, a, autype, elem_au, loaded, true));
            enode vc = e_create(a, canonical(val_var), (Au)en, false);
            if (!vc->loaded && is_prim((Au)canonical(vc)->autype))
                vc = enode_value(vc, true);
            LLVMBuildStore(B, _llvalue((enode)vc), _llvalue((enode)val_var));
        }
        if (key_var) {
            LLVMValueRef ib64 = LLVMBuildSExt(B, ib, LLVMInt64TypeInContext(a->module_ctx), "idx.i64");
            enode idx_node = value(etypeid(i64), ib64);
            enode ic = e_create(a, canonical(key_var), (Au)idx_node, false);
            LLVMBuildStore(B, _llvalue((enode)ic), _llvalue((enode)key_var));
        }
        token saved_origin = a->statement_origin;
        sp_invoke((subprocedure)body_builder, (Au)body_exprs);
        a->statement_origin = saved_origin;
        LLVMBuildBr(B, step);

        LLVMPositionBuilderAtEnd(B, step);
        debug_emit(a);
        LLVMValueRef is2 = LLVMBuildLoad2(B, i32_type, idx, "idx.step");
        LLVMValueRef nx  = reverse
            ? LLVMBuildSub(B, is2, LLVMConstInt(i32_type, 1, false), "idx.dec")
            : LLVMBuildAdd(B, is2, LLVMConstInt(i32_type, 1, false), "idx.inc");
        LLVMBuildStore(B, nx, idx);
        LLVMBuildBr(B, cond);

    } else if (in_expr && inherits(in_expr->autype, typeid(array))) {

        // ---- array iteration via index ----
        enode count_node = etype_access((etype)in_expr, string("count"));
        enode origin     = etype_access((etype)in_expr, string("origin"));
        
        // alloca for index
        LLVMTypeRef  i32_type  = LLVMInt32TypeInContext(a->module_ctx);
        LLVMValueRef idx       = entry_alloca(a, i32_type, "for.idx");
        LLVMValueRef count_val = LLVMBuildLoad2(B, i32_type, _llvalue((enode)count_node), "count");
        if (reverse) {
            LLVMValueRef init_val = LLVMBuildSub(B, count_val, LLVMConstInt(i32_type, 1, false), "idx.init");
            LLVMBuildStore(B, init_val, idx);
        } else {
            LLVMBuildStore(B, LLVMConstInt(i32_type, 0, false), idx);
        }
        LLVMBuildBr(B, cond);

        // ---- cond ----
        LLVMPositionBuilderAtEnd(B, cond);
        LLVMValueRef idx_val = LLVMBuildLoad2(B, i32_type, idx, "idx");
        LLVMValueRef cmp     = reverse
            ? LLVMBuildICmp(B, LLVMIntSGE, idx_val, LLVMConstInt(i32_type, 0, false), "idx.ge.0")
            : LLVMBuildICmp(B, LLVMIntSLT, idx_val, count_val, "idx.lt.count");
        LLVMBuildCondBr(B, cmp, body, merge);

        // ---- body: extract element, bind, run user body ----
        LLVMPositionBuilderAtEnd(B, body);
        if (st && a->coverage) aether_emit_block_probe(a, st->probe_id);

        LLVMValueRef idx_body = LLVMBuildLoad2(B, i32_type, idx, "idx.body");
        
        // origin[idx] -> Au pointer
        LLVMTypeRef ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef elem_ptr = LLVMBuildGEP2(B, 
            ptr,
            LLVMBuildLoad2(B, ptr, _llvalue((enode)origin), "count"), &idx_body, 1, "elem.ptr");
        LLVMValueRef elem = LLVMBuildLoad2(B,
            ptr,
            elem_ptr, "elem");

        if (val_var) {
            enode val_node = value(etypeid(Au), elem);
            etype cv       = canonical(val_var);
            enode val_cast = e_create(a, cv, (Au)val_node, false);
            if (!val_cast->loaded && is_struct(cv) && !is_ptr(cv)) {
                LLVMValueRef sv = LLVMBuildLoad2(B, lltype(cv), _llvalue((enode)val_cast), "struct_elem");
                LLVMBuildStore(B, sv, _llvalue((enode)val_var));
            } else {
                LLVMBuildStore(B, _llvalue((enode)val_cast), _llvalue((enode)val_var));
            }
        }

        if (key_var) {
            validate(key_var->autype->src == typeid(i64) || key_var->autype->src == typeid(u64),
                "array index-key must be castable to num/i64/u64");

            LLVMValueRef idx_i64 = LLVMBuildSExt(B, idx_body, LLVMInt64TypeInContext(a->module_ctx), "idx.i64");
            enode idx_node = value(etypeid(i64), idx_i64);
            enode idx_cast = e_create(a, canonical(key_var), (Au)idx_node, false);
            LLVMBuildStore(B, _llvalue((enode)idx_cast), _llvalue((enode)key_var));
        }

        token saved_origin = a->statement_origin;
        sp_invoke((subprocedure)body_builder, (Au)body_exprs);
        a->statement_origin = saved_origin;
        LLVMBuildBr(B, step);

        // ---- step: idx += 1 / idx -= 1 ----
        LLVMPositionBuilderAtEnd(B, step);
        debug_emit(a);
        LLVMValueRef idx_step = LLVMBuildLoad2(B, i32_type, idx, "idx.step");
        LLVMValueRef idx_next = reverse
            ? LLVMBuildSub(B, idx_step, LLVMConstInt(i32_type, 1, false), "idx.dec")
            : LLVMBuildAdd(B, idx_step, LLVMConstInt(i32_type, 1, false), "idx.inc");
        LLVMBuildStore(B, idx_next, idx);
        LLVMBuildBr(B, cond);

    } else if (in_expr && inherits(in_expr->autype, typeid(micro))) {

        // ---- micro iteration: inlay struct with origin (Au_t*) + count (i32) ----
        enode count_node  = etype_access((etype)in_expr, string("count"));
        enode origin_node = etype_access((etype)in_expr, string("origin"));

        LLVMTypeRef  i32_type  = LLVMInt32TypeInContext(a->module_ctx);
        LLVMValueRef idx       = entry_alloca(a, i32_type, "micro.idx");
        LLVMValueRef count_val = LLVMBuildLoad2(B, i32_type, _llvalue((enode)count_node), "micro.count");
        if (reverse) {
            LLVMValueRef init_val = LLVMBuildSub(B, count_val, LLVMConstInt(i32_type, 1, false), "idx.init");
            LLVMBuildStore(B, init_val, idx);
        } else {
            LLVMBuildStore(B, LLVMConstInt(i32_type, 0, false), idx);
        }
        LLVMBuildBr(B, cond);

        // ---- cond ----
        LLVMPositionBuilderAtEnd(B, cond);
        LLVMValueRef idx_val = LLVMBuildLoad2(B, i32_type, idx, "micro.idx");
        LLVMValueRef cmp     = reverse
            ? LLVMBuildICmp(B, LLVMIntSGE, idx_val, LLVMConstInt(i32_type, 0, false), "idx.ge.0")
            : LLVMBuildICmp(B, LLVMIntSLT, idx_val, count_val, "idx.lt.count");
        LLVMBuildCondBr(B, cmp, body, merge);

        // ---- body: load origin[i] as Au_t ----
        LLVMPositionBuilderAtEnd(B, body);
        if (st && a->coverage) aether_emit_block_probe(a, st->probe_id);

        LLVMValueRef idx_body   = LLVMBuildLoad2(B, i32_type, idx, "micro.idx.body");
        LLVMTypeRef  ptr_type   = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef origin_ptr = LLVMBuildLoad2(B, ptr_type, _llvalue((enode)origin_node), "micro.origin");
        LLVMValueRef elem_ptr   = LLVMBuildGEP2(B, ptr_type, origin_ptr, &idx_body, 1, "micro.elem.ptr");
        LLVMValueRef elem       = LLVMBuildLoad2(B, ptr_type, elem_ptr, "micro.elem");

        if (val_var) {
            enode val_node = value(etypeid(Au), elem);
            etype cv       = canonical(val_var);
            enode val_cast = e_create(a, cv, (Au)val_node, false);
            if (!val_cast->loaded && is_struct(cv) && !is_ptr(cv)) {
                LLVMValueRef sv = LLVMBuildLoad2(B, lltype(cv), _llvalue((enode)val_cast), "micro.struct_elem");
                LLVMBuildStore(B, sv, _llvalue((enode)val_var));
            } else {
                LLVMBuildStore(B, _llvalue((enode)val_cast), _llvalue((enode)val_var));
            }
        }

        if (key_var) {
            validate(key_var->autype->src == typeid(i64) || key_var->autype->src == typeid(u64),
                "micro index-key must be i64/u64");
            LLVMValueRef idx_i64 = LLVMBuildSExt(B, idx_body, LLVMInt64TypeInContext(a->module_ctx), "idx.i64");
            enode idx_node = value(etypeid(i64), idx_i64);
            enode idx_cast = e_create(a, canonical(key_var), (Au)idx_node, false);
            LLVMBuildStore(B, _llvalue((enode)idx_cast), _llvalue((enode)key_var));
        }

        token saved_origin_micro = a->statement_origin;
        sp_invoke((subprocedure)body_builder, (Au)body_exprs);
        a->statement_origin = saved_origin_micro;
        LLVMBuildBr(B, step);

        // ---- step ----
        LLVMPositionBuilderAtEnd(B, step);
        debug_emit(a);
        LLVMValueRef idx_step_m = LLVMBuildLoad2(B, i32_type, idx, "micro.idx.step");
        LLVMValueRef idx_next_m = reverse
            ? LLVMBuildSub(B, idx_step_m, LLVMConstInt(i32_type, 1, false), "idx.dec")
            : LLVMBuildAdd(B, idx_step_m, LLVMConstInt(i32_type, 1, false), "idx.inc");
        LLVMBuildStore(B, idx_next_m, idx);
        LLVMBuildBr(B, cond);

    } else {
        // ---- standard for loop (existing code) ----
        if (len(init_exprs))
            sp_invoke((subprocedure)init_builder, (Au)init_exprs);

        if (do_while)
            LLVMBuildBr(B, body);
        else
            LLVMBuildBr(B, cond);

        // ---- cond ----
        LLVMPositionBuilderAtEnd(B, cond);
        enode cond_res = (enode)sp_invoke((subprocedure)cond_builder, (Au)cond_exprs);
        LLVMValueRef cond_val = _llvalue((enode)e_create(a, etypeid(bool), (Au)cond_res, false));
        LLVMBuildCondBr(B, cond_val, body, merge);

        // ---- body ----
        LLVMPositionBuilderAtEnd(B, body);
        if (st && a->coverage) aether_emit_block_probe(a, st->probe_id);
        token saved_origin = a->statement_origin;
        sp_invoke((subprocedure)body_builder, (Au)body_exprs);
        a->statement_origin = saved_origin;
        LLVMBuildBr(B, step);

        // ---- step ----
        LLVMPositionBuilderAtEnd(B, step);
        debug_emit(a);
        if (len(step_exprs))
            sp_invoke((subprocedure)step_builder, (Au)step_exprs);
        LLVMBuildBr(B, cond);
    }

    // ---- end ----
    LLVMPositionBuilderAtEnd(B, merge);
    pop_scope(a);
    return e_noop(a, null);
}

AU_EXPORT enode aether_e_noop(aether a, etype mdl) {
    enode op = enode(mod, a, loaded, false,
        autype, mdl ? mdl->autype : etypeid(none)->autype,
        meta_a, mdl ? mdl->meta_a : null,
        meta_b, mdl ? mdl->meta_b : null);
    return op;
}

enode aether_e_if_else(
    aether a,
    array conds,
    array exprs,
    subprocedure cond_builder,
    subprocedure expr_builder)
{
    emit_guard;
    // set debug location for if/else entry
    debug_emit(a);

    u32 ln_conds = (u32)len(conds);

    // if the parser stored a final `el` as an empty condition entry,
    // treat that as "final else" and do not compile it as a condition.
    bool conds_has_empty_tail = false;
    if (ln_conds > 0) {
        // in your case conds->origin[i] is itself an array (len == 0 for the final else)
        array last = (array)conds->origin[ln_conds - 1];
        if (last && len(last) == 0) {
            conds_has_empty_tail = true;
            ln_conds -= 1;
        }
    }

    bool has_final_else = (len(exprs) > ln_conds) || conds_has_empty_tail;

    verify(
        ln_conds == (u32)len(exprs) ||
        ln_conds + 1 == (u32)len(exprs),
        "mismatch between conditions and expressions");

    LLVMBasicBlockRef cur_block = LLVMGetInsertBlock(B);
    LLVMValueRef fn = LLVMGetBasicBlockParent(cur_block);
    LLVMBasicBlockRef merge = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "ifcont");

    for (u32 i = 0; i < ln_conds; i++) {

        LLVMBasicBlockRef then_block = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "then");
        LLVMBasicBlockRef else_block = null;

        bool is_last = (i + 1 == ln_conds);
        if (is_last) {
            else_block = has_final_else
                ? LLVMAppendBasicBlockInContext(a->module_ctx, fn, "else")
                : merge;
        } else {
            else_block = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "else");
        }

        // build condition in the current block
        enode cond_node = (enode)sp_invoke((subprocedure)cond_builder, conds->origin[i]);

        // coerce to bool and grab value
        enode cond_bool = e_create(a, etypeid(bool), (Au)cond_node, false);
        LLVMValueRef condition = _llvalue((enode)cond_bool);

        LLVMBuildCondBr(B, condition, then_block, else_block);

        // then
        LLVMPositionBuilderAtEnd(B, then_block);
        sp_invoke((subprocedure)expr_builder, exprs->origin[i]);

        LLVMBasicBlockRef end_then = LLVMGetInsertBlock(B);
        if (!LLVMGetBasicBlockTerminator(end_then)) {
            // use the if-condition's debug location for the merge branch,
            // not the last statement in the then-body
            debug_emit(a);
            LLVMBuildBr(B, merge);
        }

        // next condition (or final else)
        if (else_block != merge)
            LLVMPositionBuilderAtEnd(B, else_block);
        else
            LLVMPositionBuilderAtEnd(B, merge);
    }

    // final else body (exprs[ln_conds])
    if (has_final_else) {
        sp_invoke((subprocedure)expr_builder, exprs->origin[ln_conds]);

        LLVMBasicBlockRef end_else = LLVMGetInsertBlock(B);
        if (!LLVMGetBasicBlockTerminator(end_else)) {
            debug_emit(a);
            LLVMBuildBr(B, merge);
        }
    }

    LLVMPositionBuilderAtEnd(B, merge);
    // reset debug location to the if-statement itself so the merge block
    // does not inherit the last line of the then/else body — prevents
    // debugger from stopping on inner-block lines during fallthrough
    debug_emit(a);

    return with_value(null, enode(
        mod,    a,          // note: 'mod' must exist in your scope; otherwise replace with your module ref
        loaded, false,
        autype,     typeid(none)));
}

/*
enode aether_e_if_else(
    aether a,
    array conds,
    array exprs,
    subprocedure cond_builder,
    subprocedure expr_builder)
{
    emit_guard;
    int ln_conds = len(conds);
    bool has_else = len(exprs) > ln_conds;

    verify(
        ln_conds == len(exprs) - 1 ||
        ln_conds == len(exprs),
        "mismatch between conditions and expressions");

    LLVMBasicBlockRef block = LLVMGetInsertBlock(B);
    LLVMValueRef      fn    = LLVMGetBasicBlockParent(block);
    LLVMBasicBlockRef merge = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "ifcont");

    for (int i = 0; i < ln_conds; i++) {
        LLVMBasicBlockRef then_block = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "then");
        LLVMBasicBlockRef else_block;
        
        // Last condition with no else goes directly to merge
        bool is_last = (i == ln_conds - 1);
        if (is_last && !has_else)
            else_block = merge;
        else
            else_block = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "else");

        // Build condition
        array tokens_cond = (array)conds->origin[i];
        enode cond_node = (enode)sp_invoke((subprocedure)cond_builder, (Au)tokens_cond);
        LLVMValueRef condition = e_create(a, etypeid(bool), (Au)cond_node, false)->value;

        LLVMBuildCondBr(B, condition, then_block, else_block);

        // Then block
        LLVMPositionBuilderAtEnd(B, then_block);
        sp_invoke((subprocedure)expr_builder, exprs->origin[i]);

        if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B))) // would the insert b lock be different at this point from where we were before?
            LLVMBuildBr(B, merge);

        // Position for next iteration or else
        if (else_block != merge)
            LLVMPositionBuilderAtEnd(B, else_block);
    }

    // Else block
    if (has_else) {
        sp_invoke((subprocedure)expr_builder, exprs->origin[ln_conds]);
        if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B)))
            LLVMBuildBr(B, merge);
    }

    LLVMPositionBuilderAtEnd(B, merge);

    return enode(
        mod,    a,
        loaded, false,
        autype,     typeid(none),
        value,  null);
}
*/

enode aether_e_addr_of(aether a, enode expr, etype mdl) {
    fault("verify e_create usage e_create(a, (etype)expr, (Au)mdl, false);");
    return e_create(a, (etype)expr, (Au)mdl, false);
}

AU_EXPORT enode enode_load(enode e) {
    emit_guard;
    aether a = au_active(e->mod);
    LLVMTypeRef i8_ty = LLVMInt8TypeInContext(a->module_ctx);
    LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
    return with_value(LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)e), "instance_ptr"), enode(mod, a, autype, e->autype, loaded, true));
}

AU_EXPORT enode enode_shape(enode instance) {
    emit_guard;
    aether a = au_active(instance->mod);
    LLVMTypeRef i8_ty = LLVMInt8TypeInContext(a->module_ctx);
    LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
    
    // if instance is an alloca (unloaded), load the pointer first
    LLVMValueRef base = _llvalue((enode)instance);
    if (!instance->loaded) {
        base = LLVMBuildLoad2(B, ptr_ty, base, "instance_ptr");
    }
    
    i64 shape_offset = -(i64)sizeof(struct _Au) + (i64)sizeof(void*);
    LLVMValueRef offset = LLVMConstInt(
        LLVMInt64TypeInContext(a->module_ctx), shape_offset, true);
    LLVMValueRef shape_field = LLVMBuildGEP2(B,
        i8_ty, base, &offset, 1, "shape_ptr");
    LLVMValueRef shape = LLVMBuildLoad2(B, ptr_ty, shape_field, "shape");
    return with_value(shape, enode(mod, a, autype, typeid(shape), loaded, true));
}

enode aether_e_offset(aether a, enode n, Au offset, bool in_ref) { sequencer
    emit_guard;
    Au_t au = n->autype;
    // a vector indexes its packed elements through origin, typed by meta
    Au_t vdeep9 = au;
    while (vdeep9 && vdeep9->member_type == AU_MEMBER_VAR) vdeep9 = vdeep9->src;
    bool is_vec9 = vdeep9 && au_is_vector(vdeep9);
    Au_t velem9  = null;
    if (is_vec9) {
        velem9 = au->meta.a ? au->meta.a : (Au_t)n->meta_a;
        // through vars and aliases (alias names : vec string) to
        // the type that says what its elements are
        for (Au_t w = au->src; !velem9 && w && w != au; w = w->src) {
            velem9 = w->meta.a;
            if (w->src == w) break;
        }
        if (!velem9) velem9 = typeid(Au);
    }
    if (a->no_build) return e_noop(a, is_vec9 ? etype_prep(a, velem9) : (etype)evar_type((evar)n));

    enode  i = e_operand(a, offset, null);
    Au_t fx9 = fixed_array_of(au);
    {
        Au_t deep = n->autype;
        while (deep && deep->member_type == AU_MEMBER_VAR)
            deep = deep->src;
        verify(is_vec9 || fx9 || is_ptr(n) || n->autype->elements > 0 || n->autype->is_explicit_ref ||
            (deep && (deep->is_pointer || deep->is_explicit_ref || deep->elements > 0)),
            "offset requires pointer (is_explicit_ref=%d)", n->autype->is_explicit_ref);
    }

    LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMValueRef base = _llvalue((enode)n);
    enode vobj9 = null;
    if (is_vec9) {
        vobj9 = n->loaded ? n : enode_value(n, true);
        enode on9  = etype_access((etype)vobj9, string("origin"));
        base = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)on9), "origin");
    } else if (!n->loaded && !(n->autype->elements > 0) && !(fx9 && array_slot(base))) {
        // for ref params, n->value may be the raw parameter (already a pointer)
        // only skip load if the value is a function argument (not alloca or GEP)
        if (n->autype->is_explicit_ref && LLVMIsAArgument(base))
            ; // base is already the pointer value (function parameter)
        else
            base = LLVMBuildLoad2(B, ptr_ty, base, "base_ptr");
    }
    // resolve element type: walk through VAR->src, pointer->src, and array->src.
    // if the VAR is is_explicit_ref, the ref flag already accounts for one
    // level of indirection — don't strip the underlying pointer as well, or
    // `ref cstr[0]` would collapse from cstr down to i8.
    bool var_is_ref = au->member_type == AU_MEMBER_VAR && au->is_explicit_ref;
    Au_t elem_au = au;
    while (elem_au && elem_au->member_type == AU_MEMBER_VAR)
        elem_au = elem_au->src;
    if (fx9)
        elem_au = fx9->src;
    else {
        if (!var_is_ref && (elem_au->is_pointer || elem_au->is_explicit_ref))
            elem_au = elem_au->src;
        if (elem_au->elements > 0 && elem_au->src)
            elem_au = elem_au->src;
    }
    if (is_vec9) elem_au = velem9;
    verify(elem_au, "e_offset: no element type on %s", au->ident ? au->ident : "?");
    LLVMTypeRef elem_ty = lltype(u(etype, elem_au));
    
    // a nested subscript index (a[b[i]]) arrives as an unloaded GEP —
    // materialize the integer before using it as a GEP index
    if (!i->loaded && _llvalue((enode)i) &&
        LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)i))) == LLVMPointerTypeKind &&
        !is_struct(canonical(i)))
        i = enode_value(i, true);

    // widen the index to i64 before the GEP. a narrow integer index (e.g. a
    // u16 address like 0xFFFC) is otherwise used as an i16/i32 GEP index, which
    // LLVM SIGN-extends — so 0x8000 becomes -32768 and the access faults. zero-
    // extend unsigned index types, sign-extend signed ones.
    LLVMValueRef idx    = _llvalue((enode)i);
    LLVMTypeRef  idx_ty = LLVMTypeOf(idx);
    if (LLVMGetTypeKind(idx_ty) == LLVMIntegerTypeKind &&
        LLVMGetIntTypeWidth(idx_ty) < 64) {
        LLVMTypeRef i64t = LLVMInt64TypeInContext(a->module_ctx);
        idx = is_unsign(canonical(i))
            ? LLVMBuildZExt(B, idx, i64t, "idx.zext")
            : LLVMBuildSExt(B, idx, i64t, "idx.sext");
    }

    // debug builds check a vector index against its count
    if (is_vec9 && a->debug) {
        LLVMTypeRef  i64t   = LLVMInt64TypeInContext(a->module_ctx);
        LLVMValueRef idx64  = LLVMTypeOf(idx) == i64t ? idx :
            LLVMBuildSExt(B, idx, i64t, "idx.chk");
        enode        cn9    = etype_access((etype)vobj9, string("count"));
        LLVMValueRef cnt9   = LLVMBuildSExt(B, LLVMBuildLoad2(B,
            LLVMInt32TypeInContext(a->module_ctx), _llvalue((enode)cn9), "count"), i64t, "cnt64");
        LLVMValueRef ok9    = LLVMBuildICmp(B, LLVMIntULT, idx64, cnt9, "idx.ok");
        LLVMValueRef      fn9   = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
        LLVMBasicBlockRef bad9  = LLVMAppendBasicBlockInContext(a->module_ctx, fn9, "idx.bad");
        LLVMBasicBlockRef good9 = LLVMAppendBasicBlockInContext(a->module_ctx, fn9, "idx.good");
        LLVMBuildCondBr(B, ok9, good9, bad9);
        LLVMPositionBuilderAtEnd(B, bad9);
        efunc f_if = (efunc)u(efunc, find_member(typeid(vector), "vector_index_fault",
            AU_MEMBER_FUNC, 0, false));
        enode in9 = with_value(idx64, enode(mod, a, autype, typeid(i64), loaded, true));
        e_fn_call(a, f_if, a(vobj9, in9), false, false);
        LLVMBuildBr(B, good9);
        LLVMPositionBuilderAtEnd(B, good9);
    }

    char N[32];
    sprintf(N, "%i_offset", seq);
    LLVMValueRef ptr_offset = LLVMBuildGEP2(B,
        elem_ty, base, &idx, 1, N);


    Au_t arg_type = au_arg_type((Au)n);
    if (arg_type->is_pointer)
        arg_type = arg_type->src;

    Au_t result_au = is_vec9 ? velem9 : (n->autype->is_explicit_ref ? elem_au : arg_type);
    return with_value(ptr_offset, enode(mod, a, autype, result_au,
        loaded, false, is_explicit_ref, n->autype->is_explicit_ref || in_ref));
}

enode aether_e_load(aether a, enode mem, enode target) { sequencer
    emit_guard;
    a->is_const_op = false;
    etype  resolve   = (mem->autype->src && (mem->autype->src->is_schema || mem->autype->src == typeid(Au_t)))
        ? (etype)mem : resolve(mem);
    if (a->no_build) {
        enode n = e_noop(a, resolve);
        // a no_build load of a ref member must keep ref-ness so DECL
        // inference (`dst: t.floats`) borrows a ref, not a scalar
        if (mem->autype->is_explicit_ref || mem->is_explicit_ref)
            n->is_explicit_ref = true;
        return n;
    }

    LLVMValueRef ptr = _llvalue((enode)mem);
    verify(is_ptr(mem) || !mem->loaded, "expected pointer to load from, given %o", mem);
    
    string id = f(string, "eload_%i", seq);
    // if the variable holds a pointer (new, alloc, ref), load as ptr, not element type
    Au_t mem_au = au_arg_type((Au)mem);
    if (mem_au->is_pointer || mem->autype->is_explicit_ref) {
        LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMValueRef loaded = LLVMBuildLoad2(B, ptr_ty, _llvalue((enode)mem), id->chars);
        enode r = with_value(loaded, enode(mod, a, loaded, true, autype, mem_au, is_any, mem->is_any,
            meta_a, mem->meta_a ? mem->meta_a : (Au)mem->autype->meta.a,
            meta_b, mem->meta_b ? mem->meta_b : mem->autype->meta.b,
            is_explicit_ref, mem->autype->is_explicit_ref || mem->is_explicit_ref));
        return r;
    }

    LLVMTypeRef load_ty = (mem_au->is_class) ?
        LLVMPointerTypeInContext(a->module_ctx, 0) : lltype(resolve);
    LLVMValueRef loaded = LLVMBuildLoad2(
        B, load_ty, _llvalue((enode)mem), id->chars);
    // a loaded value keeps the slot's meta (vec T stays a vector of T)
    enode r = with_value(loaded, enode(mod, a, loaded, true, autype, resolve->autype, is_any, mem->is_any,
        meta_a, mem->meta_a ? mem->meta_a : (Au)mem->autype->meta.a,
        meta_b, mem->meta_b ? mem->meta_b : mem->autype->meta.b));
    return r;
}

/// general signed/unsigned/1-64bit and float/double conversion
/// should NOT be loading, should absolutely be calling model_convertible -- why is it not?
enode aether_e_primitive_convert(aether a, enode expr, etype rtype) { sequencer
    emit_guard;
    if (!rtype) return expr;

    a->is_const_op &= expr->autype == rtype->autype; // we may allow from-bit-width <= to-bit-width
    if (a->no_build) return e_noop(a, rtype);

    //expr = e_load(a, expr, null); // i think we want to place this somewhere else for better structural use

    // unloaded prim GEP (array subscript `f32[ d[i] ]`) — load the element
    if (!expr->loaded && _llvalue((enode)expr) &&
        LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)expr))) == LLVMPointerTypeKind) {
        Au_t eau = au_arg_type((Au)expr);
        if (eau && eau->is_primitive && !eau->is_pointer)
            expr = e_load(a, expr, null);
    }

    etype F = canonical(expr);
    etype T = canonical(rtype);

    // unichar literal → string: synthesize const_string at compile time from
    // the known codepoint. avoids the Au_cast_string runtime path. also fires
    // for any target with a string ctr ('8' → Radius): synthesize the string
    // and construct the target from it.
    if (expr->literal && isa(expr->literal) == typeid(unichar) &&
        (T->autype == typeid(string) || T->autype == typeid(cstr) || T->autype == typeid(symbol))) {
        extern string unicode_char(i32);
        i32 ch = *(i32*)expr->literal;
        string s = unicode_char(ch);
        Au s_lit = (Au)const_string(chars, (cstr)s->chars);
        return e_operand(a, s_lit, rtype);
    }
    if (expr->literal && isa(expr->literal) == typeid(unichar) &&
        (constructs_with(T->autype, typeid(string)) ||
         constructs_with(T->autype, typeid(cstr))   ||
         constructs_with(T->autype, typeid(symbol)))) {
        extern string unicode_char(i32);
        i32 ch = *(i32*)expr->literal;
        string s = unicode_char(ch);
        Au s_lit = (Au)const_string(chars, (cstr)s->chars);
        enode s_node = e_operand(a, s_lit, etypeid(string));
        return (enode)e_create(a, rtype, (Au)s_node, false);
    }

    //
    if (is_prim(F->autype) && T->autype == typeid(string)) {
        // isa(ptr) reads ((struct _Au*)ptr - 1)->type; typesize = sizeof(struct _Au)
        u64 au_header_size = typeid(Au)->typesize;
        u64 prim_size      = F->autype->abi_size / 8;
        u64 total_size     = au_header_size + prim_size;

        LLVMTypeRef  i8_ty  = LLVMInt8TypeInContext(a->module_ctx);
        LLVMTypeRef  i64_ty = LLVMInt64TypeInContext(a->module_ctx);
        LLVMTypeRef  byte_array  = LLVMArrayType(i8_ty, total_size);
        LLVMValueRef temp_alloca = entry_alloca(a, byte_array, "au_prim_temp");

        // zero the whole allocation
        LLVMValueRef zero   = LLVMConstInt(i8_ty, 0, 0);
        LLVMValueRef sz_val = LLVMConstInt(i64_ty, total_size, 0);
        LLVMBuildMemSet(B, temp_alloca, zero, sz_val, 1);

        // type pointer at byte 0 — isa() reads (struct _Au*)data_ptr - 1, which lands here
        enode type_val = e_typeid(a, F);
        LLVMBuildStore(B, _llvalue((enode)type_val), temp_alloca);

        // data_ptr = alloca + sizeof(struct _Au)
        LLVMValueRef hdr_off  = LLVMConstInt(i64_ty, au_header_size, 0);
        LLVMValueRef data_ptr = LLVMBuildGEP2(B, i8_ty, temp_alloca, &hdr_off, 1, "data_ptr");

        // store primitive value at data_ptr
        LLVMBuildStore(B, _llvalue((enode)expr), data_ptr);

        // Au_cast_string receives the data pointer; isa() finds type at data_ptr - sizeof(struct _Au)
        Au_t fn_cast = find_member(typeid(Au), "cast_string", AU_MEMBER_CAST, 0, false);
        verify(u(efunc, fn_cast), "Au_cast_string not found");

        enode au_arg = with_value(data_ptr, enode(mod, a, loaded, false, autype, typeid(Au)));
        return e_fn_call(a, u(efunc, fn_cast), a(au_arg), false, true);
    }
    
    LLVMValueRef V = _llvalue((enode)expr);

    if (F == T) return expr;  // no cast needed

    // LLVM type kinds
    LLVMTypeKind F_kind = LLVMGetTypeKind(lltype(F));
    LLVMTypeKind T_kind = LLVMGetTypeKind(lltype(T));

    // integer conversion
    if (F_kind == LLVMIntegerTypeKind &&  T_kind == LLVMIntegerTypeKind) {
        u32 F_bits = LLVMGetIntTypeWidth(lltype(F)), T_bits = LLVMGetIntTypeWidth(lltype(T));
        if (F_bits < T_bits) {
            bool is_s = is_sign(F);
            V = is_s ? LLVMBuildSExt(B, V, lltype(T), "sext")
                     : LLVMBuildZExt(B, V, lltype(T), "zext");
        } else if (F_bits > T_bits) {
            if (T_bits == 1)
                V = LLVMBuildICmp(B, LLVMIntNE, V,
                    LLVMConstInt(LLVMIntTypeInContext(a->module_ctx, F_bits), 0, false), "to_bool");
            else
                V = LLVMBuildTrunc(B, V, lltype(T), "trunc");
        }
        else if (is_sign(F) != is_sign(T))
            V = LLVMBuildIntCast2(B, V, lltype(T), is_sign(T), "int-cast");
        else
            V = _llvalue((enode)expr);
    }

    // int to real
    else if (F_kind == LLVMIntegerTypeKind && is_fp_type(lltype(T)))
        V = is_sign(F) ? LLVMBuildSIToFP(B, V, lltype(T), "sitofp")
                         : LLVMBuildUIToFP(B, V, lltype(T), "uitofp");

    // real to int
    else if (is_fp_type(lltype(F)) && T_kind == LLVMIntegerTypeKind)
        V = is_sign(T) ? LLVMBuildFPToSI(B, V, lltype(T), "fptosi")
                         : LLVMBuildFPToUI(B, V, lltype(T), "fptoui");

    // real conversion: bf16/half are 16 bits, float 32, double 64
    else if (is_fp_type(lltype(F)) && is_fp_type(lltype(T)))
        V = F->autype->typesize > T->autype->typesize ?
            LLVMBuildFPTrunc(B, V, lltype(T), "fptrunc") :
            LLVMBuildFPExt  (B, V, lltype(T), "fpext");

    // ptr conversion
    else if (is_ptr(F) && is_ptr(T))
        V = LLVMBuildPointerCast(B, V, lltype(T), "ptr_cast");

    // ptr to int
    else if (is_ptr(F) && is_integral(T))
        V = LLVMBuildPtrToInt(B, V, lltype(T), "ptr_to_int");

    // int to ptr
    else if (is_integral(F) && is_ptr(T))
        V = LLVMBuildIntToPtr(B, V, lltype(T), "int_to_ptr");

    // bitcast for same-size types
    else if (F_kind == T_kind)
        V = LLVMBuildBitCast(B, V, lltype(T), "bitcast2");

    else if (F_kind == LLVMVoidTypeKind)
        V = LLVMConstNull(lltype(T));
    else {
        // cast primitives to pointers of temporary; this works for target values however may be a bit lieniant for other cases
        bool make_temp = is_prim(F->autype) && is_ptr(T) && resolve(T) == F;
        if (make_temp) {
            V = entry_alloca(a, lltype(F), "prim_addr");
            LLVMBuildStore(B, _llvalue((enode)expr), V);
        }
        verify(make_temp, "unsupported cast");
    }

    enode res = value(T, V);
    res->literal = hold(expr->literal);
    return res;
}

AU_EXPORT void aether_push_tokens(aether a, tokens t, num cursor) {
    //struct silver_f* table = isa(a);
    tokens_data state = tokens_data(tokens_list, (array)a->tokens, cursor, a->cursor,
        saved_origin, a->statement_origin);
    push(a->stack, (Au)state);

    if (t != a->tokens) {
        drop(a->tokens);
        a->tokens = hold(t);
    }
    a->cursor = cursor;
    a->stack_test++;
}

AU_EXPORT void aether_pop_tokens(aether a, bool transfer) {
    int len = a->stack->count;
    assert(len, "expected stack");
    tokens_data state = (tokens_data)last_element(a->stack);
    a->stack_test--;

    if (!transfer) {
        a->cursor = state->cursor;
        a->statement_origin = state->saved_origin;
        if (state->tokens_list != a->tokens) {
            drop(a->tokens);
            a->tokens = (tokens)hold(state->tokens_list);
        }
    } else {
        a->statement_origin = state->saved_origin;
        if (state->tokens_list != a->tokens) {
            a->cursor += state->cursor;
            drop(state->tokens_list);  // we're keeping a->tokens, so release the saved one
        }
    }
    pop(a->stack);
}

define_class(tokens_data, Au)

AU_EXPORT void aether_push_current(aether a) {
    push_tokens(a, a->tokens, a->cursor);
}

static etype etype_deref(aether a, Au_t au) {
    return au->src ? u(etype, au->src) : null;
}

AU_EXPORT etype get_type_t_ptr(etype t);

AU_EXPORT void aether_create_type_members(aether a, Au_t ctx) {
    // we must do this after building records / enums (in silver)
    members(ctx, mem) {
        if (mem->member_type == AU_MEMBER_VAR)
            mem = mem->src;
        if (mem == typeid(Au_t)) continue;
        etype e = u(etype, mem);
        if (mem->ident && is_au_type(mem) && e && !e->type_id && !mem->is_system && !mem->is_schema) {
            if (!e->autype->ident) continue;
            // a record whose body waits: its table needs the methods
            if (is_rec(e) && e->body && !e->user_built) continue;
            get_type_t_ptr(e);
            implement_type_id(e);
        }
    }
}

/// materialize Au_t to its etype/efunc/evar, creating and registering if needed
AU_EXPORT etype aether_e_materialize(aether a, Au_t m) {
    if (!m) return null;
    etype existing = u(etype, m);
    if (existing) return existing;

    int mt = m->member_type;
    if (mt == AU_MEMBER_ENUMV)
        return null; // enum values handled by their parent enum

    if (is_func((Au)m) || is_func_ptr((Au)m))
        return (etype)efunc(mod, a, loaded, true, autype, m);

    if (mt == AU_MEMBER_VAR) {
        enode n = enode(mod, a, loaded, false, autype, m);
        etype_register(a, (Au)m, (Au)hold(n), false);
        return (etype)n;
    }

    etype t = etype(mod, a, autype, m);
    return t;
}

AU_EXPORT etype rlookup(aether a, string name) {
    Au_t au = lexical(a->lexical, cstring(name));
    return etype_prep(a, au);
}

AU_EXPORT array etype_class_list(etype t) {
    aether a = au_active(t->mod);
    array res = array(alloc, 32, assorted, true);
    Au_t src = t->autype;
    while (src) {
        etype_create(a, src);
        verify(u(etype, src), "etype (user) not set for %s", src->ident);
        push(res, (Au)u(etype, src));
        if (src->context == src)
            break;
        src = src->context;
    }
    return reverse(res);
}

static void set_global_construct(aether a, efunc fn) {
    emit_guard;
    LLVMModuleRef mod = a->module_ref;

    LLVMValueRef ctor_func = _llvalue((enode)fn);  // LLVM function
    LLVMTypeRef  int32_t   = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef  i8ptr_t   = LLVMPointerTypeInContext(a->module_ctx, 0);

    // Priority: 65535 is lowest priority (runs last); you can choose another.
    LLVMValueRef priority = LLVMConstInt(int32_t, 65535, false);
    LLVMValueRef null_ptr = LLVMConstNull(i8ptr_t);

    // Construct struct { i32 priority, void()* fn, i8* data }
    LLVMTypeRef ctor_type = LLVMStructTypeInContext(a->module_ctx,
        (LLVMTypeRef[]){
            int32_t,
            LLVMPointerTypeInContext(a->module_ctx, 0),
            i8ptr_t
        },
        3, false
    );

    LLVMValueRef ctor_entry = LLVMConstStructInContext(a->module_ctx,
        (LLVMValueRef[]){
            priority,
            ctor_func,
            null_ptr
        },
        3, false
    );

    // Create array [1 x { i32, fn, i8* }]
    LLVMTypeRef array_type = LLVMArrayType(ctor_type, 1);
    LLVMValueRef array = LLVMConstArray(ctor_type, &ctor_entry, 1);

    // Create or fetch global named llvm.global_ctors
    LLVMValueRef global = LLVMGetNamedGlobal(mod, "llvm.global_ctors");
    if (!global) {
        global = LLVMAddGlobal(mod, array_type, "llvm.global_ctors");
    }

    LLVMSetInitializer(global, array);
    LLVMSetLinkage(global, LLVMAppendingLinkage);
    LLVMSetGlobalConstant(global, false);
}

static void emit_expect_exit(aether a);
static void emit_export_exit(aether a);
static void emit_export_funcs(aether a, Au_t module_base, efunc f);
static void emit_expect_tests(aether a, Au_t module_base, efunc f);

// a library's ctor runs before the rest of its .so's ctors;
// its tests run from <module>_late, linked last (silver.c)
static LLVMValueRef expect_failed_global(aether a);
static array expect_tests(Au_t module_base);

// a library has no report: any failed test exits 1 here
static void emit_expect_failures(aether a, Au_t module_base) {
    emit_guard;
    if (a->strip_expect || !len(expect_tests(module_base))) return;
    int total = 0;
    each(expect_tests(module_base), Au_t, mem) total++;
    LLVMTypeRef  i32_t = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef  i8p_t = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMValueRef nfail = LLVMBuildLoad2(B, i32_t, expect_failed_global(a), "expect_failed");
    LLVMValueRef anyf  = LLVMBuildICmp(B, LLVMIntNE, nfail, LLVMConstInt(i32_t, 0, 0), "");
    LLVMValueRef fnv   = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    LLVMBasicBlockRef bb_bad = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.bad");
    LLVMBasicBlockRef bb_ok  = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.ok");
    LLVMBuildCondBr(B, anyf, bb_bad, bb_ok);
    LLVMPositionBuilderAtEnd(B, bb_bad);
    char buf[256];
    snprintf(buf, sizeof(buf), "[%s] expect: %%d of %d failed\n", module_base->ident, total);
    LLVMTypeRef  pf_ty = LLVMFunctionType(i32_t, &i8p_t, 1, 1);
    LLVMValueRef pf_fn = LLVMGetNamedFunction(a->module_ref, "printf");
    if (!pf_fn) pf_fn = LLVMAddFunction(a->module_ref, "printf", pf_ty);
    LLVMValueRef pargs[] = { LLVMBuildGlobalStringPtr(B, buf, ""), nfail };
    LLVMBuildCall2(B, pf_ty, pf_fn, pargs, 2, "");
    LLVMTypeRef  ff_ty = LLVMFunctionType(i32_t, &i8p_t, 1, 0);
    LLVMValueRef ff_fn = LLVMGetNamedFunction(a->module_ref, "fflush");
    if (!ff_fn) ff_fn = LLVMAddFunction(a->module_ref, "fflush", ff_ty);
    LLVMValueRef nullp = LLVMConstNull(i8p_t);
    LLVMBuildCall2(B, ff_ty, ff_fn, &nullp, 1, "");
    LLVMTypeRef  ex_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx), &i32_t, 1, 0);
    LLVMValueRef ex_fn = LLVMGetNamedFunction(a->module_ref, "exit");
    if (!ex_fn) ex_fn = LLVMAddFunction(a->module_ref, "exit", ex_ty);
    LLVMValueRef one = LLVMConstInt(i32_t, 1, 0);
    LLVMBuildCall2(B, ex_ty, ex_fn, &one, 1, "");
    LLVMBuildUnreachable(B);
    LLVMPositionBuilderAtEnd(B, bb_ok);
}

static void emit_library_late(aether a, Au_t module_base) {
    string name = f(string, "%o_late", symbol_name((Au)module_identity(a)));
    Au_t  au_late = def_member(a->autype, name->chars, typeid(none), AU_MEMBER_FUNC, 0);
    efunc late    = efunc(mod, a, autype, au_late,
        loaded, true, used, true, has_code, true);
    etype_implement((etype)late, false);
    LLVMSetValueName2(_llvalue((enode)late), name->chars, len(name));
    LLVMSetLinkage  (_llvalue((enode)late), LLVMExternalLinkage);
    LLVMSetVisibility(_llvalue((enode)late), LLVMDefaultVisibility);
#ifdef _WIN32
    LLVMSetDLLStorageClass(_llvalue((enode)late), LLVMDLLExportStorageClass);
#endif
    a->late_symbol = hold(name);
    // held open: re-entering would move the builder to entry
    push_scope(a, (Au)late, 13);
    emit_expect_tests(a, module_base, late);
    emit_expect_failures(a, module_base);
    emit_export_funcs(a, module_base, late);
    if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B)))
        LLVMBuildRetVoid(B);
    pop_scope(a);
}

static void build_entrypoint(aether a, efunc module_init_fn) {
    emit_guard;
    if (a->internal_module) {
        a->is_library = true;
        return;
    }
    Au_t module_base = a->autype;

    // check for live_app subclass — builds as .so with exported frame/destroy
    etype live_spec = etypeid(live_app);
    if (live_spec && is_class(live_spec)) {
        etype live_class  = null;
        etype app_element = null;
        members(module_base, mem) {
            if (is_class(mem)) {
                etype cls = u(etype, mem);
                if (inherits(cls->autype, live_spec->autype) && !mem->is_abstract) {
                    verify(!live_class, "found multiple live_app classes");
                    live_class = cls;
                } else if (mem->is_app && !mem->is_abstract) {
                    verify(!app_element, "found multiple app element classes");
                    app_element = cls;
                }
            }
        }
        if (app_element) {
            verify(!live_class, "module defines both a live_app class and an app element");
            live_class = etype_prep(a, app_element->autype->meta.a);
            verify(live_class && is_class(live_class), "app element meta is not a class");
        }
        if (live_class) {
            a->is_library = true;
            a->is_live    = true;
            emit_expect_tests(a, module_base, module_init_fn);
            emit_export_funcs(a, module_base, module_init_fn);

            LLVMTypeRef ptr_ty  = LLVMPointerTypeInContext(a->module_ctx, 0);
            LLVMTypeRef void_ty = LLVMVoidTypeInContext(a->module_ctx);
            LLVMTypeRef i1_ty   = LLVMInt1TypeInContext(a->module_ctx);
            LLVMTypeRef i32_ty  = LLVMInt32TypeInContext(a->module_ctx);
            LLVMTypeRef i64_ty  = LLVMInt64TypeInContext(a->module_ctx);
            LLVMTypeRef fn0_ty  = LLVMFunctionType(void_ty, NULL, 0, false);
            LLVMTypeRef fn0i_ty = LLVMFunctionType(i32_ty,  NULL, 0, false);

            // module-level global holds instance across frame/destroy calls
            LLVMValueRef inst_g = LLVMAddGlobal(a->module_ref, ptr_ty, "live_app_g");
            LLVMSetInitializer(inst_g, LLVMConstNull(ptr_ty));
            LLVMSetLinkage(inst_g, LLVMInternalLinkage);

            // find virtual method Au_t for vtable dispatch
            Au_t fn_run     = find_member(live_spec->autype, "run",     AU_MEMBER_FUNC, 0, false);
            Au_t fn_frame   = find_member(live_spec->autype, "frame",   AU_MEMBER_FUNC, 0, false);
            Au_t fn_destroy = find_member(live_spec->autype, "destroy", AU_MEMBER_FUNC, 0, false);

            // --- silver_live_init(): module_init + create instance + run ---
            // NOT a global constructor — host calls it explicitly after dlopen so that
            // dependency .so refcounts are bumped before the old handle is dlclose'd.
            Au_t au_ctor = def_member(a->autype, "silver_live_init", typeid(none), AU_MEMBER_FUNC, 0);
            efunc ctor_fn = efunc(mod, a, autype, au_ctor,
                loaded, true, used, true, has_code, true);
            etype_implement((etype)ctor_fn, false);
            // give the LLVM function the exported name silver_live_init
            LLVMSetValueName2(_llvalue((enode)ctor_fn), "silver_live_init", strlen("silver_live_init"));
            LLVMSetLinkage  (_llvalue((enode)ctor_fn), LLVMExternalLinkage);
            LLVMSetVisibility(_llvalue((enode)ctor_fn), LLVMDefaultVisibility);
            push_scope(a, (Au)ctor_fn, 11);
            e_fn_call(a, module_init_fn, null, false, false);
            emit_expect_exit(a);
            emit_export_exit(a);

            bool saved = a->skip_context_resolve;
            a->skip_context_resolve = true;
            enode inst;
            if (app_element) {
                // app element: create it, apply argv to its schema (the element IS
                // the CLI surface), then construct the meta delegate with the element
                // given as root. props apply before init, so the delegate's init
                // performs the mount — no run call.
                // no_pool: nothing owns this element -- the delegate takes it
                // as a prop and the tree only borrows it, so at refs==0 the
                // frame loop's auto_free would free it outright
                // --as <Class>: a subclass of the app element in this
                // module (a view of the app) is made in its place
                array subs = array(alloc, 8);
                members(module_base, sm) {
                    if (!is_class(sm) || sm->is_abstract) continue;
                    if (sm == app_element->autype) continue;
                    if (!inherits(sm, app_element->autype)) continue;
                    push(subs, (Au)sm);
                }
                enode root;
                if (len(subs) == 0) {
                    root = e_create(a, app_element, null, true);
                } else {
                    LLVMValueRef slot = entry_alloca(a, ptr_ty, "app-root");
                    LLVMValueRef fn_  = LLVMGetBasicBlockParent(
                        LLVMGetInsertBlock(B));
                    LLVMTypeRef  as_ty = LLVMFunctionType(
                        LLVMInt1TypeInContext(a->module_ctx),
                        (LLVMTypeRef[]){ ptr_ty }, 1, false);
                    LLVMValueRef as_fn = LLVMGetNamedFunction(
                        a->module_ref, "au_app_as");
                    if (!as_fn) as_fn = LLVMAddFunction(
                        a->module_ref, "au_app_as", as_ty);
                    LLVMBasicBlockRef done_bb = LLVMAppendBasicBlockInContext(
                        a->module_ctx, fn_, "app-made");
                    each(subs, Au_t, sm) {
                        LLVMValueRef nm = LLVMBuildGlobalStringPtr(B,
                            sm->ident, "app-as");
                        LLVMValueRef is = LLVMBuildCall2(B, as_ty, as_fn,
                            (LLVMValueRef[]){ nm }, 1, "");
                        LLVMBasicBlockRef yes = LLVMAppendBasicBlockInContext(
                            a->module_ctx, fn_, "app-as-yes");
                        LLVMBasicBlockRef no = LLVMAppendBasicBlockInContext(
                            a->module_ctx, fn_, "app-as-no");
                        LLVMBuildCondBr(B, is, yes, no);
                        LLVMPositionBuilderAtEnd(B, yes);
                        enode sr = e_create(a, u(etype, sm), null, true);
                        LLVMBuildStore(B, _llvalue(sr), slot);
                        LLVMBuildBr(B, done_bb);
                        LLVMPositionBuilderAtEnd(B, no);
                    }
                    enode dr = e_create(a, app_element, null, true);
                    LLVMBuildStore(B, _llvalue(dr), slot);
                    LLVMBuildBr(B, done_bb);
                    LLVMPositionBuilderAtEnd(B, done_bb);
                    root = value(app_element,
                        LLVMBuildLoad2(B, ptr_ty, slot, "app-root"));
                }
                root->is_any = true;
                {
                    LLVMTypeRef  aa_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx),
                        (LLVMTypeRef[]){ ptr_ty }, 1, false);
                    LLVMValueRef aa_fn = LLVMGetNamedFunction(a->module_ref, "au_apply_args");
                    if (!aa_fn) aa_fn = LLVMAddFunction(a->module_ref, "au_apply_args", aa_ty);
                    LLVMBuildCall2(B, aa_ty, aa_fn, (LLVMValueRef[]){ _llvalue((enode)root) }, 1, "");
                }
                Au_t m_root = find_member(live_class->autype, "root", AU_MEMBER_VAR, 0, true);
                verify(m_root, "%s (app meta) has no 'root' member to receive the element",
                    live_class->autype->ident);
                map props = map(hsize, 8);
                set(props, (Au)string("root"), (Au)root);
                inst = e_create(a, live_class, (Au)props, false);
            } else
                inst = e_create(a, live_class, null, false);
            a->skip_context_resolve = saved;
            inst->is_any = true;
            LLVMBuildStore(B, _llvalue((enode)inst), inst_g);
            // the module global owns the instance; live_destroy drops it
            efunc fn_hold = (efunc)u(efunc,
                find_member(etypeid(Au)->autype, "hold", AU_MEMBER_FUNC, 0, true));
            e_fn_call(a, fn_hold, a(inst), false, false);

            if (!app_element) {
                // parse the process argv (stashed by silver-host via au_main_args) into the
                // instance, so the app receives its own command-line flags via its schema.
                {
                    LLVMTypeRef  aa_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx),
                        (LLVMTypeRef[]){ ptr_ty }, 1, false);
                    LLVMValueRef aa_fn = LLVMGetNamedFunction(a->module_ref, "au_apply_args");
                    if (!aa_fn) aa_fn = LLVMAddFunction(a->module_ref, "au_apply_args", aa_ty);
                    LLVMBuildCall2(B, aa_ty, aa_fn, (LLVMValueRef[]){ _llvalue((enode)inst) }, 1, "");
                }

                if (fn_run) e_fn_call(a, (efunc)u(efunc, fn_run), a(inst), false, false);
            }

            if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(B)))
                LLVMBuildRetVoid(B);
            pop_scope(a);
            // NOT calling set_global_construct — host drives the init sequence


            // --- silver_live_frame() -> int (1=running, 0=done) ---
            // unique names avoid conflict with live_app method stubs in libAu.so
            LLVMValueRef frame_fn = LLVMAddFunction(a->module_ref, "silver_live_frame", fn0i_ty);
            LLVMSetLinkage(frame_fn, LLVMExternalLinkage);
#ifdef _WIN32
            // the host reaches this by dlsym, so it must be exported
            LLVMSetDLLStorageClass(frame_fn, LLVMDLLExportStorageClass);
#endif
            LLVMBasicBlockRef frame_bb = LLVMAppendBasicBlockInContext(a->module_ctx, frame_fn, "fentry");
            LLVMPositionBuilderAtEnd(B, frame_bb);
            LLVMValueRef running = LLVMConstInt(i32_ty, 1, 0);
            if (fn_frame) {
                LLVMValueRef _inst = LLVMBuildLoad2(B, ptr_ty, inst_g, "inst");
                LLVMValueRef _hdr  = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), _inst,
                    (LLVMValueRef[]){LLVMConstInt(i64_ty, -(i64)sizeof(struct _Au), true)}, 1, "hdr");
                LLVMValueRef _tp   = LLVMBuildLoad2(B, ptr_ty, _hdr, "tp");
                LLVMValueRef _ftb  = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), _tp,
                    (LLVMValueRef[]){LLVMConstInt(i64_ty, offsetof(struct _Au_f, ft), false)}, 1, "ftb");
                LLVMValueRef _fpa  = LLVMBuildGEP2(B, ptr_ty, _ftb,
                    (LLVMValueRef[]){LLVMConstInt(i32_ty, fn_frame->member_index, false)}, 1, "fpa");
                LLVMValueRef _fp   = LLVMBuildLoad2(B, ptr_ty, _fpa, "fp");
                LLVMTypeRef  _fty  = LLVMFunctionType(i1_ty, (LLVMTypeRef[]){ptr_ty}, 1, false);
                LLVMValueRef _r    = LLVMBuildCall2(B, _fty, _fp, (LLVMValueRef[]){_inst}, 1, "r");
                running = LLVMBuildZExt(B, _r, i32_ty, "running");
            }
            LLVMBuildRet(B, running);

            // --- silver_live_destroy() ---
            LLVMValueRef dtor_fn = LLVMAddFunction(a->module_ref, "silver_live_destroy", fn0_ty);
            LLVMSetLinkage(dtor_fn, LLVMExternalLinkage);
#ifdef _WIN32
            // the host reaches this by dlsym, so it must be exported
            LLVMSetDLLStorageClass(dtor_fn, LLVMDLLExportStorageClass);
#endif
            LLVMBasicBlockRef dtor_bb = LLVMAppendBasicBlockInContext(a->module_ctx, dtor_fn, "dentry");
            LLVMPositionBuilderAtEnd(B, dtor_bb);
            LLVMTypeRef  puts_ty = LLVMFunctionType(i32_ty, (LLVMTypeRef[]){ptr_ty}, 1, false);
            LLVMValueRef puts_fn = LLVMGetNamedFunction(a->module_ref, "puts");
            if (!puts_fn) puts_fn = LLVMAddFunction(a->module_ref, "puts", puts_ty);
            if (fn_destroy) {
                LLVMValueRef _inst = LLVMBuildLoad2(B, ptr_ty, inst_g, "inst");
                LLVMValueRef _hdr  = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), _inst,
                    (LLVMValueRef[]){LLVMConstInt(i64_ty, -(i64)sizeof(struct _Au), true)}, 1, "hdr");
                LLVMValueRef _tp   = LLVMBuildLoad2(B, ptr_ty, _hdr, "tp");
                LLVMValueRef _ftb  = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), _tp,
                    (LLVMValueRef[]){LLVMConstInt(i64_ty, offsetof(struct _Au_f, ft), false)}, 1, "ftb");
                LLVMValueRef _fpa  = LLVMBuildGEP2(B, ptr_ty, _ftb,
                    (LLVMValueRef[]){LLVMConstInt(i32_ty, fn_destroy->member_index, false)}, 1, "fpa");
                LLVMValueRef _fp   = LLVMBuildLoad2(B, ptr_ty, _fpa, "fp");
                LLVMTypeRef  _fty  = LLVMFunctionType(void_ty, (LLVMTypeRef[]){ptr_ty}, 1, false);
                LLVMBuildCall2(B, _fty, _fp, (LLVMValueRef[]){_inst}, 1, "");
            }
            // drop the instance so Display/vk_context dealloc chains fire
            // (cleans up VkSwapchain/VkSurface before the module unloads)
            Au_t au_drop = find_member(typeid(Au), "drop", AU_MEMBER_FUNC, 0, false);
            if (au_drop) {
                efunc fn_drop = u(efunc, au_drop);
                if (fn_drop && _llvalue((enode)fn_drop)) {
                    LLVMValueRef _inst_d = LLVMBuildLoad2(B, ptr_ty, inst_g, "inst_d");
                    LLVMTypeRef  drop_ty = LLVMFunctionType(void_ty, (LLVMTypeRef[]){ptr_ty}, 1, false);
                    LLVMBuildCall2(B, drop_ty, _llvalue((enode)fn_drop),
                        (LLVMValueRef[]){_inst_d}, 1, "");
                }
            }
            LLVMBuildStore(B, LLVMConstNull(ptr_ty), inst_g);

            // drain the pool and report leaks NOW — after the instance drop,
            // BEFORE any module erase frees the Au_t idents the report reads
            {
                Au_t au_af = find_member(typeid(Au), "auto_free", AU_MEMBER_FUNC, 0, false);
                if (au_af) {
                    efunc fn_af = u(efunc, au_af);
                    if (fn_af && _llvalue((enode)fn_af)) {
                        LLVMTypeRef af_ty = LLVMFunctionType(void_ty, null, 0, false);
                        LLVMBuildCall2(B, af_ty, _llvalue((enode)fn_af), null, 0, "");
                    }
                }
                Au_t au_lr = find_member(typeid(Au), "leak_report", AU_MEMBER_FUNC, 0, false);
                if (au_lr) {
                    efunc fn_lr = u(efunc, au_lr);
                    if (fn_lr && _llvalue((enode)fn_lr)) {
                        LLVMTypeRef lr_ty = LLVMFunctionType(void_ty, null, 0, false);
                        LLVMBuildCall2(B, lr_ty, _llvalue((enode)fn_lr), null, 0, "");
                    }
                }
            }
            // class statics of object type: the image's slots own what they
            // hold; a persist slot was already taken by the host
            if (au_drop) {
                efunc fn_drop = u(efunc, au_drop);
                if (fn_drop && _llvalue((enode)fn_drop)) {
                    LLVMTypeRef drop_ty = LLVMFunctionType(void_ty, (LLVMTypeRef[]){ptr_ty}, 1, false);
                    members(a->autype, t) {
                        if (!t || !t->is_class || !t->ident) continue;
                        members(t, mem) {
                            if (!mem || mem->member_type != AU_MEMBER_VAR || !mem->is_static ||
                                mem->is_persist || !mem->type || !mem->type->is_class || mem->type->is_struct)
                                continue;
                            string c_name = f(string, "%s_%s", t->ident, mem->ident);
                            symbol c_id = storage_id(a, mem, c_name->chars);
                            LLVMValueRef g = LLVMGetNamedGlobal(a->module_ref, c_id);
                            // a core emitted it: reach it as an external of the same name
                            if (!g) g = LLVMAddGlobal(a->module_ref, ptr_ty, c_id);
                            LLVMValueRef v = LLVMBuildLoad2(B, ptr_ty, g, "static_slot");
                            LLVMBuildCall2(B, drop_ty, _llvalue((enode)fn_drop), (LLVMValueRef[]){v}, 1, "");
                            LLVMBuildStore(B, LLVMConstNull(ptr_ty), g);
                        }
                    }
                }
            }
            // erase THIS module (by its own descriptor: the reloaded image's
            // module of the same name is registered by the time this runs)
            Au_t au_module_erase = find_member(typeid(Au), "module_erase", AU_MEMBER_FUNC, 0, false);
            if (au_module_erase) {
                efunc fn_erase = u(efunc, au_module_erase);
                if (fn_erase && _llvalue((enode)fn_erase)) {
                    LLVMTypeRef  erase_ty = LLVMFunctionType(void_ty,
                        (LLVMTypeRef[]){ptr_ty, ptr_ty}, 2, false);
                    LLVMBuildCall2(B, erase_ty, _llvalue((enode)fn_erase),
                        (LLVMValueRef[]){_llvalue(e_typeid(a, (etype)a)), LLVMConstNull(ptr_ty)}, 2, "");
                }
            }
            LLVMBuildRetVoid(B);

            // --- silver_live_set_window(void*) ---
            // called by the host after each dlopen to pass the persistent GLFW window
            LLVMTypeRef fn1_ty = LLVMFunctionType(void_ty, (LLVMTypeRef[]){ptr_ty}, 1, false);
            LLVMValueRef setwin_fn = LLVMAddFunction(a->module_ref, "silver_live_set_window", fn1_ty);
            LLVMSetLinkage(setwin_fn, LLVMExternalLinkage);
#ifdef _WIN32
            // the host reaches this by dlsym, so it must be exported
            LLVMSetDLLStorageClass(setwin_fn, LLVMDLLExportStorageClass);
#endif
            LLVMBasicBlockRef setwin_bb = LLVMAppendBasicBlockInContext(a->module_ctx, setwin_fn, "swentry");
            LLVMPositionBuilderAtEnd(B, setwin_bb);
            {
                LLVMValueRef win_arg = LLVMGetParam(setwin_fn, 0);
                Au_t au_live_window_set = find_member(typeid(Au), "live_window_set", AU_MEMBER_FUNC, 0, false);
                if (au_live_window_set) {
                    efunc fn_lws = u(efunc, au_live_window_set);
                    if (fn_lws && _llvalue((enode)fn_lws))
                        LLVMBuildCall2(B, fn1_ty, _llvalue((enode)fn_lws), (LLVMValueRef[]){win_arg}, 1, "");
                }
                LLVMBuildRetVoid(B);
            }

            // Restore B to module_init_fn so silver.c's e_fn_return emits the
            // module initializer's ret void there, not into dtor_bb.
            LLVMPositionBuilderAtEnd(B, _llentry((enode)module_init_fn));
            return;
        }
    }

    etype main_spec  = etypeid(app);
    verify(main_spec && is_class(main_spec), "expected app class");

    etype main_class = null;
    members(module_base, mem) {
        if (is_class(mem)) {
            etype cls = u(etype, mem);
            if (inherits(cls->autype, main_spec->autype) && !mem->is_abstract) {
                verify(!main_class, "found multiple app classes");
                main_class = cls;
            }
        }
    }


    // no app class: check for coverage tests, otherwise library
    if (!main_class) {
        etype cov_spec = etypeid(coverage);
        array cov_classes = null;
        if (cov_spec) {
            members(module_base, mem) {
                if (is_class(mem)) {
                    etype cls = u(etype, mem);
                    if (cls->autype->context == cov_spec->autype) {
                        if (!cov_classes) cov_classes = array(16);
                        push(cov_classes, (Au)cls);
                    }
                }
            }
        }

        emit_library_late(a, module_base);
        if (!cov_classes) {
            set_global_construct(a, module_init_fn);
            a->is_library = true;
            return;
        }

        // coverage module is still a LIBRARY (apps are element-based);
        // export silver_coverage_run for a host to dlopen and invoke —
        // the global ctor performs module init at load
        set_global_construct(a, module_init_fn);
        a->is_library    = true;
        a->has_coverage  = true;

        Au_t au_f_cov = def_member(a->autype, "silver_coverage_run", typeid(i32), AU_MEMBER_FUNC, 0);
        au_f_cov->is_export = true;
        efunc cov_fn = efunc(mod, a, autype, au_f_cov,
            loaded, true, used, true, has_code, true);
        etype_implement((etype)cov_fn, false);

        push_scope(a, (Au)cov_fn, 9);

        Au_t fn_run = find_member(cov_spec->autype, "run", AU_MEMBER_FUNC, 0, false);
        verify(fn_run, "coverage abstract missing run method");

        each(cov_classes, etype, cls) {
            enode inst = e_create(a, cls, null, false);
            e_fn_call(a, (efunc)u(efunc, fn_run), a(inst), false, true);
        }

        report_coverage(a);
        e_fn_return(a, (Au)e_operand(a, _i32(0), etypeid(i32)));
        pop_scope(a);
        return;
    }

    if (main_class) {
        emit_expect_tests(a, module_base, module_init_fn);
        emit_export_funcs(a, module_base, module_init_fn);
    }

    // for apps, build int main(argc, argv)
    Au_t au_f_main = def_member(a->autype, "main", typeid(i32), AU_MEMBER_FUNC, 0);
    Au_t argc = def_arg(au_f_main,  "argc", typeid(i32), 0);
    Au_t argv = def_arg(au_f_main,  "argv", typeid(cstrs), 0);

    au_f_main->is_export = true;
    efunc main_fn = efunc(mod, a, autype, au_f_main,
        loaded, true, used, true, has_code, true);
    etype_implement((etype)main_fn, false);

    push_scope(a, (Au)main_fn, 10);
    if (a->share_name && len(a->share_name)) {
        LLVMTypeRef ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMTypeRef fn_ty = LLVMFunctionType(
            LLVMVoidTypeInContext(a->module_ctx), &ptr, 1, 0);
        LLVMValueRef fn = LLVMGetNamedFunction(a->module_ref,
            "path_set_share_name");
        if (!fn)
            fn = LLVMAddFunction(a->module_ref,
                "path_set_share_name", fn_ty);
        LLVMValueRef value = LLVMBuildGlobalStringPtr(B,
            a->share_name->chars, "share_name");
        LLVMBuildCall2(B, fn_ty, fn, &value, 1, "");
    }
    e_fn_call(a, module_init_fn, null, false, false);
    emit_expect_exit(a);
    emit_export_exit(a);

    // call engage
    efunc Au_engage = u(efunc, find_member(typeid(Au), "engage", AU_MEMBER_FUNC, 0, false));
    e_fn_call(a, Au_engage, a(u(evar, argv)), false, false);

    // create main class ( i think this is not working )
    // skip context resolution: the module owns its own bootstrap and will
    // wire context members itself. The auto-resolver has no useful scope
    // to look in here anyway (we're in the synthetic main).
    bool saved_skip_ctx = a->skip_context_resolve;
    a->skip_context_resolve = true;
    enode m = e_create(a, main_class, (Au)u(evar, argv), false); // a loop would be nice, since none of our members will be ref+1'd yet
    m->is_any = true;
    a->skip_context_resolve = saved_skip_ctx;
    Au_t fn_run = find_member(main_spec->autype, "run", AU_MEMBER_FUNC, 0, false);

    enode r = e_fn_call(a, (efunc)u(efunc, fn_run), a(m), false, true);

    // tear the app graph down and drain the pool before atexit runs:
    // a --leaks report is only meaningful over what teardown left behind
    efunc Au_drop_fn = (efunc)u(efunc,
        find_member(typeid(Au), "drop", AU_MEMBER_FUNC, 0, false));
    e_fn_call(a, Au_drop_fn, a(m), false, false);
    efunc Au_af_fn = (efunc)u(efunc,
        find_member(typeid(Au), "auto_free", AU_MEMBER_FUNC, 0, false));
    e_fn_call(a, Au_af_fn, null, false, false);
    // report HERE, while module type data is still alive — the atexit
    // fallback fires too late (LIFO) and reads erased Au_t idents
    efunc Au_lr_fn = (efunc)u(efunc,
        find_member(typeid(Au), "leak_report", AU_MEMBER_FUNC, 0, false));
    e_fn_call(a, Au_lr_fn, null, false, false);

    // give a full-coverage-report to number one
    report_coverage(a);

    e_fn_return(a, (Au)r);
    pop_scope(a);
}

AU_EXPORT Au_t arg_type(Au_t au) {
    Au_t res = au;
    while (res) {
        if (res->member_type != AU_MEMBER_TYPE) {
            res = res->src;
            continue;
        }
        break;
    }
    //verify(res, "argument not resolving type: %s", au);
    return res;
}

AU_EXPORT etype etype_canonical(etype t) {
    aether a = au_active(t->mod);
    Au_t au = t->autype;
    if (au->member_type == AU_MEMBER_MODULE)
        return t;
    if (au->member_type == AU_MEMBER_ENUMV)
        return u(etype, au->src);
    if (au->member_type == AU_MEMBER_VAR)
        au = au->src;
    if (au->is_typeid && au->src)
        au = au->src;

    while (au && au->src) {
        etype e = u(etype, au);
        if (e && _lltype_slot(e))
            break;
        au = au->src;
    }

    // weed out cases where rogue pointers are made
    etype au_user = (false && au->is_pointer && au->is_primitive && au->src && au->src->ptr &&
        (au->src->is_integral || au->src->is_realistic)) ?
        u(etype, au->src->ptr) : u(etype, au);
    etype res = (au_user && lltype(au_user)) ? au_user : null;
    return res;
}

// if given an enode, will always resolve the etype instance
AU_EXPORT etype etype_resolve(etype t) {
    aether a = au_active(t->mod);
    Au_t au = t->autype;

    if (is_func(au) || au->member_type == AU_MEMBER_MACRO)
        return u(etype, au);

    if (au->member_type == AU_MEMBER_VAR)
        au = au->src;

    while (au && !au->is_funcptr && au->src) {
        au = au->src;
        etype au_user = u(etype, au);
        if (au_user && _lltype_slot(au_user))
            break;
    }

    etype au_user = u(etype, au);
    if (au->is_abstract) return au_user;

    Au info = head(au_user);
    return (au_user && lltype(au_user)) ? au_user : null;
}

etype struct_from_au(aether a, string name, Au_t au, bool is_system) {
    // a second implement of the same lambda reuses its struct
    Au_t prior = find_member(a->autype, name->chars, AU_MEMBER_TYPE, 0, false);
    etype prior_t = prior ? u(etype, prior) : null;
    if (prior_t) return prior_t;
    Au_t struct_au = def(a->autype, name->chars, AU_MEMBER_TYPE, AU_TRAIT_STRUCT | (is_system ? AU_TRAIT_SYSTEM : 0));
    int  index = 0;

    for (int i = 0; i < au->members.count; i++) {
        Au_t arg = (Au_t)au->members.origin[i];
        // a capture's src is the outer variable: the field takes its type
        Au_t ft = arg->src;
        while (ft && ft->member_type == AU_MEMBER_VAR && ft->src) ft = ft->src;
        Au_t mem = def_member(struct_au, arg->ident, ft, AU_MEMBER_VAR, 0);
        mem->member_index = index++;
    }

    if (is_class((Au)au->context)) {
        Au_t mem = def_member(
            struct_au, "a", is_module(au->context) ? typeid(Au) : au->context,
            AU_MEMBER_VAR, AU_TRAIT_IS_TARGET);
        mem->member_index = index++;
    }

    etype result = etype(mod, a, autype, struct_au);
    etype_implement(result, false);
    return result;
}

// 
AU_EXPORT none push_lambda_members(aether a, efunc f) {
    emit_guard;
    if (a->no_build) return;
    statements lambda_code = statements(mod, (aether)a);
    // this scope IS the lambda's context space: its members carry GEP values
    lambda_code->autype->is_lambda = true;
    push_scope(a, (Au)lambda_code, 11);

    Au_t fn = f->autype;
    LLVMValueRef context_ptr = _llvalue((enode)f->context_node);
    LLVMTypeRef  ctx_struct  = _lltype_slot(u(etype, f->context_node->autype->src));

    // Extract each context member from the context struct
    int ctx_index = 0;
    members(fn, mem) {
        if (mem->member_type != AU_MEMBER_VAR) continue;
        
        Au_t ctx_au = def_member(lambda_code->autype, mem->ident, mem->src, AU_MEMBER_VAR, mem->traits);
        evar ctx_evar = evar(mod, (aether)a, autype, ctx_au);
        etype_register(a, (Au)ctx_au, (Au)hold(ctx_evar), true);
        
        LLVMValueRef indices[2] = {
            LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0),
            LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), ctx_index, 0)
        };
        LLVMValueRef field_ptr = LLVMBuildGEP2(
            B, ctx_struct, context_ptr, indices, 2, mem->ident);
        LLVMValueRef loaded = LLVMBuildLoad2(
            B, lltype(u(etype, mem->src)), field_ptr, mem->ident);
        
        _llvalue_set((enode)ctx_evar, loaded);
        ctx_evar->loaded = true;
        ctx_index++;
    }
}


// this is the declare (this comment stays)
AU_EXPORT none etype_init(etype t) {
    emit_guard;
    // the world stops only to register or to change a shared list
    type_lazy;
    if (t->mod == null) t->mod = (aether)instanceof(t, aether);
    aether a = au_active(t->mod); // silver's mod will be a delegate to aether, not inherited
    
    t->iteration = a->iteration;
    Au_t au_store = typeid(store);
    if (!a->registry) {
        type_need;
        if (!a->registry) a->registry = store(hsize, 262144);
    }

    bool etype_is_module = isa(t) == typeid(aether) || isa(t)->context == typeid(aether);
    if (!etype_is_module && !t->autype) {
        type_need;
        t->autype = def(a->autype, null, AU_MEMBER_NAMESPACE, 0);
    }

    Au_t    au  = t->autype;
    bool  named = au && au->ident && strlen(au->ident);
    enode     n = instanceof(t, enode);

#ifndef NDEBUG
    if (a->dbg_init && au && au->ident && eq(a->dbg_init, au->ident)) {
        printf("breaking for init of %s\n", a->dbg_init->chars);
        raise(SIGTRAP);
    }
#endif
    
    if (_lltype_slot(t) && !t->is_schema || (n && _llvalue(n) && n->symbol_name))
        return;

    if (etype_is_module) {
        a = (aether)t;
        verify(a->module && len(a->module), "no module provided");
        string n = a->name ? a->name : stem(a->module);
        a->name = hold(n);
        //au = t->autype = def_module(a->name->chars);
        //if (!u(etype, au)) {
        //    set(a->registry, (Au)au, (Au)hold(t));
        //}
        return;
    } else if (t->is_schema && a->core == 0) {
        // one-time: build the __X_f schema autype + copy members. core 0 only;
        // worker cores reuse the shared autype and just rebuild the lltype below.
        type_need;
        Au_t source_au = t->autype;

            
        au = t->autype = def(typeid(Au),
            fmt("__%o_%s",
                symbol_name((Au)string(au->ident)),
                is_module(au) ? "module_f" : "f")->chars,
            AU_MEMBER_TYPE, AU_TRAIT_SCHEMA | AU_TRAIT_STRUCT);

        if (source_au->is_c) {
            t->autype->is_c = true;
            t->autype->typesize = source_au->typesize;
        }
        
        Au_t ref = typeid(Au_t);
        for (int i = 0; i < ref->members.count; i++) {
            Au_t au_mem  = (Au_t)ref->members.origin[i];

            // this is the last member (function table), if that changes, we no longer break
            if (au_mem->ident && strcmp(au_mem->ident, "ft_space") == 0) {
                continue;
            }
            if (au_mem->ident && strcmp(au_mem->ident, "ft") == 0) {
                Au_t ft_type = def(au, "ft", AU_MEMBER_TYPE, AU_TRAIT_STRUCT);
                Au_t ft_var = def(au, "ft", AU_MEMBER_VAR, 0);
                ft_var->src = ft_type;

                Au_t fn_first = def(ft_type, "_none_", AU_MEMBER_VAR, 0);
                fn_first->src  = typeid(ARef);

                // the slots come at implement: the class bodies are
                // parsed by then (ft_slots)
                if (!au->is_c) {
                    bool use_src = source_au->is_class && !source_au->is_c && !source_au->is_funcptr;
                    etype source_etype = use_src ? u(etype, source_au) : t;
                    t->schema_of = source_etype;
                }

                break;
            }
            Au_t new_mem      = def(au, au_mem->ident, au_mem->member_type, au_mem->traits);
            new_mem->src      = au_mem->src;
            new_mem->isize    = au_mem->isize;
            new_mem->elements = au_mem->elements;
            new_mem->typesize = au_mem->typesize;
            new_mem->abi_size = au_mem->abi_size;
            new_mem->offset   = au_mem->offset;

            members(au_mem, mem)
                micro_push(&new_mem->members, (Au)mem);

            arg_list(au_mem, mem)
                micro_push(&new_mem->args,    (Au)mem);
            
            new_mem->context = t->autype; // copy entire member and reset for our for context
        }

        // schema struct type is a named LLVM struct; body set at implement
        if (!_lltype_slot(t))
            ll_named(a, t, au->ident);
    }

    if (!au->member_type) {
        type_need;
        au->member_type = AU_MEMBER_TYPE;
    }

    // we register import (enamespace) ourselves
    if (!u(etype, au) && isa(t) != typeid(enode) && !instanceof(t, enamespace)) {
        type_need;
        if (!u(etype, au)) etype_register(a, (Au)au, (Au)hold(t), false);
    }

    Au_t_f* au_t = (Au_t_f*)isa(au);

    if (is_func((Au)au)) {
        type_need;
        int   is_inst = au->is_imethod;
        efunc fn      = (efunc)t;
        int   n_args  = fn->autype->args.count;
        int   index   = 0;
        
        // If this needs a wrapper, append _generated to avoid collision with C function
        // one-time (core 0): renames au->alt and builds the remote proxy func.
        if (t->remote_code && a->core == 0 && au->ident && (strcmp(au->ident, "init") == 0 || strcmp(au->ident, "dealloc") == 0)) {
            // normal implemented-else-where does not do this; this is for method proxying 
            // save the original symbol name before renaming
            cstr orig_name = au->alt ? au->alt : au->ident;
            Au_t remote_au = def(au->context, au->ident, au->member_type, au->traits);
            remote_au->rtype = au->rtype ? au->rtype : etypeid(none)->autype;
            remote_au->alt   = cstr_copy(orig_name);
            def_arg(remote_au, "a", au->context, 0);
            fn->remote_func = efunc(mod, a, autype, remote_au);

            // now we have to modify our own name; our own method implementation will call the user function (after a preamble)
            au->alt = cstr_copy((cstr)fmt("%s_generated", orig_name)->chars);
        }

        etype* arg_types = calloc(4 + n_args, sizeof(etype));

        if (is_lambda(au))
            index = 1; // context inserted at [0]; gives us the target as well as the other args
        
        arg_list(au, arg) {
            Au_t t = arg->src;

            // register type if we have not (skip opaque types for ref args)
            if (!u(etype, t) && !(arg->is_explicit_ref && !t->typesize))
                etype(mod, a, autype, t);

            bool convert_prim_target = is_prim(t) && arg->is_target;
            bool struct_by_ref = is_struct(u(etype, t)) && !arg->is_inlay;
            etype mdl = null;

            
            if (!convert_prim_target && !struct_by_ref && !arg->is_explicit_ref) {
                mdl = etype_prep(a, t);
            }
            // funcptr/lambda args are always pointer type; also catch void (from
            // imported lambdas whose arg->src resolved to 'none' via def_arg)
            Au_t resolved_t = au_arg_type((Au)t);
            bool is_fp = is_func_ptr((Au)t) || is_lambda((Au)t) ||
                         resolved_t->is_funcptr || resolved_t->is_lambda ||
                         t == etypeid(none)->autype;
            arg_types[index++] = (convert_prim_target || struct_by_ref || arg->is_explicit_ref) ?
                pointer(a, (Au)t) :
                (is_fp ? etype_prep(a, typeid(handle)) : mdl);
        }

        if (is_lambda(au)) {
            string context_name = f(string, "%s_%s_context", au->context->ident, au->ident);
            etype etype_context = struct_from_au(a, context_name, au, false);
            fn->context_node = hold(with_value(null, enode(mod, a, autype, pointer(a, (Au)etype_context)->autype, loaded, true)));
            etype_register(a, (Au)fn->context_node->autype, (Au)hold(fn->context_node), true);

            // create published type (we set this global on global initialize)
            // module-level lambdas have no alt (that is a record's prefix)
            string member_symbol = f(string, "%s_type", au->alt ? au->alt : au->ident);
            // name it AFTER ll_global: enode_init resolves symbol_name eagerly,
            // and the global does not exist until ll_global creates it
            fn->published_type = enode(mod, a, autype, typeid(Au_t));
            // Hidden symbols keep LLVM's dso_local flag.
            ll_global(a, fn->published_type, u(etype, typeid(Au_t)->ptr),
                llvm_id(a, member_symbol->chars), true, false, true);
            fn->published_type->symbol_name = hold(member_symbol);
            fn->published_type->loaded = false;
            arg_types[0] = (etype)fn->context_node;
            n_args++;
        }

        if (au->is_sret_thunk) {
            // thunk signature: void f(Ret* out, args...)
            memmove(&arg_types[1], &arg_types[0], n_args * sizeof(etype));
            arg_types[0] = pointer(a, (Au)au->rtype);
            n_args++;
        }
        ll_fn(a, (etype)fn,
            (au->rtype && !au->is_sret_thunk) ? u(etype, au->rtype) : null,
            arg_types, n_args, au->is_vargs);

        etype_ptr(a, au, null);
        free(arg_types);

    } else if (is_func_ptr((Au)au)) {
        arg_types(au, arg)
            etype_create(a, arg);
        if (au->rtype) etype_create(a, au->rtype);
        ll_ptr(a, t);
    } else if (au && au->is_pointer && au->src && !au->src->is_primitive) {
        ll_ptr(a, t);
    } else if (au->elements > 0 && au->src) {
        etype_create(a, au->src);
        ll_array(a, t, u(etype, au->src), au->elements);
    } else if (named && (!instanceof(t, enode) && (is_rec((Au)t) || au->is_union || au == typeid(Au_t)))) {
        type_need;
        // aliases never own their lltype — resolution walks src
        if (au->is_alias) {
            // leave _lltype_slot(t) null; canonical/u(etype, src) provides type info
        } else {
            // non-pointer alias: don't create own lltype, resolve from src
            if (au->src && au->src != au && !au->is_pointer &&
                (au->src->is_struct || au->src->is_union) &&
                au->member_type == AU_MEMBER_TYPE) {
                etype src_e = u(etype, au->src);
                if (src_e && lltype(src_e))
                    ll_same(a, t, src_e);
            }
            if (!_lltype_slot(t)) {
                // alias to pointer type: use ptr, not a named struct
                Au_t resolved = au_arg_type((Au)au);
                if (resolved && resolved->is_pointer)
                    ll_ptr(a, t);
                else
                    ll_named(a, t, au->ident);
            }
            if (au != typeid(Au_t) && !au->is_system)
                etype_ptr(a, t->autype, null);
        }
    } else if (is_enum(t)) {
        etype_prep(a, au->src);
        ll_same(a, t, au->src ? u(etype, au->src) : etypeid(i32));
    }
    else if (au == typeid(f32))  ll_f32 (a, t);
    else if (au == typeid(f64))  ll_f64 (a, t);
    else if (au == typeid(none)) ll_void(a, t);
    else if (au == typeid(bool)) ll_int (a, t, 1);
    else if (au == typeid(i8)  || au == typeid(u8))
        ll_int(a, t, 8);
    else if (au == typeid(i16) || au == typeid(u16))
        ll_int(a, t, 16);
    else if (au == typeid(i32) || au == typeid(u32) || au == typeid(AFlag) || au == typeid(unichar))
        ll_int(a, t, 32);
    else if (au == typeid(i64) || au == typeid(u64) || au == typeid(num))
        ll_int(a, t, 64);
    else if (au == typeid(symbol) || au == typeid(cstr) || au == typeid(raw)) {
        ll_ptr(a, t);
    } else if (au == typeid(cstrs)) {
        ll_ptr(a, t);
    } else if (au == typeid(sz)) {
        ll_sz(a, t);
    } else if (au == typeid(cereal)) {
        ll_field members[] = { { .e = etype_prep(a, typeid(handle)) } }; // char* → i8*
        ll_named(a, t, "cereal");
        ll_body (a, t, members, 1, true);
    } else if (au == typeid(micro)) {
        ll_field members[] = {
            { .e = etype_prep(a, typeid(handle)) },
            { .e = etype_prep(a, typeid(i32))    },
            { .e = etype_prep(a, typeid(i32))    }
        };
        ll_named(a, t, "micro");
        ll_body (a, t, members, 3, true);
        t->is_implemented = true;
        for (int i = 0; i < au->members.count; i++) {
            Au_t m = (Au_t)au->members.origin[i];
            if (m->member_type == AU_MEMBER_VAR)
                m->member_index = i;
        }
    } else if (au == typeid(meta_t)) {
        ll_field members[] = {
            { .e = etype_prep(a, typeid(handle)) },
            { .e = etype_prep(a, typeid(handle)) }
        };
        ll_named(a, t, "meta_t");
        ll_body (a, t, members, 2, true);
    } else if (au == typeid(floats_t)) {
        ll_ptr(a, t);
    } else if (au == typeid(func)) {
        ll_ptr(a, t);
    } else if (au == typeid(hook)) {
        Au_t e_A = au_lookup("Au");
        if (!u(etype, e_A))
            fault("issue");
        ll_ptr(a, t);
    } else if (au == typeid(callback)) {
        ll_ptr(a, t);
    } else if (au == typeid(callback_extra)) {
        ll_ptr(a, t);
    }
    else if (au == typeid(ref_u8)  || au == typeid(ref_u16) || 
             au == typeid(ref_u32) || au == typeid(ref_u64) || 
             au == typeid(ref_i8)  || au == typeid(ref_i16) || 
             au == typeid(ref_i32) || au == typeid(ref_i64) || 
             au == typeid(ref_f32) || au == typeid(ref_f64) || 
             au == typeid(ref_bool)) {
        verify(au->src, "expected src on reference type");
        Au_t b  = au->src;
        b->ptr  = au;
        au->src = b;
        au->src->ptr = au;
        ll_ptr(a, t);
        au->is_pointer = true;
    }
    else if (au == typeid(handle))   ll_ptr(a, t);
    else if (au == typeid(ARef)) {
        au->src = typeid(Au);
        au->src->ptr = au;
        ll_ptr(a, t);
    }
    else if (au == typeid(Au_ts)) {
        au->is_pointer = true;
        au->src = typeid(Au_t);
        ll_ptr(a, t);
    }
    else if (au == typeid(bf16))     ll_bf16(a, t);
    else if (au == typeid(fp16))     ll_fp16(a, t);
    else if (au->is_pointer) {
        if (!au->src) {
            ll_ptr(a, t);
        } else {
            string n       = string(au->ident);
            Au_t   src     = au->src;
            cstr   src_name = src->ident;
            verify(u(etype, src) && lltype(u(etype, src)), "type must be created before %o: %s", n, src_name);
            ll_ptr(a, t);
            // a shaped alloc must NEVER become the canonical pointer
            if (!(au->traits & AU_TRAIT_SHAPED) && src->ptr != au) {
                type_need;
                src->ptr = au;
            }
        }
    } else if ((au->traits & AU_TRAIT_ABSTRACT) == 0) {
        
    } else if (!au->is_abstract) {
        fault("not intializing %s", au->ident);
    }
}

// an intern member is its module's alone: another module cannot know
// where it lies (interns are laid out after the public members)
AU_EXPORT bool is_accessible(aether a, Au_t m) {
    if (m->access_type != interface_intern) return true;
    Au_t owner = m->context;
    return !owner || !owner->module || (Au_t)owner->module == a->autype;
}

AU_EXPORT Au_t read_arg_type(Au_t stored_arg) {
    if (stored_arg->member_type == AU_MEMBER_VAR) return stored_arg->src;
    return stored_arg;
}

AU_EXPORT etype get_type_t_ptr(etype t) {
    aether a = au_active(t->mod);

    if (t->schema)
        return u(etype, t->schema->autype->ptr);

    // schema must have it's static_value set to the instance
    etype schema = etype(mod, a, autype, t->autype, is_schema, true);
    t->schema = hold(schema);
    
    etype mt = etype_ptr(a, schema->autype, null);
    return mt;
}

// type registration is global: always run it as the root, so the result
// does not depend on which worker first asked for it
AU_EXPORT etype implement_type_id(etype t) {
    type_guard;
    emit_guard;
    aether a  = au_active(t->mod);
    aether rt = a->root ? a->root : a;
    __attribute__((cleanup(restore_codegen_active))) aether _prev_ = au_codegen_active;
    au_codegen_active = rt;
    a = rt;
    Au_t   au = t->autype;

    if (t->schema) {
        etype tt = u(etype, t->autype);
        if (t && tt->type_id)
            return u(etype, t->schema->autype->ptr);
    }

    // schema must have it's static_value set to the instance
    if (!t->schema)
        t->schema = hold(etype(mod, a, autype, t->autype, is_schema, true));

    etype mt = etype_ptr(a, t->schema->autype, null);
    mt->autype->is_typeid = true;
    mt->autype->is_imported = a->is_Au_import;
    // resolve typesize for aliases/pointers to opaque types (e.g. VkImage).
    // classes are excluded: walking src would inherit the BASE size (Au = 8)
    // before implement computes the real struct size — alloc under-sizes and
    // member defaults corrupt the heap
    if (!au->typesize && !au->is_class) {
        Au_t walk = au;
        while (walk && !walk->typesize)
            walk = walk->src;
        if (walk && walk->typesize)
            au->typesize = walk->typesize;
        else if (is_ptr(au))
            au->typesize = LLVMPointerSize(ll_td(a));
    }

    Au_t au_type = au_lookup("Au");
    verify(au_type->ptr, "expected ptr type on Au");

    // we need to create the %o_i instance inline struct
    bool au_is_module = au->member_type == AU_MEMBER_MODULE;
    string n = f(string, "%s_%s", au->ident, au_is_module ? "module" : "info");
    Au_t type_info = def_type  (null, n->chars, AU_TRAIT_STRUCT | AU_TRAIT_SYSTEM);
    Au_t type_h    = def_member(type_info, "base", au_type, AU_MEMBER_VAR, AU_TRAIT_SYSTEM | AU_TRAIT_INLAY);
    Au_t type_f    = def_member(type_info, "type", t->schema->autype, AU_MEMBER_VAR, AU_TRAIT_SYSTEM | AU_TRAIT_INLAY);
    type_f->member_index = 1;
    etype au_t = etype(mod, a, autype, type_info);

    etype_implement(au_t, false);

    if (!au->ident) return null;

    string owner = au->module == a->autype
        ? module_identity(a)
        : string(au->module ? au->module->ident : a->name->chars);
    string name = is_module(au) ?
        f(string, "%o_m", symbol_name((Au)(
            au == a->autype ? module_identity(a) : string(au->ident)))) :
        f(string, "%o_%s_i", symbol_name((Au)owner), au->ident);
    // Au's own types live in libAu, whoever names them
    bool in_au = a->is_Au_import
        || (au->module && au->module == typeid(Au)->module);
    evar schema_i = evar(mod, a, autype, def_member(
                null, name->chars, type_info, AU_MEMBER_VAR,
                AU_TRAIT_SYSTEM | (in_au ? AU_TRAIT_IS_IMPORTED : 0)));
    
    etype_implement((etype)schema_i, false);

    // type_id is a constant address, not a GEP instruction — it is read
    // from every core, so it can carry no builder insert point
    etype tt  = u(etype, t->autype);
    enode tid = enode(mod, a, autype, type_f, loaded, false);
    ll_const_gep(a, tid, au_t, (enode)schema_i, type_f->member_index);
    tt->type_id = hold(tid);
    if (!a->is_Au_import && t != a) {
        set(a->user_type_ids, (Au)t, (Au)tt->type_id);
    }
    return mt;
}

// the slots of a schema's ft struct, from the class chain of src
static none ft_slots(aether a, Au_t ft_type, etype src) {
    array cl = etype_class_list(src);
    each (cl, etype, tt) {
        if (tt->body && !tt->user_built && !tt->autype->is_system && a->prepare_record) {
            int _sd = emit_suspend();
            ((void(*)(Au, Au))a->prepare_record)((Au)a, (Au)tt);
            emit_resume(_sd);
        }
        for (int ai = 0; ai < tt->autype->members.count; ai++) {
            Au_t ai_mem = (Au_t)tt->autype->members.origin[ai];
            if (!is_func(ai_mem)) continue;
            Au_t fn = def(ft_type, ai_mem->ident, AU_MEMBER_VAR, 0);
            fn->src = typeid(ARef); // these are effectively opaque in design
            for (int arg = 0; arg < ai_mem->args.count; arg++) {
                Au_t arg_src = (Au_t)ai_mem->args.origin[arg];
                micro_push(&fn->args, (Au)def_arg(fn, arg_src->ident, arg_type(arg_src), 0));
            }
        }
    }
}

none etype_implement(etype t, bool w) { sequencer
    // fast path: already built and not an enum re-entry — no lock
    if (t->is_implemented && !is_enum(t)) return;
    type_guard;
    Au_t    au = t->autype;
    aether a  = au_active(t->mod);
    enode nn = (enode)instanceof(t, enode);
    Au_t      top       = top_scope(a);
    aether    module    = is_module(top) ? a : null;

#ifndef NDEBUG
    if (a->dbg_implement && au && au->ident && eq(a->dbg_implement, au->ident)) {
        printf("breaking for implementation of %s\n", a->dbg_implement->chars);
        raise(SIGTRAP);
    }
#endif

    if (au->member_type == AU_MEMBER_DECL || 
        au->member_type == AU_MEMBER_NAMESPACE || (is_func(au) && !((enode)t)->used && !a->is_Au_import))
        return;
    Au commander_solo = head(t);

    bool was_implemented = t->is_implemented;
    if (was_implemented && !is_enum(t)) return;

    // ensure record body is parsed before implementing
    if (is_rec(t) && t->body && !t->user_built && !au->is_system && a->prepare_record)
        { int _sd = emit_suspend();
          ((void(*)(Au, Au))a->prepare_record)((Au)a, (Au)t);
          emit_resume(_sd); }

    t->is_implemented = true;

    // a schema's function table: one slot per method of the class
    // chain, every body parsed first
    etype ft_of = au->ident && au->context && au->context->is_schema && strcmp(au->ident, "ft") == 0 ? u(etype, au->context) : null;
    if (ft_of && ft_of->schema_of) ft_slots(a, au, ft_of->schema_of);

    bool is_Au = !a->import_c && is_au_type(resolve(t)) &&
        (!au->is_schema && !au->is_system && !au->is_pointer && au->ident);
    etype type_t_ptr = is_Au ? get_type_t_ptr(t) : null;

    bool is_ARef = au == typeid(ARef);
    if (!is_ARef && au && au->src && u(etype, au->src) && !is_prim(au->src) && isa(u(etype, au->src)) == typeid(etype))
        if (au->src != typeid(Au_t) && !au->is_funcptr) {
            etype_prep(a, au->src);
        }

    if (au->member_type == AU_MEMBER_VAR) {
        enode n = (enode)instanceof(t, enode);
        verify(n, "expected enode instance for AU_MEMBER_VAR");
        etype mdl = etype_prep(a, au->src);
        LLVMTypeRef type = lltype(mdl);

        // if module member or C extern, then its a global value.
        // a struct/class with null context is a record, NOT a module — don't
        // promote its fields to LLVM globals.
        bool parent_is_record = au->context && (au->context->is_struct || au->context->is_class);
        if (!au->context || (!au->context->context && !parent_is_record) || (au->is_c && au->is_static)) {
            // mod->is_Au_import indicates this is coming from a lib, or we are making a new global
            // an imported member is another library's: named, not defined
            bool is_external = ((module && au->access_type == interface_public) ||
                a->is_Au_import || au->is_system || au->is_imported ||
                (au->is_c && au->is_static));
            bool set_init = !a->is_Au_import && !au->is_imported &&
                !(au->is_c && au->is_static);
            // set up twice (an enum-typed global): one llvm global
            ll_global(a, n, mdl, storage_id(a, au, au->ident),
                is_external, true, set_init);
            n->loaded = false;
            if (!is_external)
                emit_debug_global(a, au, _llvalue(n));
        } else if (!au->is_static && (au->context->is_lambda ||
                    is_struct(au->context) || is_class(au->context))) {
            // no value on these (slightly lazy to call them evar -- they should be called eprop)
        } else if (!is_func(au->context) || au->is_static) {
            // we likely need to check to see if our context is a function
            // these are stack members, and indeed inside functions! they are just not in the 'args'
            verify(!_llvalue((enode)n), "unexpected value set in enode");
            // if au->is_static then we need to create a global for it
            n->loaded = false;
            if (au->is_static && au->member_type == AU_MEMBER_VAR) {
                // class-static var: emit/reuse a single LLVM global named
                // <Class>_<member>. evar_init can run more than once for
                // the same static member (member registration vs access
                // site), and a bare LLVMAddGlobal would auto-disambiguate
                // the duplicate (Layout_defaults and Layout_defaults.1),
                // splitting writes from reads. always look up by name
                // first and only create if absent.
                evar static_node = instanceof(t, evar);
                verify(static_node, "expected evar");
                string c_name = f(string, "%s_%s", au->context->ident, au->ident);
                symbol c_id = storage_id(a, au, c_name->chars);
                ll_global(a, (enode)static_node, mdl, c_id,
                    a->is_Au_import, true, !a->is_Au_import);
                static_node->loaded = false;
            } else if (!au->is_static) {
                char id[256];
                snprintf(id, 256, "evar_%s", au->ident ? au->ident : "");
                // emit alloca in entry block so LLDB can track the variable
                LLVMBasicBlockRef current_block = LLVMGetInsertBlock(B);
                LLVMBasicBlockRef entry_block   = LLVMGetEntryBasicBlock(
                    LLVMGetBasicBlockParent(current_block));
                LLVMValueRef first_instr = LLVMGetFirstInstruction(entry_block);
                if (first_instr)
                    LLVMPositionBuilderBefore(B, first_instr);
                else
                    LLVMPositionBuilderAtEnd(B, entry_block);
                // local fixed-size Silver arrays: src type has is_pointer=true (set by
                // e_stack_array). the variable holds a ptr to the storage — use ptr alloca.
                // C fixed-size arrays (e.g. char[256] struct members) have is_pointer=false
                // and keep their array-type alloca.
                bool is_local_arr = au->src && au->src->is_pointer &&
                    LLVMGetTypeKind(type) == LLVMArrayTypeKind;
                // ref locals (`inp: input.floats` borrows) hold a POINTER to the
                // element type — an element-sized alloca truncates the pointer
                LLVMTypeRef alloca_type = (is_local_arr || au->is_explicit_ref) ?
                    LLVMPointerTypeInContext(a->module_ctx, 0) : type;
                _llvalue_set((enode)n, entry_alloca(a, alloca_type, id));
                LLVMPositionBuilderAtEnd(B, current_block);

                if (n->autype->src && n->autype->src->src) {
                    etype t1 = etype_prep(a, n->autype->src->src);
                }
                etype src = etype_prep(a, n->autype->src);
                // declare local variable for debugger
                emit_debug_variable(a, n, 0, 0);
            }
        } else if (is_func(au->context)) {
            verify(_llvalue((enode)n), "expected evar to be set for arg");
            verify(isa(t) == typeid(evar) || isa(t) == typeid(enode), "expected evar/enode instance for arg");
            // an inlay struct arrives by value: it is already loaded
            n->loaded = au->is_explicit_ref ? au->src->is_c :
                (!is_struct(au_arg_type((Au)au)) || au->is_inlay);
            /*
            bool is_struct_type = is_struct(au_arg_type((Au)au));
            bool is_class_param = !au->is_explicit_ref && !is_struct_type &&
                au_arg_type((Au)au) && au_arg_type((Au)au)->is_class;
            if (is_class_param) {
                // class-type parameters may be reassigned — give them an entry-block
                // alloca so assignments update the local pointer rather than corrupting
                // the original object. mark is_local so hold/drop is skipped on reassign
                // (params are borrowed, not owned, by the callee).
                LLVMBasicBlockRef cur_block   = LLVMGetInsertBlock(B);
                LLVMBasicBlockRef entry_block = LLVMGetEntryBasicBlock(
                    LLVMGetBasicBlockParent(cur_block));
                LLVMValueRef first_instr = LLVMGetFirstInstruction(entry_block);
                if (first_instr)
                    LLVMPositionBuilderBefore(B, first_instr);
                else
                    LLVMPositionBuilderAtEnd(B, entry_block);
                LLVMTypeRef ptr_ty = LLVMPointerTypeInContext(a->module_ctx, 0);
                char id[256];
                snprintf(id, sizeof(id), "evar_%s", au->ident ? au->ident : "param");
                LLVMValueRef raw_param = n->value;
                n->value  = LLVMBuildAlloca(B, ptr_ty, id);
                n->loaded = false;
                LLVMBuildStore(B, raw_param, n->value);
                LLVMPositionBuilderAtEnd(B, cur_block);
                evar lv = instanceof(t, evar);
                if (lv) lv->is_local = true;
            } else {
                n->loaded = au->is_explicit_ref ? false : !is_struct_type;
            }*/
        }

        return;
    }

    if (!au->is_alias && !au->is_pointer && !au->is_funcptr && (is_rec(t) || au->is_union)) {
        array cl = (au->is_union || au->is_struct) ? a(t) : etype_class_list(t);
        bool multi_Au = len(cl) > 1 && cl->origin[0] == etypeid(Au);
        int count = 0;
        int index = 0;
        int af_idx = 1;   // 1-based af-bit slot; advances only for accessible (non-intern)
                          // members → identical across modules (interns are stripped on import)
        each(cl, etype, tt) {
            if (!multi_Au || tt->autype != typeid(Au))
                for (int i = 0; i < tt->autype->members.count; i++) {
                    Au_t m = (Au_t)tt->autype->members.origin[i];
                    if (m->member_type == AU_MEMBER_VAR && !m->is_static && !m->is_elaborate && !m->is_override)
                        count++;
                }

            if (is_class(t) && (!multi_Au || tt->autype != typeid(Au)))
                count++; // u8 Type_interns[isize]
        }

        // Au uses declare_base: has fn but no af_bits.
        // Au-native (define_class) + Silver-defined classes use declare_class*: fn + af_bits.
        // Manually-registered types (Au_t, collective_abi): no prefix.
        bool is_class_type = is_class(t) && !au->is_system && !au->is_schema;
        bool has_fn_only   = is_class_type && (au == typeid(Au));
        bool has_fbits     = is_class_type && !has_fn_only &&
                             (au->is_au_native || au->module != typeid(Au)->module);

        LLVMTypeRef* fbits_type = null;
        if (has_fbits) {
            count += 2; // fn ptr + fbits struct
            char fbits_name[256];
            snprintf(fbits_name, sizeof(fbits_name), "%s_fbits", au->ident);
            ll_field fbits_fields[] = {
                { .bits = 64 }, { .bits = 64 }, { .bits = 64 }, { .bits = 64 } };
            fbits_type = ll_named_raw(a, fbits_name, fbits_fields, 4, false);
        } else if (has_fn_only) {
            count += 1; // fn ptr only
        }

        ll_field* struct_members = calloc(count + 2, sizeof(ll_field));
        etype    e_handle = etype_prep(a, typeid(handle));
        int      ilargest = 0;
        unsigned union_align = 1; // track max alignment of union members

        if (has_fbits) {
            struct_members[0].e       = e_handle; // fn
            struct_members[1].percore = fbits_type;
            index = 2;
        } else if (has_fn_only) {
            struct_members[0].e = e_handle; // fn
            index = 1;
        }

        each(cl, etype, tt) {
            etype tt_entry = u(etype, tt);
            Au    tt_info  = head(tt_entry);
            //if (len(cl) > 1 && tt->autype == typeid(Au)) break;
            int prop_index = 0;

            // two passes: accessible vars first, then intern vars
            // this ensures intern members sit at the end (matching isize block position)
            for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < tt->autype->members.count; i++) {
                Au_t m = (Au_t)tt->autype->members.origin[i];
                etype m_entry = u(etype, m);
                Au    m_info  = m_entry ? head(m_entry) : null;

                if (is_func((Au)m)) {

                    if (pass == 1) continue;
                    etype_create(a, m->rtype);
                    etype_implement(u(etype, m->rtype), false);

                    arg_types (m, t) {
                        if (t->is_pointer && t->src && !u(etype, t)) {
                            etype_create(a, t->src);
                            etype_implement(u(etype, t->src), false);
                            etype_ptr(a, t->src, null);
                        }
                        etype_create(a, t);
                        etype_implement(u(etype, t), false);
                    }

                    etype_create(a, m);
                    etype_implement(u(etype, m), false);
                }
                else if (m->member_type == AU_MEMBER_VAR) {
                    if (m->is_elaborate || m->is_override) {
                        // elaborate: retype an inherited slot (no new storage).
                        // override: redeclare an inherited member to provide a
                        // different default initializer (no new storage).
                        // both reuse the base class's slot index — the subclass
                        // member is metadata only.
                        Au_t base_m = find_member(tt->autype->context, m->ident, AU_MEMBER_VAR, 0, true);
                        if (base_m) {
                            m->member_index = base_m->member_index;
                            m->af_index     = base_m->af_index;
                        }
                        continue;
                    }
                    bool is_intern = m->access_type == interface_intern;
                    if (( is_intern && pass == 0) ||
                        (!is_intern && pass == 1))
                        continue;

                    if (m->is_static ) {
                        if (pass == 1) continue;
                        if (m->is_c && m->is_static) continue;
                        // reuse an existing global if one was already
                        // emitted by evar_init for this static member;
                        // otherwise LLVM auto-disambiguates duplicates
                        // (e.g. Layout_defaults vs Layout_defaults.1) and
                        // writes go to one global while metadata uses
                        // the other.
                        // named by the declaring class: one global per static
                        string c_name = f(string, "%s_%s", tt->autype->ident, m->ident);
                        symbol c_id = storage_id(a, m, c_name->chars);
                        evar static_node = u(evar, m) ?
                            u(evar, m) : evar(mod, a, autype, m, loaded, false);
                        ll_global(a, (enode)static_node, u(etype, m->src), c_id,
                            a->is_Au_import, true, !a->is_Au_import);

                    } else {
                        Au_t src = m->src;
                        if (multi_Au && tt->autype == typeid(Au))
                            continue;

                        verify(src, "no src type set for member %o", m);
                        etype_create(a, src);
                        if (!is_class(src))
                            etype_implement(u(etype, src), false);

                        // get largest union member
                        Au src_info = head(src);
                        etype s = u(etype, src);
                        ll_field* f = &struct_members[index];
                        if (m->is_explicit_ref) {
                            // ref T fields: laid out as a pointer in the struct.
                            // src is unwrapped to T, so wrap it back to T* for the LLVM type.
                            f->e = pointer(a, (Au)src);
                        } else if (m->is_inlay) {
                            f->e   = s;
                            f->raw = src->is_class;
                        } else
                            f->e = s;

                        LLVMTypeRef cur = ll_field_at(a, f, 0);
                        if (!src->abi_size && cur) {
                            int base_size = LLVMABISizeOfType(ll_td(a), cur);
                            if (base_size) src->abi_size = base_size * 8;
                        }

                        f->elements = m->elements;
                        f->arr      = m->elements > 0;
                        cur = ll_field_at(a, f, 0);

                        verify(cur, "no lltype found for member %s.%s", au->ident, m->ident);
                        int abi_member  = LLVMABISizeOfType(ll_td(a), cur);
                        if (!abi_member && a->import_c) {
                            // C-imported opaque/union members may have zero size; skip
                            m->member_index = index++;
                            continue;
                        }
                        verify(abi_member, "type has no size: %s.%s", au->ident, m->ident);
                        m->typesize = abi_member;
                        if (au->is_union) {
                            unsigned mem_align = LLVMABIAlignmentOfType(ll_td(a), cur);
                            if (abi_member > ilargest)
                                ilargest = abi_member;
                            if (mem_align > union_align)
                                union_align = mem_align;
                            if (au->ident && strcmp(au->ident, "v4l2_format") == 0)
                                printf("v4l2_format union member %s size=%d align=%u\n",
                                    m->ident ? m->ident : "?", abi_member, mem_align);
                        }
                        // member_index = LLVM struct-field ordinal (storage/GEP); advances for
                        // every laid-out member (union members alias slot 0).
                        m->member_index = au->is_union ? 0 : index;
                        index++;
                        // af_index = af-bit slot; only accessible (non-union, non-intern) members.
                        // a struct has no af bits: an index there writes past it
                        if (!(au->is_union || is_intern || au->is_struct))
                            m->af_index = af_idx++;
                    }
                }
            }
            }

            // set icount for this level (needed for fbits_index across modules)
            {
                int ic = 0;
                for (int i = 0; i < tt->autype->members.count; i++) {
                    Au_t m = (Au_t)tt->autype->members.origin[i];
                    if (m->member_type == AU_MEMBER_VAR && !m->is_static &&
                        m->access_type == interface_intern)
                        ic++;
                }
                if (!tt->autype->icount) tt->autype->icount = ic;
            }

            // lets define this as a form of byte accessible opaque.
            if (is_class(t) && (!multi_Au || tt->autype != typeid(Au))) {
                struct_members[index].e        = etypeid(u8);
                struct_members[index].arr      = true;
                struct_members[index].elements = tt->autype->isize;
                index++;
            }
        }
        verify(count == index, "member indexing mismatch on %o", t);

        etype type_t_ptr = null;
        if (is_class(t) && au != etypeid(Au_t) &&
           !au->is_system && !au->is_schema) {
            type_t_ptr = get_type_t_ptr(t);

        } else if (count == 0) {
            if (au->is_scalar && au->src) {
                etype scalar_src = etype_prep(a, au->src);
                etype_implement(scalar_src, false);
                struct_members[count++].e = scalar_src;
            } else {
                struct_members[count++].e = etypeid(u8);
            }
        }

        if (au->is_union) {
            count = 1;
            // round union size up to union_align and build body as an array of
            // integers of width=union_align bytes so LLVM picks up the correct
            // alignment. the raw [N x u8] representation has align=1 which
            // causes containing structs (e.g. v4l2_format with a pointer-holding
            // member) to miscompute sizeof vs the C kernel ABI.
            int padded = (ilargest + (int)union_align - 1) & ~((int)union_align - 1);
            int elem_bits = (int)union_align * 8;
            struct_members[0] = (ll_field) {
                .bits = elem_bits, .arr = true,
                .elements = padded / (int)union_align };
            if (au->ident && strcmp(au->ident, "v4l2_format") == 0)
                printf("v4l2_format union: ilargest=%d union_align=%u padded=%d body=[%d x i%d]\n",
                    ilargest, union_align, padded, padded / (int)union_align, elem_bits);
        }

        if (!_lltype_slot(t))
            return;   // id-only types (anonymous fn types) carry no body
        for (int ci = 0; ci < count; ci++)
            verify(ll_field_at(a, &struct_members[ci], 0),
                "etype_implement %s: member slot %d has null lltype",
                au->ident ? au->ident : "?", ci);
        ll_body(a, t, struct_members, count, au->is_c ? 0 : 1);

        // assign byte offsets to members so reflection (JSON parser, hold_members)
        // can do raw pointer arithmetic via mem->offset
        // only set offsets that haven't been explicitly assigned (current value 0);
        // C-defined types set their offsets via offsetof() at registration time
        // scalable-vector structs have no static layout — offsets stay unset.
        // offsets are accumulated manually: LLVM 22's LLVMOffsetOfElement asserts
        // (scalable TypeSize conversion) even on fixed-size structs
        if (!au->is_union && !has_scalable_vector(_lltype_slot(t))) {
            unsigned ecount = LLVMCountStructElementTypes(_lltype_slot(t));
            u64*     eoffs  = calloc(ecount, sizeof(u64));
            bool     packed = LLVMIsPackedStruct(_lltype_slot(t));
            u64      eoff   = 0;
            for (unsigned i = 0; i < ecount; i++) {
                LLVMTypeRef et = LLVMStructGetTypeAtIndex(_lltype_slot(t), i);
                if (!packed) {
                    unsigned al = LLVMABIAlignmentOfType(ll_td(a), et);
                    if (al) eoff = (eoff + al - 1) / al * al;
                }
                eoffs[i] = eoff;
                eoff += LLVMABISizeOfType(ll_td(a), et);
            }
            each(cl, etype, tt) {
                if (multi_Au && tt->autype == typeid(Au)) continue;
                for (int i = 0; i < tt->autype->members.count; i++) {
                    Au_t m = (Au_t)tt->autype->members.origin[i];
                    if (m->member_type != AU_MEMBER_VAR) continue;
                    if (m->is_static || m->is_elaborate) continue;
                    if (m->offset != 0) continue;
                    if (m->member_index < 0 || m->member_index >= (int)ecount)
                        continue;
                    m->offset = eoffs[m->member_index];
                }
            }
            free(eoffs);
        }

    } else if (is_enum(t)) {
        /*
        if (au->traits & AU_TRAIT_ENUM) {
            if (!lltype(t) && au->src)
                _lltype_set(t, lltype(u(etype, au->src)));
            au->typesize = au->src->typesize;
            for (int i = 0; i < au->members.count; i++) {
                Au_t mem = (Au_t)au->members.origin[i];
                if (mem->member_type != AU_MEMBER_ENUMV) continue;
                enode n = u(enode, mem);
                if (!n) {
                    // C-imported enum values have no enode — create one
                    Au lit = mem->value ? primitive(au->src, mem->value) : null;
                    int *lit_i = (int*)lit;
                    n = enode(mod, a, autype, mem, literal, lit);
                    etype_register(a, (Au)mem, (Au)hold(n), false);
                }
                if (n && !n->value) {
                    Au lit = n->literal;
                    if (!lit && mem->value && au->src)
                        lit = primitive(au->src, mem->value);
                    if (lit) {
                        enode prim = e_operand_primitive(a, lit);
                        n->value   = e_create(a, u(etype, au->src), (Au)prim, false)->value;
                        n->loaded  = true;
                    }
                }
            }
        }*/

        Au_t et = au->src;
        //static bool enum_processing = false;
        //if (enum_processing) {
        //    return; // safe for global usage
        //}
        //enum_processing = true;
        verify(et, "expected source type for enum %s", au);
        for (int i = 0; i < au->members.count; i++) {
            Au_t   m = (Au_t)au->members.origin[i]; // has ident, and value set (required)
            Au_t isa_type = isa(u(etype, m));
            if (!u(etype, m)) {
                etype_register(a, (Au)m, (Au)hold(with_value(null, enode(mod, a, loaded, false, autype, m))), false);
            }
            enode nn = (enode)u(etype, m);
            if (_llvalue(nn)) {
                //enum_processing = false;
                continue;
            }
            verify(m->value, "no value set for enum %s:%s", au->ident, m->ident);
            string n = f(string, "%s_%s", au->ident, m->ident);
            
            LLVMTypeRef tr = _lltype_slot(t);
            //LLVMValueRef G = a->is_Au_import ?
            //    LLVMFetchGlobal(a->module_ref, tr, n->chars) :
            //    LLVMAddGlobal(a->module_ref, tr, n->chars);
            
            //LLVMSetLinkage(G, a->is_Au_import ? LLVMExternalLinkage : LLVMInternalLinkage);
            //LLVMSetGlobalConstant(G, 1);
            if (!a->is_Au_import) {
                if (et == typeid(i32))
                    ll_const_int(a, nn, t, *((i32*)m->value), 1);
                else if (et == typeid(u32))
                    ll_const_int(a, nn, t, *((u32*)m->value), 0);
                else if (et == typeid(i16))
                    ll_const_int(a, nn, t, *((i16*)m->value), 1);
                else if (et == typeid(u16))
                    ll_const_int(a, nn, t, *((u16*)m->value), 0);
                else if (et == typeid(i8))
                    ll_const_int(a, nn, t, *((i8*)m->value), 1);
                else if (et == typeid(u8))
                    ll_const_int(a, nn, t, *((u8*)m->value), 0);
                else if (et == typeid(i64))
                    ll_const_int(a, nn, t, *((i64*)m->value), 1);
                else if (et == typeid(u64))
                    ll_const_int(a, nn, t, *((u64*)m->value), 0);
                else if (et == typeid(f32))
                    ll_const_real(a, nn, t, (double)*((f32*)m->value));
                else if (et == typeid(f64))
                    ll_const_real(a, nn, t, *((f64*)m->value));
                else
                    fault("unsupported enum value: %s", et->ident);

                nn->loaded = true;
            }
        }
        //enum_processing = false;
    } else if (is_func((Au)t)) {
        Au_t cl = isa(t);
        verify(cl == typeid(efunc), "expected efunc");
        //string n = is_rec(au->context) ?
        //    f(string, "%s_%s", au->context->ident, au->ident) : string(au->ident);
        cstr n = au->alt ? au->alt : au->ident;
        verify(n, "no name given to function");
        efunc fn = (efunc)t;

        // functions, on init, create the arg enodes from the model data
        // make sure the types are ready for use
        arg_list(au, arg) {
        }

        arg_types(au, arg_type) {
            etype t = u(etype, arg_type);
            if (t) {
                verify(t, "expected user data on type %s", arg_type->ident);
                etype_implement(t, false);
            }
        }

        // the return struct's body first: its C shape needs it
        etype rt9 = (au->rtype && !au->is_sret_thunk) ?
            u(etype, au->rtype) : null;
        if (rt9 && rt9->autype && rt9->autype->is_struct &&
                !rt9->autype->is_pointer) {
            etype_implement(rt9, false);
            ll_fn_retype(a, t, rt9);
        }
        if (a->internal_module && !a->is_Au_import && fn->has_code
                && au->module == a->autype && !au->is_c
                && !(au->traits & AU_TRAIT_MODINIT)) {
            au->alt = internal_symbol(a, n);
            n = au->alt;
        }
        ll_func(a, (enode)fn, t, n);

        // fill out enode values for our args type pointer
        // context type pointer (we register these on init)
        if (is_lambda(au))
            ll_param(a, fn->context_node, (enode)fn, 0); // context sits before the args


        Au_t au_target = (au->is_imethod || au->is_smethod) && au->args.count > 0 && au->args.origin ?
            (Au_t)au->args.origin[0] : null;


        fn->target = au_target ?
            hold(enode(mod, a, autype, au_target, arg_index, 0, loaded, true)) : null;

        // structs are a loaded:false target, with a struct interface (non-ptr)
        if (fn->target && is_struct((Au)au_target)) {
            fn->target->loaded = fn->target->autype->is_pointer;
        }

        if (fn->target) {
            Au_t target_type = au_arg_type((Au)fn->target->autype);
            if (target_type)
                etype_prep(a, target_type);
        }

        string label = f(string, "%s_entry", au->ident);
        bool is_user_implement = fn->autype->module == a->autype && fn->has_code;

        if (is_user_implement)
            ll_entry(a, (enode)fn, label->chars);

        bool global_public_fn = au->access_type != interface_intern;
        ll_linkage(a, (enode)fn,
            !global_public_fn && is_user_implement && !au->is_export ?
                LLVMInternalLinkage : LLVMExternalLinkage);



        int index = 0;
        arg_list(fn->autype, arg) {
            verify(arg != typeid(Au), "unexpected Au");
            evar t = u(evar, arg);
            if (!t) {
                bool is_explicit_ref = arg->is_explicit_ref;
                t = evar(mod, a, autype, arg, is_explicit_ref, is_explicit_ref, arg_index, index,
                    loaded, (!is_struct(arg->src) || arg->is_inlay) && !is_explicit_ref);
            }
            index++;
        }
    } else if (au->is_alias && is_ptr(au->src)) {
        etype src = etype_prep(a, au->src);
        if (!_lltype_slot(src))
            ll_ptr(a, src);
    }

    // classes can arrive re-implemented with typesize still unset (ptr view first);
    // let them size themselves once the struct body exists
    if (!was_implemented || (!au->typesize && au->is_class))
    if (!au->is_void && !is_opaque(au) && !is_func((Au)au) && _lltype_slot(t)) {
        // wrap as fixed-size array only when this Au is not itself a pointer.
        // is_pointer + elements = "pointer to N elements" (decayed array), lltype stays ptr.
        if (au->elements && !au->is_pointer && LLVMGetTypeKind(_lltype_slot(t)) != LLVMArrayTypeKind)
            ll_wrap_array(a, t, au->elements);
        /// /// /// /// /// /// /// /// /// /// /// /// /// /// /// /// ///
            // a class measured through its pointer slot must not define sizes —
            // the ptr etype can implement before the struct etype and would stamp
            // typesize = 8, under-allocating every instance
            bool ptr_view_of_class = au->is_class && !au->is_pointer &&
                LLVMGetTypeKind(_lltype_slot(t)) == LLVMPointerTypeKind;
            if (!ptr_view_of_class) {
                if (!au->abi_size)
                    au->abi_size   = LLVMABISizeOfType(ll_td(a), _lltype_slot(t)) * 8;
                if (!au->typesize || !au->is_au || au->is_c)
                    au->typesize = LLVMABISizeOfType(ll_td(a), _lltype_slot(t));
                if (!au->align_bits)
                    au->align_bits = LLVMABIAlignmentOfType(ll_td(a), _lltype_slot(t)) * 8;
            }
        }
}

void aether_build_user_initializer(aether a, etype m) { }
void aether_emit_override_init(aether a, enode alloc, Au_t override_member) { }
enode aether_build_attrib_value(aether a, evar var) { return null; }

// a literal register in asm text, as LLVM names it for a clobber:
// arm64 x/w -> x, vector v/q/d/s/h -> v; x86 gp and xmm/ymm/zmm
static string asm_register_name(cstr t) {
    static symbol x86[] = { "rax","rbx","rcx","rdx","rsi","rdi","rbp","rsp",
        "eax","ebx","ecx","edx","esi","edi", null };
    for (int i = 0; x86[i]; i++)
        if (strcmp(t, x86[i]) == 0) return string(t);
    int  n   = 0;
    char cls = t[0];
    if (cls == 'r' && isdigit((unsigned char)t[1])) {
        if (sscanf(t + 1, "%d", &n) == 1 && n >= 8 && n <= 15) return string(t);
        return null;
    }
    if ((cls == 'x' || cls == 'y' || cls == 'z') && strncmp(t + 1, "mm", 2) == 0 &&
        sscanf(t + 3, "%d", &n) == 1)
        return f(string, "xmm%d", n);
    if (strchr("xwvqdsh", cls) && isdigit((unsigned char)t[1]) &&
        sscanf(t + 1, "%d", &n) == 1 && n >= 0 && n <= 31) {
        if (cls == 'x' || cls == 'w') return n <= 30 ? f(string, "x%d", n) : null;
        return f(string, "v%d", n);
    }
    return null;
}

enode aether_e_asm(aether a, array body, array input_nodes, etype out_type, string return_name)
{
    emit_guard;
    a->is_const_op = false;
    bool has_out = out_type != null;
    int  n_in    = input_nodes ? len(input_nodes) : 0;

    if (a->no_build)
        return e_noop(a, has_out ? out_type : etypeid(none));

    // ---- check if return target is an input or a register ----
    int return_input = -1;

    if (return_name)
        for (int i = 0; i < n_in; i++) {
            Au input = get(input_nodes, i);
            enode n = instanceof(input, enode);
            verify (n, "unexpected member found in asm input: %o", input);
            if (strcmp(n->autype->ident, return_name->chars) == 0) {
                verify(return_input == -1,
                    "duplicate member of return found in asm input: %o", return_name);
                return_input = i;
            }
        }

    // ---- build asm text with $N replacement ----
    string buf = string(alloc, 1024);
    int    prev_line = -1;
    bool   dot_suffix = false;
    cstr   prev_chars = NULL;

    array input_names = array(alloc, len(input_nodes));
    each(input_nodes, enode, n)
        push(input_names, (Au)string(n->autype->ident));
    array clobbers = array(alloc, 16);

    // names : list for input_nodes [ i: object ] if instanceof[ i, enode ] select i

    for (int i = 0; i < len(body); i++) {
        token t = (token)get(body, i);

        bool new_line = prev_line >= 0 && t->line > prev_line;
        bool tight_dot = !new_line &&
            (strcmp(t->chars, ".") == 0 ||
             (prev_chars && strcmp(prev_chars, ".") == 0) ||
             (dot_suffix && isalnum((unsigned char)t->chars[0])));
        // newline between lines, space between tokens on same line unless the
        // target assembler needs a compact dotted suffix, e.g. ARM v0.4s.
        if (prev_line >= 0)
            append(buf, new_line ? "\n" : (tight_dot ? "" : " "));

        if (new_line)
            dot_suffix = false;
        prev_line = t->line;
        dot_suffix = tight_dot && (strcmp(t->chars, ".") != 0);

        // check if this token matches an input name
        int match = -1;
        for (int j = 0; j < n_in; j++) {
            string name = (string)get(input_names, j);
            if (strcmp(t->chars, name->chars) == 0) {
                match = j;
                break;
            }
        }

        if (match >= 0) {
            // replace with $index (inputs start at $1 if output, $0 if no output)
            int idx = has_out ? match + 1 : match;
            concat(buf, f(string, "$%d", idx));
            
        } else {
            concat(buf, (string)t);
            // a register the text names is scratch: clobber it, or the
            // allocator may place an "r" input in that same register
            string reg = asm_register_name(t->chars);
            if (reg && index_of(clobbers, (Au)reg) < 0)
                push(clobbers, (Au)reg);
        }
        prev_chars = t->chars;
    }

    // ---- build constraint string ----
    string constraint = string(alloc, 256);
    if (has_out) {
        if (return_input >= 0) {
            // output goes to a register
            append(constraint, "=r");
        } else {
            // output tied to a specific register (xmm0, rax, etc)
            concat(constraint, f(string, "={%s}", return_name->chars));
        }
    }
    for (int i = 0; i < n_in; i++) {
        if (len(constraint))
            append(constraint, ",");
        append(constraint, (has_out && i == return_input) ? "0" : "r");
    }
    // clobbers: the block writes memory through pointer inputs and uses
    // vector registers freely. without these, -O2 caches memory across
    // the asm (stale reads) and keeps live values in ymm regs we smash.
    if (len(constraint)) append(constraint, ",");
    append(constraint, "~{memory},~{cc}");
    each(clobbers, string, reg)
        concat(constraint, f(string, ",~{%o}", reg));
    for (int xi = 0; xi < 16; xi++)
        concat(constraint, f(string, ",~{ymm%d}", xi));

    // ---- build LLVM types ----
    LLVMTypeRef   ret    = has_out ? lltype(out_type) : LLVMVoidTypeInContext(a->module_ctx);
    LLVMTypeRef*  params = n_in ? calloc(n_in, sizeof(LLVMTypeRef)) : NULL;
    LLVMValueRef* args   = n_in ? calloc(n_in, sizeof(LLVMValueRef)) : NULL;

    for (int i = 0; i < n_in; i++) {
        enode op     = (enode)get(input_nodes, i);
        enode loaded = enode_value(op, false);
        params[i]    = LLVMTypeOf(_llvalue((enode)loaded));
        args[i]      = _llvalue((enode)loaded);
    }
    
    LLVMTypeRef fn_type = LLVMFunctionType(ret, params, n_in, false);

    // the dialect follows the TARGET, not this compiler's host: intel is an
    // x86 notion, and stamping it on a cross build to arm emits a
    // .intel_syntax directive the arm assembler rejects
    bool x86_target = a->target_triple ?
        (strstr(a->target_triple, "x86_64") != NULL ||
         strstr(a->target_triple, "i686")   != NULL ||
         strstr(a->target_triple, "i386")   != NULL) :
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
        true;
#else
        false;
#endif
    LLVMInlineAsmDialect dialect = x86_target ?
        LLVMInlineAsmDialectIntel : LLVMInlineAsmDialectATT;

    // ---- create inline asm ----
    LLVMValueRef asm_val = LLVMGetInlineAsm(
        fn_type,
        buf->chars,        len(buf),
        constraint->chars, len(constraint),
        true,              // side effects
        true,              // align stack
        dialect,
        false);            // can't throw

    // ---- call it ----
    LLVMValueRef result = LLVMBuildCall2(
        B, fn_type, asm_val,
        args, n_in,
        has_out ? "asm_out" : "");

    free(args);
    free(params);

    if (has_out)
        return with_value(result, enode(mod, a, autype, out_type->autype, loaded, true));
    
    return e_noop(a, etypeid(none));
}

enode enode_offset(enode ptr, etype offset_type, i64 index) { sequencer
    emit_guard;
    aether a = au_active(ptr->mod);
    if (a->no_build) return e_noop(a, (etype)ptr);
    
    LLVMValueRef base = _llvalue((enode)ptr);
    
    char N[32];
    sprintf(N, "%i_offset", seq);
    LLVMValueRef idx = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), index, true);
    LLVMValueRef result = LLVMBuildGEP2(B,
        lltype(offset_type), base, &idx, 1, N);
    
    return with_value(result, enode(mod, a, autype, au_arg_type((Au)ptr->autype), loaded, false));
}

// emit puts(msg) at the current builder position
static void emit_expect_puts(aether a, const char* msg) {
    emit_guard;
    LLVMTypeRef  i8p     = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef  i32_ty  = LLVMInt32TypeInContext(a->module_ctx);
    LLVMValueRef gstr    = LLVMBuildGlobalStringPtr(B, msg, "");
    LLVMTypeRef  puts_ty = LLVMFunctionType(i32_ty, &i8p, 1, 0);
    LLVMValueRef puts_fn = LLVMGetNamedFunction(a->module_ref, "puts");
    if (!puts_fn)
        puts_fn = LLVMAddFunction(a->module_ref, "puts", puts_ty);
    LLVMBuildCall2(B, puts_ty, puts_fn, &gstr, 1, "");
    // flush so the line survives an abort in the test body
    LLVMTypeRef  fflush_ty = LLVMFunctionType(i32_ty, &i8p, 1, 0);
    LLVMValueRef fflush_fn = LLVMGetNamedFunction(a->module_ref, "fflush");
    if (!fflush_fn)
        fflush_fn = LLVMAddFunction(a->module_ref, "fflush", fflush_ty);
    LLVMValueRef nullp = LLVMConstNull(i8p);
    LLVMBuildCall2(B, fflush_ty, fflush_fn, &nullp, 1, "");
}

// the module's count of failed tests, read by the report
static LLVMValueRef expect_failed_global(aether a) {
    LLVMTypeRef  i32_ty = LLVMInt32TypeInContext(a->module_ctx);
    LLVMValueRef g = LLVMGetNamedGlobal(a->module_ref, "silver_expect_failed");
    if (!g) {
        g = LLVMAddGlobal(a->module_ref, i32_ty, "silver_expect_failed");
        LLVMSetInitializer(g, LLVMConstInt(i32_ty, 0, 0));
        LLVMSetLinkage(g, LLVMInternalLinkage);
    }
    return g;
}

static bool is_expect_test(Au_t mem) {
    return mem->member_type == AU_MEMBER_FUNC &&
           mem->access_type == interface_expect &&
           mem->rtype == typeid(bool);
}

// the module's tests in source order, a class's where it is declared
static array expect_tests(Au_t module_base) {
    array res = array(alloc, 64);
    members(module_base, mem) {
        if (is_expect_test(mem)) push(res, (Au)mem);
        else if (mem->member_type == AU_MEMBER_TYPE && mem->is_class)
            members(mem, cm)
                if (is_expect_test(cm)) push(res, (Au)cm);
    }
    return res;
}

// SILVER_EXPECT is a test run: after module init, report and exit 0
static void emit_expect_exit(aether a) {
    emit_guard;
    if (a->strip_expect) return;
    LLVMTypeRef  i8p       = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef  getenv_ty = LLVMFunctionType(i8p, &i8p, 1, 0);
    LLVMValueRef getenv_fn = LLVMGetNamedFunction(a->module_ref, "getenv");
    if (!getenv_fn)
        getenv_fn = LLVMAddFunction(a->module_ref, "getenv", getenv_ty);
    LLVMValueRef key   = LLVMBuildGlobalStringPtr(B, "SILVER_EXPECT", "");
    LLVMValueRef env   = LLVMBuildCall2(B, getenv_ty, getenv_fn, &key, 1, "expect_env");
    LLVMValueRef isset = LLVMBuildICmp(B, LLVMIntNE, env, LLVMConstNull(i8p), "expect_on");
    LLVMValueRef fnv   = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    LLVMBasicBlockRef bb_exit = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.exit");
    LLVMBasicBlockRef bb_go   = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.go");
    LLVMBuildCondBr(B, isset, bb_exit, bb_go);
    LLVMPositionBuilderAtEnd(B, bb_exit);
    // a failed test was counted and the run went on
    int total = 0, skipped = 0;
    each(expect_tests(a->autype), Au_t, mem) {
        total++;
        arg_list(mem, arg) {
            etype at = etype_prep(a, au_arg_type((Au)arg));
            if (!at || !is_class(at)) { skipped++; break; }
        }
    }
    int ran = total - skipped;
    char buf[256];
    LLVMTypeRef  i32_t  = LLVMInt32TypeInContext(a->module_ctx);
    LLVMValueRef nfail  = LLVMBuildLoad2(B, i32_t, expect_failed_global(a), "expect_failed");
    LLVMValueRef anyf   = LLVMBuildICmp(B, LLVMIntNE, nfail, LLVMConstInt(i32_t, 0, 0), "expect_anyfail");
    LLVMBasicBlockRef bb_bad  = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.bad");
    LLVMBasicBlockRef bb_good = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.good");
    LLVMBuildCondBr(B, anyf, bb_bad, bb_good);
    LLVMPositionBuilderAtEnd(B, bb_bad);
    {
        LLVMTypeRef  i8p_t   = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMTypeRef  pf_ty   = LLVMFunctionType(i32_t, &i8p_t, 1, 1);
        LLVMValueRef pf_fn   = LLVMGetNamedFunction(a->module_ref, "printf");
        if (!pf_fn) pf_fn = LLVMAddFunction(a->module_ref, "printf", pf_ty);
        snprintf(buf, sizeof(buf), "[%s] expect: %%d/%d passed, %%d failed\n",
            a->autype->ident, ran);
        LLVMValueRef fmt   = LLVMBuildGlobalStringPtr(B, buf, "");
        LLVMValueRef npass = LLVMBuildSub(B, LLVMConstInt(i32_t, ran, 0), nfail, "");
        LLVMValueRef pargs[] = { fmt, npass, nfail };
        LLVMBuildCall2(B, pf_ty, pf_fn, pargs, 3, "");
        LLVMTypeRef  ff_ty = LLVMFunctionType(i32_t, &i8p_t, 1, 0);
        LLVMValueRef ff_fn = LLVMGetNamedFunction(a->module_ref, "fflush");
        if (!ff_fn) ff_fn = LLVMAddFunction(a->module_ref, "fflush", ff_ty);
        LLVMValueRef nullp = LLVMConstNull(i8p_t);
        LLVMBuildCall2(B, ff_ty, ff_fn, &nullp, 1, "");
        LLVMTypeRef  ex_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx), &i32_t, 1, 0);
        LLVMValueRef ex_fn = LLVMGetNamedFunction(a->module_ref, "exit");
        if (!ex_fn) ex_fn = LLVMAddFunction(a->module_ref, "exit", ex_ty);
        LLVMValueRef one = LLVMConstInt(i32_t, 1, 0);
        LLVMBuildCall2(B, ex_ty, ex_fn, &one, 1, "");
        LLVMBuildUnreachable(B);
    }
    LLVMPositionBuilderAtEnd(B, bb_good);
    // every test passed: the module is marked tested (a gated app's
    // reload waits on this mark)
    {
        LLVMTypeRef  i8p_t = LLVMPointerTypeInContext(a->module_ctx, 0);
        LLVMTypeRef  tm_ty = LLVMFunctionType(
            LLVMVoidTypeInContext(a->module_ctx), &i8p_t, 1, 0);
        LLVMValueRef tm_fn = LLVMGetNamedFunction(a->module_ref, "au_tested_mark");
        if (!tm_fn) tm_fn = LLVMAddFunction(a->module_ref, "au_tested_mark", tm_ty);
        LLVMValueRef mn = LLVMBuildGlobalStringPtr(B, a->autype->ident, "");
        LLVMBuildCall2(B, tm_ty, tm_fn, &mn, 1, "");
    }
    if (skipped)
        snprintf(buf, sizeof(buf), "[%s] expect: %d/%d passed (%d%%), %d skipped",
            a->autype->ident, ran, total, total ? (ran * 100) / total : 100, skipped);
    else
        snprintf(buf, sizeof(buf), "[%s] expect: %d/%d passed (100%%)",
            a->autype->ident, ran, total);
    emit_expect_puts(a, buf);
    LLVMTypeRef  i32_ty  = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef  exit_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx), &i32_ty, 1, 0);
    LLVMValueRef exit_fn = LLVMGetNamedFunction(a->module_ref, "exit");
    if (!exit_fn)
        exit_fn = LLVMAddFunction(a->module_ref, "exit", exit_ty);
    LLVMValueRef zero = LLVMConstInt(i32_ty, 0, 0);
    LLVMBuildCall2(B, exit_ty, exit_fn, &zero, 1, "");
    LLVMBuildUnreachable(B);
    LLVMPositionBuilderAtEnd(B, bb_go);
}

// module init tail: run expect tests when SILVER_EXPECT is set
static void emit_expect_tests(aether a, Au_t module_base, efunc f) {
    emit_guard;
    if (a->strip_expect) return;
    array tests = expect_tests(module_base);
    if (!len(tests)) return;
    push_scope(a, (Au)f, 13);
    LLVMTypeRef  i8p       = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef  getenv_ty = LLVMFunctionType(i8p, &i8p, 1, 0);
    LLVMValueRef getenv_fn = LLVMGetNamedFunction(a->module_ref, "getenv");
    if (!getenv_fn)
        getenv_fn = LLVMAddFunction(a->module_ref, "getenv", getenv_ty);
    LLVMValueRef key   = LLVMBuildGlobalStringPtr(B, "SILVER_EXPECT", "");
    LLVMValueRef env   = LLVMBuildCall2(B, getenv_ty, getenv_fn, &key, 1, "expect_env");
    LLVMValueRef isset = LLVMBuildICmp(B, LLVMIntNE, env, LLVMConstNull(i8p), "expect_on");
    LLVMValueRef fnv   = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    LLVMBasicBlockRef bb_run  = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.run");
    LLVMBasicBlockRef bb_skip = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.skip");
    LLVMBuildCondBr(B, isset, bb_run, bb_skip);
    LLVMPositionBuilderAtEnd(B, bb_run);
    // the runtime starts before the tests, as main would start it
    efunc fn_engage = (efunc)u(efunc,
        find_member(etypeid(Au)->autype, "engage", AU_MEMBER_FUNC, 0, false));
    if (fn_engage) {
        LLVMTypeRef  eng_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx), &i8p, 1, 0);
        LLVMValueRef nil    = LLVMConstNull(i8p);
        LLVMBuildCall2(B, eng_ty, _llvalue((enode)fn_engage), &nil, 1, "");
    }
    efunc fn_drop = (efunc)u(efunc,
        find_member(etypeid(Au)->autype, "drop", AU_MEMBER_FUNC, 0, false));
    each(tests, Au_t, mem) {
        efunc tf = (efunc)u(efunc, mem);
        if (!tf) continue;
        char buf[512], tname[256];
        bool inner = mem->context && mem->context != module_base;
        snprintf(tname, sizeof(tname), "%s%s%s", inner ? mem->context->ident : "",
            inner ? "." : "", mem->ident);
        // args must all be default-constructible classes
        bool constructible = true;
        arg_list(mem, arg) {
            etype at = etype_prep(a, au_arg_type((Au)arg));
            if (!at || !is_class(at)) { constructible = false; break; }
        }
        if (!constructible) {
            snprintf(buf, sizeof(buf), "[%s] expect: %s skipped (args not constructible)",
                module_base->ident, tname);
            emit_expect_puts(a, buf);
            continue;
        }
        tf->used = true;
        etype_implement((etype)tf, false);
        // the per-test lines are verbose detail; a run reports its tally
        if (a->verbose) {
            snprintf(buf, sizeof(buf), "[%s] expect: %s", module_base->ident, tname);
            emit_expect_puts(a, buf);
        }
        array vals = array(alloc, 8);
        arg_list(mem, arg) {
            etype at = etype_prep(a, au_arg_type((Au)arg));
            enode inst = e_init(a, e_alloc(a, at, false), null, null, null);
            push(vals, (Au)inst);
        }
        // the test's own objects are freed before its arguments are
        // dropped: a vk_context dropped first finds its buffers alive
        LLVMTypeRef  i32m_t   = LLVMInt32TypeInContext(a->module_ctx);
        LLVMTypeRef  mark_ty  = LLVMFunctionType(i32m_t, null, 0, 0);
        LLVMValueRef mark_fn  = LLVMGetNamedFunction(a->module_ref, "auto_mark");
        if (!mark_fn) mark_fn = LLVMAddFunction(a->module_ref, "auto_mark", mark_ty);
        LLVMTypeRef  freet_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx),
                                                 &i32m_t, 1, 0);
        LLVMValueRef freet_fn = LLVMGetNamedFunction(a->module_ref, "auto_free_to");
        if (!freet_fn) freet_fn = LLVMAddFunction(a->module_ref, "auto_free_to", freet_ty);
        LLVMValueRef pool_mark = LLVMBuildCall2(B, mark_ty, mark_fn, null, 0, "pool_mark");
        enode r = e_fn_call(a, tf, len(vals) ? vals : null, false, false);
        // a failure is counted; the tests after it still run
        LLVMValueRef ok = _llvalue((enode)e_create(a, etypeid(bool), (Au)r, false));
        LLVMValueRef fnv = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
        LLVMBasicBlockRef bb_f = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.failed");
        LLVMBasicBlockRef bb_c = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "expect.next");
        LLVMBuildCondBr(B, ok, bb_c, bb_f);
        LLVMPositionBuilderAtEnd(B, bb_f);
        snprintf(buf, sizeof(buf), "[%s] expect: %s failed", module_base->ident, tname);
        emit_expect_puts(a, buf);
        LLVMTypeRef  i32_t = LLVMInt32TypeInContext(a->module_ctx);
        LLVMValueRef gfail = expect_failed_global(a);
        LLVMValueRef cur   = LLVMBuildLoad2(B, i32_t, gfail, "");
        LLVMBuildStore(B, LLVMBuildAdd(B, cur, LLVMConstInt(i32_t, 1, 0), ""), gfail);
        LLVMBuildBr(B, bb_c);
        LLVMPositionBuilderAtEnd(B, bb_c);
        if (a->verbose) {
            snprintf(buf, sizeof(buf), "[%s] expect: %s passed", module_base->ident, tname);
            emit_expect_puts(a, buf);
        }
        LLVMBuildCall2(B, freet_ty, freet_fn, &pool_mark, 1, "");
        if (fn_drop)
            each(vals, Au, v)
                e_fn_call(a, fn_drop, a((enode)v), false, false);
    }
    // a test run ends in _exit: no atexit writes the report
    report_coverage(a);
    LLVMBuildBr(B, bb_skip);
    LLVMPositionBuilderAtEnd(B, bb_skip);
    pop_scope(a);
}

static bool is_export_fn(Au_t mem) {
    return mem->member_type == AU_MEMBER_FUNC &&
           mem->access_type == interface_export;
}

// SILVER_EXPORT ran the module's export funcs: report and exit 0.
// export funcs live in EVERY build — release bakes at full speed
static void emit_export_exit(aether a) {
    emit_guard;
    LLVMTypeRef  i8p       = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef  getenv_ty = LLVMFunctionType(i8p, &i8p, 1, 0);
    LLVMValueRef getenv_fn = LLVMGetNamedFunction(a->module_ref, "getenv");
    if (!getenv_fn)
        getenv_fn = LLVMAddFunction(a->module_ref, "getenv", getenv_ty);
    LLVMValueRef key   = LLVMBuildGlobalStringPtr(B, "SILVER_EXPORT", "");
    LLVMValueRef env   = LLVMBuildCall2(B, getenv_ty, getenv_fn, &key, 1, "export_env");
    LLVMValueRef isset = LLVMBuildICmp(B, LLVMIntNE, env, LLVMConstNull(i8p), "export_on");
    LLVMValueRef fnv   = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    LLVMBasicBlockRef bb_exit = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "export.exit");
    LLVMBasicBlockRef bb_go   = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "export.go");
    LLVMBuildCondBr(B, isset, bb_exit, bb_go);
    LLVMPositionBuilderAtEnd(B, bb_exit);
    char buf[256];
    snprintf(buf, sizeof(buf), "[%s] export: complete", a->autype->ident);
    emit_expect_puts(a, buf);
    LLVMTypeRef  i32_ty  = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef  exit_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx), &i32_ty, 1, 0);
    LLVMValueRef exit_fn = LLVMGetNamedFunction(a->module_ref, "exit");
    if (!exit_fn)
        exit_fn = LLVMAddFunction(a->module_ref, "exit", exit_ty);
    LLVMValueRef zero = LLVMConstInt(i32_ty, 0, 0);
    LLVMBuildCall2(B, exit_ty, exit_fn, &zero, 1, "");
    LLVMBuildUnreachable(B);
    LLVMPositionBuilderAtEnd(B, bb_go);
}

// a source file's FNV-1a hash as hex ("0" when unread)
static void export_source_hash(path f, char* out, int n) {
    snprintf(out, n, "0");
    if (!f) return;
    FILE* sf = fopen(f->chars, "rb");
    if (!sf) return;
    u64 h = 1469598103934665603ull;
    int c;
    while ((c = fgetc(sf)) != EOF) { h ^= (u64)(u8)c; h *= 1099511628211ull; }
    fclose(sf);
    snprintf(out, n, "%016llx", (unsigned long long)h);
}

// module init tail: run export funcs when SILVER_EXPORT is set —
// artifact producers, no pass/fail verification
static void emit_export_funcs(aether a, Au_t module_base, efunc f) {
    emit_guard;
    bool any = false;
    members(module_base, mem)
        if (is_export_fn(mem)) any = true;
    if (!any) return;
    push_scope(a, (Au)f, 13);
    LLVMTypeRef  i8p       = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef  getenv_ty = LLVMFunctionType(i8p, &i8p, 1, 0);
    LLVMValueRef getenv_fn = LLVMGetNamedFunction(a->module_ref, "getenv");
    if (!getenv_fn)
        getenv_fn = LLVMAddFunction(a->module_ref, "getenv", getenv_ty);
    LLVMValueRef key   = LLVMBuildGlobalStringPtr(B, "SILVER_EXPORT", "");
    LLVMValueRef env   = LLVMBuildCall2(B, getenv_ty, getenv_fn, &key, 1, "export_env");
    LLVMValueRef isset = LLVMBuildICmp(B, LLVMIntNE, env, LLVMConstNull(i8p), "export_on");
    LLVMValueRef fnv   = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    LLVMBasicBlockRef bb_run  = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "export.run");
    LLVMBasicBlockRef bb_skip = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "export.skip");
    LLVMBuildCondBr(B, isset, bb_run, bb_skip);
    LLVMPositionBuilderAtEnd(B, bb_run);
    efunc fn_drop = (efunc)u(efunc,
        find_member(etypeid(Au)->autype, "drop", AU_MEMBER_FUNC, 0, false));
    // each export runs once per source: a stamp of the hash of the
    // file it is written in, written after it ran (--export forces it)
    LLVMTypeRef  i32t   = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef  pp[2]  = { i8p, i8p };
    LLVMTypeRef  due_ty = LLVMFunctionType(i32t, pp, 2, 0);
    LLVMValueRef due_fn = LLVMGetNamedFunction(a->module_ref, "au_export_due");
    if (!due_fn) due_fn = LLVMAddFunction(a->module_ref, "au_export_due", due_ty);
    LLVMTypeRef  don_ty = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx), pp, 2, 0);
    LLVMValueRef don_fn = LLVMGetNamedFunction(a->module_ref, "au_export_done");
    if (!don_fn) don_fn = LLVMAddFunction(a->module_ref, "au_export_done", don_ty);
    members(module_base, mem) {
        if (!is_export_fn(mem)) continue;
        efunc tf = (efunc)u(efunc, mem);
        if (!tf) continue;
        char src_hash[32];
        export_source_hash(tf->source_file ? tf->source_file : a->module_file,
            src_hash, sizeof(src_hash));
        LLVMValueRef hash_v = LLVMBuildGlobalStringPtr(B, src_hash, "");
        char buf[512];
        // args must all be default-constructible classes
        bool constructible = true;
        arg_list(mem, arg) {
            etype at = etype_prep(a, au_arg_type((Au)arg));
            if (!at || !is_class(at)) { constructible = false; break; }
        }
        if (!constructible) {
            snprintf(buf, sizeof(buf), "[%s] export: %s skipped (args not constructible)",
                module_base->ident, mem->ident);
            emit_expect_puts(a, buf);
            continue;
        }
        tf->used = true;
        etype_implement((etype)tf, false);
        char key[512];
        snprintf(key, sizeof(key), "%s.%s", module_base->ident, mem->ident);
        LLVMValueRef key_v = LLVMBuildGlobalStringPtr(B, key, "");
        LLVMValueRef dargs[2] = { key_v, hash_v };
        LLVMValueRef due = LLVMBuildCall2(B, due_ty, due_fn, dargs, 2, "export_due");
        LLVMValueRef go  = LLVMBuildICmp(B, LLVMIntNE, due,
            LLVMConstInt(i32t, 0, 0), "export_go");
        LLVMBasicBlockRef bb_one  = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "export.one");
        LLVMBasicBlockRef bb_next = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "export.next");
        LLVMBuildCondBr(B, go, bb_one, bb_next);
        LLVMPositionBuilderAtEnd(B, bb_one);
        snprintf(buf, sizeof(buf), "[%s] export: %s", module_base->ident, mem->ident);
        emit_expect_puts(a, buf);
        array vals = array(alloc, 8);
        arg_list(mem, arg) {
            etype at = etype_prep(a, au_arg_type((Au)arg));
            enode inst = e_init(a, e_alloc(a, at, false), null, null, null);
            push(vals, (Au)inst);
        }
        e_fn_call(a, tf, len(vals) ? vals : null, false, false);
        if (fn_drop)
            each(vals, Au, v)
                e_fn_call(a, fn_drop, a((enode)v), false, false);
        LLVMBuildCall2(B, don_ty, don_fn, dargs, 2, "");
        LLVMBuildBr(B, bb_next);
        LLVMPositionBuilderAtEnd(B, bb_next);
    }
    LLVMBuildBr(B, bb_skip);
    LLVMPositionBuilderAtEnd(B, bb_skip);
    pop_scope(a);
}

static void static_initializer(aether a, Au_t mem) {
    evar var = u(evar, mem);
    if (!var || !var->initializer) return;
    if (!mem->is_persist) {
        build_user_initializer(a, u(etype, mem));
        return;
    }
    // Restored zeroes also override a declared default.
    LLVMTypeRef ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef ty = LLVMFunctionType(LLVMInt1TypeInContext(a->module_ctx), &ptr, 1, false);
    LLVMValueRef bound = LLVMGetNamedFunction(a->module_ref, "au_persist_bound");
    if (!bound) bound = LLVMAddFunction(a->module_ref, "au_persist_bound", ty);
    LLVMValueRef slot = _llvalue((enode)var);
    LLVMValueRef kept = LLVMBuildCall2(B, ty, bound, &slot, 1, "restored");
    LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
    LLVMBasicBlockRef fresh = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "default");
    LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "ready");
    LLVMBuildCondBr(B, kept, done, fresh);
    LLVMPositionBuilderAtEnd(B, fresh);
    build_user_initializer(a, u(etype, mem));
    LLVMBuildBr(B, done);
    LLVMPositionBuilderAtEnd(B, done);
}

AU_EXPORT none aether_build_module_initializer(aether a, enode init) {
    emit_guard;
    Au_t au = init->autype;
    if (!au->is_mod_init)
        return;

    a->direct = true;

    aether_eputs(a, f(string, "%o: initializing", a));

    // verify typeid(string) matches between compiler and runtime
    {
        efunc fn_check = efind(efunc, etypeid(Au), typeid_string);
        enode str_tid  = e_typeid(a, etypeid(string));
        e_fn_call(a, fn_check, a(str_tid), false, false);
    }

    if (a->coverage || a->timing)
        emit_coverage_register(a);

    efunc f = (efunc)u(efunc, au);
    Au_t  module_base = a->autype;

    efunc fn_module_lookup = efind(efunc, etypeid(Au), module_lookup);
    efunc fn_find_member   = efind(efunc, etypeid(Au), find_member);
    efunc fn_emplace       = efind(efunc, etypeid(Au), emplace_type);
    efunc fn_def_func      = efind(efunc, etypeid(Au), def_func);
    efunc fn_def_prop      = efind(efunc, etypeid(Au), def_prop);
    efunc fn_def_dflt      = efind(efunc, etypeid(Au), def_prop_default);
    efunc fn_def_enum      = efind(efunc, etypeid(Au), def_enum_value);
    efunc fn_def_arg       = efind(efunc, etypeid(Au), def_arg);
    efunc fn_def_meta      = efind(efunc, etypeid(Au), def_meta);
    efunc fn_def_type      = efind(efunc, etypeid(Au), def_type);
    efunc fn_push          = efind(efunc, etypeid(Au), push_type);

    efunc fn_def_test      = efind(efunc, etypeid(Au), def_test);

    push_scope(a, (Au)f, 12);

    // re-entry guard: the initializer is both a global constructor (dlopen of
    // an imported module) and called explicitly (main / dependent module
    // inits) — the second entry must be a no-op or types register twice.
    {
        LLVMTypeRef  i1g = LLVMInt1TypeInContext(a->module_ctx);
        LLVMValueRef gv  = LLVMAddGlobal(a->module_ref, i1g, "module_inited");
        LLVMSetInitializer(gv, LLVMConstInt(i1g, 0, 0));
        LLVMSetLinkage(gv, LLVMInternalLinkage);
        LLVMValueRef fnv     = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
        LLVMBasicBlockRef bb_done = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "init_done");
        LLVMBasicBlockRef bb_go   = LLVMAppendBasicBlockInContext(a->module_ctx, fnv, "init_go");
        LLVMValueRef was = LLVMBuildLoad2(B, i1g, gv, "inited");
        LLVMBuildCondBr(B, was, bb_done, bb_go);
        LLVMPositionBuilderAtEnd(B, bb_done);
        LLVMBuildRetVoid(B);
        LLVMPositionBuilderAtEnd(B, bb_go);
        LLVMBuildStore(B, LLVMConstInt(i1g, 1, 0), gv);
    }

    // run every imported module's initializer first (their re-entry guards
    // make repeats no-ops; shared modules already ran via their dlopen ctor).
    // this is what registers app/live modules' types in THIS process.
    if (a->import_inits) {
        LLVMTypeRef vfn = LLVMFunctionType(LLVMVoidTypeInContext(a->module_ctx), NULL, 0, false);
        each(a->import_inits, string, nm) {
            char sym[256];
            string init_name = module_initializer_symbol(nm);
            snprintf(sym, sizeof(sym), "%s", init_name->chars);
            LLVMValueRef fdep = LLVMGetNamedFunction(a->module_ref, sym);
            if (!fdep) fdep = LLVMAddFunction(a->module_ref, sym, vfn);
            LLVMBuildCall2(B, vfn, fdep, NULL, 0, "");
        }
    }

    // module's own published type id (etype container)
    enode module_type_id = e_typeid(a, (etype)a);

    // ---- NEW: emplace + push the module type itself FIRST ----
    u64 module_isize = 0;
    i32 module_icount = 0;
    members(module_base, mem) {
        if (mem->member_type == AU_MEMBER_VAR &&
            mem->access_type == interface_intern) {
            module_isize += mem->typesize;
            module_icount++;
        }
    }

    // NOTE: module has no context; its src is its base (usually Au/module base)
    e_fn_call(a, fn_emplace, a(
        module_type_id,
        e_null(a, etypeid(Au_t)), // no context
        e_null(a, etypeid(Au_t)), // no src on modules
        module_type_id, // bind to emodule container
        const_string(chars, module_identity(a)->chars),
        _i32(module_base->member_type),
        _u64(module_base->traits),
        _u64(module_base->typesize),
        _u64(module_isize),
        _i32(module_icount),
        module_base->source ? (Au)const_string(chars, module_base->source) : (Au)e_null(a, etypeid(symbol)),
        _i32(module_base->src_line)
    ), false, false);

    // define public functions at the module level; this effectively imports
    members(module_base, mem) {
        etype mdl = u(etype, mem);
        evar var_mdl2 = u(evar, mem);

        if (mem->is_system || mem->is_schema) continue;

        // strip_expect: expect members are not emitted at all
        if (a->strip_expect && is_func(mem) && mem->access_type == interface_expect)
            continue;

        if (is_func(mem) && mem->access_type != interface_intern) {
            efunc mf = (efunc)u(etype, mem);
            if (!mf) continue;
            mf->used = true;
            etype_implement((etype)mf, false);

            // register as module global
            enode fn = e_fn_call(a, fn_def_func, a(
                module_type_id,
                const_string(chars, mem->ident),
                e_typeid(a, u(etype, mem->rtype)),
                _u32(mem->member_type),
                _u32(mem->access_type),
                _u32(mem->operator_type),
                _u64(mem->traits),
                value(etypeid(ARef), _llvalue((enode)mf)),
                mem->alt ? (Au)const_string(chars, mem->alt) : (Au)e_null(a, etypeid(cstr)),
                _i32(mem->member_index),
                mem->meta.a ? e_typeid(a, u(etype, mem->meta.a)) : e_null(a, etypeid(Au_t)),
                mem->meta.b ? e_typeid(a, u(etype, (Au_t)mem->meta.b)) : e_null(a, etypeid(Au)),
                mem->source ? (Au)const_string(chars, mem->source) : (Au)e_null(a, etypeid(symbol)),
                _i32(mem->src_line),
                mem->meta.m ? e_typeid(a, u(etype, mem->meta.m)) : e_null(a, etypeid(Au_t)),
                mem->meta.member_b ? e_typeid(a, u(etype, mem->meta.member_b)) : e_null(a, etypeid(Au_t))
            ), false, false);

            arg_list(mem, arg) {
                // ref args cross as pointer typeids (primitives) or as
                // flag + bare src (structs: no ref_<T> typeid to import)
                bool ref_prim = arg->is_explicit_ref && arg->src->is_primitive;
                etype arg_type = ref_prim ?
                    pointer(a, (Au)arg->src) :
                    u(etype, arg->src);
                i64 arg_traits = (arg->is_explicit_ref && !ref_prim) ?
                    AU_TRAIT_EXPLICIT_REF : 0;
                e_fn_call(a, fn_def_arg, a(
                    fn,
                    const_string(chars, arg->ident),
                    e_typeid(a, arg_type),
                    _i64(arg_traits)
                ), false, false);
            }
        }

        if (u(evar, mem) && mem->access_type != interface_intern) {
            //aether_eputs(a, f(string, "%o: var", mem));
            evar mvar = (evar)u(evar, mem);
            mvar->used = true;
            etype_implement((etype)mvar, false);

            enode e_meta_b = e_null(a, etypeid(Au));
            if (mem->meta.b) {
                if (instanceof(mem->meta.b, Au_t))
                    e_meta_b = (enode)e_typeid(a, u(etype, (Au_t)mem->meta.b));
                else if (instanceof(mem->meta.b, shape)) {
                    shape s = (shape)mem->meta.b;
                    array indices = array(alloc, s->count);
                    for (i32 si = 0; si < s->count; si++)
                        push(indices, (Au)e_operand(a, _i64(s->data[si]), etypeid(i64)));
                    e_meta_b = eshape_from_indices(a, indices);
                }
            }
            enode prop_reg = e_fn_call(a, fn_def_prop, a(
                module_type_id,
                const_string(chars, mem->ident),
                e_typeid(a, u(etype, mem->rtype)), // this is the source.
                _u64(mem->traits),
                _u32(mem->rtype->offset), // offset?
                _u32(mem->rtype->abi_size),
                mem->is_persist ? value(etypeid(ARef), _llvalue((enode)mvar)) : e_null(a, null),
                mem->meta.a ? e_typeid(a, u(etype, mem->meta.a)) : e_null(a, etypeid(Au_t)),
                e_meta_b,
                _i32(fbits_index(mem->context, mem) + 1), // AF-bit slot (1-based; 0=unset)
                _i32(mem->access_type),
                mem->source ? (Au)const_string(chars, mem->source) : (Au)e_null(a, etypeid(symbol)),
                _i32(mem->src_line),
                mem->meta.m ? e_typeid(a, u(etype, mem->meta.m)) : e_null(a, etypeid(Au_t)),
                mem->meta.member_b ? e_typeid(a, u(etype, mem->meta.member_b)) : e_null(a, etypeid(Au_t))
            ), false, false);
            // the declared default rides the descriptor: reflection reads it
            if (mem->dflt)
                e_fn_call(a, fn_def_dflt, a(prop_reg, const_string(chars, mem->dflt)), false, false);
        }
    }

    
    // iterate through user-defined type id
    pairs(a->user_type_ids, i) {
        etype mdl     = instanceof(i->key,   etype);
        enode type_id = instanceof(i->value, enode);

        if (!mdl || !type_id)
            continue;

        Au_t mem = mdl->autype;

        bool is_class_t  = is_class(mdl);
        bool is_struct_t = is_struct(mdl);
        bool is_enum_t   = is_enum(mdl);
        bool is_alias_t  = mdl->autype->is_alias || (mdl->autype->is_pointer && !is_class_t);

        if (!is_class_t && !is_struct_t && !is_enum_t && !is_alias_t)
            continue;

        // intern classes still need emplace for typesize

        Au_t tau = mdl->autype;

        // classes may still be unsized here (ptr view implemented first, and
        // etype_implement early-returns on re-entry): size from the struct body.
        // a FRESH DataLayout is required — the module's cached a StructLayout
        // from before the body was set (setBody never invalidates the cache)
        if (!tau->typesize && tau->is_class) {
            etype ce = u(etype, tau);
            if (ce && _lltype_slot(ce) &&
                LLVMGetTypeKind(_lltype_slot(ce)) == LLVMStructTypeKind &&
                !has_scalable_vector(_lltype_slot(ce))) {
                char* dl_rep = LLVMCopyStringRepOfTargetData(ll_td(a));
                LLVMTargetDataRef fresh_td = LLVMCreateTargetData(dl_rep);
                tau->typesize = LLVMABISizeOfType(fresh_td, _lltype_slot(ce));
                if (!tau->abi_size)
                    tau->abi_size = tau->typesize * 8;
                if (!tau->align_bits)
                    tau->align_bits = LLVMABIAlignmentOfType(fresh_td, _lltype_slot(ce)) * 8;
                LLVMDisposeTargetData(fresh_td);
                LLVMDisposeMessage(dl_rep);
            }
        }

        // calculate internal size and count — ONLY interns that stay
        // unregistered pad here; registered interns carry their own offsets
        u64 isize = 0;
        i32 icount = 0;
        if (!is_alias_t) {
            members(tau, mem) {
                if (mem->member_type == AU_MEMBER_VAR &&
                    mem->access_type == interface_intern &&
                    (!mem->src || !mem->src->ident || mem->src->is_system ||
                     mem->src->is_c || !mem->src->is_class)) {
                    isize += mem->typesize;
                    icount++;
                }
            }
        }

        //aether_eputs(a, f(string, "%o: var", type_id->autype));
        if (!mdl->autype->typesize && !is_class_t) continue; // skip opaque types (e.g. GLFWwindow); classes still need ft copy

        // class/struct aliases: pass src as context so emplace_type's
        // memcpy(&type->ft, &context->ft, context->table_size) copies the
        // target's method table. primitive/enum aliases keep their
        // original context (nothing meaningful to inherit).
        bool alias_to_rec = is_alias_t && tau->src &&
                            (tau->src->traits & (AU_TRAIT_CLASS | AU_TRAIT_STRUCT));
        Au_t emplace_ctx = alias_to_rec ? tau->src : tau->context;
        // imported-but-unused C++ types never implement; register as null
        etype ctx_t = emplace_ctx ? u(etype, emplace_ctx) : null;
        if (ctx_t && !_lltype_slot(ctx_t)) ctx_t = null;
        etype src_t = tau->src ? u(etype, tau->src) : null;
        if (src_t && !_lltype_slot(src_t)) src_t = null;
        e_fn_call(a, fn_emplace, a(
            type_id,
            ctx_t ? e_typeid(a, ctx_t) : e_null(a, etypeid(Au_t)),
            src_t ? e_typeid(a, src_t) : e_null(a, etypeid(Au_t)),
            module_type_id,
            const_string(chars, tau->ident),
            _u64(tau->member_type),
            _u64(tau->traits),
            _u64(mdl->autype->typesize),
            _u64(isize),
            _i32(icount),
            tau->source ? (Au)const_string(chars, tau->source) : (Au)e_null(a, etypeid(symbol)),
            _i32(tau->src_line)
        ), false, false);

        // export class meta (e.g. GLSL<Au>)
        if (tau->meta.a) {
            enode meta_a_access = etype_access((etype)type_id, string("meta"));
            enode meta_a_field  = access(meta_a_access, string("a"));
            e_assign(a, meta_a_field, (Au)e_typeid(a, u(etype, tau->meta.a)), OPType__assign);
        }

        // C-imported types: size-only registration, no member/function metadata

        i64 max_ft_end = tau->context ? tau->context->table_size : 0;
        if (!tau->is_c)
        members(tau, mem) {
            // interns register; skip system types, remote C types, and
            // those without an id (nothing refcounted to drop in them).
            // an annotated member always registers: the meta IS its use
            if (mem->access_type == interface_intern && !mem->meta.m &&
                (mem->member_type != AU_MEMBER_VAR ||
                 !mem->src || !mem->src->ident || mem->src->is_system ||
                 mem->src->is_c || !mem->src->is_class))
                continue;

            if (is_func(mem)) {
                efunc mf = u(efunc, mem);
                mf->used = true;
                etype_implement((etype)mf, false);

                // an abstract method has no body to point at
                bool  abs9 = mem->is_abstract || mem->access_type == interface_abstract;
                enode fptr = abs9 ? e_null(a, etypeid(ARef)) : value(etypeid(ARef), _llvalue((enode)mf));

                enode e_mem = e_fn_call(a, fn_def_func, a(
                    type_id,
                    const_string(chars, mem->ident),
                    e_typeid(a, u(etype, mem->rtype)),
                    _u32(mem->member_type),
                    _u32(mem->access_type),
                    _u32(mem->operator_type),
                    _u64(mem->traits),
                    fptr,
                    mem->alt ? (Au)const_string(chars, mem->alt) : (Au)e_null(a, etypeid(cstr)),
                    _i32(mem->member_index),
                    mem->meta.a ? e_typeid(a, u(etype, mem->meta.a)) : e_null(a, etypeid(Au_t)),
                    mem->meta.b ? e_typeid(a, u(etype, (Au_t)mem->meta.b)) : e_null(a, etypeid(Au)),
                    mem->source ? (Au)const_string(chars, mem->source) : (Au)e_null(a, etypeid(symbol)),
                    _i32(mem->src_line),
                    mem->meta.m ? e_typeid(a, u(etype, mem->meta.m)) : e_null(a, etypeid(Au_t)),
                    mem->meta.member_b ? e_typeid(a, u(etype, mem->meta.member_b)) : e_null(a, etypeid(Au_t))
                ), false, false);

                // structs have no vtable — skip function pointer slot assignment
                if (!is_struct_t && !abs9) {
                LLVMTargetDataRef layout = LLVMGetModuleDataLayout(a->module_ref);
                i64 ptr = LLVMPointerSize(layout);
                int idx_adj = -1;
                int au_t_sz = etypeid(Au_t)->autype->typesize;
                i64 byte_offset = etypeid(Au_t)->autype->typesize +
                        ((mem->member_index + idx_adj) * ptr);
                LLVMValueRef offset = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), byte_offset, false);
                LLVMValueRef slot = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx), _llvalue((enode)type_id), &offset, 1, "ft_slot");
                enode fn_slot = with_value(slot, enode(mod, a, autype, typeid(ARef), loaded, false));
                e_assign(a, fn_slot, (Au)mf, OPType__assign);

                // track max ftable end for table_size update
                i64 ft_end = byte_offset - offsetof(struct _Au_f, ft) + ptr;
                if (ft_end > max_ft_end) max_ft_end = ft_end;
                }

                arg_list(mem, arg) {
                    // same ref-arg crossing convention as module free funcs
                    bool ref_prim = arg->is_explicit_ref && arg->src->is_primitive;
                    etype arg_type = ref_prim ?
                        pointer(a, (Au)arg->src) :
                        u(etype, arg->src);
                    i64 arg_traits = (arg->is_explicit_ref && !ref_prim) ?
                        AU_TRAIT_EXPLICIT_REF : 0;
                    e_fn_call(a, fn_def_arg, a(
                        e_mem,
                        const_string(chars, arg->ident),
                        e_typeid(a, arg_type),
                        _i64(arg_traits)
                    ), false, false);
                }

                if (is_lambda((Au)mem)) {
                    enode n = (enode)u(etype, mem);
                    verify(n->published_type, "expected published Au_t symbol for lambda");
                    e_assign(a, n->published_type, (Au)e_mem, OPType__assign);
                }

            } else if (mem->member_type == AU_MEMBER_VAR) {
                if (mem->is_system)
                    continue;
                enode e_meta_b = e_null(a, etypeid(Au));
                if (mem->meta.b) {
                    Au_t mb = (Au_t)instanceof(mem->meta.b, Au_t);
                    if (mb && mb->ident && !mb->is_system)
                        e_meta_b = (enode)e_typeid(a, u(etype, mb));
                    else if (instanceof(mem->meta.b, shape)) {
                        shape s = (shape)mem->meta.b;
                        array indices = array(alloc, s->count);
                        for (i32 si = 0; si < s->count; si++)
                            push(indices, (Au)e_operand(a, _i64(s->data[si]), etypeid(i64)));
                        e_meta_b = eshape_from_indices(a, indices);
                    }
                }

                // for attrib members, build the initializer and pass as value
                enode e_attrib_val = e_null(a, etypeid(ARef));
                if (mem->is_persist) {
                    evar var = u(evar, mem);
                    etype_implement((etype)var, false);
                    e_attrib_val = value(etypeid(ARef), _llvalue((enode)var));
                } else if (mem->is_attrib) {
                    evar var = u(evar, mem);
                    enode constructed = build_attrib_value(a, var);
                    if (constructed && _llvalue((enode)constructed)) {
                        efunc fn_hold = efind(efunc, etypeid(Au), hold);
                        if (fn_hold)
                            e_attrib_val = e_fn_call(a, fn_hold, a(constructed), false, false);
                    }
                }

                // a lambda signature is no registered type: canonical
                // reads its return type; importers see a lambda
                bool sig = mem->src && mem->src->is_lambda;
                etype prop_type = mem->is_explicit_ref ?
                    pointer(a, (Au)mem->src) :
                    sig ? etypeid(lambda) :
                    canonical(u(etype, mem->src));
                // ref members register as plain pointer types — the ref trait
                // would double-count the indirection on the importer side
                // (local convention is flag + BARE src; imported is ptr src)
                // structs lack ref_<T> typeids — keep the flag for them
                u64 prop_traits = mem->traits;
                if (mem->is_explicit_ref && mem->src->is_primitive)
                    prop_traits &= ~AU_TRAIT_EXPLICIT_REF;
                enode class_prop = e_fn_call(a, fn_def_prop, a(
                    type_id,
                    const_string(chars, mem->ident),
                    e_typeid(a, prop_type),
                    _u64(prop_traits),
                    _u32(mem->offset),
                    _u32(mem->abi_size),
                    e_attrib_val,
                    (mem->meta.a && mem->meta.a->ident && !mem->meta.a->is_system)
                        ? e_typeid(a, u(etype, mem->meta.a)) : e_null(a, etypeid(Au_t)),
                    e_meta_b,
                    _i32(fbits_index(mem->context, mem) + 1), // AF-bit slot (1-based; 0=unset)
                    _i32(mem->access_type),
                    mem->source ? (Au)const_string(chars, mem->source) : (Au)e_null(a, etypeid(symbol)),
                    _i32(mem->src_line),
                    mem->meta.m ? e_typeid(a, u(etype, mem->meta.m)) : e_null(a, etypeid(Au_t)),
                    mem->meta.member_b ? e_typeid(a, u(etype, mem->meta.member_b)) : e_null(a, etypeid(Au_t))
                ), false, false);
                // its declared default: a class's style text is read
                // across its bases
                if (mem->dflt)
                    e_fn_call(a, fn_def_dflt, a(class_prop,
                        const_string(chars, mem->dflt)), false, false);
            } else if (mem->member_type == AU_MEMBER_ENUMV) {
                static int seq = 0;
                seq++;
                etype_implement(u(etype, mem->context), false);
                enode val = (enode)u(enode, mem);

                // def_enum_value keeps the box forever: hold it, or
                // the pool reaps it and evalue reads recycled memory
                enode boxed = e_create(a, etypeid(Au), (Au)val, false);
                efunc fn_hold = efind(efunc, etypeid(Au), hold);
                e_fn_call(a, fn_hold, a(boxed), false, false);
                e_fn_call(a, fn_def_enum, a(
                    type_id,
                    const_string(chars, mem->ident),
                    boxed
                ), false, false);

            } else if (mem->member_type == AU_MEMBER_TYPE) {
                // not allowed (types embedded in types)
            } else {
                fault("unsupported member");
            }
        }

        // update table_size on schema so child emplace_type copies full ftable
        if (!tau->is_c && max_ft_end > 0) {
            LLVMValueRef ts_offset = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx),
                offsetof(struct _Au_f, table_size), false);
            LLVMValueRef ts_ptr = LLVMBuildGEP2(B, LLVMInt8TypeInContext(a->module_ctx),
                _llvalue((enode)type_id), &ts_offset, 1, "table_size_ptr");
            LLVMValueRef ts_slot = LLVMBuildBitCast(B, ts_ptr,
                LLVMPointerType(LLVMInt32TypeInContext(a->module_ctx), 0), "table_size_slot");
            LLVMValueRef ts_val = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), max_ft_end, false);
            LLVMBuildStore(B, ts_val, ts_slot);
            // propagate into the compiler's in-memory Au_t so child modules see correct table_size at compile time
            //if (!tau->table_size)
            tau->table_size = (u32)max_ft_end;
        }

        e_fn_call(a, fn_push, a(type_id, module_type_id), false, false);
    }

    // polymorphism works now
    a->direct = false;
    pop_scope(a);
    push_scope(a, (Au)f, 13);
    members(module_base, au) {
        if (au->member_type == AU_MEMBER_VAR) static_initializer(a, au);
    }

    // static class members with initializers also emit here, in module init.
    // (per-instance constructors deliberately skip statics — see build_init_preamble.)
    pairs(a->user_type_ids, ti) {
        etype mdl = instanceof(ti->key, etype);
        if (!mdl || !mdl->autype) continue;
        if (!is_class(mdl) && !is_struct(mdl)) continue;
        members(mdl->autype, smem) {
            if (smem->member_type != AU_MEMBER_VAR) continue;
            if (!smem->is_static) continue;
            static_initializer(a, smem);
        }
    }
    pop_scope(a);
    build_entrypoint(a, f);
}

AU_EXPORT statements aether_context_code(aether a) {
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        if (u(statements, ctx))
            return u(statements, ctx);
        break;
    }
    return null;
}

AU_EXPORT efunc aether_context_func(aether a) {
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        efunc f = (efunc)u(enode, ctx);
        if   (f) return f;
    }
    return null;
}

AU_EXPORT etype aether_context_class(aether a) {
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        etype ctx_u = u(etype, ctx);
        if (ctx->member_type == AU_MEMBER_TYPE && ctx->is_class)
            return ctx_u;
    }
    return null;
}

AU_EXPORT etype aether_context_struct(aether a) {
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        etype ctx_u = u(etype, ctx);
        if (ctx->member_type == AU_MEMBER_TYPE && ctx->is_struct)
            return ctx_u;
    }
    return null;
}

AU_EXPORT etype aether_context_model(aether a, Au_t type) {
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        etype ctx_u = u(etype, ctx);
        if (ctx->member_type == AU_MEMBER_TYPE && isa(ctx_u) == type)
            return ctx_u;
    }
    return null;
}

AU_EXPORT catcher context_catcher_depth(aether a, int depth) {
    int found = 0;
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        catcher ctx_u = u(catcher, ctx);
        if (ctx_u && ++found > depth) return ctx_u;
    }
    return null;
}

AU_EXPORT catcher context_catcher(aether a) {
    return context_catcher_depth(a, 0);
}

AU_EXPORT etype aether_context_record(aether a) {
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        etype ctx_u = u(etype, ctx);
        if (ctx->member_type == AU_MEMBER_TYPE && (ctx->is_struct || ctx->is_class))
            return ctx_u;
    }
    return null;
}

AU_EXPORT Au_t aether_top_scope(aether a) {
    Au_t open = null;
    each(a->lexical, Au_t, au_module) {
        if (!au_module->is_closed)
            open = au_module;
    }
    return open ? open : null;
}

AU_EXPORT none aether_push_scope(aether a, Au arg, int label) {
    emit_guard;
    Au_t au = au_arg(arg);
    Au_t auu = au;
    int mtype = au->member_type;

    while  (au &&
            au->member_type != AU_MEMBER_MODULE    &&
            au->member_type != AU_MEMBER_NAMESPACE &&
            au->member_type != AU_MEMBER_FUNC      &&
            au->member_type != AU_MEMBER_CAST      &&
            au->member_type != AU_MEMBER_GETTER    &&
            au->member_type != AU_MEMBER_SETTER    &&
            au->member_type != AU_MEMBER_OPERATOR  &&
            au->member_type != AU_MEMBER_CONSTRUCT &&
           !au->is_primitive &&
           !au->is_enum  &&
           !au->is_class && 
           !au->is_struct) {
        au = au->src;
    }

    verify(au, "invalid scope given: %o", arg);

    efunc prev_fn = context_func(a);

    if (!is_func(au) && au->src && (au->src->is_class || au->src->is_struct)) {
        au->src->reserved = label;
        push(a->lexical, (Au)au->src);
    } else {
        au->reserved = label;
        push(a->lexical, (Au)au);
    }

    statements st = u(statements, au);
    token peek = a->statement_origin ? a->statement_origin : aether_peek(a);
    // only a function's blocks run: a class body never does
    if (st && a->coverage && peek && aether_context_func(a)) {
        st->probe_id   = coverage_probe_open(a, peek);
        st->probe_line = peek->line;
        debug_emit(a);
        aether_emit_block_probe(a, st->probe_id);
    }

    // create DWARF lexical block for namespace scopes (loops, if/else blocks)
    // so that same-named variables in different scopes get distinct DILocalVariable entries
    if (st && a->debug && !a->no_build && mtype == AU_MEMBER_NAMESPACE && peek) {
        etype st_etype = u(etype, auu);
        if (st_etype && !_llscope(st_etype)) {
            llscope_set(st_etype, debug_create_lexical_block(a, peek->line, peek->column));
        }
    }

    efunc fn = context_func(a);
    if (fn && isa(fn) == typeid(efunc) && (fn != prev_fn) && !a->no_build) {
        // building core appends the entry block on first scope entry
        if (!_llentry((enode)fn) && fn->has_code && fn->autype->module == a->autype && _llvalue((enode)fn)) {
            string elabel = f(string, "%s_entry", fn->autype->ident);
            ll_entry(a, (enode)fn, elabel->chars);
        }
        // worker cores derive their own params for shared arg nodes
        if (a->core > 0 && _llvalue((enode)fn)) {
            LLVMValueRef fv     = _llvalue((enode)fn);
            int          offset = is_lambda((Au)fn->autype) ? 1 : 0;
            arg_list(fn->autype, arg) {
                enode av = (enode)u(etype, arg);
                if (av && instanceof(av, enode) && av->autype->member_type == AU_MEMBER_VAR)
                    _llvalue_set(av, LLVMGetParam(fv, av->arg_index + offset));
            }
            if (fn->target)
                _llvalue_set(fn->target, LLVMGetParam(fv, 0));
            if (fn->context_node)
                _llvalue_set(fn->context_node, LLVMGetParam(fv, 0));
        }
        // attach DWARF subprogram for debugger (breakpoints, stack frames)
        if (fn->has_code && fn->autype->module == a->autype)
            emit_debug_function(a, fn, false);
#ifdef _WIN32
        // pe: an importing module binds this through our export table, so a
        // method we define has to be named in it
        // hidden means the split build had to promote an internal function to
        // external linkage -- still module-private, so it stays unexported
        if (fn->has_code && fn->autype->module == a->autype && _llvalue((enode)fn) &&
            LLVMGetVisibility(_llvalue((enode)fn)) == LLVMDefaultVisibility)
            LLVMSetDLLStorageClass(_llvalue((enode)fn), LLVMDLLExportStorageClass);
#endif
        LLVMPositionBuilderAtEnd(B, _llentry((enode)fn));
        LLVMSetCurrentDebugLocation2(B, _lldbg((enode)fn));
        // preamble at the func declaration line
        if (a->debug) {
            token ot = fn->origin_token;
            emit_debug_loc(a, null, ot ? ot->line : 0, ot ? ot->column : 0);
        }
        // emit parameter debug variables (self, args) for LLDB locals view — skip for
        // synthetic functions (no origin_token): they have no DISubprogram, so their
        // param vars would scope to the compile unit (an invalid DILocation scope).
        if (fn->origin_token)
            emit_debug_params(a, fn);
        a->coverage_seq_local = null; // reset per-function __seq alloca
        if (a->timing && !fn->timing_start_value) {
            // one id space for every core: the counter lives on the root
            aether r = a->root ? a->root : a;
            pthread_mutex_lock(&timing_id_mtx);
            fn->timing_func_id = r->next_func_id++;
            pthread_mutex_unlock(&timing_id_mtx);
            fn->timing_start_value = emit_func_timing_start(a, fn->timing_func_id);
            if (a->coverage || a->timing)
                coverage_set_func_name(a, fn->timing_func_id, fn->autype->alt ? fn->autype->alt : fn->autype->ident);
        }

        // set debug location to first body statement BEFORE any user code
        // runs — otherwise sub-expression GEPs inherit the preamble line
        if (a->debug && a->statement_origin)
            emit_debug_loc(a, null, a->statement_origin->line, a->statement_origin->column);
    }
}

AU_EXPORT etype get_type_t_ptr(etype t);

static Au_t map_etype(aether a, symbol name, int *out_depth) {
    // a C keyword type names a silver primitive
    if (strcmp(name, "int")    == 0) return typeid(i32);
    if (strcmp(name, "char")   == 0) return typeid(i8);
    if (strcmp(name, "short")  == 0) return typeid(i16);
    if (strcmp(name, "float")  == 0) return typeid(f32);
    if (strcmp(name, "double") == 0) return typeid(f64);
    if (strcmp(name, "void")   == 0) return typeid(none);
    Au_t t = au_lookup(name);
    if (!t) return null;

    if (t->member_type == AU_MEMBER_TYPE) return t;
    if (t->member_type != AU_MEMBER_MACRO) return null;

    macro mac = (macro)u(macro, t);
    if (mac->autype->is_functional || len(mac->def) == 0) return null;

    token f = (token)first_element(mac->def);
    if (!f || eq(f, name)) return null;

    for (int i = 1; i < mac->def->count; i++) {
        if (!eq((token)mac->def->origin[i], "*")) return null;
        (*out_depth)++;
    }
    return map_etype(a, f->chars, out_depth);
}

// an object-like macro naming a type (#define T int) becomes its alias
AU_EXPORT none aether_macro_type(aether a, Au_t m) {
    if (!m || m->member_type != AU_MEMBER_MACRO || m->is_functional) return;
    int  depth = 0;
    Au_t base  = map_etype(a, m->ident, &depth);
    if (!base || base == m) return;
    m->member_type = AU_MEMBER_TYPE;
    m->src         = base;
    m->is_alias    = true;
    for (int i = 0; i < depth; i++)
        m->src = pointer(a, (Au)m->src)->autype;
    // sizeof reads the alias itself: it carries the size it names
    m->typesize = depth ? (u64)sizeof(void*) : m->src->typesize;
    // the type's etype replaces the one it had as a macro
    etype_register(a, (Au)m, (Au)hold(etype(mod, a, autype, m)), true);
}

AU_EXPORT none aether_import_models(aether a, Au_t ctx, bool au_mode) {
    // initialization table for has/not bits, controlling init and implement
    struct filter {
        bool init, impl;
        bool additional;
        bool is_func;
        bool func_xor;
        int  member_type;
        u32 has_bits;
        u32 not_bits;
    } filters[10] = {
        { true,  true,  false, false, false, 0, AU_TRAIT_PRIMITIVE, AU_TRAIT_POINTER | AU_TRAIT_FUNCPTR },
        { true,  true,  false, false, false, 0, AU_TRAIT_STRUCT | AU_TRAIT_SYSTEM, 0 },
        { true,  true,  false, false, false, 0, AU_TRAIT_PRIMITIVE | AU_TRAIT_POINTER, 0 },
        { true,  true,  false, false, false, 0, AU_TRAIT_PRIMITIVE, 0 },
        { true,  true,  false, false, false, 0, AU_TRAIT_ENUM,   0 },
        { true,  false, false, false, false, 0, AU_TRAIT_UNION,  0 },
        { true,  false, false, false, false, 0, AU_TRAIT_STRUCT, 0 },
        { true,  false, false, false, false, 0, AU_TRAIT_CLASS,  0 },
        { false, true,  true,  false, false, 0, 0, 0 }, // lets run through non-functions
        { false, true,  true,  true,  false, 0, 0, 0 }  // now implement functions, whose args will always be implemented
    };

    a->import_c = !au_mode;
    if (a->import_c)
        return;

    for (int filter = 0; filter < 10; filter++) {
        struct filter* ff = &filters[filter];
        for (num i = 0; i < ctx->members.count; i++) {
            Au_t m  =  (Au_t)ctx->members.origin[i];
            
            //if (m->module != ctx)
            //    continue;


            if (ff->member_type && ff->member_type != m->member_type) continue;
            if (m->member_type == AU_MEMBER_ENUMV) continue; // enum values handled via their enum type's etype_implement

            bool is_func = m->member_type == AU_MEMBER_FUNC || m->member_type == AU_MEMBER_GETTER ||
                           m->member_type == AU_MEMBER_SETTER ||
                           m->member_type == AU_MEMBER_CAST || m->member_type == AU_MEMBER_OPERATOR;
            bool p0      = (ff->has_bits & m->traits) == ff->has_bits;
            bool p1      = (ff->not_bits & m->traits) == 0;
            bool proceed = p0 && p1;

            if (ff->additional) {
                bool proceed = (is_func == ff->is_func) ^ ff->func_xor;
                if (!proceed) continue;
            }

            if (proceed) {

                if (ff->init || ff->impl) {
                    etype_create(a, m);
                }
                if (ff->impl) {
                    etype e = u(etype, m);
                    Au info = head(e);
                    etype_implement(e, false);
                }
            }
        }
    }

    aether_create_type_members(a, ctx);

    // typed macros to member type aliases
    members (ctx, m)
        aether_macro_type(a, m);

    a->import_c = false;
}

void aether_import_Au(aether a, string ident, Au lib) {

    a->current_import = (path)(instanceof(lib, Au_t) ? path(((Au_t)lib)->ident) : lib ? (path)lib : path("Au"));
    a->is_Au_import  = true;
    string  lib_name = lib && instanceof(lib, path) ? stem((path)lib) : null;
    Au_t    au_module = null;
    handle  lib_instance = null;


    if (instanceof(lib, path)) {
        au_module = find_module(ident->chars);
        if (!au_module) {
            string path_str = string(((path)lib)->chars);
            lib_instance = dlopen(cstring(path_str), RTLD_NOW);
            verify(lib_instance, "shared-lib failed to load: %o\n  %s", lib, dlerror());
            set(a->libs, path_str, (Au)lib_instance);
            au_module = find_module(ident->chars);
            if (!au_module) {
                // app/live modules have no registration constructor (the host
                // drives their init) — drive it here so an app module can be
                // imported for its classes (orbiter imports the emulators)
                char init_sym[256];
                string init_name = module_initializer_symbol(ident);
                snprintf(init_sym, sizeof(init_sym), "%s", init_name->chars);
                void (*mod_init)(void) = (void(*)(void))dlsym(lib_instance, init_sym);
                verify(mod_init, "module %o did not register and exports no %s",
                    ident, init_sym);
                mod_init();
                au_module = find_module(ident->chars);
            }
            verify(au_module, "module %o failed to register after load", ident);
        }
        // record for the emitted initializer: our module_init must call each
        // imported module's initializer at RUNTIME too — app/live modules have
        // no registration constructor, so without this their type globals stay
        // BLANK in the importing process (typesize 0 → header-sized allocs →
        // construction writes the full object over a 92-byte block: heap smash)
        if (au_module) {
            if (!a->import_inits) a->import_inits = array(16);
            push(a->import_inits, (Au)hold(ident));
        }

    } else if (!lib) {
        // Au is loaded already in global()
        au_module = global();
        set(a->libs, string("Au"), _bool(true));
    } else {
        Au_t t = isa(lib);
        if (t && t->ident && strcmp(t->ident, "Au_t") == 0) {
            au_module = (Au_t)lib;
        } else if (t == typeid(string)) {
            cstr built_in = cast(cstr, (string)lib);
            au_module = find_module(built_in);
        }
    }

    if (lib)
        push_scope(a, (Au)au_module, 15);

    a->import_module = au_module;

    if (!u(etype, typeid(Au))) {
        etype_ptr(a, etype(mod, a, autype, typeid(Au))->autype, null);
        etype_ptr(a, etype(mod, a, autype, typeid(Au_t))->autype, null);
    }

    aether_import_models(a, au_module, true);

    etype Au_t_ = u(etype, typeid(Au_t));
    etype lookup = u(etype, typeid(micro));
    etype_implement(lookup, false);

    if (!u(etype, (Au)au_module)) {
        emodule(mod, a, autype, au_module);
    }
    if (!lib) {
        // this causes a name-related error in IR
        Au_t f = find_member(au_module, "app", AU_MEMBER_TYPE, 0, false);
        verify(f, "could not import app abstract");

        if (!u(etype, f)) {
            etype t = etype(mod, a, autype, f);
            etype_register(a, (Au)f, (Au)hold(t), false);
            implement(t, false);
        }

        verify(f->context == typeid(Au), "expected Au type context");

        Au_t cov = find_member(au_module, "coverage", AU_MEMBER_TYPE, 0, false);
        if (cov) {
            if (!u(etype, cov)) {
                etype t = etype(mod, a, autype, cov);
                etype_register(a, (Au)cov, (Au)hold(t), false);
                implement(t, false);
            }
        }
    } else {

        // for imported libraries with required calls, we must invoke them here
        // when they crash, they crash us -- thats great because when 
        // we run silver in lldb we arrive at user code
        //
        // this is great for advancing language and foundation
        // once per build of the import: a library no newer than the mark
        // its passing tests left has passed them already
        path   libp   = instanceof(lib, path) ? (path)lib : null;
        path   tested = libp ? f(path, "%o.tested", libp) : null;
        bool   passed = tested && file_exists("%o", tested) &&
            modified_time(tested) >= modified_time(libp);
        // an import's tests run for a release build only
        if (lib_instance && !passed && a->release) {
            // its tests read their files from its share, as --test does
            char was[4096];
            bool back = getcwd(was, sizeof was) != NULL;
            path share = a->install
                ? f(path, "%o/share/%s", a->install, au_module->ident) : null;
            if (share && dir_exists("%o", share)) chdir(share->chars);
            // a test may drain the pool: only its own objects go
            i32 mark  = auto_mark();
            i32 under = auto_floor(mark);
            members(au_module, mem) {
                if (mem->member_type == AU_MEMBER_FUNC &&
                    mem->access_type == interface_expect &&
                    mem->rtype == typeid(bool) &&
                    mem->args.count == 0)
                {
                    bool (*fn)() = dlsym(lib_instance, mem->alt ? mem->alt : mem->ident);
                    verify(fn,   "[import %s] expect: not-found %s",   au_module->ident, mem->ident);
                    verify(fn(), "[import %s] expect: %s failed",      au_module->ident, mem->ident);
                    print       ("[import %s] expect: %s successful",  au_module->ident, mem->ident);
                }
            }
            auto_free_to(mark);
            auto_floor(under);
            if (back) chdir(was);
            // every one passed (a failure stops the build above)
            if (tested) save(tested, (Au)string("passed\n"), null);
        }

        au_module->is_closed = true;
    }
    a->is_Au_import  = false;
    a->import_module = null;

}

AU_EXPORT void aether_import_internal(aether a, string name, Au_t child) {
    if (!a->import_inits) a->import_inits = array(16);
    if (index_of(a->import_inits, (Au)name) >= 0) return;
    push(a->import_inits, (Au)hold(name));
    aether_import_Au(a, name, (Au)child);
}

AU_EXPORT void aether_llflag(aether a, symbol flag, i32 ival) {
    emit_guard;
    LLVMMetadataRef v = LLVMValueAsMetadata(
        LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), ival, 0));

    char sflag[64];
    memcpy(sflag, flag, strlen(flag) + 1);
    LLVMAddModuleFlag(a->module_ref, LLVMModuleFlagBehaviorError, sflag, strlen(sflag), v);
}


// phase-2 implement() gives every function an entry block; build_fn fills the
// body + terminator. A function that's implemented but never built (no body)
// is left as an empty, unterminated entry block — invalid IR that fails verify.
// Strip those stubs back to clean declarations (no blocks). Fully-built functions
// (terminated last block) and existing declarations are left alone.
static void strip_unbuilt_functions(LLVMModuleRef m) {
    emit_guard;
    for (LLVMValueRef fn = LLVMGetFirstFunction(m); fn; fn = LLVMGetNextFunction(fn)) {
        if (!LLVMGetFirstBasicBlock(fn)) continue;       // already a declaration
        bool incomplete = false;
        for (LLVMBasicBlockRef bb = LLVMGetFirstBasicBlock(fn); bb; bb = LLVMGetNextBasicBlock(bb))
            if (!LLVMGetBasicBlockTerminator(bb)) { incomplete = true; break; }
        if (!incomplete) continue;                       // fully built — keep
        LLVMBasicBlockRef bb = LLVMGetFirstBasicBlock(fn);
        while (bb) {
            LLVMBasicBlockRef nb = LLVMGetNextBasicBlock(bb);
            LLVMDeleteBasicBlock(bb);
            bb = nb;
        }
        LLVMLinkage lk = LLVMGetLinkage(fn);
        if (lk == LLVMInternalLinkage || lk == LLVMPrivateLinkage)
            LLVMSetLinkage(fn, LLVMExternalLinkage);
    }
}

static bool module_has_body(LLVMModuleRef m);

AU_EXPORT bool aether_emit(aether a, ARef ref_ll, ARef ref_bc) {
    emit_guard;
    path* ll = (path*)ref_ll;
    path* bc = (path*)ref_bc;
    cstr err = NULL;

    path c = path_cwd();

    // strip any function left as an unterminated stub (implemented but never built)
    // so the module verifies — without this a clean rebuild emits invalid IR.
    // every core carries its own stubs: the entry block is declared up front
    // but only the core that builds the body fills it in.
    for (int ci = 0; ci < ll_n(a); ci++)
        strip_unbuilt_functions(ll_mod(a, ci));

    if (a->internal_module && !target_is_pe(a)) {
        for (int i = 0; i < ll_n(a); i++) {
            LLVMModuleRef m = ll_mod(a, i);
            for (LLVMValueRef fn = LLVMGetFirstFunction(m); fn;
                    fn = LLVMGetNextFunction(fn))
                if (!LLVMIsDeclaration(fn) &&
                        LLVMGetLinkage(fn) == LLVMExternalLinkage)
                    LLVMSetVisibility(fn, LLVMHiddenVisibility);
            for (LLVMValueRef g = LLVMGetFirstGlobal(m); g;
                    g = LLVMGetNextGlobal(g))
                if (!LLVMIsDeclaration(g) &&
                        LLVMGetLinkage(g) == LLVMExternalLinkage)
                    LLVMSetVisibility(g, LLVMHiddenVisibility);
        }
    }

    // finalize DWARF debug info before emitting
    if (a->debug)
        for (int ci = 0; ci < ll_n(a); ci++)
            LLVMDIBuilderFinalize((LLVMDIBuilderRef)a->dbgs->origin[ci]);

    // build_dir is per-platform: a cross build must not write its .ll
    // beside the native one
    path bdir = a->build_dir ? a->build_dir : form(path, "%o/build", a->install);
    *ll = form(path, "%o/%o.ll", bdir, a);
    *bc = form(path, "%o/%o.bc", bdir, a);

    // a try's setjmp returns twice: locals written before a throw
    // must reach memory, so their loads and stores go volatile
    for (int ci = 0; ci < ll_n(a); ci++) {
        LLVMModuleRef m = ll_mod(a, ci);
        for (LLVMValueRef f = LLVMGetFirstFunction(m); f; f = LLVMGetNextFunction(f)) {
            if (LLVMIsDeclaration(f)) continue;
            bool twice = false;
            for (LLVMBasicBlockRef bb = LLVMGetFirstBasicBlock(f); bb && !twice; bb = LLVMGetNextBasicBlock(bb))
                for (LLVMValueRef in = LLVMGetFirstInstruction(bb); in && !twice; in = LLVMGetNextInstruction(in)) {
                    if (LLVMGetInstructionOpcode(in) != LLVMCall) continue;
                    LLVMValueRef callee = LLVMGetCalledValue(in);
                    size_t nl = 0;
                    const char* nm = callee ? LLVMGetValueName2(callee, &nl) : null;
                    if (nm && nl == 6 && memcmp(nm, "setjmp", 6) == 0) twice = true;
                }
            if (!twice) continue;
            for (LLVMBasicBlockRef bb = LLVMGetFirstBasicBlock(f); bb; bb = LLVMGetNextBasicBlock(bb))
                for (LLVMValueRef in = LLVMGetFirstInstruction(bb); in; in = LLVMGetNextInstruction(in)) {
                    LLVMOpcode op = LLVMGetInstructionOpcode(in);
                    if (op != LLVMLoad && op != LLVMStore) continue;
                    LLVMValueRef ptr = LLVMGetOperand(in, op == LLVMLoad ? 0 : 1);
                    if (ptr && LLVMIsAAllocaInst(ptr)) LLVMSetVolatile(in, 1);
                }
        }
    }

    // frame pointers: the crash walk and sample see every caller
    for (int ci = 0; ci < ll_n(a); ci++) {
        LLVMModuleRef  m  = ll_mod(a, ci);
        LLVMContextRef mc = LLVMGetModuleContext(m);
        for (LLVMValueRef f = LLVMGetFirstFunction(m); f; f = LLVMGetNextFunction(f))
            if (!LLVMIsDeclaration(f))
                LLVMAddAttributeAtIndex(f, LLVMAttributeFunctionIndex,
                    LLVMCreateStringAttribute(mc, "frame-pointer", 13, "all", 3));
    }

    bool validation_error = false;
    // dump before verbose check to catch crashes
    validation_error  = LLVMVerifyModule(a->module_ref, LLVMReturnStatusAction, &err);
    if (validation_error) {
        fprintf(stderr, "LLVM verify failed: %s\n", err ? err : "unknown");
        LLVMPrintModuleToFile(a->module_ref, "/tmp/crashing.ll", &err);
        fprintf(stderr, "dumped to /tmp/crashing.ll\n");
        fflush(stderr);
        return false;
    }

    // worker cores emit unverified otherwise: bad IR reaches ISel and
    // segfaults with no dump — verify each and name the .ll on failure
    for (int ci = 1; ci < ll_n(a); ci++) {
        LLVMModuleRef m = ll_mod(a, ci);
        if (!module_has_body(m)) continue;
        path cdir = a->build_dir ? a->build_dir : form(path, "%o/build", a->install);
        path cl   = form(path, "%o/%o.core%i.ll", cdir, a, ci);
        if (a->verbose) LLVMPrintModuleToFile(m, cstring(cl), &err);
        if (LLVMVerifyModule(m, LLVMPrintMessageAction, &err)) {
            LLVMPrintModuleToFile(m, cstring(cl), &err);
            fprintf(stderr, "LLVM verify failed on core %i — dumped %s\n", ci, cstring(cl));
            fflush(stderr);
            return false;
        }
    }
    verify (!LLVMPrintModuleToFile(a->module_ref, cstring(*ll), &err), "print-to-module: %s (path: %s)", err ? err : "unknown", cstring(*ll));
    //printf("wrote %s\n", cstring(*ll));
    //fflush(stdout);
    if (LLVMWriteBitcodeToFile(a->module_ref, cstring(*bc)) != 0)
        fault("LLVMWriteBitcodeToFile failed");
    validation_error  = LLVMVerifyModule(a->module_ref, LLVMReturnStatusAction, &err);
    validation_error |= LLVMVerifyModule(a->module_ref, LLVMPrintMessageAction, &err);
    if (validation_error) {
        fprintf(stderr, "LLVM verify failed: %s\n", err ? err : "unknown");
        LLVMPrintModuleToFile(a->module_ref, "/tmp/crashing.ll", &err);
        fprintf(stderr, "dumped to /tmp/crashing.ll\n");
        fflush(stderr);
        return false;
    }

    return true;
}

static path core_object(aether a, path obj_path, int core) {
    return f(path, "%o.core%i.o", obj_path, core);
}

// a module is worth emitting only if a body was built into it
static bool module_has_body(LLVMModuleRef m) {
    for (LLVMValueRef fn = LLVMGetFirstFunction(m); fn; fn = LLVMGetNextFunction(fn))
        if (LLVMCountBasicBlocks(fn)) return true;
    return false;
}

// extra objects for the link line, one per worker core that built code
// point codegen at another machine: llvm is a cross compiler, so every
// core emits objects for the device directly — no external llc step
AU_EXPORT none aether_set_target(aether a, symbol triple) {
    if (triple && (strstr(triple, "windows") || strstr(triple, "mingw")))
        g_target_pe = true;
    cstr err = NULL;
    LLVMTargetRef tref = null;
    char* t = strdup((cstr)triple);
    if (LLVMGetTargetFromTriple(t, &tref, &err)) {
        fault("no llvm target for %s: %s", triple, err ? err : "");
        return;
    }
    for (int i = 0; i < AU_CORES; i++)
        if (a->target_machines[i])
            LLVMDisposeTargetMachine((LLVMTargetMachineRef)a->target_machines[i]);
    a->target_triple = t;
    a->target_ref    = tref;
    // frameworks belong to the SDK being parsed, not to this machine. a cross
    // parse that kept the host's /System/Library/Frameworks read macOS headers
    // under a device triple and registered none of the framework's types
    // (AudioToolbox -> "found AudioQueueRef"); an apple device names its own,
    // and no other platform has frameworks at all
    if (a->target_sysroot)
        a->framework_paths = strstr(t, "apple")
            ? hold(a(f(path, "%o/System/Library/Frameworks", a->target_sysroot)))
            : hold(array(alloc, 1));
    // generic cpu and no feature string: the device names the arch, and a
    // host-specific cpu (x86-64-v3) is meaningless anywhere else
    // debian riscv64 is rv64gc/lp64d: without the extensions the objects
    // come out soft-float and will not link against its crt
    bool   rv    = strstr(t, "riscv") != NULL;
    symbol feats = rv ? "+m,+a,+f,+d,+c" : "";
    for (int i = 0; i < AU_CORES; i++)
        a->target_machines[i] = (ARef)LLVMCreateTargetMachine(
            tref, t, "generic", (cstr)feats,
            a->debug ? LLVMCodeGenLevelNone : LLVMCodeGenLevelAggressive,
            LLVMRelocPIC, LLVMCodeModelDefault);
    for (int i = 0; i < AU_CORES; i++)
        allvm_init_array((LLVMTargetMachineRef)a->target_machines[i]);
    // the object WRITER reads the module's own triple; without this it
    // falls back to the host and emits ELF for a windows machine
    for (int i = 0; i < AU_CORES; i++) {
        LLVMModuleRef m = ll_mod(a, i);
        if (!m) continue;
        LLVMSetTarget(m, t);
        char* dl = LLVMCopyStringRepOfTargetData(
            LLVMCreateTargetDataLayout((LLVMTargetMachineRef)a->target_machines[i]));
        if (dl) { LLVMSetDataLayout(m, dl); LLVMDisposeMessage(dl); }
    }
}

AU_EXPORT string aether_core_objects(aether a, path obj_path) {
    string s = string(alloc, 128);
    for (int i = 1; i < ll_n(a); i++) {
        if (!module_has_body(ll_mod(a, i))) continue;
        append(s, " ");
        append(s, core_object(a, obj_path, i)->chars);
    }
    return s;
}

// each core's module emits its own object; core 0 keeps obj_path
typedef struct { LLVMTargetMachineRef tm; LLVMModuleRef m; char* path; bool ok; bool asan; bool optimize; } emit_job;

// -O2: the module's own switch (off under --debug), run before codegen
static bool optimize_module(LLVMModuleRef m, LLVMTargetMachineRef tm) {
    LLVMPassBuilderOptionsRef o = LLVMCreatePassBuilderOptions();
    LLVMErrorRef e = LLVMRunPasses(m, "default<O2>", tm, o);
    LLVMDisposePassBuilderOptions(o);
    if (e) {
        char* msg = LLVMGetErrorMessage(e);
        fprintf(stderr, "O2 pass failed: %s\n", msg);
        LLVMDisposeErrorMessage(msg);
        return false;
    }
    return true;
}

// --asan: every defined function opts in, then the asan pass instruments
// the module in place (the old external clang step used to do this)
static bool asan_instrument(LLVMModuleRef m, LLVMTargetMachineRef tm) {
    unsigned kind = LLVMGetEnumAttributeKindForName("sanitize_address", 16);
    LLVMAttributeRef at = LLVMCreateEnumAttribute(LLVMGetModuleContext(m), kind, 0);
    for (LLVMValueRef fn = LLVMGetFirstFunction(m); fn; fn = LLVMGetNextFunction(fn))
        if (LLVMCountBasicBlocks(fn))
            LLVMAddAttributeAtIndex(fn, LLVMAttributeFunctionIndex, at);
    LLVMPassBuilderOptionsRef o = LLVMCreatePassBuilderOptions();
    LLVMErrorRef e = LLVMRunPasses(m, "asan", tm, o);
    LLVMDisposePassBuilderOptions(o);
    if (e) {
        char* msg = LLVMGetErrorMessage(e);
        fprintf(stderr, "asan pass failed: %s\n", msg);
        LLVMDisposeErrorMessage(msg);
        return false;
    }
    return true;
}

static void* emit_job_run(void* arg) {
    emit_job* j = (emit_job*)arg;
    char* err = NULL;
    if (j->asan && !asan_instrument(j->m, j->tm)) { j->ok = false; return null; }
    if (j->optimize && !optimize_module(j->m, j->tm)) { j->ok = false; return null; }
    j->ok = !LLVMTargetMachineEmitToFile(j->tm, j->m, j->path, LLVMObjectFile, &err);
    if (!j->ok && err) {
        fprintf(stderr, "emit .o failed: %s\n", err);
        LLVMDisposeMessage(err);
    }
    return null;
}

// each core owns its module and target machine, so the objects emit at once
AU_EXPORT bool aether_emit_object(aether a, path obj_path) {
    // every core has emitted: the timing names are complete now
    if (a->timing) finalize_timing_names(a);
    if (a->coverage) finalize_coverage_map(a);
    // the object writer reads the module's triple, and a module may have been
    // created after set_target — stamp every one right before it emits
    for (int i = 0; i < ll_n(a); i++) {
        LLVMModuleRef m = ll_mod(a, i);
        if (!m || !a->target_triple) continue;
        LLVMSetTarget(m, a->target_triple);
        // O2 folds struct offsets with the module's datalayout: without the
        // target's it uses llvm's default (i64 aligned to 4) and every C
        // struct with an i64 after an i32 lands its fields 4 bytes early
        LLVMTargetDataRef td = LLVMCreateTargetDataLayout((LLVMTargetMachineRef)a->target_machines[i]);
        char* dl = LLVMCopyStringRepOfTargetData(td);
        if (dl) { LLVMSetDataLayout(m, dl); LLVMDisposeMessage(dl); }
        LLVMDisposeTargetData(td);
        // the float ABI travels as a module flag, the way clang emits it
        if (strstr(a->target_triple, "riscv"))
            LLVMAddModuleFlag(m, LLVMModuleFlagBehaviorError, "target-abi", 10,
                LLVMMDStringInContext2(ll_ctx(a, i), "lp64d", 5));
    }
    emit_job  jobs[AU_CORES];
    pthread_t th  [AU_CORES];
    int       n = 0;
    for (int i = 0; i < ll_n(a); i++) {
        LLVMModuleRef m = ll_mod(a, i);
        if (i > 0 && !module_has_body(m)) continue;
        path p = i == 0 ? obj_path : core_object(a, obj_path, i);
        jobs[n].tm   = (LLVMTargetMachineRef)a->target_machines[i];
        jobs[n].m    = m;
        jobs[n].path = (char*)cstring(hold(p));
        jobs[n].ok   = false;
        jobs[n].asan = a->asan;
        jobs[n].optimize = !a->debug;
        n++;
    }
    for (int i = 1; i < n; i++)
        pthread_create(&th[i], null, emit_job_run, &jobs[i]);
    if (n) emit_job_run(&jobs[0]);
    bool ok = n ? jobs[0].ok : true;
    for (int i = 1; i < n; i++) {
        pthread_join(th[i], null);
        ok = ok && jobs[i].ok;
    }
    return ok;
}

AU_EXPORT void llvm_reinit(aether a) {
    emit_guard;
    LLVMDisposeBuilder  (B);
    LLVMDisposeDIBuilder(a->dbg_builder);
    LLVMDisposeModule   (a->module_ref);
    for (int i = 0; i < AU_CORES; i++)
        if (a->target_machines[i]) {
            LLVMDisposeTargetMachine((LLVMTargetMachineRef)a->target_machines[i]);
            a->target_machines[i] = null;
        }
    a->target_machine = null;
    LLVMContextDispose  (a->module_ctx);
    LLVMDisposeMessage  (a->target_triple);
    for (int i = 1; a->ctxs && i < a->ctxs->count; i++) {
        if (a->mods->origin[i]) LLVMDisposeModule((LLVMModuleRef)a->mods->origin[i]);
        if (a->ctxs->origin[i]) LLVMContextDispose((LLVMContextRef)a->ctxs->origin[i]);
    }

    a->module_ctx     = LLVMContextCreate();
    a->module_ref     = LLVMModuleCreateWithNameInContext(a->name->chars, a->module_ctx);
    a->dbg_builder    = LLVMCreateDIBuilder(a->module_ref);

    // one context + module per codegen core; types register into all of them
    a->ncores         = AU_CORES;
    a->ctxs           = hold(array(alloc, AU_CORES, unmanaged, true));
    a->mods           = hold(array(alloc, AU_CORES, unmanaged, true));
    a->ctxs->count    = AU_CORES;
    a->mods->count    = AU_CORES;
    a->dbgs           = hold(array(alloc, AU_CORES, unmanaged, true));
    a->files          = hold(array(alloc, AU_CORES, unmanaged, true));
    a->cus            = hold(array(alloc, AU_CORES, unmanaged, true));
    a->dbgs->count    = AU_CORES;
    a->files->count   = AU_CORES;
    a->cus->count     = AU_CORES;
    a->ctxs->origin[0] = (Au)a->module_ctx;
    a->mods->origin[0] = (Au)a->module_ref;
    a->dbgs->origin[0] = (Au)a->dbg_builder;
    for (int i = 1; i < AU_CORES; i++) {
        LLVMContextRef c = LLVMContextCreate();
        LLVMModuleRef  m = LLVMModuleCreateWithNameInContext(a->name->chars, c);
        a->ctxs->origin[i] = (Au)c;
        a->mods->origin[i] = (Au)m;
        a->dbgs->origin[i] = (Au)LLVMCreateDIBuilder(m);
    }
    B        = LLVMCreateBuilderInContext(a->module_ctx);
    a->target_triple  = LLVMGetDefaultTargetTriple();
#ifdef __APPLE__
    // llvm's default names the RUNNING os (macosx26.0); the linker's floor
    // is the sdk's, and every object then warns. one deployment for both
    {
        cstr t = a->target_triple;
        cstr m = strstr(t, "-macosx");
        if (!m) m = strstr(t, "-darwin");
        if (m) {
            char fixed[256];
            snprintf(fixed, sizeof(fixed), "%.*s-macosx13.0", (int)(m - t), t);
            a->target_triple = strdup(fixed);
        }
    }
#endif

    cstr err = NULL;
    if (LLVMGetTargetFromTriple(a->target_triple, &a->target_ref, &err))
        fault("error: %s", err);
    // release tunes for the host's own arch; x86 names are not features
    // on arm64 and strip its fp (NEON asm then fails to assemble)
    bool   x86   = strstr(a->target_triple, "x86_64") != NULL;
    bool   apple = strstr(a->target_triple, "apple")  != NULL;
    symbol cpu   = a->debug ? "generic" : x86 ? "x86-64-v3" :
                   apple ? "apple-m1" : "generic";
    symbol feats = a->debug ? "" : x86 ? "+avx2,+fma" : "";
    // a target machine carries per-compilation state: one per core
    for (int i = 0; i < AU_CORES; i++) {
        a->target_machines[i] = (ARef)LLVMCreateTargetMachine(
            a->target_ref, a->target_triple, cpu, feats,
            a->debug ? LLVMCodeGenLevelNone : LLVMCodeGenLevelAggressive,
            LLVMRelocPIC, LLVMCodeModelDefault);
        // FastISel (the -O0 fast path) segfaults in X86FastISel on
        // instructions it cannot select, and the emit worker takes the
        // build down silently. EnableFastISel=0 alone is not enough --
        // llvm force-picks it at CodeGenLevelNone -- so debug builds
        // at Less, where the full selector always runs
        LLVMSetTargetMachineFastISel((LLVMTargetMachineRef)a->target_machines[i], 0);
        allvm_init_array((LLVMTargetMachineRef)a->target_machines[i]);
    }
    a->target_machine = (LLVMTargetMachineRef)a->target_machines[0];
    // DataLayout caches struct layouts as it answers size queries — one per core
    for (int i = 0; i < AU_CORES; i++)
        a->target_datas[i] = (ARef)LLVMCreateTargetDataLayout(
            (LLVMTargetMachineRef)a->target_machines[i]);
    
    // the relative path should be from our cwd, i think.  all choices have loss but this one we can work with
    // silver compiles user code relative to the silver path, better this than having different projects
    //
    path rel = path_cwd();
    for (int i = 0; i < AU_CORES; i++)
        a->files->origin[i] = (Au)LLVMDIBuilderCreateFile(
            (LLVMDIBuilderRef)a->dbgs->origin[i],
            a->module_file->chars, len(a->module_file), rel->chars, len(rel));
    a->file = (LLVMMetadataRef)a->files->origin[0];
    a->current_file = a->file;

    a->target_data = (LLVMTargetDataRef)a->target_datas[0];
#ifndef NDEBUG
    aether_init_listen(a);
#endif
    if (a->debug) {
        for (int i = 0; i < AU_CORES; i++) {
            LLVMDIBuilderRef  db = (LLVMDIBuilderRef)a->dbgs->origin[i];
            LLVMModuleRef     m  = (LLVMModuleRef)   a->mods->origin[i];
            LLVMContextRef    c  = (LLVMContextRef)  a->ctxs->origin[i];
            a->cus->origin[i] = (Au)LLVMDIBuilderCreateCompileUnit(
                db, LLVMDWARFSourceLanguageC, (LLVMMetadataRef)a->files->origin[i],
                "silver", 6, 0, "", 0,
                0, "", 0, LLVMDWARFEmissionFull, 0, 0, 0, "", 0, "", 0);
            LLVMAddModuleFlag(m, LLVMModuleFlagBehaviorWarning,
                "Debug Info Version", 18,
                LLVMValueAsMetadata(LLVMConstInt(LLVMInt32TypeInContext(c), 3, 0)));
            // dwarf everywhere: mingw's debuggers read it, and codeview only
            // ever served the msvc toolchain
            LLVMAddModuleFlag(m, LLVMModuleFlagBehaviorWarning,
                "Dwarf Version", 13,
                LLVMValueAsMetadata(LLVMConstInt(LLVMInt32TypeInContext(c), 4, 0)));
        }
        a->compile_unit = (LLVMMetadataRef)a->cus->origin[0];
    }
    B = LLVMCreateBuilderInContext(a->module_ctx);

    // init our coverage mapping
    init_coverage(a);
}

/// Clone an aether/silver instance for parallel phase-3 codegen. Every
/// core owns a context, module, DIBuilder and compile unit, all built
/// up front; the clone binds to its core's set and emits into its own
/// module, which becomes its own object on the link line.
AU_EXPORT aether aether_clone(aether a, int core) {
    emit_guard;
    aether c = (aether)Au_copy((Au)a);
    c->core    = core < ll_n(a) ? core : 0;
    c->root    = a->root ? a->root : a;
    c->builder = LLVMCreateBuilderInContext(ll_ctx(a, c->core));

    // own lexical scope stack + token save-stack, seeded from parent state
    c->module_ctx   = ll_ctx(a, c->core);
    c->module_ref   = ll_mod(a, c->core);
    c->dbg_builder  = (LLVMDIBuilderRef)a->dbgs->origin[c->core];
    c->file         = (LLVMMetadataRef) a->files->origin[c->core];
    c->current_file = c->file;
    if (a->debug) c->compile_unit = (LLVMMetadataRef)a->cus->origin[c->core];

    c->lexical = array(alloc, 32, unmanaged, true, assorted, true);
    concat(c->lexical, a->lexical);
    c->stack   = array(16);
    concat(c->stack, a->stack);
    c->last_return      = null;
    c->statement_origin = null;
    return c;
}


AU_EXPORT void aether_unload_libs(aether a) {
    // don't dlclose — types registered by constructors are still
    // referenced across the type system. dlopen will reuse the
    // already-loaded library and constructors re-register via emplace.
}

// todo: adding methods to header does not update the methods header (requires clean)
AU_EXPORT void aether_reinit_startup(aether a) {
    au_space_begin((void*)a);

    a->iteration++;
    a->import_inits   = null;
    a->import_objects = null;
    a->fn_init        = null;
    a->stack          = array(16);
    a->import_c       = false;
    a->direct         = false;
    a->no_build       = false;
    a->no_const       = false;
    a->in_ref         = false;
    a->expr_level     = 0;
    a->cursor         = 0;
    a->is_implemented = false;
    aether_unload_libs(a);
    a->libs           = map(assorted, true, unmanaged, true);
    a->user_type_ids  = map(assorted, true);
    a->lexical        = array(alloc, 32, unmanaged, true, assorted, true);
    a->registry       = store(hsize, 262144);
    a->next_func_id   = 0;
    a->next_probe_id  = 0; // send out a class-3 probe

    Au_t mc = typeid(micro);

    // this is so a new external may reset state for itself
    module_erase(a->autype, null);
    
    a->autype = def_module(a->name->chars);
    etype_register(a, (Au)a->autype, (Au)hold(a), false);
    a->type_id = null;
    a->schema  = null;

    if (a->module_file) // if this is not yet set, we do nothing (its set in silver; we must prime lldb with a manual call before the watch)
        llvm_reinit(a);

    // push our module space to the scope
    Au_t g = global();
    g->is_closed = true;

    verify(g,           "globals not registered");
    verify(a->autype,       "no module registered for aether");
    verify(g != a->autype,  "aether using global module");

    push_scope(a, (Au)g, 16);
    a->autype->is_au = true;

    import_Au(a, string("Au"), null);

    a->autype->is_namespace = true; // for the 'module' namespace at [1], i think we dont require the name.. or, we set a trait
    a->autype->is_nameless  = false; // we have no names, man. no names. we are nameless! -cereal
    push_scope(a, (Au)a->autype, 17);
} 

AU_EXPORT none aether_test_write(aether a) {
    emit_guard;
    char* err = 0;
    LLVMPrintModuleToFile(a->module_ref, "crashing.ll", &err);
}

AU_EXPORT enode aether_sequence_enode(aether a) {
    emit_guard;
    LLVMTypeRef  i64t = LLVMInt64TypeInContext(a->module_ctx);
    LLVMValueRef v    = (a->coverage_seq_local && !a->no_build)
        ? LLVMBuildLoad2(B, i64t, a->coverage_seq_local, "sequence")
        : LLVMConstInt(i64t, 0, 0);
    return with_value(v, enode(mod, a, autype, etypeid(i64)->autype, loaded, true));
}

// overlay hand-off: the checkout child ctor is at its prop-pair max, so
// the importer stashes these right before constructing it
static __thread path g_overlay_install;
static __thread path g_overlay_base;
AU_EXPORT void aether_overlay(path install, path base) {
    g_overlay_install = install;
    g_overlay_base    = base;
}

#ifdef _WIN32
// the sdk and msvc each live under a version dir. these names are
// fixed width, so the greatest string is the newest one
static string newest_sub(path dir) {
    array  all  = ls(dir, null, false);
    string pick = null;
    each (all, path, p) {
        string nm = filename(p);
        if (!nm || !len(nm)) continue;
        if (!pick || compare(nm, pick) > 0) pick = nm;
    }
    return pick ? pick : string("");
}
#endif

AU_EXPORT none aether_init(aether a) {
    emit_guard;
    // every target llvm was built with, not just this machine's: a device
    // build emits objects in-process, so its backend must be registered
    LLVMInitializeAllTargetInfos();
    LLVMInitializeAllTargets();
    LLVMInitializeAllTargetMCs();
    LLVMInitializeAllAsmPrinters();
    LLVMInitializeAllAsmParsers();

    if (!a->install && g_overlay_install) {
        a->install      = hold(g_overlay_install);
        a->base_install = hold(g_overlay_base);
        g_overlay_install = null;
        g_overlay_base    = null;
    }
    if (!a->install) {
        cstr import = getenv("IMPORT");
        if (import) {
            a->install = f(path, "%s", import);
        } else {
            path   exe = path_self();
            // resolve symlinks (e.g. ~/.local/bin/silver -> .../platform/native/
            // debug/silver from `make install`) so install is derived from the
            // real binary location, not the symlink dir.
            string es = cast(string, exe);
            char   real[4096];
            if (es && es->chars && realpath(es->chars, real))
                exe = f(path, "%s", real);
            path   bin = parent_dir(exe);
            path   install = absolute(f(path, "%o/..", bin));
            a->install = install;
        }
    }
    if (a->release) a->debug = false;
    a->root_path = absolute(f(path, "%o/../..", a->install));
    a->include_paths    = a(f(path, "%o/include", a->install));
    if (a->base_install)
        push(a->include_paths, (Au)f(path, "%o/include", a->base_install));
    a->sys_inc_paths    = array(alloc, 32);
    a->sys_exc_paths    = array(alloc, 32);
    a->lexical          = array(alloc, 32, unmanaged, true, assorted, true);


#ifdef _WIN32
    // the windows sdk and msvc each sit under a version dir; take the
    // newest. no shell here, so the listing is our own
    string kits = f(string, "C:/Program Files (x86)/Windows Kits/10");
    string kv   = newest_sub(f(path, "%o/Include", kits));
    path   vsd  = f(path,   "%o/vs2022/VC/Tools/MSVC", a->install);
    string mv   = newest_sub(vsd);
    a->sys_inc_paths = a(f(path, "%o/%o/include",      vsd,  mv),
                         f(path, "%o/Include/%o/ucrt", kits, kv),
                         f(path, "%o/Include/%o/um",   kits, kv),
                         f(path, "%o/Include/%o/shared", kits, kv));
    a->lib_paths     = a(f(path, "%o/bin", a->install),
                         f(path, "%o/lib", a->install),
                         f(path, "%o/%o/lib/x64",      vsd,  mv),
                         f(path, "%o/Lib/%o/ucrt/x64", kits, kv),
                         f(path, "%o/Lib/%o/um/x64",   kits, kv));
#elif defined(__linux)
#if defined(__aarch64__)
    // this machine's own arch: the phone is arm64
    symbol multi = "/usr/include/aarch64-linux-gnu";
#else
    symbol multi = "/usr/include/x86_64-linux-gnu";
#endif
    a->sys_inc_paths = a(f(path, "/usr/include"), f(path, multi));
    a->lib_paths     = array(alloc, 32);
#elif defined(__APPLE__)
    string sdk          = run(false, "xcrun --show-sdk-path");
    string toolchain    = f(string, "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain"); // run("xcrun --show-toolchain-path");
    // the builtin headers sit under a version dir that moves with xcode
    string clang_ver    = run(false, "ls %o/usr/lib/clang | sort -V | tail -1", toolchain);
    a->isystem          =   f(path, "%o/usr/include", toolchain);
    a->sys_inc_paths    = a(f(path, "%o/usr/include", toolchain),
                            f(path, "%o/usr/local/include", sdk),
                            f(path, "%o/usr/lib/clang/%o/include", toolchain, clang_ver));
    a->sys_exc_paths    = a(f(path, "%o/usr/include", sdk),
                            f(path, "%o/usr/include", toolchain));
    a->lib_paths        = a(f(path, "%o/usr/lib", sdk));
    a->framework_paths  = a(f(path, "%o/System/Library/Frameworks", sdk));
    a->isysroot         =   f(path, "%o/", sdk);
    a->resource_dir     =   f(path, "%o/usr/lib/clang/%o", toolchain, clang_ver);
#endif

    //push(a->include_paths, f(path, "%o/lib/clang/22/include", a->install));
    push(a->lib_paths, (Au)f(path, "%o/lib", a->install));
    //path src_path = a->module;
    //push(a->include_paths, (Au)src_path);
}

AU_EXPORT none aether_dealloc(aether a) {
    emit_guard;
    for(item i = a->registry->first; i; i = i->next) {
        etype e = (etype)i->value;
        if (!e || !e->autype || e->autype == a->autype || e == (etype)a)
            continue;

        if (e->autype->module == a->autype)
            e->autype = null;
        
        drop(e);
    }
    a->registry = null;
    
    LLVMDisposeBuilder  (B);
    LLVMDisposeDIBuilder(a->dbg_builder);
    LLVMDisposeModule   (a->module_ref);
    LLVMDisposeTargetMachine(a->target_machine);
    LLVMContextDispose  (a->module_ctx);
    LLVMDisposeMessage  (a->target_triple);

    module_erase(a->autype, null);
}

AU_EXPORT string etype_cast_string(etype t) {
    return t->autype ? f(string, "%o", t->autype) : string("[no-type]");
}

AU_EXPORT Au_t etype_cast_Au_t(etype t) {
    return t->autype;
}


AU_EXPORT none enode_init(enode n) {
    emit_guard;
    Au_t n_isa = isa(n);
    aether a = au_active(n->mod);
    bool is_const = n->literal != null;

    // derive the LLVM param for function-arg members ONLY when no value was
    // provided by the constructor — result nodes built via value(m, vr) reuse
    // the operand's arg autype, and clobbering here replaced their computed
    // instruction with LLVMGetParam(fn, 0) (the self pointer)
    if (!a->no_build && is_func((Au)n->autype->context) && !n->symbol_name && !_llvalue((enode)n)) {
        int offset = 0;

        if (is_lambda((Au)n->autype->context))
            offset += 1;

        

        enode fn = (enode)u(enode, (Au)n->autype->context);
        if (!fn) {
            fn = (enode)efunc(mod, a, autype, n->autype->context);
            etype_implement((etype)fn, false);
        }
        if (!_llvalue((enode)fn) && _lltype_slot((etype)fn)) {
            // extern fn not yet declared (lazy declare also at e_operand)
            cstr fname = fn->autype->alt ? fn->autype->alt : fn->autype->ident;
            LLVMValueRef fv = LLVMGetNamedFunction(a->module_ref, fname);
            if (!fv)
                fv = LLVMAddFunction(a->module_ref, fname, _lltype_slot((etype)fn));
            if (fv) _llvalue_set((enode)fn, fv);
        }
        _llvalue_set((enode)n, LLVMGetParam(_llvalue((enode)fn), n->arg_index + offset));
        // for explicit ref parameters (e.g. `src: ref u8`), the LLVM arg IS the pointer —
        // it does not need to be dereferenced to obtain the pointer value
        //n->loaded = n->autype->is_explicit_ref ? n->autype->src->is_c : (!is_struct(n->autype->src) && !n->autype->is_inlay);
        n->loaded = n->autype->is_explicit_ref ? true : (!is_struct(n->autype->src) || n->autype->is_inlay);
    } else if (n->symbol_name && !_llvalue((enode)n)) {
        LLVMValueRef g = LLVMGetNamedGlobal  (a->module_ref, n->symbol_name->chars);
        if (!g)      g = LLVMGetNamedFunction(a->module_ref, n->symbol_name->chars);
        verify(g, "global symbol not found: %o", n->symbol_name);
        _llvalue_set((enode)n, g);
        n->loaded = false; // globals are already addresses
    }
    // per-enode value trace for a named --listen target (no-op otherwise)
    aether_emit_listen_value(a, n);
}

AU_EXPORT none enode_dealloc(enode a) {
}

AU_EXPORT Au_t enode_cast_Au_t(enode a) {
    return a->autype;
}

AU_EXPORT array read_arg(array tokens, int start, int* next_read);
AU_EXPORT array read_arg_br(array tokens, int start, int* next_read, cstr open, cstr close);

AU_EXPORT array macro_expand(macro m, array args) {
    aether a = au_active(m->mod);
    int   ln_args   = len(args);
    array r         = array(alloc, 32);
    array args_exp  = array(alloc, 32);
    int   ln_params = len(m->params);

    // if we provide too many, it may be checked as a var-arg
    if (ln_args < ln_params || (ln_args != ln_params && !m->va_args)) return null;

    // now its a simple replacement within the definition
    array initial = array(alloc, 32);
    each(m->def, token, t) {
        // parameter -> arg replacement (each item is a token list)
        bool found = false;
        for (int param = 0; param < ln_params; param++) {
            // if token matches parameter, replace; further replacement happens within silver
            if (compare(t, (token)m->params->origin[param]) == 0) {
                concat(initial, (array)args->origin[param]);
                found = true;
                break;
            } 
        }
        if (!found) {
            push(initial, (Au)t);
        }
    }

    // once replaced, we expand those as a flat token list
    return initial;
}

// return tokens for function content (not its surrounding def)
AU_EXPORT array codegen_generate_fn(codegen code, efunc f, array query) {
    aether a = au_active(code->mod);
    fault("must subclass codegen for usable code generation");
    return null;
}

// make a design-time resource from its design instance
AU_EXPORT bool codegen_generate_res(codegen code, Au design, path file,
        string prompt) {
    aether a = au_active(code->mod);
    fault("must subclass codegen to make design-time resources");
    return false;
}

AU_EXPORT void aether_e_print_node(aether a, enode n) {
    if (a->no_build) return;

    efunc  printf_fn = (efunc)elookup("printf");
    etype  can       = canonical(n);

    // string/path: cast to cstr first, then print with %s
    if (can == etypeid(string) || can == etypeid(path)) {
        enode as_cstr = e_create(a, etypeid(cstr), (Au)n, false);
        enode fmt_node = with_value(const_cstr(a, "%s", 2), enode(mod, a, autype, etypeid(cstr)->autype, loaded, true));
        e_fn_call(a, printf_fn, a(fmt_node, as_cstr), false, false);
        return;
    }

    cstr fmt = null;
    if      (can == etypeid(cstr) || can == etypeid(symbol)) fmt = "%s";
    else if (can == etypeid(i32))    fmt = "%i";
    else if (can == etypeid(u32))    fmt = "%u";
    else if (can == etypeid(i64))    fmt = "%lli";
    else if (can == etypeid(u64))    fmt = "%llu";
    else if (can == etypeid(f32) || can == etypeid(f64)) fmt = "%f";
    else if (can == etypeid(bool))   fmt = "%i";

    verify(fmt, "eprint_node: unsupported type: %o", n);
    enode fmt_node = with_value(const_cstr(a, fmt, strlen(fmt)), enode(mod, a, autype, etypeid(cstr)->autype, loaded, true));
    e_fn_call(a, printf_fn, a(fmt_node, n), false, false);
}

// f = format string; this is evaluated from nodes given at runtime
AU_EXPORT void aether_eprint(aether a, symbol f, ...) {
    if (a->no_build) return;
    va_list args;
    va_start(args, f);

    a->direct = true;

    int   format_len  = strlen(f);
    int   pos         = 0;
    int   max_arg     = -1;
    cstr  buf         = calloc(1, format_len + 1);
    cstr  ptr         = (cstr)f;
    array schema      = array(32);
    cstr  start       = null;

    while (*ptr) {
        if (*ptr == '{' && isdigit(*(ptr + 1))) {
            if (start) {
                int block_sz = ((sz)ptr - (sz)start);
                memcpy(buf, start, block_sz);
                buf[block_sz] = 0;
                push(schema, (Au)string(buf));
            }
            // Parse the number inside {N}
            int i = 0;
            ptr++;
            while (isdigit(*ptr)) {
                buf[i++] = *ptr++;
            }
            buf[i] = '\0';
            i32 n = atoi(buf);
            if (max_arg < n)
                max_arg = n;
            push(schema, _i32(n));
            verify(*ptr == '}', "expected }");
            ptr++;
            start = ptr;
        } else if (!start) {
            start = ptr;
        }
        ptr++;
    }

    if (start && start[0]) {
        int block_sz = ((sz)ptr - (sz)start);
        memcpy(buf, start, block_sz);
        buf[block_sz] = 0;
        push(schema, (Au)string(buf));
    }

    enode *arg_nodes = calloc(max_arg + 1, sizeof(i32));
    for (int i = 0; i < max_arg; i++)
        arg_nodes[i] = va_arg(args, enode);
    
    string res = string(alloc, 32);
    etype mdl_cstr = etypeid(cstr);
    etype mdl_i32  = etypeid(i32);
    each(schema, Au, obj) {
        enode n = instanceof(obj, enode);
        if (n) {
            e_print_node(a, n);
        } else {
            string s = (string)instanceof(obj, string);
            verify(s, "invalid type data");
            enode n_str = e_operand(a, (Au)s, null);
            e_print_node(a, n_str);
        }
    }

    va_end(args);
    free(arg_nodes);
    free(buf);
    a->direct = false;
}

AU_EXPORT void code_init(code c) {
    emit_guard;
    efunc fn = context_func(c->mod);
    aether a = au_active(fn->mod);
    verify(fn, "no function in context for code block");
    c->block = LLVMAppendBasicBlockInContext(a->module_ctx, _llvalue((enode)fn), c->label);
}

AU_EXPORT void code_seek_end(code c) {
    emit_guard;
    LLVMPositionBuilderAtEnd(c->mod->builder, c->block);
}

AU_EXPORT void aether_e_cmp_code(aether a, enode l, comparison comp, enode r, code lcode, code rcode) {
    emit_guard;
    if (a->no_build) {
        a->is_const_op = false;
        return;
    }
    LLVMValueRef cond = LLVMBuildICmp(
        B, (LLVMIntPredicate)comp, _llvalue((enode)l), _llvalue((enode)r), "cond");
    LLVMBuildCondBr(B, cond, lcode->block, rcode->block);
}

AU_EXPORT void aether_e_inc(aether a, enode v, num amount) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return;
    enode lv = e_load(a, v, null);
    LLVMValueRef one = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), amount, 0);
    LLVMValueRef nextI = LLVMBuildAdd(a->mod->builder, _llvalue((enode)lv), one, "nextI");
    LLVMBuildStore(a->mod->builder, nextI, _llvalue((enode)v));
}

AU_EXPORT void aether_e_branch(aether a, code c) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return;
    LLVMBuildBr(B, c->block);
}

AU_EXPORT enode aether_e_cmp(aether a, enode L, enode R) {
    emit_guard;
    Au_t Lt = isa(L->literal);
    Au_t Rt = isa(R->literal);
    bool Lc = is_class(L);
    bool Rc = is_class(R);
    bool Ls = is_struct(L);
    bool Rs = is_struct(R);
    bool Lr = is_realistic(L);
    bool Rr = is_realistic(R);

    // Compile-time constant comparison
    if (Lt && Rt) {
        i32 diff = 0;
        bool Lr = (Lt->traits & AU_TRAIT_REALISTIC) != 0;
        bool Rr = (Rt->traits & AU_TRAIT_REALISTIC) != 0;

        if (Lr || Rr) {
            f64 L_64 = (Lt == typeid(f32)) ? *(f32*)L->literal :
                       (Lt == typeid(f64)) ? *(f64*)L->literal :
                       ((f64)0.0);
            f64 R_64 = (Rt == typeid(f32)) ? *(f32*)R->literal :
                       (Rt == typeid(f64)) ? *(f64*)R->literal :
                       ((f64)0.0);
            diff = (L_64 < R_64) ? -1 : (L_64 > R_64) ? 1 : 0;
        } else {
            diff = compare(L->literal, R->literal);
        }

        Au    literal = _i32(diff);
        enode res     = value(etypeid(i32), LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), diff, 0));
        res->literal  = hold(literal);
        return res;
    }

    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(i32));

    verify(context_func(a), "non-const compare must be in a function");

    // Class comparison - try member function first, fall back to pointer compare
    if (Lc || Rc) {
        if (!Lc) { enode t = L; L = R; R = t; }

        Au_t eq = find_member(L->autype, "compare", AU_MEMBER_FUNC, 0, true);
        if (eq) {
            verify(eq->rtype == typeid(i32), "compare function must return i32, found %o", eq->rtype);
            return e_fn_call(a, (efunc)u(efunc, eq), a(L, R), false, false);
        }

        LLVMValueRef lt = LLVMBuildICmp(B, LLVMIntULT, _llvalue((enode)L), _llvalue((enode)R), "cmp_lt");
        LLVMValueRef gt = LLVMBuildICmp(B, LLVMIntUGT, _llvalue((enode)L), _llvalue((enode)R), "cmp_gt");
        LLVMValueRef neg_one = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), -1, true);
        LLVMValueRef pos_one = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx),  1, false);
        LLVMValueRef zero    = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx),  0, false);
        LLVMValueRef lt_val  = LLVMBuildSelect(B, lt, neg_one, zero, "lt_val");
        LLVMValueRef result  = LLVMBuildSelect(B, gt, pos_one, lt_val, "cmp_r");
        return value(etypeid(i32), result);
    }

    // Struct comparison - member-by-member with early exit
    if (Ls || Rs) {
        verify(Ls && Rs && (canonical(L) == canonical(R)),
            "struct type mismatch %o != %o", L->autype->ident, R->autype->ident);

        LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(B));
        LLVMBasicBlockRef exit_block = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "cmp_exit");

        array phi_vals   = array(alloc, 32, unmanaged, true);
        array phi_blocks = array(alloc, 32, unmanaged, true);

        members(L->autype, mem) {
            if (is_func(mem)) continue;

            LLVMValueRef lv  = LLVMBuildExtractValue(B, _llvalue((enode)L), mem->member_index, "lv");
            LLVMValueRef rv  = LLVMBuildExtractValue(B, _llvalue((enode)R), mem->member_index, "rv");
            etype        mdl = u(etype, mem);
            enode        cmp = e_cmp(a, value(mdl, lv), value(mdl, rv));

            LLVMValueRef is_nonzero = LLVMBuildICmp(
                B, LLVMIntNE, _llvalue((enode)cmp),
                LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0), "cmp_nz");

            LLVMBasicBlockRef next_block = LLVMAppendBasicBlockInContext(a->module_ctx, fn, "cmp_next");

            // Record this block + value for phi, then branch
            push(phi_vals,   (Au)_llvalue((enode)cmp));
            push(phi_blocks, (Au)LLVMGetInsertBlock(B));
            LLVMBuildCondBr(B, is_nonzero, exit_block, next_block);

            LLVMPositionBuilderAtEnd(B, next_block);
        }

        // Fallthrough: all members equal
        push(phi_vals,   (Au)LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), 0, 0));
        push(phi_blocks, (Au)LLVMGetInsertBlock(B));
        LLVMBuildBr(B, exit_block);

        LLVMPositionBuilderAtEnd(B, exit_block);
        LLVMValueRef phi = LLVMBuildPhi(B, LLVMInt32TypeInContext(a->module_ctx), "cmp_phi");
        LLVMAddIncoming(phi, (LLVMValueRef*)vdata(phi_vals), (LLVMBasicBlockRef*)vdata(phi_blocks), len(phi_vals));

        return value(etypeid(i32), phi);
    }

    // Type coercion for mismatched types
    if (canonical(L) != canonical(R)) {
        if (L->autype->abi_size >= R->autype->abi_size) {
            R = e_create(a, (etype)L, (Au)R, false);
        } else {
            L = e_create(a, (etype)R, (Au)L, false);
        }
    }

    // Float comparison
    if (Lr || Rr) {
        LLVMValueRef lt = LLVMBuildFCmp(B, LLVMRealOLT, _llvalue((enode)L), _llvalue((enode)R), "cmp_lt");
        LLVMValueRef gt = LLVMBuildFCmp(B, LLVMRealOGT, _llvalue((enode)L), _llvalue((enode)R), "cmp_gt");
        LLVMValueRef neg_one = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), -1, true);
        LLVMValueRef pos_one = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx),  1, false);
        LLVMValueRef zero    = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx),  0, false);
        LLVMValueRef lt_val  = LLVMBuildSelect(B, lt, neg_one, zero, "lt_val");
        LLVMValueRef result  = LLVMBuildSelect(B, gt, pos_one, lt_val, "cmp_r");
        return value(etypeid(i32), result);
    }

    // integers by sign: a narrowed difference loses it for wide values
    bool sg = is_sign(canonical(L));
    LLVMValueRef lt = LLVMBuildICmp(B, sg ? LLVMIntSLT : LLVMIntULT, _llvalue((enode)L), _llvalue((enode)R), "cmp_lt");
    LLVMValueRef gt = LLVMBuildICmp(B, sg ? LLVMIntSGT : LLVMIntUGT, _llvalue((enode)L), _llvalue((enode)R), "cmp_gt");
    LLVMValueRef neg_one = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx), -1, true);
    LLVMValueRef pos_one = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx),  1, false);
    LLVMValueRef zero    = LLVMConstInt(LLVMInt32TypeInContext(a->module_ctx),  0, false);
    LLVMValueRef lt_val  = LLVMBuildSelect(B, lt, neg_one, zero, "lt_val");
    LLVMValueRef result  = LLVMBuildSelect(B, gt, pos_one, lt_val, "cmp_r");
    return value(etypeid(i32), result);
}

AU_EXPORT enode aether_compatible(aether a, etype r, string n, AFlag f, array args) {
    members (r->autype, mem) {
        efunc fn = u(efunc, mem);
        // must be function with optional name check
        if (!fn || (((f & mem->traits) != f) && (!n || !eq(n, mem->ident))))
            continue;
        if (mem->args.count != len(args))
            continue;
        
        bool compatible = true;
        int ai = 0;
        arg_types(mem, au) {
            etype fr = (etype)args->origin[ai];
            if (!convertible(fr, u(etype, au))) {
                compatible = false;
                break;
            }
            ai++;
        }
        if (compatible)
            return (enode)u(etype, mem);
    }
    return (enode)false;
}

AU_EXPORT enode aether_e_break(aether a, catcher cat) {
    emit_guard;
    a->is_const_op = false;
    if (!a->no_build) {
        if (cat->rtype) {
            LLVMValueRef def = LLVMConstNull(lltype(cat->rtype));
            LLVMAddIncoming(_llvalue((enode)cat->phi), &def,
                &(LLVMBasicBlockRef){LLVMGetInsertBlock(B)}, 1);
        }
        LLVMBuildBr(B, cat->block);
    }
    return e_noop(a, null);
}

AU_EXPORT enode aether_e_continue(aether a, catcher cat) {
    emit_guard;
    a->is_const_op = false;
    if (!a->no_build) {
        verify(cat->continue_block, "continue outside of loop");
        LLVMBuildBr(B, cat->continue_block);
    }
    return e_noop(a, null);
}

AU_EXPORT enode aether_e_bitwise_not(aether a, enode L) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(bool));
    if (!L->loaded && !is_ptr(L) && !is_class(L) && !is_func_ptr((Au)L))
        L = enode_value(L, true);
    return value(L, LLVMBuildNot(B, _llvalue((enode)L), "bitwise-not"));
}

AU_EXPORT enode aether_e_neg(aether a, enode L) {
    emit_guard;
    a->is_const_op = false;
    etype Lm = canonical(L);
    if (a->no_build) return e_noop(a, Lm);
    if (!L->loaded && !is_ptr(L) && !is_class(L) && !is_func_ptr((Au)L))
        L = enode_value(L, true);
    if (Lm->autype->is_realistic)
        return value(L, LLVMBuildFNeg(B, _llvalue((enode)L), "neg"));
    return value(L, LLVMBuildNeg(B, _llvalue((enode)L), "neg"));
}

static LLVMValueRef scalar_max(aether a, LLVMValueRef Lv, LLVMValueRef Rv, etype common) {
    emit_guard;
    LLVMValueRef cmp;
    if (common->autype->is_realistic)
        cmp = LLVMBuildFCmp(B, LLVMRealOGT, Lv, Rv, "max_cmp");
    else if (is_unsign(common))
        cmp = LLVMBuildICmp(B, LLVMIntUGT, Lv, Rv, "max_cmp");
    else
        cmp = LLVMBuildICmp(B, LLVMIntSGT, Lv, Rv, "max_cmp");
    return LLVMBuildSelect(B, cmp, Lv, Rv, "max");
}

static LLVMValueRef scalar_min(aether a, LLVMValueRef Lv, LLVMValueRef Rv, etype common) {
    emit_guard;
    LLVMValueRef cmp;
    if (common->autype->is_realistic)
        cmp = LLVMBuildFCmp(B, LLVMRealOLT, Lv, Rv, "min_cmp");
    else if (is_unsign(common))
        cmp = LLVMBuildICmp(B, LLVMIntULT, Lv, Rv, "min_cmp");
    else
        cmp = LLVMBuildICmp(B, LLVMIntSLT, Lv, Rv, "min_cmp");
    return LLVMBuildSelect(B, cmp, Lv, Rv, "min");
}

typedef LLVMValueRef (*scalar_op_fn)(aether, LLVMValueRef, LLVMValueRef, etype);

static enode vector_binary_op(aether a, enode L, enode R, scalar_op_fn op, cstr name) {
    emit_guard;
    a->is_const_op = false;
    Au_t Lve = null, Rve = null;
    bool L_vec = vec_prim_elem(L, &Lve);
    bool R_vec = vec_prim_elem(R, &Rve);
    Au_t L_au = L->autype, R_au = R->autype;
    bool L_arr = L_vec || (L_au->elements > 0 && L_au->src && L_au->src->is_primitive);
    bool R_arr = R_vec || (R_au->elements > 0 && R_au->src && R_au->src->is_primitive);

    Au_t L_elem = L_vec ? Lve : (L_arr ? L_au->src : L_au);
    Au_t R_elem = R_vec ? Rve : (R_arr ? R_au->src : R_au);
    etype L_ety = u(etype, L_elem); if (!L_ety) L_ety = etype_prep(a, L_elem);
    etype R_ety = u(etype, R_elem); if (!R_ety) R_ety = etype_prep(a, R_elem);
    etype common = determine_rtype(a, OPType__add, L_ety, R_ety);

    if (!L_arr && !R_arr) {
        // an element of a vec arrives as its address: load it first
        if (!L->loaded && !is_ptr(L) && !is_class(L) && !is_func_ptr((Au)L))
            L = enode_value(L, true);
        if (!R->loaded && !is_ptr(R) && !is_class(R) && !is_func_ptr((Au)R))
            R = enode_value(R, true);
        L = e_create(a, common, (Au)L, false);
        R = e_create(a, common, (Au)R, false);
        if (a->no_build) return e_noop(a, common);
        return value(common, op(a, _llvalue((enode)L), _llvalue((enode)R), common));
    }
    if (a->no_build) return e_noop(a, common);

    LLVMTypeRef  lt     = lltype(common);
    LLVMTypeRef  i32_ty = LLVMInt32TypeInContext(a->module_ctx);
    LLVMValueRef Lbase  = null, Rbase = null, cnt;
    if      (L_vec) Lbase = vec_origin(a, L);
    else if (L_arr) Lbase = _llvalue((enode)L);
    if      (R_vec) Rbase = vec_origin(a, R);
    else if (R_arr) Rbase = _llvalue((enode)R);
    if (L_vec || R_vec)
        cnt = vec_count(a, L_vec ? L : R);
    else
        cnt = LLVMConstInt(i32_ty, L_arr ? L_au->elements : R_au->elements, 0);

    // vec input yields a vec result; C arrays keep the stack array form
    etype        rtype;
    LLVMValueRef out, res_obj = null;
    if (L_vec || R_vec) {
        etype vt  = etype_prep(a, typeid(vector));
        etype vm  = etype(mod, a, autype, vt->autype, meta_a, (Au)common->autype);
        enode vn  = e_create(a, vm, null, false);
        vn->meta_a = (Au)common->autype;
        efunc f_rs = (efunc)u(efunc, find_member(typeid(vector), "resize",
            AU_MEMBER_FUNC, 0, true));
        enode cn  = with_value(LLVMBuildSExt(B, cnt, LLVMInt64TypeInContext(a->module_ctx), "cnt64"),
            enode(mod, a, autype, typeid(i64), loaded, true));
        e_fn_call(a, f_rs, a(vn, cn), false, false);
        res_obj = _llvalue((enode)vn);
        out     = vec_origin(a, vn);
        rtype   = vm;
    } else {
        i32 count = L_arr ? L_au->elements : R_au->elements;
        out = entry_alloca(a, LLVMArrayType(lt, count), name);
        Au_t res_au = def(a->autype, null, AU_MEMBER_TYPE, 0);
        res_au->src = common->autype;
        res_au->elements = count;
        res_au->is_pointer = true;
        rtype = etype(mod, a, autype, res_au);
    }

    LLVMBasicBlockRef entry_bb = LLVMGetInsertBlock(B);
    LLVMValueRef fn = LLVMGetBasicBlockParent(entry_bb);
    LLVMBasicBlockRef loop_bb = LLVMAppendBasicBlock(fn, "mm_loop");
    LLVMBasicBlockRef done_bb = LLVMAppendBasicBlock(fn, "mm_done");
    LLVMValueRef zero = LLVMConstInt(i32_ty, 0, 0);
    LLVMValueRef nz   = LLVMBuildICmp(B, LLVMIntUGT, cnt, zero, "mm_nz");
    LLVMBuildCondBr(B, nz, loop_bb, done_bb);

    LLVMPositionBuilderAtEnd(B, loop_bb);
    LLVMValueRef idx = LLVMBuildPhi(B, i32_ty, "idx");

    LLVMTypeRef L_lt = lltype(L_ety);
    LLVMTypeRef R_lt = lltype(R_ety);
    LLVMValueRef Lv, Rv;
    if (L_arr) {
        LLVMValueRef gep = LLVMBuildGEP2(B, L_lt, Lbase, &idx, 1, "l_ptr");
        Lv = LLVMBuildLoad2(B, L_lt, gep, "l_v");
    } else Lv = _llvalue((enode)L);
    if (R_arr) {
        LLVMValueRef gep = LLVMBuildGEP2(B, R_lt, Rbase, &idx, 1, "r_ptr");
        Rv = LLVMBuildLoad2(B, R_lt, gep, "r_v");
    } else Rv = _llvalue((enode)R);

    if (L_elem != common->autype) {
        enode tmp = with_value(Lv, enode(mod, a, autype, L_elem, loaded, true));
        Lv = _llvalue((enode)((enode)e_create(a, common, (Au)tmp, false)));
    }
    if (R_elem != common->autype) {
        enode tmp = with_value(Rv, enode(mod, a, autype, R_elem, loaded, true));
        Rv = _llvalue((enode)((enode)e_create(a, common, (Au)tmp, false)));
    }

    LLVMValueRef rv  = op(a, Lv, Rv, common);
    LLVMValueRef dst = LLVMBuildGEP2(B, lt, out, &idx, 1, "dst_ptr");
    LLVMBuildStore(B, rv, dst);

    LLVMValueRef one  = LLVMConstInt(i32_ty, 1, 0);
    LLVMValueRef next = LLVMBuildAdd(B, idx, one, "next");
    LLVMBasicBlockRef cur_bb = LLVMGetInsertBlock(B);
    LLVMValueRef cond = LLVMBuildICmp(B, LLVMIntULT, next, cnt, "cond");
    LLVMBuildCondBr(B, cond, loop_bb, done_bb);
    LLVMAddIncoming(idx, &zero, &entry_bb, 1);
    LLVMAddIncoming(idx, &next, &cur_bb, 1);

    LLVMPositionBuilderAtEnd(B, done_bb);
    return with_value(res_obj ? res_obj : out, enode(mod, a,
        loaded, res_obj ? true : false,
        autype, rtype->autype,
        meta_a, rtype->meta_a));
}

AU_EXPORT enode aether_e_max(aether a, enode L, enode R) {
    return vector_binary_op(a, L, R, scalar_max, "vmax");
}

AU_EXPORT enode aether_e_min(aether a, enode L, enode R) {
    return vector_binary_op(a, L, R, scalar_min, "vmin");
}

AU_EXPORT enode aether_e_abs(aether a, enode L) {
    emit_guard;
    a->is_const_op = false;
    etype Lm = canonical(L);
    if (a->no_build) return e_noop(a, Lm);
    if (Lm->autype->is_realistic) {
        LLVMValueRef neg = LLVMBuildFNeg(B, _llvalue((enode)L), "abs_neg");
        LLVMValueRef cmp = LLVMBuildFCmp(B, LLVMRealOLT, _llvalue((enode)L),
            LLVMConstReal(lltype(Lm), 0.0), "abs_cmp");
        return value(Lm, LLVMBuildSelect(B, cmp, neg, _llvalue((enode)L), "abs"));
    }
    LLVMValueRef neg = LLVMBuildNeg(B, _llvalue((enode)L), "abs_neg");
    LLVMValueRef cmp = LLVMBuildICmp(B, LLVMIntSLT, _llvalue((enode)L),
        LLVMConstInt(lltype(Lm), 0, true), "abs_cmp");
    return value(Lm, LLVMBuildSelect(B, cmp, neg, _llvalue((enode)L), "abs"));
}

static LLVMValueRef scalar_clamp(aether a, LLVMValueRef v, LLVMValueRef lo, LLVMValueRef hi, etype common) {
    return scalar_min(a, scalar_max(a, v, lo, common), hi, common);
}

AU_EXPORT enode aether_e_clamp(aether a, enode val, enode lo, enode hi) {
    emit_guard;
    a->is_const_op = false;
    bool v_arr = val->autype->elements > 0 && val->autype->src && val->autype->src->is_primitive;

    Au_t v_elem = v_arr ? val->autype->src : au_arg_type((Au)val);
    etype common = determine_rtype(a, OPType__add, etype_prep(a, v_elem), (etype)lo);
    common = determine_rtype(a, OPType__add, common, (etype)hi);

    if (!v_arr) {
        val = e_create(a, common, (Au)val, false);
        lo  = e_create(a, common, (Au)lo, false);
        hi  = e_create(a, common, (Au)hi, false);
        if (a->no_build) return e_noop(a, common);
        return value(common, scalar_clamp(a, _llvalue((enode)val), _llvalue((enode)lo), _llvalue((enode)hi), common));
    }
    if (a->no_build) return e_noop(a, common);

    lo = e_create(a, common, (Au)lo, false);
    hi = e_create(a, common, (Au)hi, false);

    i32 count = val->autype->elements;
    LLVMTypeRef lt = lltype(common);
    LLVMTypeRef i32_ty = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef arr_type = LLVMArrayType(lt, count);
    LLVMValueRef out = entry_alloca(a, arr_type, "vclamp");

    LLVMBasicBlockRef entry_bb = LLVMGetInsertBlock(B);
    LLVMValueRef fn = LLVMGetBasicBlockParent(entry_bb);
    LLVMBasicBlockRef loop_bb = LLVMAppendBasicBlock(fn, "clamp_loop");
    LLVMBasicBlockRef done_bb = LLVMAppendBasicBlock(fn, "clamp_done");
    LLVMValueRef zero = LLVMConstInt(i32_ty, 0, 0);
    LLVMValueRef cnt  = LLVMConstInt(i32_ty, count, 0);
    LLVMBuildBr(B, loop_bb);

    LLVMPositionBuilderAtEnd(B, loop_bb);
    LLVMValueRef idx = LLVMBuildPhi(B, i32_ty, "idx");

    LLVMTypeRef v_lt = lltype(u(etype, v_elem));
    LLVMValueRef gep = LLVMBuildGEP2(B, v_lt, _llvalue((enode)val), &idx, 1, "v_ptr");
    LLVMValueRef v = LLVMBuildLoad2(B, v_lt, gep, "v");
    if (v_elem != common->autype) {
        enode tmp = with_value(v, enode(mod, a, autype, v_elem, loaded, true));
        v = _llvalue((enode)((enode)e_create(a, common, (Au)tmp, false)));
    }

    LLVMValueRef res = scalar_clamp(a, v, _llvalue((enode)lo), _llvalue((enode)hi), common);
    LLVMValueRef gep_out = LLVMBuildGEP2(B, lt, out, &idx, 1, "out_ptr");
    LLVMBuildStore(B, res, gep_out);

    LLVMValueRef one = LLVMConstInt(i32_ty, 1, 0);
    LLVMValueRef next = LLVMBuildAdd(B, idx, one, "next");
    LLVMBuildCondBr(B, LLVMBuildICmp(B, LLVMIntULT, next, cnt, ""), loop_bb, done_bb);
    LLVMAddIncoming(idx, &zero, &entry_bb, 1);
    LLVMAddIncoming(idx, &next, &loop_bb, 1);
    LLVMPositionBuilderAtEnd(B, done_bb);

    Au_t res_au = def(a->autype, null, AU_MEMBER_TYPE, 0);
    res_au->src = common->autype;
    res_au->elements = count;
    res_au->is_pointer = true;
    return with_value(out, enode(mod, a, loaded, false, autype, res_au));
}

// math intrinsic IDs (matches LLVM intrinsic naming)
enum {
    MATH_SQRT  = 0, MATH_SIN   = 1, MATH_COS   = 2, MATH_TAN    = 3,
    MATH_ASIN  = 4, MATH_ACOS  = 5, MATH_ATAN   = 6, MATH_EXP    = 7,
    MATH_LOG   = 8, MATH_FLOOR = 9, MATH_CEIL  = 10, MATH_ROUND  = 11,
    MATH_POW   = 12
};

static unsigned math_intrinsic_id(aether a, int op, LLVMTypeRef ty) {
    emit_guard;
    bool is_f32 = (ty == LLVMFloatTypeInContext(a->module_ctx));
    unsigned ids[][2] = {
        { LLVMLookupIntrinsicID("llvm.sqrt.f32", 14),  LLVMLookupIntrinsicID("llvm.sqrt.f64", 14) },
        { LLVMLookupIntrinsicID("llvm.sin.f32", 13),   LLVMLookupIntrinsicID("llvm.sin.f64", 13) },
        { LLVMLookupIntrinsicID("llvm.cos.f32", 13),   LLVMLookupIntrinsicID("llvm.cos.f64", 13) },
        { 0, 0 }, // tan — no intrinsic, use libm
        { 0, 0 }, // asin
        { 0, 0 }, // acos
        { 0, 0 }, // atan
        { LLVMLookupIntrinsicID("llvm.exp.f32", 13),   LLVMLookupIntrinsicID("llvm.exp.f64", 13) },
        { LLVMLookupIntrinsicID("llvm.log.f32", 13),   LLVMLookupIntrinsicID("llvm.log.f64", 13) },
        { LLVMLookupIntrinsicID("llvm.floor.f32", 15),  LLVMLookupIntrinsicID("llvm.floor.f64", 15) },
        { LLVMLookupIntrinsicID("llvm.ceil.f32", 14),  LLVMLookupIntrinsicID("llvm.ceil.f64", 14) },
        { LLVMLookupIntrinsicID("llvm.round.f32", 15),  LLVMLookupIntrinsicID("llvm.round.f64", 15) },
        { LLVMLookupIntrinsicID("llvm.pow.f32", 13),   LLVMLookupIntrinsicID("llvm.pow.f64", 13) },
    };
    return ids[op][is_f32 ? 0 : 1];
}

// mingw spells setjmp as a macro over the caller's frame address, and llvm
// carries the intrinsic that supplies it
AU_EXPORT enode aether_e_frameaddress(aether a, enode level) {
    emit_guard;
    if (a->no_build) return e_noop(a, etypeid(ARef));
    LLVMTypeRef  i8ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    unsigned     iid   = LLVMLookupIntrinsicID("llvm.frameaddress", 17);
    LLVMTypeRef  ov[]  = { i8ptr };
    LLVMValueRef fn    = LLVMGetIntrinsicDeclaration(a->module_ref, iid, ov, 1);
    LLVMTypeRef  i32t  = LLVMInt32TypeInContext(a->module_ctx);
    LLVMTypeRef  fty   = LLVMFunctionType(i8ptr, &i32t, 1, 0);
    enode        lv    = e_create(a, etypeid(i32), (Au)level, false);
    if (!lv->loaded && is_prim(lv->autype)) lv = e_load(a, lv, null);
    LLVMValueRef args[] = { _llvalue(lv) };
    LLVMValueRef res = LLVMBuildCall2(B, fty, fn, args, 1, "frameaddr");
    return with_value(res, enode(mod, a, autype, typeid(ARef), loaded, true));
}

AU_EXPORT enode aether_e_math(aether a, i32 op, enode val) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, canonical(val));

    Au_t val_au = au_arg_type((Au)val->autype);
    Au_t vec_elem = null;
    bool is_vec = vec_prim_elem(val, &vec_elem) && vec_elem->is_realistic;
    bool is_arr = is_vec || (val_au->elements > 0 && val_au->src && val_au->src->is_realistic);

    Au_t elem_au = is_vec ? vec_elem : (is_arr ? val_au->src : val_au);
    etype elem_ty = u(etype, elem_au);
    LLVMTypeRef lt = lltype(elem_ty);

    // get or declare the intrinsic/libm function
    unsigned iid = math_intrinsic_id(a, op, lt);
    LLVMValueRef math_fn;
    if (iid) {
        LLVMTypeRef overload[] = { lt };
        math_fn = LLVMGetIntrinsicDeclaration(a->module_ref, iid, overload, 1);
    } else {
        // fallback to libm (tan, asin, acos, atan)
        static cstr libm_names[][2] = {
            {null, null}, {null, null}, {null, null},
            {"tanf", "tan"}, {"asinf", "asin"}, {"acosf", "acos"}, {"atanf", "atan"},
        };
        bool is_f32 = (lt == LLVMFloatTypeInContext(a->module_ctx));
        cstr fn_name = libm_names[op][is_f32 ? 0 : 1];
        verify(fn_name, "no math function for op %d", op);
        math_fn = LLVMGetNamedFunction(a->module_ref, fn_name);
        if (!math_fn) {
            LLVMTypeRef fn_ty = LLVMFunctionType(lt, &lt, 1, 0);
            math_fn = LLVMAddFunction(a->module_ref, fn_name, fn_ty);
        }
    }

    if (!is_arr) {
        // scalar; e_create's identity shortcut can hand back an
        // unloaded GEP (array element) — the intrinsic needs the value
        enode v = e_create(a, elem_ty, (Au)val, false);
        if (!v->loaded && is_prim(v->autype))
            v = e_load(a, v, null);
        LLVMValueRef args[] = { _llvalue((enode)v) };
        LLVMTypeRef fn_ty = LLVMFunctionType(lt, &lt, 1, 0);
        LLVMValueRef result = LLVMBuildCall2(B, fn_ty, math_fn, args, 1, "math_op");
        return with_value(result, enode(mod, a, autype, elem_au, loaded, true));
    }

    // array or vec: emit loop
    LLVMTypeRef i32_ty = LLVMInt32TypeInContext(a->module_ctx);
    LLVMValueRef in_base, out, res_obj = null, cnt;
    etype vec_rt = null;
    if (is_vec) {
        in_base = vec_origin(a, val);
        cnt     = vec_count(a, val);
        etype vt = etype_prep(a, typeid(vector));
        vec_rt   = etype(mod, a, autype, vt->autype, meta_a, (Au)elem_au);
        enode vn = e_create(a, vec_rt, null, false);
        vn->meta_a = (Au)elem_au;
        efunc f_rs = (efunc)u(efunc, find_member(typeid(vector), "resize",
            AU_MEMBER_FUNC, 0, true));
        enode cn = with_value(LLVMBuildSExt(B, cnt, LLVMInt64TypeInContext(a->module_ctx), "cnt64"),
            enode(mod, a, autype, typeid(i64), loaded, true));
        e_fn_call(a, f_rs, a(vn, cn), false, false);
        res_obj = _llvalue((enode)vn);
        out     = vec_origin(a, vn);
    } else {
        i32 count = val_au->elements;
        in_base = _llvalue((enode)val);
        cnt     = LLVMConstInt(i32_ty, count, 0);
        out     = entry_alloca(a, LLVMArrayType(lt, count), "math_arr");
    }

    LLVMBasicBlockRef entry_bb = LLVMGetInsertBlock(B);
    LLVMValueRef fn_val = LLVMGetBasicBlockParent(entry_bb);
    LLVMBasicBlockRef loop_bb = LLVMAppendBasicBlock(fn_val, "math_loop");
    LLVMBasicBlockRef done_bb = LLVMAppendBasicBlock(fn_val, "math_done");
    LLVMValueRef zero = LLVMConstInt(i32_ty, 0, 0);
    LLVMValueRef nz   = LLVMBuildICmp(B, LLVMIntUGT, cnt, zero, "math_nz");
    LLVMBuildCondBr(B, nz, loop_bb, done_bb);

    LLVMPositionBuilderAtEnd(B, loop_bb);
    LLVMValueRef idx = LLVMBuildPhi(B, i32_ty, "idx");
    LLVMValueRef gep_in = LLVMBuildGEP2(B, lt, in_base, &idx, 1, "in_ptr");
    LLVMValueRef elem_val = LLVMBuildLoad2(B, lt, gep_in, "in_v");
    LLVMValueRef args[] = { elem_val };
    LLVMTypeRef fn_ty = LLVMFunctionType(lt, &lt, 1, 0);
    LLVMValueRef res_val = LLVMBuildCall2(B, fn_ty, math_fn, args, 1, "math_v");
    LLVMValueRef gep_out = LLVMBuildGEP2(B, lt, out, &idx, 1, "out_ptr");
    LLVMBuildStore(B, res_val, gep_out);

    LLVMValueRef one = LLVMConstInt(i32_ty, 1, 0);
    LLVMValueRef next = LLVMBuildAdd(B, idx, one, "next");
    LLVMBasicBlockRef cur_bb = LLVMGetInsertBlock(B);
    LLVMValueRef cond = LLVMBuildICmp(B, LLVMIntULT, next, cnt, "cond");
    LLVMBuildCondBr(B, cond, loop_bb, done_bb);

    LLVMAddIncoming(idx, &zero, &entry_bb, 1);
    LLVMAddIncoming(idx, &next, &cur_bb, 1);

    LLVMPositionBuilderAtEnd(B, done_bb);

    if (is_vec)
        return with_value(res_obj, enode(mod, a, loaded, true,
            autype, vec_rt->autype, meta_a, (Au)elem_au));
    Au_t res_au = def(a->autype, null, AU_MEMBER_TYPE, 0);
    res_au->src = elem_au;
    res_au->elements = val_au->elements;
    res_au->is_pointer = true;
    return with_value(out, enode(mod, a, loaded, false, autype, res_au));
}

AU_EXPORT enode aether_e_math2(aether a, i32 op, enode L, enode R) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, canonical(L));

    etype common = determine_rtype(a, OPType__add, (etype)L, (etype)R);
    L = e_create(a, common, (Au)L, false);
    R = e_create(a, common, (Au)R, false);
    if (!L->loaded && is_prim(L->autype)) L = e_load(a, L, null);
    if (!R->loaded && is_prim(R->autype)) R = e_load(a, R, null);

    Au_t elem_au = common->autype;
    LLVMTypeRef lt = lltype(common);
    bool is_f32 = (lt == LLVMFloatTypeInContext(a->module_ctx));

    // atan2 and pow use libm
    cstr fn_name = null;
    if (op == 12) fn_name = is_f32 ? "atan2f" : "atan2";
    if (op == 13) fn_name = is_f32 ? "powf"   : "pow";
    verify(fn_name, "unknown two-arg math op %d", op);

    LLVMValueRef fn = LLVMGetNamedFunction(a->module_ref, fn_name);
    if (!fn) {
        LLVMTypeRef args[] = { lt, lt };
        LLVMTypeRef fn_ty = LLVMFunctionType(lt, args, 2, 0);
        fn = LLVMAddFunction(a->module_ref, fn_name, fn_ty);
    }
    LLVMTypeRef args_ty[] = { lt, lt };
    LLVMTypeRef fn_ty = LLVMFunctionType(lt, args_ty, 2, 0);
    LLVMValueRef call_args[] = { _llvalue((enode)L), _llvalue((enode)R) };
    LLVMValueRef result = LLVMBuildCall2(B, fn_ty, fn, call_args, 2, "math2_r");
    return with_value(result, enode(mod, a, autype, elem_au, loaded, true));
}

AU_EXPORT enode aether_e_stack_array(aether a, etype elem_type, i32 count) {
    emit_guard;
    a->is_const_op = false;
    Au_t arr_au = def(a->autype, null, AU_MEMBER_TYPE, AU_TRAIT_SHAPED);
    arr_au->src = elem_type->autype;
    arr_au->elements = count;
    arr_au->is_pointer = true;
    // no_build (type inference, e.g. record-member parse): produce the shaped
    // array type WITHOUT emitting an alloca. returning e_noop(elem_type) here
    // dropped the shape, so a `local T[N]` member inferred as scalar T and lost
    // its [N x T] inline layout (and indexing).
    if (a->no_build) return enode(mod, a, autype, arr_au, loaded, false);
    etype elem = u(etype, elem_type->autype);
    if (!elem) elem = elem_type;
    etype_implement(elem_type, false);
    LLVMTypeRef lt = lltype(elem_type);
    LLVMTypeRef arr_type = LLVMArrayType(lt, count);
    LLVMValueRef alloc = entry_alloca(a, arr_type, "stack_arr");
    return with_value(alloc, enode(mod, a, loaded, false, autype, arr_au));
}

AU_EXPORT enode aether_e_stack_array_dynamic(aether a, etype elem_type, enode count_expr) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, elem_type);
    etype elem = u(etype, elem_type->autype);
    if (!elem) elem = elem_type;
    etype_implement(elem_type, false);
    LLVMTypeRef  lt        = lltype(elem_type);
    enode        loaded_ct = count_expr->loaded ? count_expr : e_load(a, count_expr, null);
    LLVMValueRef count_val = _llvalue((enode)loaded_ct);
    count_val = LLVMBuildIntCast2(B, count_val, LLVMInt32TypeInContext(a->module_ctx), false, "local_sz");
    LLVMValueRef alloc     = LLVMBuildArrayAlloca(B, lt, count_val, "stack_arr_dyn");
    Au_t arr_au = def(a->autype, null, AU_MEMBER_TYPE, AU_TRAIT_SHAPED);
    arr_au->src        = elem_type->autype;
    arr_au->elements   = 0;
    arr_au->is_pointer = true;
    return with_value(alloc, enode(mod, a, loaded, false, autype, arr_au));
}

AU_EXPORT enode aether_e_direct_cast(aether a, enode input, etype target) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, target);
    Au_t input_au = input->autype;
    if (input_au->member_type == AU_MEMBER_VAR)
        input_au = input_au->src;
    Au_t target_au = target->autype;
    if (target_au->member_type == AU_MEMBER_VAR)
        target_au = target_au->src;
    if (input_au->is_scalar && target_au->is_scalar) {
        etype input_type = u(etype, input_au);
        etype target_type = u(etype, target_au);
        enode custom = castable(input_type, target_type);
        efunc fn = instanceof(custom, efunc);
        if (fn && fn->autype->member_type == AU_MEMBER_CAST)
            return e_fn_call(a, fn, a(input), false, true);
    }
    // numeric primitives convert; bitcast only fits same-layout types
    if (is_prim(canonical(input)) && is_prim(target))
        return e_convert_or_cast(a, canonical(target), input);
    // a vector cast to a raw pointer hands its origin, not the object
    Au_t iv = au_arg_type((Au)input->autype);
    Au_t tv = au_arg_type((Au)target->autype);
    if (iv && tv && au_is_vector(iv) && !tv->is_class &&
            (tv->is_pointer || (tv->traits & AU_TRAIT_POINTER) ||
             target->is_explicit_ref || target->autype->is_explicit_ref))
        return e_convert_or_cast(a, target, input);
    LLVMValueRef val = _llvalue((enode)input);
    LLVMTypeRef target_ll = lltype(target);
    bool loaded9 = input->loaded;
    if (LLVMTypeOf(val) != target_ll) {
        // a struct reinterpret reads the bits through the slot pointer;
        // bitcast cannot produce an aggregate value
        if (LLVMGetTypeKind(target_ll) == LLVMStructTypeKind &&
            LLVMGetTypeKind(LLVMTypeOf(val)) == LLVMPointerTypeKind) {
            val = LLVMBuildLoad2(B, target_ll, val, "direct_cast");
            loaded9 = true;
        } else if (LLVMGetTypeKind(target_ll) == LLVMPointerTypeKind &&
                   LLVMGetTypeKind(LLVMTypeOf(val)) == LLVMIntegerTypeKind)
            val = LLVMBuildIntToPtr(B, val, target_ll, "direct_cast");
        else if (LLVMGetTypeKind(target_ll) == LLVMIntegerTypeKind &&
                 LLVMGetTypeKind(LLVMTypeOf(val)) == LLVMPointerTypeKind)
            val = LLVMBuildPtrToInt(B, val, target_ll, "direct_cast");
        else
            val = LLVMBuildBitCast(B, val, target_ll, "direct_cast");
    }
    return with_value(val, enode(mod, a, loaded, loaded9, autype, target->autype));
}

AU_EXPORT enode efunc_fptr(efunc f) {
    f->used = true;
    etype_implement((etype)f, false);
    etype func_ptr = pointer(f->mod, (Au)f);
    // in C, we get the address here
    // merely the f->value, with a type given as f->type or pointer(f->type) ?
    return with_value(_llvalue((enode)f), enode(mod, f->mod, autype, func_ptr->autype, loaded, true));
}

// changes the type out, loads value
enode enode_deref(enode n) {
    aether a = au_active(n->mod);
    verify(!n->literal, "unable to dereference literal %o", isa(n->literal));
    etype typed = canonical(n);
    Au_t src = typed->autype->src;
    if (a->no_build) return e_noop(a, u(etype, src));
    verify(src, "cannot dereference type %o", typed);
    etype src_etype = u(etype, src);
    // C array decay: dereferencing a pointer to an array type yields the pointer, not a load
    if (src->elements > 0)
        return with_value(_llvalue((enode)n), enode(mod, a, autype, src, loaded, false));
    return with_value(LLVMBuildLoad2(B, _lltype_slot(src_etype), _llvalue((enode)n), "deref"), enode(mod, a, autype, src, loaded, true));
}

AU_EXPORT enode aether_e_not(aether a, enode L) {
    emit_guard;
    a->is_const_op = false;
    if (a->no_build) return e_noop(a, etypeid(bool));

    if (!L->loaded && !is_ptr(L) && !is_class(L) && !is_func_ptr((Au)L))
        L = enode_value(L, true);

    LLVMValueRef result;
    etype Lm = canonical(L);
    verify(convertible(Lm, etypeid(bool)),
        "cannot apply '!' to %o (not convertible to bool)", Lm);
    // canonical() resolves through a ref to its pointee (ref u8 -> u8), so the
    // is_ptr(Lm) checks below miss a real pointer value and fall into the
    // integer branch (icmp ule <ptr>, i8 0 — mismatched operands). trust the
    // actual LLVM value type for the pointer case.
    bool val_is_ptr = LLVMGetTypeKind(LLVMTypeOf(_llvalue((enode)L))) == LLVMPointerTypeKind;
    if (val_is_ptr || is_ptr(Lm) || is_class(Lm) || is_func_ptr((Au)Lm)) {
        // for pointers, compare with null
        result = LLVMBuildICmp(B, LLVMIntEQ, _llvalue((enode)L),
            LLVMConstNull(LLVMTypeOf(_llvalue((enode)L))), "ptr-not");
    } else if (is_float(Lm)) {
        // for floats, compare with 0.0 and return true if > 0.0
        result = LLVMBuildFCmp(B, LLVMRealOLE, _llvalue((enode)L),
                               LLVMConstReal(lltype(Lm), 0.0), "float-not");
    } else if (is_unsign(Lm)) {
        // for unsigned integers, compare with 0
        result = LLVMBuildICmp(B, LLVMIntULE, _llvalue((enode)L),
                               LLVMConstInt(lltype(Lm), 0, 0), "unsigned-not");
    } else {
        // for signed integers, compare with 0
        result = LLVMBuildICmp(B, LLVMIntSLE, _llvalue((enode)L),
                               LLVMConstInt(lltype(Lm), 0, 0), "signed-not");
    }
    return value(etypeid(bool), result);
}

AU_EXPORT enode enode_retain(enode mem) {
    aether a = au_active(mem->mod);
    etype mdl = (etype)evar_type((evar)mem);
    a->is_const_op = false;
    // a lambda slot holds its lambda object, as a class slot does
    bool held = mdl->autype->is_class || mdl->autype->is_lambda;
    if (held && !a->no_build) {
        efunc fn_hold = (efunc)u(efunc, find_member(etypeid(Au)->autype, "hold", AU_MEMBER_FUNC, 0, true));
        e_fn_call(a, fn_hold, a(mem), false, false);
    }
    return mem;
}

AU_EXPORT enode enode_emit_release(enode mem) {
    aether a = au_active(mem->mod);
    etype mdl = (etype)evar_type((evar)mem);

    a->is_const_op = false;
    if (mdl->autype->is_class && !a->no_build) {
        efunc fn_drop = (efunc)u(efunc, find_member(etypeid(Au)->autype, "drop", AU_MEMBER_FUNC, 0, true));
        e_fn_call(a, fn_drop, a(mem), false, false);
    }
    return mem;
}

AU_EXPORT Au_t aether_pop_scope(aether a) {
    emit_guard;
    statements st = u(statements, top_scope(a));
    efunc prev_fn = context_func(a);

    if (prev_fn && !a->no_build)
        lldbg_set((enode)prev_fn, LLVMGetCurrentDebugLocation2(B));

    // a block's lines end at the last token it consumed
    if (st && a->coverage && st->probe_line > 0 && a->tokens && a->cursor > 0)
        coverage_probe_close(a, st->probe_id,
            (u32)((token)a->tokens->origin[a->cursor - 1])->line);

    pop(a->lexical);
    a->top = (Au_t)last_element(a->lexical);

    efunc fn = context_func(a);
    if (fn && (fn != prev_fn) && !a->no_build) {
        LLVMPositionBuilderAtEnd(B, _llentry((enode)fn));
        LLVMSetCurrentDebugLocation2(B, _lldbg((enode)fn));
    }
    return a->top;
}

AU_EXPORT etype aether_return_type(aether a) {
    for (int i = len(a->lexical) - 1; i >= 0; i--) {
        Au_t ctx = (Au_t)a->lexical->origin[i];
        etype ctx_u = u(etype, ctx);
        if (isa(ctx_u) == typeid(catcher) && ((catcher)ctx_u)->rtype)
            return ((catcher)ctx_u)->rtype;
        if (isa(ctx_u) == typeid(efunc) && ctx->rtype)
            return u(etype, ctx->rtype);
    }
    return null;
}

// ident is optional, and based on 
AU_EXPORT efunc aether_function(aether a, etype place, string ident, etype rtype, array args, u8 member_type, u32 traits, u8 operator_type) {
    Au_t context = place->autype;
    Au_t au = def(context, ident->chars, AU_MEMBER_FUNC, traits);
    if (traits & AU_TRAIT_OVERRIDE) {
        Au_t parent = find_member(context->context, ident->chars, member_type, 0, true);
        if (parent)
            au->member_index = parent->member_index;
    }
    if (context->member_type == AU_MEMBER_MODULE) {
        if (au->module && au->module != context) {
            fprintf(stderr, "MODULE OVERWRITE [aether_function]: %s (%p) module %p -> %p\n", au->ident, au, au->module, context);
            exit(1);
        }
        au->module = context;
    } else if (context->is_class || context->is_struct) {
        if (au->module && au->module != context->module) {
            fprintf(stderr, "MODULE OVERWRITE [aether_function]: %s (%p) module %p -> %p\n", au->ident, au, au->module, context->module);
            exit(1);
        }
        au->module = context->module;
    }

    if (!rtype) rtype = etypeid(none);
    int arg_idx = 0;
    each(args, Au, arg) {
        Au_t a = au_arg(arg);
        Au_t argument = def(au, arg_idx == 0 ? "a" : null, AU_MEMBER_VAR, 0);
        argument->src = a;
        micro_push(&au->args, (Au)argument);
        arg_idx++;
    }
    au->src = (Au_t)hold(rtype->autype);
    efunc f = efunc(mod, a, autype, au, used, true, loaded, true);
    return f;
}

etype aether_record(aether a, etype place, etype based, string ident, u32 traits) { sequencer
    Au_t au = def(place->autype, ident->chars, AU_MEMBER_TYPE, traits);
    au->context = (traits & AU_TRAIT_STRUCT) ? null : (based ? based->autype : etypeid(Au)->autype);

    // propagate is_user_init from ancestor chain
    Au_t walk = au->context;
    while (walk && walk != typeid(Au)) {
        if (walk->is_user_init) {
            au->is_user_init = true;
            break;
        }
        if (walk->context == walk) break;
        walk = walk->context;
    }

    etype n = etype(mod, a, autype, au);
    return n;
}

AU_EXPORT Au enode_literal_value(enode a, Au_t of_type) {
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

AU_EXPORT efunc aether_module_initializer(aether a) {
    emit_guard;
    if (a->fn_init) return a->fn_init;

    verify(a, "model given must be module (aether-based)");

    efunc init = function(a, (etype)a,
        module_initializer_symbol(module_identity(a)), etypeid(none), array(),
        AU_MEMBER_FUNC, AU_TRAIT_MODINIT, OPType__undefined);
    init->autype->access_type = interface_intern;
    init->has_code = true;

    etype_implement((etype)init, false);
    // exported: importing a module whose .so has no registration constructor
    // (app/live modules — the host drives their init) needs to dlsym+call
    // <ident>_initializer explicitly after dlopen (see aether_import_Au).
    // the initializer's re-entry guard makes repeat calls no-ops.
    if (_llvalue((enode)init)) {
        // exported for dlsym: split builds must not leave it hidden
        LLVMSetLinkage  (_llvalue((enode)init), LLVMExternalLinkage);
        LLVMSetVisibility(_llvalue((enode)init), LLVMDefaultVisibility);
#ifdef _WIN32
        // pe has no default export; this is visibility's counterpart there
        LLVMSetDLLStorageClass(_llvalue((enode)init), LLVMDLLExportStorageClass);
#endif
    }
    a->fn_init = hold(init);
    return init;
}

AU_EXPORT none aether_e_memcpy(aether a, enode _dst, enode _src, Au_t au_size) {
    emit_guard;
    if (a->no_build) return;
    a->is_const_op = false;
    LLVMTypeRef i8ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMValueRef dst  = LLVMBuildBitCast(B, _llvalue((enode)_dst), i8ptr, "dst");
    LLVMValueRef src  = LLVMBuildBitCast(B, _llvalue((enode)_src), i8ptr, "src");
    LLVMValueRef sz   = LLVMConstInt(LLVMInt64TypeInContext(a->module_ctx), au_size->abi_size / 8, 0);
    LLVMBuildMemCpy(B, dst, 1, src, 1, sz);
}

/// memcpy/memset with runtime size — called from silver parser for builtin interception
AU_EXPORT enode aether_e_memop(aether a, enode dst, enode arg2, enode size, bool is_memcpy) {
    emit_guard;
    if (a->no_build) return e_noop(a, null);
    a->is_const_op = false;

    // a vector operand is its element memory (origin)
    Au_t dv9 = dst->autype, sv9 = arg2->autype;
    while (dv9 && dv9->member_type == AU_MEMBER_VAR) dv9 = dv9->src;
    while (sv9 && sv9->member_type == AU_MEMBER_VAR) sv9 = sv9->src;
    bool dst_vec = dv9 && au_is_vector(dv9);
    bool src_vec = is_memcpy && sv9 && au_is_vector(sv9);
    LLVMValueRef vdst0 = dst_vec ? vec_origin(a, dst) : null;
    LLVMValueRef vsrc0 = src_vec ? vec_origin(a, arg2) : null;

    dst  = enode_value(dst,  true);
    arg2 = enode_value(arg2, true);
    size = enode_value(size, true);

    LLVMTypeRef  i8ptr = LLVMPointerTypeInContext(a->module_ctx, 0);
    LLVMTypeRef  i64   = LLVMInt64TypeInContext(a->module_ctx);
    LLVMValueRef vdst  = vdst0 ? vdst0 : LLVMBuildBitCast(B, _llvalue((enode)dst), i8ptr, "dst");
    LLVMValueRef vsz   = _llvalue((enode)size);

    if (LLVMTypeOf(vsz) != i64)
        vsz = LLVMBuildZExt(B, vsz, i64, "sz64");

    if (is_memcpy) {
        LLVMValueRef vsrc = vsrc0 ? vsrc0 : LLVMBuildBitCast(B, _llvalue((enode)arg2), i8ptr, "src");
        LLVMBuildMemCpy(B, vdst, 1, vsrc, 1, vsz);
    } else {
        LLVMValueRef vval = _llvalue((enode)arg2);
        LLVMTypeRef  i8   = LLVMInt8TypeInContext(a->module_ctx);
        if (LLVMTypeOf(vval) != i8)
            vval = LLVMBuildTrunc(B, vval, i8, "val8");
        LLVMBuildMemSet(B, vdst, vval, vsz, 1);
    }
    return dst;
}

define_class(etype,      Au)
// its nice to have an args scope + function scope, but we get the same with a statements + function too
// plus we have .args on the au, we also don't need a list for args when we have Au-t.args
//define_class(eargs,      etype)
define_class(macro,      etype)
define_class(catcher,    etype)
define_class(statements, etype)
define_class(evar,       enode)
define_class(emeta,      etype) // we need a type to track the usage of actual meta args in context
define_class(enode,      etype) // not a member unless member is set (direct, or created with name)
define_class(edecl,      etype)
define_class(efunc,      enode)
define_class(enamespace, etype)
define_class(emodule,    etype)
define_class(import,     enamespace)
define_class(aether,     emodule)

define_class(aclang_cc,  Au)
define_class(codegen,    Au)
define_class(code,       Au)

define_class(static_array, array)

AU_EXPORT void aether_module_anchor(void) { }

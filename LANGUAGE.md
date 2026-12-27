# Silver Language Design

This document describes the design principles, syntax rules, and constraints of the silver programming language. It is the authoritative reference for how the language works and why.

---

## Silver is a Build Language

Silver is unique in that the language IS the build system. There is no separate `CMakeLists.txt`, `Makefile`, `package.json`, or `Cargo.toml` for your project. The `.ag` source file describes everything — its dependencies, how to build them, what to link, and what to export. A single `import` line identifies a git repository, detects its build system (cmake, meson, cargo, make, autotools), builds it with that project's own tools, and links the result into your module.

This means silver builds other people's software — not just its own. Vulkan headers, GLFW, freetype, OpenCV, zlib, libpng — all built from source using their native build systems, driven by silver's import mechanism. The local silver install contains the full toolchain: clang, lld, llvm-ar, and the SDK. Nothing external is required.

```
import KhronosGroup:Vulkan-Headers/29184b9
import glfw:glfw/fdd14e6 <GLFW/glfw3.h>
    +GLFW_INCLUDE_VULKAN
    -lvulkan -lglfw3
import freetype:freetype/VER-2-13-3 <ft2build.h, freetype/freetype.h>
    -I{install}/include/freetype2
import AcademySoftwareFoundation:openexr/0b83825
    -DBUILD_SHARED_LIBS=ON
```

Each dependency is pinned to a commit hash. No version ranges, no lock files, no resolver. You know exactly what you're building.

---

## Design Elements

**Native apps and libraries.** A module builds to a shared library or executable. Resources live in the module folder — available during development and packaged for release.

**Debug-first.** Every build emits full LLDB debug information. Debug is the default. Release builds use `-O2` with AVX2/FMA and emit object files directly from LLVM in-memory.

**C interop through Au.** Write `.c` or `.cc` companion files next to your `.ag` source. They compile and link automatically with full access to your types. C headers are parsed through an integrated libclang frontend — macros, structs, functions, and enums are available at design time.

**Self-contained toolchain.** The silver install includes clang, lld, llvm-ar, and the SDK. File watching (`--watch`), build caching, clean builds (`--clean`), and module search paths are built in. One binary, no external dependencies.

---

## Module Structure

A module is a directory containing a matching `.ag` file:

```
mymodule/
  mymodule.ag       # silver source
  mymodule.c        # C companion (optional)
  mymodule.cc       # C++ companion (optional)
```

A folder with its own matching source file is an internal module.
For example, `features/itest/itest.ag` can `import imod` from
`features/itest/imod/imod.ag`.

- An import first checks the current module's children, then the
  children of each enclosing module up to the build target. Next
  it checks extensions in the current folder and external modules.
- Silver links each imported internal module into the target once.
  Changing its source rebuilds the target. External modules keep
  their shared libraries.
- A nested app can also run directly. From the Silver folder, run
  `silver features/texttest` or `silver --test features/itest`.
- Other folders such as `data/` and `images/` supply resources.
  Each module has its own share folder. Internal module sources
  stay out of the parent's share.
- A `.c`, `.cc` or `.rs` companion named for the module implements
  what the `.ag` declares: a func with no body is the companion's.
- More `.ag` files in the folder are the same module: each starts
  `extend <module>` and is imported by name (`import More`). The
  module may name itself there; any other name is an error.
- `export` lines write the module's registry (`export/<module>.agi`),
  read by orbiter and other tools:

```
export 1.0.0                         # its version
export FEATURES_MODE: 'test'         # set in the environment at init
export extensions [ '.feat' ]        # files it opens
export landscape: true               # a flag
export formats [ '.fa': FileType.ascii, '.fb' ]   # values by kind
```

- An app's public members are its command line: `--depth 4 --fast`
  set `depth` and `fast`; a `default` member takes the bare argument.

---

## Declarations

`:` declares. `=` assigns. These are always distinct operations.

```
x: i32 0           # declare x as i32, value 0
x = 10              # assign 10 to existing x
y: x + 1            # declare y, type inferred from expression
```

`=` will never create a variable. `:` always does.

Name the type only when it changes something. A value that
already has the type is declared without it; naming it again
is a build error ("type 'string' is redundant"):

```
s: '{minutes}'               # right: interpolation is a string
s: string [ '{minutes}' ]    # error: string is redundant
n: f32 [ count ]             # right: count is i64, n is f32
```

The same holds for every cast and operation: what is written
happens. A cast to the type a value already has, or to the type
its declaration converts it to anyway, is a build error ("cast to
'i32' changes nothing"), primitives included. The reader can
trust that each conversion they see is a real one:

```
c: i32 [ w / (150.0 * u) ]          # right: the declaration converts
c: i32 [ i32[ w / (150.0 * u) ] ]   # error: the cast changes nothing
```

A literal's cast is allowed (`f32[ 1 ]`). `silver --fix_casts
<module>` takes every such cast out of the module's sources (and
its imports') in place of the error: `T[ x ]` becomes `x`, `T[ a +
b ]` becomes `(a + b)`; it rewrites source and installs nothing.

A name is letters of any script, `_` and digits (not first):
Chinese, Japanese, Cyrillic, accented Latin. Punctuation, symbols
and emoji are not letters (`、` `。` `×` end a name). Names stay
UTF-8 bytes from the source to the symbols in the binary:

```
func 加 [ 甲: i32, 乙: i32 ] -> i32
    return 甲 + 乙

class 帐户
    public 余额 : i32
```

---

## Types

### Primitives
`i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 bool none`

### Built-in
`string array map path shape handle symbol`

### Pointers
`ref T` — pointer to T. Used for C interop, stack arrays, and explicit reference passing.

### Allocation
`new T [ count ]` — heap-allocates contiguous typed memory. `local T [ count ]` — stack-allocates.

### Order
Enums, aliases and forward references resolve in passes: a type may
be used before the line that declares it.

---

## Functions

```
func name [ arg1: Type, arg2: Type ] -> ReturnType
    body
```

- No `-> Type` means `-> none`
- At expression level 0, zero-arg calls omit brackets: `ensure_seeded`
- In expressions, brackets are required: `result: add[ 1, 2 ]`

- An argument may be a type alone, C style: `func f [ i32 ] -> i32`
- `no-op` is an empty statement
- Names are letters of any script, read in Unicode's NFC: `é` as one
  character or as `e` and an accent is the same name
- The nearest declaration wins: a local may take the name of a module
  func, a C import, a type, an import alias or a member (its own
  class's or a base's; `a.name` still reaches the member)

### Access
- `public func` — exported
- `intern func` — module-internal
- No modifier at module level — public by default
- No modifier in a class — private by default

### Expect Functions
`expect func` declares a test. The compiler verifies it returns `true`:

```
expect func test_math [] -> bool
    return add[ 1, 2 ] == 3
```

`silver --test <module>` runs every expect in the order written; a
failure fails the build. A test declared in a class runs on a new
default instance of it. `expect cond` alone is an assertion.

When every expect passes, the module is marked tested:
`install/tmp/<module>.tested` is touched (a `--release` build's own
test run marks it too). A module whose export says `reload
['tested']` is live reloaded by a rebuild only once that mark is
newer: a build that is not tested waits, running code stays as it
is, and the reload comes when the mark does.

```
export reload ['tested']      # rebuilds reload only once tested
export reload ['trust']       # a good build marks it; reload after
```

With `trust` the build is the whole transaction: a good build marks
the module tested itself, and the running app reloads after it.

Orbiter is gated this way: it is the platform everything runs in,
so a half-done change never reloads under the user. There the mark
is part of the agent's work rather than a step the user takes: an
agent changing orbiter touches `install/tmp/orbiter.tested` when its
change is done and checked, and that is what reloads it.

### Export Functions
`export func` runs at the module's build, for one-off work whose
result is kept (a baked map, a written table). Each runs once per
source: after it runs, a stamp of its file's hash is written, and a
later build (a `--clean` one too) skips it until that file changes.
`--export` runs them all again.

---

## Commaless Arguments (CSS-Style Matching)

Without commas, arguments match parameters by type:

```
set_margin 20px
transition 200ms ease_in
```

With commas, arguments are positional:

```
resize[ 800, 600 ]
```

No varargs. Fixed arity means every type is known.

---

## Scalars

```
scalar px  : f32
scalar ms  : i64
```

The type name becomes a numeric suffix: `200px`, `16ms`. Type-safe — `px` and `em` are different types. Casts between scalars compile to single arithmetic instructions.

Integer scalars reject float literals: `14.4ms` is a compile error when `ms : i64`.

A scalar prints as its value with its unit as a suffix (`'{d}'` is
`200ms`) unless it declares its own string cast.

---

## Classes

Reference-counted, heap-allocated. A class's members (fields, methods,
their types and meta) can be enumerated at run time.

```
class Counter
    public count: i64
    func init []
        count = 0
    func increment []
        count += 1
```

Construct with property pairs:

```
c: Counter [ count: 0 ]
```

### Inheritance

The parent class name becomes a keyword:

```
Counter DoubleCounter
    func increment []
        super.increment[]
        count += 1
```

### Abstract Methods and Overrides
A method with no body is abstract: a subclass supplies it. An
override may return a C typedef of the base's return type. A class
may carry its own meta type: `class MetaHolder < string >`.

### Methods Written Apart
A method is declared in its class and its body may be written in
another file of the module, as `func Class.method`; its header may
run over several lines, as in the class. That file is imported
after the class:

```
class Board
    func place [ x: i32, y: i32,
                 piece: string ] -> bool

# Moves.ag (extend mymodule)
func Board.place [ x: i32, y: i32,
                   piece: string ] -> bool
    ...
```

### Redeclared Members
A subclass setting a base member's value keeps the base's type: a
number redeclared with a literal is the base's `f32`, not the
`f64` the literal reads as.

```
class Faded
    public fade : f32
Faded Fader
    fade : 24.0        # still f32
```

### Member Access
- `public` — readable outside, written inside
- `mutable` — writable from outside too
- `intern` — module-internal
- `static` — one per type, shared by every instance
- `context` — read-only, injected by type matching
- `expect` — required at construction
- `action func` — a method a host or an agent may call, found by
  its access (orbiter's menus list a hosted app's actions)
- `attrib` — a static object built when the module loads,
  declaration-time data a reader finds by its trait (trinity reads
  shader bindings so)

```
class Counter
    public  count  : i64
    mutable label  : string
    intern  hidden : i64
    static  made   : i64
    action func bump []
        count += 1
```

At module level, `persist x : T [ v ]` is a static with a start
value that a live reload carries over to the new code (the old
value is kept, never re-initialized). Its type must come from a
module the reload does not replace.

### Member Meta
Classes in brackets before a member are its meta, readable at run
time through the member's descriptor (`meta.m`, the second in
`meta.member_b`):

```
class MemberMeta

class Host
    public [ MemberMeta ] value : i32
    public [ MemberMeta ] func marked [] -> none
        no-op
```

### Change Blocks
Statements indented under a member run after each store to it from
outside its `init` (a method's store counts):

```
class Watched
    public stores : i32
    public v : i32
        stores += 1
```

### Dynamic Dispatch
Calls are direct by default. `*` asks for the object's own
override: `shape.describe*[]`.

### Public Type Exposure Rule
Public members and public function arguments cannot expose C-imported opaque types. Use `intern` for members that reference C types without typesize.

---

## Structs

Value types. Passed by reference to methods. No reference counting.

```
struct vec3f
    public x: f32
    public y: f32
    public z: f32
    operator + [ b: vec3f ] -> vec3f [ x: x + b.x, y: y + b.y, z: z + b.z ]
```

A struct is passed, returned and read out of arrays, vectors,
pointers and members by its value; a small one comes back in C's
registers, a large one by pointer. Same-size structs convert by
construction: `rgbaf [ v ]` (see Construction).

---

## Enums

```
enum Color : u8
    red:   1
    green: 2
    blue:  3
```

Bare member names work in switch cases. Enums convert to integers and floats.

An enum may hold floats (`enum Ease : f32`); a value with none counts
on from the last. Meta types follow the storage type, and a value is
found from its name at run time.

---

## Control Flow

### if / el

```
if [ condition ]
    body
el [ other_condition ]
    body
el
    body
```

### for

```
for [ i: i32 0, i < n, i += 1 ]
    body
```

Single expression = condition only (while loop):

```
for [ running ]
    process
```

### for in

```
for [ x: i64 ] in v                  # each value
for [ x: i64, i: i64 ] in v          # with its index
```

A null vec iterates zero times; a map from a call is walked as a
local one is.

### while

```
while [ condition ]
    body
```

### switch

```
switch [ expr ]
    case value1
        body
    case value2, value3
        body
    default
        body
```

Cases never fall through. Bare enum member names work when type is inferred.

---

## Expressions

### Ternary
Condition must be in parentheses:

```
result: (x > 0) ? x : -x
```

### Cast
`T[ x ]` converts: a real conversion by the target type (its
construct or the value's cast), never a reinterpretation of the
same bits. A declaration converts too, so its value needs no cast
of its own (see Declarations):

```
y: f32 [ count ]          # the declaration converts
z: f32[ a ] * k           # a cast inside an expression
```

### Null Guard
`->` between member accesses returns default if null:

```
value: obj->field->subfield
```

### Short-Circuit
`||` and `&&` are short-circuit. When types match, they return the value (like JavaScript). When types differ, they return `bool`.

```
a: x || fallback     # returns x if truthy, else fallback
b: x && y            # returns y if x is truthy
```

### Null Coalescing
```
value: ptr ?? fallback
```

### Ranges and Matches
```
x == (1, 3, 5, 7)      # true when any one matches
x != (2, 4, 6)         # true when none match
x == (2 ... 10)        # inclusive range
x != (6 ..< 9)         # end-exclusive range
c: (a <=> b)           # spaceship: -1, 0 or 1 (i32)
nn: not false          # `not` is `!`
```

### Types at Run Time
`typeid[ T ]` (or of a value) is its type's descriptor (`Au_t`);
`x inherits T` walks the ancestry:

```
ok: bool [ typeid[ s ] == typeid[ string ] ]
ok: bool [ d inherits Counter ]
```

---

## Strings

Single quotes interpolate, double quotes are literals:

```
log 'hello {name}, value is {x}'
```

A value formats C style by a postfix: `x.2f`, `n.02x`, `n.05d`,
`s.4s`, in `{}` or anywhere, and the chain goes on from the string
(`x.2f.count`).

A double-quoted string is a C string: it never interpolates (its
braces are text). A string compares by content, a parameter too.
Every C escape gives its code; quotes nest inside an interpolation.

A single-quoted literal of one character (`'a'`, `'{'`) is a
character, as in C; a one-character string is double-quoted
(`"a"`) or written where a string is expected
(`x : string [ "^" ]`).

`#` starts a line comment; `##` alone on a line opens a block
comment that the next `##` line closes.

A `{ }` block given to a string type (`string`, `command`, `path`)
interpolates the same way; `{{` and `}}` are a literal brace. A
`command` block may span lines and reaches the shell as one line:

```
run : command { rm -rf {root}
    2>&1 }
env : string { ${{HOME}}/bin }    # ${HOME}/bin
```

Other types built from a block (`CSS`, `Region`) keep its text
as written.

A block keeps its lines and their indents, less the indent all its
lines share. It starts with the newline after its `{`: `.trim[]`
when that is not wanted.

```
s : string {
    a
      b
    c
}                       # '\na\n  b\nc'
```

A quote glued to a name inside a block starts a string when what
follows it is not a letter (`awk -F': *'` is `-F` then the string
`': *'`); before a letter it stays an apostrophe (`Euclid's`). An
apostrophe right after an interpolation is text: `'{name}'s'`.

A list in a string is its values; a list of bytes is its text; a
struct is its fields:

```
v : vec f32 [] [ 1.5, 2.25 ]
b : vec u8 [] [ 104, 105 ]
log '{v} {b}'           # [ 1.5, 2.25 ] hi
p : vec InterpPt [] [ InterpPt [ x: 1.0, y: 2.0 ] ]
log '{p}'               # [ [ x: 1.0, y: 2.0 ] ]
```

---

## Collections

```
items: array i32 [ 1, 2, 3 ]
data:  map image<string> [ hsize: 32 ]
```

A map type's own settings follow its key after a comma, set on each
map made of the type before its init: a map that will hold many
keys is made with buckets for them.

```
heads : map string [ string, hsize: 1048576 ] []
```

### vec
- `vec T` alone is a null slot; `vec T []` makes an empty growable
  one; `vec T [ n ]` is one allocation with room for n inline
  (growing past it moves them, values kept); `vec T [] [ a, b ]`
  seeds it with values; `vec T [ v ]` copies another vec,
  converting elements (by value, the source's cast or the target's
  construct)
- a vec takes one index per dimension when shaped
- `find`, `index_of`, `remove`, `insert`, `reverse`, `pop`, `shift`
  (the front), `unshift`, `concat`, `clear`, `count`
- an element is its value as a condition, in a ternary or with
  `&&` / `||`; an empty object slot is false
- handed to C, a vec passes its element memory

A map key may be an expression in braces: `[ {k}: v ]`.

`v += x` appends to a vec; a number is taken as the vec's element
type (an `f64` literal or a ternary into a `vec f32`):

```
v : vec f32 []
v += 2.5
v += (on) ? 1.0 : 0.0
```

### Type Parameters
Collections with `meta.a` require a type parameter:

```
items: array i32           # required
data:  map image<string>   # value type, <key type>
```

Exception: types that inherit from a collection with meta already set (e.g. `tokens` inherits `array` with element type preset).

### Iteration

```
for [ val: ElementType ] in array_member
    use val

for [ val: ValueType, key: KeyType ] in map_member
    use key, val
```

---

## Construction

### Property Pairs
Objects are constructed with named field pairs:

```
c: Counter [ count: 0, name: 'test' ]
```

### Shorthand Property Pairs
When the variable name matches the field name, use `:name` shorthand:

```
sk [ vk: vk, format: Pixel.rgba8, :width, :height ]
# equivalent to: width: width, height: height
```

### Single-Arg Struct Construction
When a single argument is passed to a multi-field struct and the types are convertible (same size), it acts as a cast:

```
f_color: rgbaf [ ref pbr.baseColorFactor ]   # vec4f -> rgbaf, same layout
```

---

## Shapes

Native dimensional literals:

```
s: 4x4
data: new f32 [ 32x32x1 ]
```

`*` inside `[]` after `new` is a shape operator. Pre-compute products as `i32` before passing to `new`.

---

## Math Builtins

All work on scalars and arrays. Array versions emit loops that LLVM auto-vectorizes with AVX2 at `-O2`.

### Single-arg
`sqrt sin cos tan asin acos atan exp log floor ceil round abs`

### Two-arg
`min max atan2 pow clamp`

Usage: `sqrt[ x ]`, `min[ a, b ]`, `clamp[ val, lo, hi ]`

---

## Element-wise Array Operations

Primitive arrays (`new f32`, `local i32`, etc.) support element-wise arithmetic:

```
a: new f32 [ 1024 ]
b: new f32 [ 1024 ]
c: a + b              # element-wise add
d: a * 2.0            # scalar broadcast
```

Operators: `+ - * / %`. Type promotion follows C rules (`i32 * f64` promotes to `f64`).

---

## Inline Assembly

```
asm x86_64
    mov rax, 1
    syscall

result: i64 asm [ x, b ]
    add x, b
    return x
```

Platform-conditional on the same line. Auto-gathers variables when no `[ args ]`.

---

## Imports

### Local modules
```
import mylib
```

### C headers
```
import <stdio.h>
import <math.h>
```

### Git dependencies
```
import user:project/commit_hash
import glfw:glfw/fdd14e6 <GLFW/glfw3.h>
    +GLFW_INCLUDE_VULKAN
    -I{install}/include/special
    -lvulkan -lglfw3
```

Silver clones the repository, detects the build system, and builds:

| Detected File | Build System |
|---|---|
| `module/module.ag` | silver |
| `CMakeLists.txt` | CMake |
| `meson.build` | Meson |
| `Cargo.toml` | Cargo (Rust) |
| `BUILD.gn` | GN |
| `Makefile` / `configure` | Make / Autotools |

### Import body options
- `+DEFINE` — C preprocessor define
- `+DEFINE=VALUE` — define with value
- `-DCMAKE_FLAG=VALUE` — passed to cmake
- `-I{install}/path` — include path (interpolated)
- `-lfoo` — link flag
- `>> shell command` — post-build shell command (interpolated)

### More import forms
```
import <ctype.h, limits.h>              # several headers, one line
import <cpp.hpp>                        # .hpp: a C++ unit
import <feat.h>                         # a header with its own config
    -DFEAT_BASE
    { (apple) ?? -DFEAT_OS }            # a flag only where defined
    +FEAT_LEVEL=3
import bzip2:bzip2/66c46b8 <bzlib.h> from gitlab   # another remote
import random with RandomExtra as rnd   # an extension, then an alias
import https://example.com/file.txt     # one file, fetched once
    > cp {import_file} {install}/share/me/data/file.txt
```

An extension adds classes and functions to the module it extends and
sees that module's interns. C++ templates a module uses are
instantiated on demand. C macros come in as values and calls (casts,
suffixed numbers, joined strings, function-like macros); a C typedef
of a fixed array fills from a list.

### Module parameters
```
import mymod
    debug: true
    coolteen: 'Tim2'
```

Module-scope members become configuration inputs. Set by the importer, read-only from within.

---

## Error Handling

```
expect condition, 'message {detail}'    # debug trap on failure
check condition, 'message'              # verify assertion
fault 'critical failure'                # unconditional abort
```

### try / catch / finally
`throw` raises a message; `catch` takes it, `finally` always runs
(it unwinds through setjmp):

```
try
    raise_feature[ 'boom' ]
catch [ message: string ]
    caught = message
finally
    hits += 1
```

---

## Operator Overloading

```
operator + [ b: Vec2 ] -> Vec2 [ x: x + b.x, y: y + b.y ]
cast -> string [ '{x}, {y}' ]
```

### Hat Operator (Multi-Value Comparison)
```
r: x == (1, 3, 5, 7, 9)    # true if x matches any
```

---

## Subprocedures

```
z: i32 sub
    if [ b > 0 ]
        return b + 1
    break
```

`sub` stores the body. `z[]` re-invokes with current scope.

---

## Lambdas

```
lambda on_event [ event: string :: source: string ] -> bool
    log '{source}: {event}'
    return true
```

`::` separates call args from captured context.

A lambda type names its return and args: `fn: lambda i64 [ i64 ]`.
An inline lambda declares its args; everything else its body uses is
copied into its context where it is made (a later change outside is
not seen). Kept in a member, the member holds it, so a closure lives
past the frame that made it.

```
f: lambda [ n: i64 ]
    return n * 2 + base
f2: lambda s.step_twice[ base ]       # a method bound with its context
```

`lambda tick[]` binds a plain function (no context): it is one
static instance per function, never counted or freed, so a slot
takes it, drops it and takes it again at no cost:
`e.think = lambda tick[]`, `e.think[ e ]`, `e.think = null`.

### async
`async` fans work items out to threads: each item goes to its
`work_fn` (a lambda, its captures in its context); `sync[ null ]`
joins them:

```
t : async [ work_fn: lambda run_job[ h ], work: jobs ]
t.sync[ null ]
```

---

## Platform

### Conditionals
```
ifdef [ linux ]
    import wayland
ifndef [ windows ]
    import <unistd.h>
```

Predefined: `x86_64 arm64 apple linux windows`. They are bool values
in code too: `return x86_64 || arm64`.

That is the whole space: `ifdef` and `ifndef` test only these
names, and they describe the build's target (its architecture and
system), nothing else. A user passes no defines to silver, and C
defines never reach `ifdef`, so no flag or header can steer which
silver code is built; the target alone does.

### Build Targets
| OS | Library | App |
|----|---------|-----|
| Linux | `.so` | (none) |
| macOS | `.dylib` | (none) |
| Windows | `.dll` | `.exe` |

---

## Build & Run

```bash
make                    # build debug (default)
make release            # build release
make clean              # clean headers

# compile a module
./platform/native/debug/silver foundry/myapp/myapp.ag

# with options
silver --watch foundry/myapp    # file watcher mode
silver --clean foundry/myapp    # force rebuild all
silver --release foundry/myapp  # release build with -O2
silver --export --build myapp   # run its export funcs again
silver --fix_casts myapp        # take out casts that change nothing
```

---

## Constraints

- **No `const` locals.** Module-level members are the only constants. LLVM optimizes never-modified locals automatically.
- **No varargs.** Fixed arity enables commaless type-matching.
- **No nested generics.** Use `alias` for complex types.
- **No `goto`.** Use `sub` for scoped reusable blocks.
- **No `-> none` on functions.** Omit the return type entirely.
- **Public members cannot expose C opaque types.** Use `intern`.
- **Collections require type parameters.** `array i32`, not `array`.

---

## License

MIT License. Copyright (C) 2017 Kalen Novis White.

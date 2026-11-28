# S++ v1.0.0 Language Specification and System Reference Manual

---

## 1. Architecture and Toolchain Reference

The S++ toolchain consists of two native executables:
* `sppc`: The compiler frontend, static analyzer, C code emitter, code formatter, and REPL driver.
* `spm`: The project lifecycle, workspace orchestrator, and dependency manager.

### 1.1 `sppc` Compiler Interface

`sppc` parses S++ source files (`.spp`), validates static typing rules, translates verified ASTs into an intermediate C representation, and invokes the host C compiler to produce native binaries.

The runtime library relies on POSIX system interfaces (`fork`, `execvp`, `waitpid`, `kill`, `realpath`, `clock_gettime`, `environ`). Cross-compilation targets must be POSIX-compliant environments.

```bash
# Compilation to a standalone native binary
sppc source.spp -o binary_name --allow-foreign

# Release build with level-3 optimization
sppc source.spp -o binary_name -O3 --allow-foreign

# Debug build with system debug symbols (-g)
sppc source.spp -o binary_name -g --allow-foreign

# Static analysis and type verification (non-emitting dry-run)
sppc source.spp --check --allow-foreign

# Retain and output transpiled C source
sppc source.spp --emit-c build/output.c --keep-c --allow-foreign

# Instrumentation build with ASan and UBSan
sppc source.spp -o binary_name --sanitize --allow-foreign

# Target-specific POSIX cross-compilation
sppc source.spp -o binary_name --target aarch64-linux-gnu --allow-foreign

# Source code formatting
sppc fmt source.spp          # Formats file in-place
sppc fmt source.spp --check  # Validates formatting compliance (exits 1 on divergence)

# Interactive execution
sppc repl

# Version display
sppc --version
```

#### Compiler Flags

| Flag | Category | Operational Semantics |
| :--- | :--- | :--- |
| `-o <path>` | Emission | Designates target binary output path. |
| `-O0`, `-O1`, `-O2`, `-O3`, `-Os`, `-Og`, `-Ofast` | Optimization | Sets backend C compiler optimization level. |
| `-g` | Debugging | Preserves native symbols and source-level debug metadata. |
| `--allow-foreign` | Security | Authorizes execution of OS process orchestration, filesystem handle manipulation, and inline foreign C. |
| `--sanitize` | Safety | Instruments generated binaries with Address and Undefined Behavior Sanitizers. |
| `--check` | Diagnostics | Executes lexical, syntactic, and semantic type analysis without file emission. |
| `--emit-c <path>` | Emission | Directs generated C code to the specified filesystem path. |
| `--keep-c` | Emission | Retains the generated C translation unit in the temporary build path. |
| `--target <triple>`| Target | Target platform triple matching `^[A-Za-z0-9_.-]+$` (cannot begin with `-`). |

#### Foreign and Unsafe Subsystem Authorization (`--allow-foreign`)
The `--allow-foreign` flag is a mandatory compile-time gate. If any of the following operations appear in the AST, compilation terminates with a security violation unless this flag is explicitly supplied:
* Inline C block execution: `stdc:RunC`
* Direct filesystem handle manipulation: `openfs`
* Process management primitives: `stdprocess:exec`, `stdprocess:execCapture`, `stdprocess:spawn`, and `stdprocess:execWithEnv`

---

### 1.2 `spm` Project and Workspace Manager

`spm` standardizes project structure, external Git dependency trees, automated regression testing, and packaging.

#### Workspace Hierarchy

```text
project_root/
├── se.config.toml     # Manifest: metadata, dependencies, build targets, lifecycle hooks
├── spm.lock           # Plain TOML manifest recording resolved dependency versions and source URLs/paths
├── src/
│   ├── main.spp       # Primary application entry translation unit
│   ├── SPPCache/      # Transient compilation artifacts and intermediate targets
│   └── SPPOutput/     # Compiled native output binaries
└── tests/
    └── test_suite.spp # Automated verification and regression test units
```

#### Manifest Validation Constraints (`se.config.toml`)

All identifiers and filesystem entries in `se.config.toml` are checked against strict schema constraints:
* **Identifiers**: Project names, package names, script keys, and library names must match `^[A-Za-z0-9_-]+$` with a maximum length of 64 characters.
* **Path Bounds**: The `header` and `sources` entries must be relative paths strictly within the module directory (max 255 characters). Absolute paths (leading `/`) and directory traversal sequences (`..`) are rejected at configuration parse time.

#### Project Operations

```bash
# Workspace initialization
spm init

# Compiles binaries defined in the package manifest
spm build

# Executes target lifecycle routines defined under [scripts] in se.config.toml
spm run <script_identifier>

# Dependency management
spm install                                             # Resolves and fetches locked dependencies
spm install https://github.com/org/repo.git --name pkg  # Adds remote Git repository
spm update                                              # Updates remote references to head revision

# Automated test execution
spm test tests/ --allow-foreign --sanitize

# Workspace cleaning
spm clean                                              # Deletes SPPCache/ and SPPOutput/

# Distribution bundling
spm pack                                               # Creates a compressed distribution tarball (.tar.gz)

# Version display
spm --version
```

---

## 2. Lexical Conventions and Grammar

Every S++ statement must terminate with a semicolon (`;`). White space is not significant except as a token separator.

### 2.1 Program Entry Point

Execution begins at the parameterless `Main` function. Secondary translation units omit `Main` and export symbols for consumption by parent modules.

```spp
import stdsys;

declare function Main() {
    stdsys:exit(0);
}
```

### 2.2 Literals and String Formats

S++ provides three string literal representations:
1. **Standard String (`"..."`)**: Standard escape sequences (`\n`, `\t`, `\"`, `\\`) are resolved at compile time.
2. **Raw String (`r"..."`)**: Escape parsing is disabled; every character represents its literal byte value.
3. **Interpolated String**: Evaluates embedded expressions at runtime.

#### Interpolation Grammar Rules
Interpolation placeholders in `printf` (`<...>`) evaluate only:
* Simple variable identifiers: `<identifier>`
* Single-level struct field access: `<struct_identifier.field_identifier>`

Complex expressions, binary arithmetic, nested lookups, and function calls enclosed in `<...>` are not evaluated and will be printed literally.

```spp
declare str user = "operator";
declare UserProfile profile = UserProfile();
profile.username = "root";
profile.permissions = 777;

// Valid: evaluated and formatted
printf("User: <user>");
printf("Active: <profile.username> (<profile.permissions>)");

// Invalid expression: prints '<1 + 2>' literally
printf("Result: <1 + 2>");
```

---

### 2.3 Compilation and Parser Invariants

The `sppc` frontend enforces fixed resource bounds during AST construction:
* **Source Size**: Maximum source file size is 64 MiB (`SPP_MAX_SOURCE_BYTES = 67108864`). Files exceeding this size are rejected before tokenization.
* **Grammar Depth**: Maximum AST nesting depth is 256 levels (`MAX_PARSE_DEPTH = 256`). Source code exceeding this bracket, control flow, or block depth triggers a parser overflow diagnostic. 

---

## 3. Type System and Memory Semantics

S++ implements a static type system. Every variable declaration must have an explicit type binding. The parser rejects untyped `declare var` declarations.

### 3.1 Primitive Types

| Type Identifier | Machine Representation | Semantic Description |
| :--- | :--- | :--- |
| `int` | 64-bit signed integer | Two's complement integer (`int64_t`). |
| `float` | 64-bit IEEE 754 | Double-precision floating point (`double`). |
| `str` | Pointer + length descriptor | UTF-8 encoded mutable byte string buffer. |
| `bool` | 8-bit boolean | Logical state (`true` or `false`). |
| `path` | Normalized string buffer | Platform-canonical filesystem path descriptor. |
| `undef` | Unit representation | Explicit nullary state indicator (`nil`). |
| `array` | Dynamic heap vector | Homogeneous or heterogeneous dynamic array container. |

```spp
declare int count = 42;
declare float ratio = 3.14159;
declare str name = "spp_v1";
declare bool active = true;
declare path filepath = "/var/log/spp_test.log";
declare undef emptyVal = nil;
```

### 3.2 Typed Variable Declarations (`declare var <name>: <type>`)

When using `var`, the declaration must include an explicit type annotation after a colon (`: <type>`):

```spp
declare var slot: str = "initial";
```

### 3.3 Opaque Standard Library Handles (`declare var <name>: undef`)

Functions returning polymorphic or internal C handles (such as `stdjson:parse`, `stdtoml:parse`, `stdsys:listEnv`, and `stdrandom:choice`) are received into variables typed as `undef`:

```spp
declare var doc: undef = stdjson:parse("{\"key\": 123}");
declare int val = stdjson:getInt(doc, "key");
```

### 3.4 Value Reassignment and Type Coercion

* **Same-type updates** use the standard assignment operator (`=`):
  ```spp
  count = 100;
  name = "updated_name";
  ```

* **Type coercion / casting** changes the underlying type of a variable slot. It requires the `overwrite` keyword combined with `&& type : <target_type>`:
  ```spp
  overwrite count : count && type : float;
  ```

### 3.5 Memory Scoping and Heap Retention

Local allocations inside loops and block scopes are released automatically upon scope exit. When a locally created object is passed to an outer container via `:amend()`, the runtime retains the reference within the container's heap allocation:

```spp
declare array heapRetention = [];

for (declare int step = 0, step < 1500, step++) {
    declare str transientAlloc = "chunk_" + step;
    if (step % 150 == 0) {
        heapRetention:amend(transientAlloc);
    }
}
// heapRetention holds exactly 10 allocated elements; other temporary strings are freed
```

---

## 4. Operators and Expressions

### 4.1 Arithmetic and Bitwise Operators

Bitwise operations function exclusively on `int` types:

```spp
declare int bitmask = 7;           // 0b00000111
declare int mAnd    = bitmask & 3; // Bitwise AND -> 3
declare int mOr     = bitmask | 8; // Bitwise OR  -> 15
declare int mXor    = bitmask ^ 2; // Bitwise XOR -> 5
declare int mInv    = ~0;          // Bitwise NOT -> -1
declare int mShl    = 1 << 5;      // Shift Left  -> 32
declare int mShr    = 64 >> 2;     // Shift Right -> 16
```

### 4.2 In-Place Mutation Directives (`run`)

Compound arithmetic and bitwise assignment statements must be prefixed with the `run` keyword:

```spp
declare int bitmask = 7;
run bitmask |= 16;  // In-place bitwise OR
run bitmask &= 25;  // In-place bitwise AND
run bitmask ^= 2;   // In-place bitwise XOR
run bitmask <<= 2;  // In-place logical left shift
run bitmask >>= 1;  // In-place logical right shift
```

### 4.3 Logical Operators

S++ reserves English-text keywords for boolean logic: `and`, `or`, and `not`.

```spp
if (testInteger != 42 or not testBoolean or dynamicVal != 999) {
    stdsys:exit(1);
}
```

---

## 5. Control Flow and Error Handling

### 5.1 Conditional Branching

Condition expressions must be enclosed in parentheses:

```spp
if (condition) {
    return true;
} else {
    return false;
}
```

### 5.2 Comma-Separated Iteration (`for`)

The `for` loop syntax employs commas to separate the variable declaration, execution predicate, and iteration step:

```spp
for (declare int step = 0, step < 1500, step++) {
    // Loop body
}
```

### 5.3 Structured Error Handling: `attempt`, `catch`, `sabotage`

S++ provides non-callstack-unwinding structured fault control:
* `attempt { ... }`: Defines a protected execution region.
* `sabotage <code>;`: Triggers an immediate fault jump out of the protected region, emitting the given status code.
* `catch { ... };`: Receives control if a `sabotage` directive is issued within the preceding `attempt` block.

```spp
declare bool caught = false;

attempt {
    sabotage 139; // Interrupts flow and routes to the following catch block
} catch {
    caught = true;
};

if (not caught) {
    stdsys:exit(1);
}
```

---

## 6. Functions, Arguments, and Scope

### 6.1 Function Declarations and Arrow Returns

Functions are declared with `declare function`. Return types are declared using arrow syntax (`-> <type>`). Functions with no return value omit the return arrow.

```spp
declare function add(int a, int b) -> int {
    return a + b;
}
```

### 6.2 Default Parameter Values

Parameters can declare default constant values. Parameters with defaults must follow non-default parameters:

```spp
declare function computeMultiplier(int baseVal, int factor = 2) -> int {
    global globalBaseline;
    return (baseVal * factor) + globalBaseline;
}
```

### 6.3 Named Argument Calls

Call sites can supply arguments positionally or by name using `identifier = value`. Named arguments bypass positional order restrictions:

```spp
// Positional invocation (factor defaults to 2)
declare int resA = computeMultiplier(10);

// Named argument invocation (order-independent)
declare int resB = computeMultiplier(factor=4, baseVal=10);
```

### 6.4 Global Scope Resolution (`global`)

Global variables cannot be mutated or read within a local function scope without an explicit `global` binding declaration:

```spp
declare int globalBaseline = 100;

declare function computeMultiplier(int baseVal, int factor = 2) -> int {
    global globalBaseline; // Import global symbol into local frame
    return (baseVal * factor) + globalBaseline;
}
```

---

## 7. Data Structures

### 7.1 User-Defined Structures (`declare struct`)

Structs are declared via `declare struct`. They are instantiated using the struct name as a constructor:

```spp
declare struct Point {
    int x;
    int y;
};

declare Point pt = Point();
pt.x = 10;
pt.y = 20;

declare struct UserProfile {
    str username;
    int permissions;
    bool active;
};

declare UserProfile profile = UserProfile();
profile.username = "root_operator";
profile.permissions = 777;
profile.active = true;
```

### 7.2 Deep-Copy Value Semantics

Struct assignments clone the entire object graph. Mutating a copy does not alter the original structure:

```spp
declare UserProfile clonedProfile = profile;
clonedProfile.username = "modified_clone";

// profile.username remains "root_operator"
// clonedProfile.username holds "modified_clone"
```

### 7.3 Dynamic Arrays (`array`)

Arrays are dynamic buffers declared via literal syntax `[...]`.

```spp
declare array numList = [10, 20, 30, 40];

// Insertion
numList:amend(50);             // Appends 50 to back
numList:amendToIndex(15, 1);    // Inserts value 15 at index position 1

// Modification using standard assignment
numList[0] = 99;

// Value Cloning
declare array clonedList = numList;
clonedList[0] = 1000;          // numList[0] remains 99; clonedList[0] is 1000

// Removal
numList:removeLast();          // Pops trailing element
numList:removeByIndex(1);      // Removes element at index 1
numList:purge(0:1);            // Deletes elements in the index range [start:end]

// Size Query
declare int total = numList:length();
```

### 7.4 String Operations

Strings are dynamic byte vectors with built-in manipulation methods:

```spp
declare str greeting = "spp";

// Scalar repetition
declare str repeated = "tick_" * 2; // "tick_tick_"

// In-place buffer append
concat(greeting, "_v1"); // "spp_v1"

// Index and range extraction
declare str firstChar = greeting:getFromIndex(0);    // "s"
declare str segment   = greeting:getFromIndex(0:2);  // "spp"

// Substring offset search
declare int offset = greeting:getIndexFromElement("v1"); // 4

// Delimiter splitting
declare array tokens = greeting:split("_"); // ["spp", "v1"]
```

---

## 8. Foreign Function Interface (`stdc`)

Direct C interoperability is exposed through the `stdc` module. Blocks declared under `stdc:RunC` inject raw C syntax directly into the emitted translation unit:

```spp
stdc:RunC({
    printf("Direct native C pipeline invocation.\n");
});
```

*Note: Compilation will abort unless the compiler is invoked with the `--allow-foreign` security override.*

---

## 9. Standard Library Reference

### 9.1 `stdmath`

#### Constants
* `stdmath.PI` : $\pi \approx 3.141592653589793$
* `stdmath.TAU` : $2\pi \approx 6.283185307179586$
* `stdmath.E` : $e \approx 2.718281828459045$
* `stdmath.INF` : IEEE 754 positive infinity ($+\infty$)
* `stdmath.NAN` : IEEE 754 Quiet Not-a-Number

#### Functions
```spp
declare float vAbs   = stdmath:abs(-5.0);              // 5.0
declare float vSqrt  = stdmath:sqrt(64.0);             // 8.0
declare float vCbrt  = stdmath:cbrt(27.0);             // 3.0
declare float vPow   = stdmath:pow(2.0, 4.0);          // 16.0
declare float vClamp = stdmath:clamp(25.0, 0.0, 10.0); // 10.0
declare float vMin   = stdmath:min(1.0, 2.0);          // 1.0
declare float vMax   = stdmath:max(1.0, 2.0);          // 2.0
declare float vFloor = stdmath:floor(1.9);             // 1.0
declare float vCeil  = stdmath:ceil(1.1);              // 2.0
declare float vRound = stdmath:round(1.5);             // 2.0
declare float vTrunc = stdmath:trunc(-1.9);            // -1.0
declare float vExp   = stdmath:exp(0.0);               // 1.0
declare float vLn    = stdmath:ln(stdmath.E);          // 1.0
declare float vLg    = stdmath:lg(100.0);              // 2.0
declare float vLog   = stdmath:log(2.0, 8.0);          // 3.0
declare float vLog2  = stdmath:log2(8.0);              // 3.0
declare float vSin   = stdmath:sin(0.0);               // 0.0
declare float vCos   = stdmath:cos(0.0);               // 1.0
declare float vTan   = stdmath:tan(0.0);               // 0.0
declare float vAsin  = stdmath:asin(0.0);              // 0.0
declare float vAcos  = stdmath:acos(1.0);              // 0.0
declare float vAtan  = stdmath:atan(0.0);              // 0.0
declare float vAtan2 = stdmath:atan2(1.0, 1.0);        // 0.785398...
declare float vRad   = stdmath:toRadians(180.0);       // 3.14159...
declare float vDeg   = stdmath:toDegrees(stdmath.PI);  // 180.0
```

---

### 9.2 `stdtime`

`stdtime:sleep` operates in **milliseconds** (`1` = 1ms, `1000` = 1 second).

```spp
// Current Clocks
declare int tUnix  = stdtime:nowUnix();        // Epoch seconds
declare int tMilli = stdtime:nowMilli();       // Epoch milliseconds
declare int tNano  = stdtime:nowNano();        // Epoch nanoseconds
declare int tMono  = stdtime:monotonicNano();  // Monotonic steady timestamp

// Thread Sleeping
stdtime:sleep(1);         // Sleep for n milliseconds (1ms)
stdtime:sleepMicro(10);   // Sleep for n microseconds (10us)

// Interval Measuring
declare int eMs = stdtime:elapsed(tMilli);     // Milliseconds elapsed since tMilli
declare int eNs = stdtime:elapsedNano(tMono);  // Nanoseconds elapsed since tMono

// Date Formatting & Parsing
declare str utcStr = stdtime:formatUtc(tUnix, "%Y");       // UTC formatting via strftime
declare str locStr = stdtime:formatLocal(tUnix, "%H");     // Local time formatting via strftime
declare int parsed = stdtime:parseIso("2026-01-01T00:00:00Z"); // ISO-8601 string to Unix seconds
```

---

### 9.3 `stdrandom`

The `stdrandom` module implements a fast, deterministic pseudo-random number generator backed by an internal **xorshift64** algorithm.

> **Security Advisory:** `stdrandom:randInt`, `stdrandom:randFloat`, and `stdrandom:randBytes` use a non-cryptographic PRNG. Do not use this module for security-sensitive workflows, such as cryptographic keys, session tokens, password hashing salts, or nonce generation.

```spp
// Seed Initializers
stdrandom:seed(42);         // Explicit deterministic seed
stdrandom:seedAuto();       // Seed from system entropy source

// Generators
declare int   rInt   = stdrandom:randInt(1, 5);              // Uniform integer [min, max]
declare float rFloat = stdrandom:randFloat();                // Uniform float [0.0, 1.0)
declare float rRange = stdrandom:randFloatRange(1.0, 2.0);   // Uniform float [min, max)
declare bool  rBool  = stdrandom:randBool();                 // Boolean (p = 0.5)
declare bool  rPass  = stdrandom:chance(0.5);                // Boolean by probability [0.0, 1.0]
declare array rBytes = stdrandom:randBytes(2);               // Raw random byte vector

// Array Operations
declare array shuffled = stdrandom:shuffle([1, 2, 3]);       // Array permutation
declare var   picked: undef = stdrandom:choice(shuffled);    // Uniform random sample selection
```
```

---

### 9.4 `stdsys`

Platform queries return POSIX environment identifiers (`"linux"`, `"macos"`, or `"unix"`).

```spp
// Environment Access
stdsys:setEnv("KEY", "value");
declare str envVal = stdsys:getEnv("KEY");
stdsys:rmEnv("KEY");
declare var envMap: undef = stdsys:listEnv(); // Returns all key-value environment pairs

// Machine and Platform Metadata
declare str osPlatform = stdsys:getPlatform(); // Returns "linux", "macos", or "unix"
declare str archTarget = stdsys:getArch();     // e.g., "x86_64", "aarch64"
declare int cores      = stdsys:cpuCount();    // Available logical execution cores
declare str homePath   = stdsys:getHomeDir();  // User home directory path
declare str tempPath   = stdsys:getTempDir();  // Platform temp path
declare array cliArgs  = stdsys:getArgs();     // Process argument vector

// Process Termination
stdsys:exit(0);
```

---

### 9.5 `stdfs`

```spp
declare str cwd = stdfs:getCwd();
declare str sandbox = stdfs:join(cwd, "sandbox_dir");

// Directory Management
stdfs:mkDir(sandbox);
declare bool dirStatus = stdfs:isDir(sandbox);

// File Path Assembly
declare str file1 = stdfs:join(sandbox, "a.txt");
declare str file2 = stdfs:join(sandbox, "b.txt");

// Direct File I/O: writefs(path, mode, content)
// mode: "o" (overwrite/create), "a" (append)
writefs(file1, "o", "data");

// Inspection
declare bool fileExists = stdfs:exists(file1);
declare bool isStandard = stdfs:isFile(file1);
declare str fileExt     = stdfs:ext(file1);   // "txt"
declare str fileStem    = stdfs:stem(file1);  // "a"

// File Operations
stdfs:cpFile(file1, file2); // Copy
stdfs:rmFile(file1);        // Delete
stdfs:mvFile(file2, file1); // Move / Rename

// Recursive Removal
stdfs:rmDirAll(sandbox);
```

---

### 9.6 `stdprocess`

The `stdprocess` module handles child process spawning, execution, signal propagation, and status probing.

> **Security Requirement:** Calls to `stdprocess:spawn`, `stdprocess:exec`, `stdprocess:execCapture`, and `stdprocess:execWithEnv` introduce external process execution and require the `--allow-foreign` flag during compilation.

`stdprocess` exports three process control signals:
* `stdprocess.SIGTERM`
* `stdprocess.SIGKILL`
* `stdprocess.SIGINT`

```spp
// Process Spawning (requires --allow-foreign)
declare int pid = stdprocess:spawn("sleep", ["2"]);

// State Verification
declare bool active = stdprocess:isAlive(pid);

// Signal Emission and Waiting
stdprocess:kill(pid, stdprocess.SIGTERM);
stdprocess:wait(pid);

// Synchronous Execution (requires --allow-foreign)
declare int returnCode = stdprocess:exec("true");
```

---

### 9.7 `stdjson`

```spp
// Object Instantiation and Building
declare var jObj: undef = stdjson:newObj();
stdjson:setStr(jObj, "v", "1.0.0");
stdjson:setInt(jObj, "n", 12);
stdjson:setBool(jObj, "ok", true);

// String Serialization
declare str jSerialized = stdjson:stringify(jObj);

// Parsing and Field Extraction
declare var jParsed: undef = stdjson:parse(jSerialized);
declare str valStr         = stdjson:getStr(jParsed, "v");
declare int valInt         = stdjson:getInt(jParsed, "n");
declare bool valB          = stdjson:getBool(jParsed, "ok");
```

---

### 9.8 `stdtoml`

```spp
declare str tomlRaw = "[app]\nname = \"spp\"\nver = 12\n";

// Document Parsing
declare var tParsed: undef = stdtoml:parse(tomlRaw);

// Section and Value Extraction
declare var tApp: undef = stdtoml:getTable(tParsed, "app");
declare str appVal      = stdtoml:getStr(tApp, "name");
declare int verVal      = stdtoml:getInt(tApp, "ver");
```
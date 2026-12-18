/*
 * LucidScript public embedding API.
 *
 * This header is the stable C boundary for loading and running compiled
 * LucidScript modules. It is usable from C11 and C++ and never lets a C++
 * exception cross the boundary. The compiler is not part of this API.
 *
 * Conventions
 * -----------
 * - Every fallible call returns lucid_status. LUCID_OK is success; every other
 *   value is an error code. If an error output is supplied, it is filled on
 *   failure. Error codes are append-only.
 * - "lucid_runtime *" is the only raw object pointer the host must keep alive.
 *   Modules, instances, tasks, snapshots, reports, views, and type references
 *   are value tokens validated by the runtime. A zero, stale, forged, or
 *   wrong-runtime token returns LUCID_ERR_BAD_HANDLE and is never dereferenced.
 * - Input buffers and strings are borrowed for the duration of a call and are
 *   copied as needed. A null data pointer is valid only for an empty string or
 *   buffer.
 * - Borrowed strings returned by a call are valid until the owning handle is
 *   destroyed or, where documented, the next mutating call on the owner.
 *   Output buffers must be released with their matching release function.
 * - Runtime token tables are internally synchronized. One instance is
 *   single-threaded: it rejects concurrent or reentrant execution with
 *   LUCID_ERR_BUSY. Separate instances may run on separate threads.
 * - The runtime pointer and host input buffers must be readable for their
 *   stated sizes. The API validates nulls, lengths, encodings, types, and
 *   tokens, but portable C cannot detect every arbitrary unreadable address.
 * - An uncaught trap poisons the instance. Metadata queries and a read-only
 *   snapshot remain available; execution returns LUCID_ERR_POISONED. Other
 *   instances in the same runtime are unaffected.
 * - No function in this API reads files, opens sockets, reads clocks, or gives
 *   language code authority. The host supplies module bytes and callbacks.
 */

#ifndef LUCID_LUCID_H
#define LUCID_LUCID_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_WIN32) && defined(LUCID_SHARED)
#  if defined(LUCID_BUILDING)
#    define LUCID_API __declspec(dllexport)
#  else
#    define LUCID_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) && defined(LUCID_SHARED)
#  define LUCID_API __attribute__((visibility("default")))
#else
#  define LUCID_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define LUCID_VERSION_MAJOR 1
#define LUCID_VERSION_MINOR 0
#define LUCID_VERSION_PATCH 0

#define LUCID_FORMAT_VERSION_MAJOR 1
#define LUCID_FORMAT_VERSION_MINOR 0

/* A value struct occupies at most this many 64-bit words. */
#define LUCID_STRUCT_MAX_WORDS 8

#define LUCID_ERROR_MESSAGE_CAP 512
#define LUCID_ERROR_SOURCE_CAP 256
#define LUCID_ERROR_FUNCTION_CAP 64
#define LUCID_ERROR_MAX_FRAMES 32

#define LUCID_DEFAULT_MEMORY_BYTES (64ULL * 1024ULL * 1024ULL)
#define LUCID_DEFAULT_STACK_DEPTH 1024u
#define LUCID_DEFAULT_FUEL (1000000ULL)
#define LUCID_FUEL_UNLIMITED UINT64_MAX

/* ------------------------------------------------------------------------- */
/* Status and errors                                                          */
/* ------------------------------------------------------------------------- */

typedef enum lucid_status {
    LUCID_OK = 0,

    LUCID_ERR_INVALID_ARGUMENT = 1,
    LUCID_ERR_BAD_HANDLE = 2,
    LUCID_ERR_OUT_OF_HOST_MEMORY = 3,
    LUCID_ERR_BAD_MODULE = 4,
    LUCID_ERR_UNSUPPORTED_FORMAT = 5,
    LUCID_ERR_MISSING_IMPORT = 6,
    LUCID_ERR_UNKNOWN_EXPORT = 7,
    LUCID_ERR_UNKNOWN_STATE = 8,
    LUCID_ERR_UNKNOWN_TYPE = 9,
    LUCID_ERR_UNKNOWN_FIELD = 10,
    LUCID_ERR_INVALID_UTF8 = 11,
    LUCID_ERR_TYPE_MISMATCH = 12,
    LUCID_ERR_UNSUPPORTED_TYPE = 13,
    LUCID_ERR_INVALID_VALUE = 14,
    LUCID_ERR_OUT_OF_BOUNDS = 15,
    LUCID_ERR_TOO_LARGE = 16,
    LUCID_ERR_BUSY = 17,
    LUCID_ERR_POISONED = 18,

    LUCID_ERR_LIMIT_FUEL = 19,
    LUCID_ERR_LIMIT_MEMORY = 20,
    LUCID_ERR_LIMIT_STACK = 21,

    LUCID_ERR_TRAP_INDEX = 22,
    LUCID_ERR_TRAP_MISSING_KEY = 23,
    LUCID_ERR_TRAP_OPTIONAL = 24,
    LUCID_ERR_TRAP_OVERFLOW = 25,
    LUCID_ERR_TRAP_DIV_ZERO = 26,
    LUCID_ERR_TRAP_ASSERT = 27,
    LUCID_ERR_TRAP_CAST = 28,

    LUCID_ERR_HOST = 29,
    LUCID_ERR_HOST_RESULT = 30,

    LUCID_ERR_SNAPSHOT_FORMAT = 31,
    LUCID_ERR_SNAPSHOT_INCONSISTENT = 32,

    LUCID_ERR_TASK_FINISHED = 33,
    LUCID_ERR_DEBUG_UNAVAILABLE = 34,
    LUCID_ERR_DEBUG_NOT_PAUSED = 35,
    LUCID_ERR_NO_CODE_AT_LINE = 36,

    LUCID_ERR_INTERNAL = 37
} lucid_status;

/*
 * Error details use fixed storage so they need no lifetime management and no
 * thread-local buffer. Strings are UTF-8 and NUL-terminated; overlong values
 * are truncated and LUCID_ERROR_TRUNCATED is set.
 */
typedef enum lucid_error_flags {
    LUCID_ERROR_TRUNCATED = 1u
} lucid_error_flags;

typedef struct lucid_trace_frame {
    char function[LUCID_ERROR_FUNCTION_CAP];
    char source[LUCID_ERROR_SOURCE_CAP];
    uint32_t line;
    uint32_t column;
} lucid_trace_frame;

typedef struct lucid_error {
    lucid_status status;
    uint32_t flags;
    char message[LUCID_ERROR_MESSAGE_CAP];
    char source[LUCID_ERROR_SOURCE_CAP];
    uint32_t line;
    uint32_t column;
    uint32_t frame_count;
    uint32_t reserved;
    lucid_trace_frame frames[LUCID_ERROR_MAX_FRAMES];
} lucid_error;

/*
 * Fill an error object. This is the helper host callbacks use; a callback may
 * also leave the error untouched. The runtime replaces the status of callback
 * failures with LUCID_ERR_HOST and adds language source locations and trace.
 * Passing status LUCID_OK clears the object.
 */
LUCID_API void lucid_error_set_message(lucid_error *error, lucid_status status,
                                       const char *message);

/* ------------------------------------------------------------------------- */
/* Strings, buffers, and tokens                                               */
/* ------------------------------------------------------------------------- */

/* A borrowed UTF-8 byte range. It is not required to be NUL-terminated. */
typedef struct lucid_str {
    const char *data;
    size_t length;
} lucid_str;

static inline lucid_str lucid_str_from_cstr(const char *text)
{
    lucid_str result;
    result.data = text;
    result.length = text != NULL ? strlen(text) : 0u;
    return result;
}

/* A runtime-allocated byte buffer. Release it with lucid_bytes_release. */
typedef struct lucid_bytes {
    uint8_t *data;
    size_t length;
} lucid_bytes;

typedef struct lucid_type {
    uint64_t token;
} lucid_type;

typedef struct lucid_module {
    uint64_t token;
} lucid_module;

typedef struct lucid_instance {
    uint64_t token;
} lucid_instance;

typedef struct lucid_task {
    uint64_t token;
} lucid_task;

typedef struct lucid_snapshot {
    uint64_t token;
} lucid_snapshot;

typedef struct lucid_restore_report {
    uint64_t token;
} lucid_restore_report;

/*
 * A borrowed read-only view of an aggregate value in a paused task or a
 * snapshot. Views are valid only while their owning paused task or snapshot
 * remains alive. They are never accepted by call or mutation functions.
 */
typedef struct lucid_view {
    uint64_t token;
} lucid_view;

typedef struct lucid_runtime lucid_runtime;

/* ------------------------------------------------------------------------- */
/* Types                                                                      */
/* ------------------------------------------------------------------------- */

typedef enum lucid_type_kind {
    LUCID_TYPE_NONE = 0,
    LUCID_TYPE_BOOL = 1,
    LUCID_TYPE_INT = 2,
    LUCID_TYPE_FLOAT = 3,
    LUCID_TYPE_STRING = 4,
    LUCID_TYPE_OPTIONAL = 5,
    LUCID_TYPE_ARRAY = 6,
    LUCID_TYPE_MAP = 7,
    LUCID_TYPE_TUPLE = 8,
    LUCID_TYPE_RESULT = 9,
    LUCID_TYPE_FUNCTION = 10,
    LUCID_TYPE_CLASS = 11,
    LUCID_TYPE_STRUCT = 12,
    LUCID_TYPE_ENUM = 13,
    LUCID_TYPE_HANDLE = 14
} lucid_type_kind;

typedef struct lucid_type_info {
    lucid_type_kind kind;
    uint32_t child_count;
    /*
     * For LUCID_TYPE_FUNCTION, children [0, param_count) are parameters and
     * child [param_count] is the return type. For an optional the only child
     * is the contained type; array has one child (element); map has key then
     * value; tuple has items in order; result has ok then error; all other
     * kinds have no children.
     */
    uint32_t param_count;
    uint32_t flags;
    lucid_str name; /* borrowed; qualified name for class/struct/enum/handle */
} lucid_type_info;

typedef struct lucid_struct_layout {
    uint32_t word_count;
    uint32_t field_count;
} lucid_struct_layout;

typedef struct lucid_struct_field_info {
    lucid_str name; /* borrowed from the runtime */
    lucid_type type;
    uint32_t word_offset;
    uint32_t word_count;
} lucid_struct_field_info;

/* ------------------------------------------------------------------------- */
/* Host boundary values                                                       */
/* ------------------------------------------------------------------------- */

typedef enum lucid_value_kind {
    LUCID_VALUE_NONE = 0, /* zero-initialized lucid_value is None */
    LUCID_VALUE_BOOL = 1,
    LUCID_VALUE_INT = 2,
    LUCID_VALUE_FLOAT = 3,
    LUCID_VALUE_STRING = 4,
    LUCID_VALUE_STRUCT = 5,
    LUCID_VALUE_HANDLE = 6
} lucid_value_kind;

/*
 * A host handle is opaque bits plus its nominal handle type. Language code can
 * store it, pass it, return it, and compare it with == and != for the same
 * type, but cannot inspect, hash, convert, or construct it. The host alone
 * decides which bits are valid. The runtime never dereferences bits.
 */
typedef struct lucid_handle {
    uint64_t bits;
    lucid_type type; /* a type whose kind is LUCID_TYPE_HANDLE */
} lucid_handle;

/*
 * Layout is canonical and independent of C struct layout: fields in
 * declaration order, nested structs flattened, one 64-bit word per scalar
 * (Bool as 0 or 1, Int as its two's-complement bits, Float as IEEE-754 bits,
 * enum as its ordinal). Obtain the type and word offsets from the manifest or
 * lucid_type_get_struct_layout / lucid_type_get_struct_field.
 */
typedef struct lucid_struct_value {
    lucid_type type; /* a type whose kind is LUCID_TYPE_STRUCT */
    uint32_t word_count;
    uint32_t reserved;
    uint64_t words[LUCID_STRUCT_MAX_WORDS];
} lucid_struct_value;

typedef struct lucid_value {
    lucid_value_kind kind;
    uint32_t reserved;
    union {
        uint8_t boolean;
        int64_t integer;
        double floating;
        lucid_str string;          /* borrowed input, or a view owned by owner */
        lucid_struct_value structure;
        lucid_handle handle;
    } as;
} lucid_value;

static inline lucid_value lucid_value_none(void)
{
    lucid_value value;
    memset(&value, 0, sizeof(value));
    return value;
}

static inline lucid_value lucid_value_bool(uint8_t boolean)
{
    lucid_value value = lucid_value_none();
    value.kind = LUCID_VALUE_BOOL;
    value.as.boolean = boolean != 0 ? 1u : 0u;
    return value;
}

static inline lucid_value lucid_value_int(int64_t integer)
{
    lucid_value value = lucid_value_none();
    value.kind = LUCID_VALUE_INT;
    value.as.integer = integer;
    return value;
}

static inline lucid_value lucid_value_float(double floating)
{
    lucid_value value = lucid_value_none();
    value.kind = LUCID_VALUE_FLOAT;
    value.as.floating = floating;
    return value;
}

static inline lucid_value lucid_value_string(lucid_str string)
{
    lucid_value value = lucid_value_none();
    value.kind = LUCID_VALUE_STRING;
    value.as.string = string;
    return value;
}

static inline lucid_value lucid_value_handle(uint64_t bits, lucid_type type)
{
    lucid_value value = lucid_value_none();
    value.kind = LUCID_VALUE_HANDLE;
    value.as.handle.bits = bits;
    value.as.handle.type = type;
    return value;
}

/* Fill a struct value directly, then set value.kind = LUCID_VALUE_STRUCT. */
static inline lucid_value lucid_value_struct(lucid_struct_value structure)
{
    lucid_value value = lucid_value_none();
    value.kind = LUCID_VALUE_STRUCT;
    value.as.structure = structure;
    return value;
}

/* ------------------------------------------------------------------------- */
/* Instance limits                                                            */
/* ------------------------------------------------------------------------- */

/*
 * memory_bytes is a hard cap on instance-owned memory. max_stack_depth is the
 * maximum number of live language call frames. Zero means zero, not unlimited.
 * Fuel is supplied per call or resume; LUCID_FUEL_UNLIMITED disables only the
 * call's fuel check.
 */
typedef struct lucid_limits {
    uint64_t memory_bytes;
    uint32_t max_stack_depth;
    uint32_t reserved;
} lucid_limits;

static inline lucid_limits lucid_limits_default(void)
{
    lucid_limits limits;
    limits.memory_bytes = LUCID_DEFAULT_MEMORY_BYTES;
    limits.max_stack_depth = LUCID_DEFAULT_STACK_DEPTH;
    limits.reserved = 0;
    return limits;
}

/* ------------------------------------------------------------------------- */
/* Runtime                                                                    */
/* ------------------------------------------------------------------------- */

/* Return the library version as a NUL-terminated static string. */
LUCID_API const char *lucid_version_string(void);

/*
 * Create an isolated runtime. A runtime owns loaded modules, instances, type
 * references, and token tables. There is no process-global runtime.
 */
LUCID_API lucid_status lucid_runtime_create(lucid_runtime **out_runtime,
                                            lucid_error *error);

/*
 * Release the runtime and everything still owned by it: instances, tasks,
 * snapshots, reports, modules, and buffers not yet released. All tokens from
 * this runtime become invalid. NULL is accepted.
 */
LUCID_API void lucid_runtime_destroy(lucid_runtime *runtime);

/*
 * Per-runtime live counters for diagnostics and leak tests. They include
 * everything still owned by the runtime, including completed-but-unreleased
 * task tokens and buffers the host has not released. A runtime with no host
 * resources left reports all zeros. Counters are monotonic only in the sense
 * that they track current totals; they are not allocation IDs.
 */
typedef struct lucid_runtime_stats {
    uint32_t live_modules;
    uint32_t live_instances;
    uint32_t live_tasks;
    uint32_t live_snapshots;
    uint32_t live_reports;
    uint32_t live_buffers;
    uint32_t reserved0;
    uint32_t reserved1;
    uint64_t module_bytes;
    uint64_t instance_bytes;
    uint64_t snapshot_bytes;
    uint64_t buffer_bytes;
} lucid_runtime_stats;

LUCID_API lucid_status lucid_runtime_get_stats(lucid_runtime *runtime,
                                               lucid_runtime_stats *out_stats,
                                               lucid_error *error);

/* Release a buffer produced by this runtime. Safe on a zeroed buffer. */
LUCID_API void lucid_bytes_release(lucid_runtime *runtime, lucid_bytes *bytes);

/* ------------------------------------------------------------------------- */
/* Modules and metadata                                                       */
/* ------------------------------------------------------------------------- */

typedef enum lucid_module_flags {
    LUCID_MODULE_HAS_FULL_DEBUG_INFO = 1u
} lucid_module_flags;

typedef struct lucid_module_details {
    uint32_t format_major;
    uint32_t format_minor;
    uint32_t flags; /* lucid_module_flags */
    uint32_t state_count;
    uint32_t export_count;
    uint32_t import_count;
    uint32_t class_count;
    uint32_t struct_count;
    uint32_t enum_count;
    uint32_t function_count;
    uint32_t source_count;
    uint32_t reserved;
    lucid_str name;        /* borrowed from the module */
    lucid_str source_hash; /* borrowed; "sha256:<hex>" */
} lucid_module_details;

typedef enum lucid_state_flags {
    LUCID_STATE_SERIALIZABLE = 1u,
    LUCID_STATE_ABI_COMPATIBLE = 2u
} lucid_state_flags;

typedef struct lucid_state_info {
    lucid_str name; /* qualified metadata name, e.g. "main.score" */
    lucid_type type;
    uint32_t flags; /* lucid_state_flags */
    uint32_t reserved;
} lucid_state_info;

/* An export type is always a LUCID_TYPE_FUNCTION. Only parameters and the
 * return type in the boundary value set (and None) are permitted. */
typedef struct lucid_export_info {
    lucid_str name;
    lucid_type type;
} lucid_export_info;

typedef enum lucid_import_kind {
    LUCID_IMPORT_FUNCTION = 1,
    LUCID_IMPORT_HANDLE_TYPE = 2
} lucid_import_kind;

/*
 * Function imports must be bound in the instance's host import table by
 * name. Handle-type imports need no binding; hosts obtain their type through
 * lucid_module_find_type and decide which handle bits are valid.
 */
typedef struct lucid_import_info {
    lucid_str name;
    lucid_import_kind kind;
    lucid_type type; /* function type, or the nominal handle type */
} lucid_import_info;

/*
 * Load and completely validate a module. Validation never executes module
 * code. The input bytes are copied before the call returns. The primary module
 * error codes are LUCID_ERR_BAD_MODULE and LUCID_ERR_UNSUPPORTED_FORMAT; an
 * unreadable pointer cannot be detected by portable C and remains a caller
 * contract.
 */
LUCID_API lucid_status lucid_module_load(lucid_runtime *runtime,
                                         const void *bytes, size_t length,
                                         lucid_module *out_module,
                                         lucid_error *error);

/*
 * Release the host's reference to a module. Instances keep the module alive
 * until they are destroyed. The module token and module-scoped type tokens
 * are invalid immediately after this call.
 */
LUCID_API lucid_status lucid_module_release(lucid_runtime *runtime,
                                            lucid_module module,
                                            lucid_error *error);

LUCID_API lucid_status lucid_module_get_info(lucid_runtime *runtime,
                                             lucid_module module,
                                             lucid_module_details *out_details,
                                             lucid_error *error);

/*
 * Emit the manifest JSON for an already loaded module. This performs no
 * execution. flags must be zero. The returned buffer is released with
 * lucid_bytes_release.
 */
LUCID_API lucid_status lucid_module_manifest_json(lucid_runtime *runtime,
                                                  lucid_module module,
                                                  uint32_t flags,
                                                  lucid_bytes *out_json,
                                                  lucid_error *error);

LUCID_API lucid_status lucid_module_source_count(lucid_runtime *runtime,
                                                 lucid_module module,
                                                 uint32_t *out_count,
                                                 lucid_error *error);

/* Source names are borrowed from the module and are used for breakpoints. */
LUCID_API lucid_status lucid_module_source_name(lucid_runtime *runtime,
                                                lucid_module module,
                                                uint32_t index,
                                                lucid_str *out_name,
                                                lucid_error *error);

/*
 * Find a nominal type (class, struct, enum, or extern handle type) by its
 * qualified name as printed in the manifest. Primitive and generic types are
 * reached through lucid_type_get_child.
 */
LUCID_API lucid_status lucid_module_find_type(lucid_runtime *runtime,
                                              lucid_module module,
                                              lucid_str qualified_name,
                                              lucid_type *out_type,
                                              lucid_error *error);

LUCID_API lucid_status lucid_module_state_count(lucid_runtime *runtime,
                                                lucid_module module,
                                                uint32_t *out_count,
                                                lucid_error *error);

LUCID_API lucid_status lucid_module_get_state_info(lucid_runtime *runtime,
                                                   lucid_module module,
                                                   uint32_t index,
                                                   lucid_state_info *out_info,
                                                   lucid_error *error);

LUCID_API lucid_status lucid_module_export_count(lucid_runtime *runtime,
                                                 lucid_module module,
                                                 uint32_t *out_count,
                                                 lucid_error *error);

LUCID_API lucid_status lucid_module_get_export_info(lucid_runtime *runtime,
                                                    lucid_module module,
                                                    uint32_t index,
                                                    lucid_export_info *out_info,
                                                    lucid_error *error);

LUCID_API lucid_status lucid_module_import_count(lucid_runtime *runtime,
                                                 lucid_module module,
                                                 uint32_t *out_count,
                                                 lucid_error *error);

LUCID_API lucid_status lucid_module_get_import_info(lucid_runtime *runtime,
                                                    lucid_module module,
                                                    uint32_t index,
                                                    lucid_import_info *out_info,
                                                    lucid_error *error);

/*
 * Type references are runtime-owned. A module-defined type stays valid until
 * that module is fully unloaded (host reference released and all instances
 * using it destroyed). A type owned by a snapshot, decoded snapshot, or
 * restore report stays valid until that owner is released. Built-in and
 * interned types stay valid until the runtime is destroyed. Stale references
 * return LUCID_ERR_BAD_HANDLE. lucid_type_info.name is borrowed for the same
 * period as its type.
 */
LUCID_API lucid_status lucid_type_get_info(lucid_runtime *runtime,
                                           lucid_type type,
                                           lucid_type_info *out_info,
                                           lucid_error *error);

LUCID_API lucid_status lucid_type_get_child(lucid_runtime *runtime,
                                            lucid_type type,
                                            uint32_t index,
                                            lucid_type *out_child,
                                            lucid_error *error);

LUCID_API lucid_status lucid_type_get_struct_layout(lucid_runtime *runtime,
                                                    lucid_type type,
                                                    lucid_struct_layout *out_layout,
                                                    lucid_error *error);

LUCID_API lucid_status lucid_type_get_struct_field(lucid_runtime *runtime,
                                                   lucid_type type,
                                                   uint32_t index,
                                                   lucid_struct_field_info *out_field,
                                                   lucid_error *error);

/* ------------------------------------------------------------------------- */
/* Instances and host imports                                                 */
/* ------------------------------------------------------------------------- */

/*
 * A host function bound to one declared extern. Arguments and the result use
 * only boundary value kinds. The callback receives borrowed arguments valid
 * only for the call; the result is copied before the callback returns.
 *
 * On success return LUCID_OK and fill *result with the exact declared result
 * type (None for a None return). On failure return a non-OK status and
 * optionally describe it with lucid_error_set_message(error, ...). The
 * runtime reports the failure as LUCID_ERR_HOST at the extern call site with
 * the callback's message and the language stack trace; the callback's own
 * status code is not propagated.
 *
 * A callback must not throw, longjmp, retain borrowed pointers, or call back
 * into the same instance. Doing so violates the ABI contract; a reentrant call
 * is detected and returns LUCID_ERR_BUSY.
 */
typedef lucid_status (*lucid_host_fn)(void *context,
                                      const lucid_value *arguments,
                                      uint32_t argument_count,
                                      lucid_value *result,
                                      lucid_error *error);

typedef struct lucid_host_import {
    lucid_str name; /* qualified import name from the manifest */
    lucid_host_fn function;
    void *context;  /* passed through unchanged; host-owned */
} lucid_host_import;

/*
 * Create an isolated instance. limits may be NULL for lucid_limits_default().
 * Every declared function import must have a binding; extra bindings are
 * ignored. Handle-type imports require no binding. An instance starts with all
 * state fields at their module defaults.
 */
LUCID_API lucid_status lucid_instance_create(lucid_runtime *runtime,
                                             lucid_module module,
                                             const lucid_limits *limits,
                                             const lucid_host_import *imports,
                                             uint32_t import_count,
                                             lucid_instance *out_instance,
                                             lucid_error *error);

/*
 * Destroy an instance and everything it owns: heap, live and suspended tasks,
 * debugger state, snapshots of paused state, and its module pin. All instance
 * and task tokens become invalid. Calling with a stale token returns
 * LUCID_ERR_BAD_HANDLE. Buffers and snapshots already returned to the host
 * stay valid until released.
 */
LUCID_API lucid_status lucid_instance_destroy(lucid_runtime *runtime,
                                              lucid_instance instance,
                                              lucid_error *error);

typedef struct lucid_instance_info {
    uint32_t flags;      /* lucid_instance_flags */
    uint32_t task_count; /* live task tokens, including completed ones */
} lucid_instance_info;

typedef enum lucid_instance_flags {
    LUCID_INSTANCE_POISONED = 1u
} lucid_instance_flags;

/* Metadata query; works on a poisoned instance. */
LUCID_API lucid_status lucid_instance_get_info(lucid_runtime *runtime,
                                               lucid_instance instance,
                                               lucid_instance_info *out_info,
                                               lucid_error *error);

LUCID_API lucid_status lucid_instance_get_limits(lucid_runtime *runtime,
                                                 lucid_instance instance,
                                                 lucid_limits *out_limits,
                                                 lucid_error *error);

/*
 * Replace both limits. The instance must not be executing on another thread.
 * Lowering memory_bytes below current usage is allowed; the next allocation
 * that would exceed the new limit fails with LUCID_ERR_LIMIT_MEMORY.
 */
LUCID_API lucid_status lucid_instance_set_limits(lucid_runtime *runtime,
                                                 lucid_instance instance,
                                                 const lucid_limits *limits,
                                                 lucid_error *error);

/*
 * Read or write an instance state field by its qualified metadata name. Only
 * state fields whose type is boundary-compatible (LUCID_STATE_ABI_COMPATIBLE)
 * may be accessed; other types return LUCID_ERR_UNSUPPORTED_TYPE and can be
 * read through a snapshot. Written strings are copied into the instance.
 * Returned string values are borrowed until the next mutating call on the
 * instance or its destruction. Both functions reject a poisoned instance.
 */
LUCID_API lucid_status lucid_instance_get_state(lucid_runtime *runtime,
                                                lucid_instance instance,
                                                lucid_str name,
                                                lucid_value *out_value,
                                                lucid_error *error);

LUCID_API lucid_status lucid_instance_set_state(lucid_runtime *runtime,
                                                lucid_instance instance,
                                                lucid_str name,
                                                const lucid_value *value,
                                                lucid_error *error);

/* ------------------------------------------------------------------------- */
/* Calls, tasks, and cooperative suspension                                   */
/* ------------------------------------------------------------------------- */

typedef enum lucid_run_outcome {
    LUCID_RUN_DONE = 1,
    LUCID_RUN_SUSPENDED = 2,
    LUCID_RUN_PAUSED = 3
} lucid_run_outcome;

typedef enum lucid_step_mode {
    LUCID_STEP_CONTINUE = 0,
    LUCID_STEP_INTO = 1,
    LUCID_STEP_OVER = 2,
    LUCID_STEP_OUT = 3
} lucid_step_mode;

/*
 * Start an exported function and run it until it completes, executes wait,
 * reaches a breakpoint or step end, or fails. fuel is the budget for this
 * slice; zero allows no instruction, LUCID_FUEL_UNLIMITED disables the fuel
 * check for this slice. The budget is renewed on every resume.
 *
 * On LUCID_OK:
 * - LUCID_RUN_DONE: *out_task is zero, *out_result is the return value (a
 *   borrowed string result stays valid until the next mutating call on the
 *   instance or its destruction).
 * - LUCID_RUN_SUSPENDED or LUCID_RUN_PAUSED: *out_task is a live task token
 *   that the host must release with lucid_task_release, and *out_result is
 *   None. A suspended task waits at `wait`; a paused task waits at a debugger
 *   breakpoint or single-step boundary and can be inspected with the debug
 *   functions.
 *
 * On error, *out_task is zero, *out_result is None, frames are unwound, and
 * the error describes the fault. A trap poisons the instance.
 */
LUCID_API lucid_status lucid_call(lucid_runtime *runtime,
                                  lucid_instance instance,
                                  lucid_str export_name,
                                  const lucid_value *arguments,
                                  uint32_t argument_count,
                                  uint64_t fuel,
                                  lucid_run_outcome *out_outcome,
                                  lucid_task *out_task,
                                  lucid_value *out_result,
                                  lucid_error *error);

/*
 * Resume a live task after wait or a debug pause. fuel applies to this slice
 * like lucid_call. LUCID_STEP_CONTINUE resumes normally (stopping only at
 * breakpoints). The other step modes require a paused, debug-inspectable task
 * and control where the next pause occurs. A step or continue from `wait`
 * resumes after the wait. On error the task token becomes invalid; on success
 * it remains live even when the outcome is DONE and still needs release.
 */
LUCID_API lucid_status lucid_task_run(lucid_runtime *runtime,
                                      lucid_task task,
                                      uint64_t fuel,
                                      lucid_step_mode step,
                                      lucid_run_outcome *out_outcome,
                                      lucid_value *out_result,
                                      lucid_error *error);

/*
 * Release a live task: a suspended task is abandoned, a paused task cannot be
 * inspected afterwards, and a finished task's result storage is freed. The
 * instance stays alive. Instance destruction invalidates all its tasks.
 */
LUCID_API lucid_status lucid_task_release(lucid_runtime *runtime,
                                          lucid_task task,
                                          lucid_error *error);

/* ------------------------------------------------------------------------- */
/* Snapshots                                                                  */
/* ------------------------------------------------------------------------- */

typedef struct lucid_data_value lucid_data_value;

typedef enum lucid_snapshot_flags {
    /*
     * The snapshot was taken from a poisoned instance. It is readable and
     * may be encoded, but its contents may reflect a partially applied
     * operation. Restoring it requires LUCID_RESTORE_ALLOW_INCONSISTENT.
     */
    LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT = 1u
} lucid_snapshot_flags;

typedef struct lucid_snapshot_info {
    uint32_t flags; /* lucid_snapshot_flags */
    uint32_t field_count;
    uint32_t serialized_count;
    uint32_t skipped_count;
} lucid_snapshot_info;

typedef enum lucid_snapshot_field_flags {
    LUCID_SNAPSHOT_FIELD_SERIALIZED = 1u,
    LUCID_SNAPSHOT_FIELD_SKIPPED = 2u
} lucid_snapshot_field_flags;

typedef struct lucid_snapshot_field_info {
    lucid_str name; /* qualified metadata name at snapshot time */
    lucid_type type;
    uint32_t flags; /* lucid_snapshot_field_flags */
    uint32_t reserved;
} lucid_snapshot_field_info;

/*
 * Take a read-only snapshot of all state fields. Serialized fields are
 * captured as values; non-serializable fields are listed with
 * LUCID_SNAPSHOT_FIELD_SKIPPED and are never approximated. This operation
 * does not run code or mutate the instance. It is allowed on a poisoned
 * instance; the resulting snapshot then carries
 * LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT.
 *
 * out_info may be NULL. The snapshot owns its data and type references until
 * lucid_snapshot_release or runtime destruction. Strings and views obtained
 * from snapshot fields remain valid for the same period.
 */
LUCID_API lucid_status lucid_snapshot_take(lucid_runtime *runtime,
                                           lucid_instance instance,
                                           lucid_snapshot *out_snapshot,
                                           lucid_snapshot_info *out_info,
                                           lucid_error *error);

LUCID_API lucid_status lucid_snapshot_get_info(lucid_runtime *runtime,
                                               lucid_snapshot snapshot,
                                               lucid_snapshot_info *out_info,
                                               lucid_error *error);

LUCID_API lucid_status lucid_snapshot_field_count(lucid_runtime *runtime,
                                                  lucid_snapshot snapshot,
                                                  uint32_t *out_count,
                                                  lucid_error *error);

LUCID_API lucid_status lucid_snapshot_get_field_info(lucid_runtime *runtime,
                                                     lucid_snapshot snapshot,
                                                     uint32_t index,
                                                     lucid_snapshot_field_info *out_info,
                                                     lucid_error *error);

/*
 * Read a captured field as a read-only data value. Arrays, maps, and tuples
 * are returned with a view token. Scalars, enums, structs, and strings are
 * inline or borrowed. LUCID_DATA_OBJECT never occurs in a snapshot. Reading a
 * skipped field returns LUCID_ERR_UNSUPPORTED_TYPE.
 */
LUCID_API lucid_status lucid_snapshot_read_field(lucid_runtime *runtime,
                                                 lucid_snapshot snapshot,
                                                 uint32_t index,
                                                 lucid_data_value *out_value,
                                                 lucid_error *error);

/* Exact current snapshot field name lookup; rename resolution happens only in
 * restore. Missing names return LUCID_ERR_UNKNOWN_FIELD. */
LUCID_API lucid_status lucid_snapshot_read_field_by_name(lucid_runtime *runtime,
                                                         lucid_snapshot snapshot,
                                                         lucid_str name,
                                                         lucid_data_value *out_value,
                                                         lucid_error *error);

LUCID_API lucid_status lucid_snapshot_release(lucid_runtime *runtime,
                                              lucid_snapshot snapshot,
                                              lucid_error *error);

/*
 * Encode a snapshot into a portable, versioned and length-prefixed byte
 * buffer. The encoding contains no pointers, handles, or executable code and
 * preserves LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT. Release the buffer with
 * lucid_bytes_release.
 */
LUCID_API lucid_status lucid_snapshot_encode(lucid_runtime *runtime,
                                             lucid_snapshot snapshot,
                                             lucid_bytes *out_bytes,
                                             lucid_error *error);

/*
 * Decode and fully validate encoded snapshot bytes in this runtime. The input
 * is copied. Invalid or truncated data returns LUCID_ERR_SNAPSHOT_FORMAT.
 * The decoded snapshot's type references are owned by that snapshot.
 */
LUCID_API lucid_status lucid_snapshot_decode(lucid_runtime *runtime,
                                             const void *bytes, size_t length,
                                             lucid_snapshot *out_snapshot,
                                             lucid_error *error);

/* ------------------------------------------------------------------------- */
/* Restore and hot reload                                                     */
/* ------------------------------------------------------------------------- */

typedef enum lucid_restore_flags {
    /* Permit a snapshot flagged LUCID_SNAPSHOT_POSSIBLY_INCONSISTENT. */
    LUCID_RESTORE_ALLOW_INCONSISTENT = 1u
} lucid_restore_flags;

typedef enum lucid_restore_outcome {
    LUCID_RESTORE_RESTORED = 1,
    LUCID_RESTORE_MISSING_IN_SNAPSHOT = 2,
    LUCID_RESTORE_MISSING_IN_MODULE = 3,
    LUCID_RESTORE_TYPE_INCOMPATIBLE = 4,
    LUCID_RESTORE_AMBIGUOUS = 5,
    LUCID_RESTORE_NOT_SERIALIZABLE = 6
} lucid_restore_outcome;

/*
 * One entry per relevant state field. For a field present in the new module,
 * field_name and field_type describe that field. For
 * LUCID_RESTORE_MISSING_IN_MODULE, field_name is the old snapshot field name
 * and field_type is zero-invalid. snapshot_field_name is the matched old name
 * (which differs from field_name when @formerly matched); otherwise empty.
 * snapshot_type is zero-invalid when no snapshot field matched. reason is a
 * borrowed human-readable explanation, possibly empty.
 */
typedef struct lucid_restore_entry {
    lucid_str field_name;
    lucid_str snapshot_field_name;
    lucid_type field_type;
    lucid_type snapshot_type;
    lucid_restore_outcome outcome;
    uint32_t reserved;
    lucid_str reason;
} lucid_restore_entry;

/*
 * Restore a snapshot into an instance created from the module the snapshot is
 * intended for. Matching uses the exact qualified name first, then each
 * snapshot name listed by the new field's @formerly attributes; ambiguity is
 * reported. Types are checked before any field is written. Unmatched and
 * non-serializable fields are reported, not treated as errors. A valid
 * restore writes every matchable field; only deterministic per-field skips
 * and allocation failure can prevent one. The instance must be healthy and
 * not executing.
 *
 * Without LUCID_RESTORE_ALLOW_INCONSISTENT, a possibly inconsistent snapshot
 * returns LUCID_ERR_SNAPSHOT_INCONSISTENT and changes nothing. On success the
 * report must be released with lucid_restore_report_release. On error no
 * report is returned; an allocation trap while applying fields poisons the
 * instance.
 */
LUCID_API lucid_status lucid_instance_restore(lucid_runtime *runtime,
                                              lucid_instance instance,
                                              lucid_snapshot snapshot,
                                              uint32_t flags,
                                              lucid_restore_report *out_report,
                                              lucid_error *error);

LUCID_API lucid_status lucid_restore_report_count(lucid_runtime *runtime,
                                                  lucid_restore_report report,
                                                  uint32_t *out_count,
                                                  lucid_error *error);

LUCID_API lucid_status lucid_restore_report_info(lucid_runtime *runtime,
                                                 lucid_restore_report report,
                                                 uint32_t index,
                                                 lucid_restore_entry *out_entry,
                                                 lucid_error *error);

LUCID_API lucid_status lucid_restore_report_release(lucid_runtime *runtime,
                                                    lucid_restore_report report,
                                                    lucid_error *error);

/* ------------------------------------------------------------------------- */
/* Read-only data values and views                                            */
/* ------------------------------------------------------------------------- */

typedef enum lucid_data_kind {
    LUCID_DATA_NONE = 0,
    LUCID_DATA_BOOL = 1,
    LUCID_DATA_INT = 2,
    LUCID_DATA_FLOAT = 3,
    LUCID_DATA_STRING = 4,
    LUCID_DATA_ENUM = 5,
    LUCID_DATA_STRUCT = 6,
    LUCID_DATA_HANDLE = 7,
    LUCID_DATA_OBJECT = 8,   /* class instance, exposed only by the debugger */
    LUCID_DATA_ARRAY = 9,
    LUCID_DATA_MAP = 10,
    LUCID_DATA_TUPLE = 11,
    LUCID_DATA_FUNCTION = 12, /* opaque function value */
    LUCID_DATA_CLOSURE = 13   /* opaque closure value */
} lucid_data_kind;

/*
 * A read-only value used by snapshot inspection and the debugger. Strings and
 * enum member names are borrowed from the owning snapshot or paused task.
 * OBJECT, ARRAY, MAP, TUPLE, FUNCTION, and CLOSURE carry a view token.
 * Strings, structs, and views are valid while that owner is valid; a debug
 * view becomes invalid as soon as its task resumes or is released.
 */
struct lucid_data_value {
    lucid_data_kind kind;
    lucid_type type;
    uint32_t reserved;
    union {
        uint8_t boolean;
        int64_t integer;
        double floating;
        lucid_str string;
        struct {
            lucid_str member;
            uint32_t ordinal;
        } enumeration;
        lucid_struct_value structure;
        lucid_handle handle;
        lucid_view view;
    } as;
};

/* OBJECT views: fields by declaration order, including inherited fields. */
LUCID_API lucid_status lucid_view_field_count(lucid_runtime *runtime,
                                              lucid_view view,
                                              uint32_t *out_count,
                                              lucid_error *error);

typedef struct lucid_field_info {
    lucid_str name;
    lucid_type type;
} lucid_field_info;

LUCID_API lucid_status lucid_view_field_info(lucid_runtime *runtime,
                                             lucid_view view,
                                             uint32_t index,
                                             lucid_field_info *out_info,
                                             lucid_error *error);

LUCID_API lucid_status lucid_view_get_field(lucid_runtime *runtime,
                                            lucid_view view,
                                            uint32_t index,
                                            lucid_data_value *out_value,
                                            lucid_error *error);

LUCID_API lucid_status lucid_view_get_field_by_name(lucid_runtime *runtime,
                                                    lucid_view view,
                                                    lucid_str name,
                                                    lucid_data_value *out_value,
                                                    lucid_error *error);

/* ARRAY and TUPLE views. */
LUCID_API lucid_status lucid_view_sequence_count(lucid_runtime *runtime,
                                                 lucid_view view,
                                                 uint32_t *out_count,
                                                 lucid_error *error);

LUCID_API lucid_status lucid_view_get_element(lucid_runtime *runtime,
                                              lucid_view view,
                                              uint32_t index,
                                              lucid_data_value *out_value,
                                              lucid_error *error);

/* MAP views. Entry order is unspecified but stable while the owner is alive. */
LUCID_API lucid_status lucid_view_map_count(lucid_runtime *runtime,
                                            lucid_view view,
                                            uint32_t *out_count,
                                            lucid_error *error);

LUCID_API lucid_status lucid_view_get_map_entry(lucid_runtime *runtime,
                                                lucid_view view,
                                                uint32_t index,
                                                lucid_data_value *out_key,
                                                lucid_data_value *out_value,
                                                lucid_error *error);

/* ------------------------------------------------------------------------- */
/* Debugging                                                                  */
/* ------------------------------------------------------------------------- */

/*
 * Breakpoints are per instance and persist across calls. source must be the
 * exact source name from lucid_module_source_name; line is 1-based. The
 * breakpoint binds to the first instruction generated for that line. Setting
 * the same source and line again returns the existing id. The id is valid
 * until cleared or the instance is destroyed. Unknown ids return
 * LUCID_ERR_BAD_HANDLE. Breakpoints may be set before a call or while a task
 * is paused between resumes. They are rejected with LUCID_ERR_BUSY only while
 * a call or resume is inside the interpreter.
 */
LUCID_API lucid_status lucid_debug_set_breakpoint(lucid_runtime *runtime,
                                                  lucid_instance instance,
                                                  lucid_str source,
                                                  uint32_t line,
                                                  uint32_t *out_breakpoint_id,
                                                  lucid_error *error);

/*
 * Exact placement by function name and instruction offset within that
 * function. instruction is the same relative index lucid_debug_frame_info
 * reports. The function name is the module's function name, such as "add"
 * or "Box.get". Setting the same function and instruction again returns the
 * existing id. The same idle-or-paused rule as lucid_debug_set_breakpoint
 * applies.
 */
LUCID_API lucid_status lucid_debug_set_instruction_breakpoint(lucid_runtime *runtime,
                                                             lucid_instance instance,
                                                             lucid_str function,
                                                             uint32_t instruction,
                                                             uint32_t *out_breakpoint_id,
                                                             lucid_error *error);

LUCID_API lucid_status lucid_debug_clear_breakpoint(lucid_runtime *runtime,
                                                    lucid_instance instance,
                                                    uint32_t breakpoint_id,
                                                    lucid_error *error);

LUCID_API lucid_status lucid_debug_clear_breakpoints(lucid_runtime *runtime,
                                                     lucid_instance instance,
                                                     lucid_error *error);

/*
 * Inspection functions require a task whose latest outcome was
 * LUCID_RUN_PAUSED. A task suspended at wait returns
 * LUCID_ERR_DEBUG_NOT_PAUSED. If the module was built without local debug
 * tables, frame and location information remains available but local queries
 * return LUCID_ERR_DEBUG_UNAVAILABLE. Frame index 0 is the innermost frame.
 * Borrowed strings and views are valid only while the task remains paused in
 * the same pause.
 */
typedef struct lucid_frame_info {
    lucid_str function;
    lucid_str source;
    uint32_t line;
    uint32_t column;
    uint32_t instruction;
    uint32_t reserved;
} lucid_frame_info;

LUCID_API lucid_status lucid_debug_frame_count(lucid_runtime *runtime,
                                               lucid_task task,
                                               uint32_t *out_count,
                                               lucid_error *error);

LUCID_API lucid_status lucid_debug_frame_info(lucid_runtime *runtime,
                                              lucid_task task,
                                              uint32_t frame_index,
                                              lucid_frame_info *out_info,
                                              lucid_error *error);

/* Locals are listed in source order: parameters first (including self), then
 * live locals. Compiler temporaries are never listed. */
typedef struct lucid_local_info {
    lucid_str name;
    lucid_type type;
    uint32_t flags; /* reserved, zero */
    uint32_t reserved;
} lucid_local_info;

LUCID_API lucid_status lucid_debug_local_count(lucid_runtime *runtime,
                                               lucid_task task,
                                               uint32_t frame_index,
                                               uint32_t *out_count,
                                               lucid_error *error);

LUCID_API lucid_status lucid_debug_local_info(lucid_runtime *runtime,
                                              lucid_task task,
                                              uint32_t frame_index,
                                              uint32_t local_index,
                                              lucid_local_info *out_info,
                                              lucid_error *error);

LUCID_API lucid_status lucid_debug_local_get(lucid_runtime *runtime,
                                             lucid_task task,
                                             uint32_t frame_index,
                                             uint32_t local_index,
                                             lucid_data_value *out_value,
                                             lucid_error *error);

#ifdef __cplusplus
}
#endif

#endif /* LUCID_LUCID_H */

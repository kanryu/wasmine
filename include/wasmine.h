#ifndef WASMINE_H
#define WASMINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WASMINE_VERSION_MAJOR 0
#define WASMINE_VERSION_MINOR 1
#define WASMINE_VERSION_PATCH 0

#if defined(_WIN32) && defined(WASMINE_SHARED)
#  if defined(WASMINE_BUILDING)
#    define WASMINE_API __declspec(dllexport)
#  else
#    define WASMINE_API __declspec(dllimport)
#  endif
#else
#  define WASMINE_API
#endif

typedef struct wasmine_vm wasmine_vm;
typedef struct wasmine_module wasmine_module;

typedef struct {
    uint32_t function_index;
    uint32_t body_offset;
} wasmine_pc;

typedef struct {
    uint32_t function_index;
    uint32_t code_section_offset;
    uint32_t file_offset;
    uint32_t body_size;
} wasmine_func_offsets;

typedef struct {
    wasmine_pc pc;
    uint32_t code_address;
    uint32_t line;
    uint32_t column;
    char source_path[512];
} wasmine_debug_location;

typedef enum {
    WASMINE_OK = 0,
    WASMINE_ERR_NOMEM,
    WASMINE_ERR_IO,
    WASMINE_ERR_DECODE,
    WASMINE_ERR_UNSUPPORTED,
    WASMINE_ERR_INVALID_ARG,
    WASMINE_ERR_NOT_FOUND,
    WASMINE_ERR_TYPE_MISMATCH,
    WASMINE_ERR_TRAP,
    WASMINE_ERR_HOST_CALL,
    WASMINE_ERR_INTERRUPTED
} wasmine_status;

typedef enum {
    WASMINE_STOP_NONE = 0,
    WASMINE_STOP_EXITED,
    WASMINE_STOP_STEP,
    WASMINE_STOP_BREAKPOINT,
    WASMINE_STOP_INTERRUPT,
    WASMINE_STOP_TRAP,
    WASMINE_STOP_HOST_ERROR
} wasmine_stop_reason;

typedef struct {
    wasmine_status status;
    wasmine_stop_reason stop_reason;
    wasmine_pc pc;
    uint32_t file_offset;
    char message[256];
} wasmine_diagnostic;

typedef enum {
    WASMINE_VAL_I32 = 0,
    WASMINE_VAL_I64,
    WASMINE_VAL_F32,
    WASMINE_VAL_F64
} wasmine_val_kind;

typedef struct {
    wasmine_val_kind kind;
    union {
        int32_t i32;
        int64_t i64;
        float f32;
        double f64;
    } as;
} wasmine_val;

typedef struct {
    wasmine_pc pc;
    uint32_t function_index;
    size_t local_count;
} wasmine_frame_info;

typedef enum {
    WASMINE_LOCAL_LOCATION_NONE = 0,
    WASMINE_LOCAL_LOCATION_FBREG,
    WASMINE_LOCAL_LOCATION_WASM
} wasmine_local_location_kind;

typedef struct {
    wasmine_local_location_kind kind;
    int64_t offset;
    uint32_t wasm_kind;
    uint32_t wasm_index;
} wasmine_local_location;

typedef struct {
    char name[256];
    char type_name[128];
    uint32_t type_ref;
    wasmine_local_location location;
} wasmine_debug_local_info;

typedef wasmine_status (*wasmine_host_fn)(
    wasmine_vm *vm,
    void *user_data,
    const wasmine_val *args,
    size_t arg_count,
    wasmine_val *results,
    size_t result_count
);

WASMINE_API wasmine_vm *wasmine_vm_create(void);
WASMINE_API void wasmine_vm_destroy(wasmine_vm *vm);

WASMINE_API wasmine_status wasmine_module_load_memory(
    wasmine_vm *vm,
    const uint8_t *bytes,
    size_t size,
    wasmine_module **out_module,
    wasmine_diagnostic *diag
);

WASMINE_API wasmine_status wasmine_module_load_file(
    wasmine_vm *vm,
    const char *path,
    wasmine_module **out_module,
    wasmine_diagnostic *diag
);

WASMINE_API void wasmine_module_destroy(wasmine_module *module);

WASMINE_API wasmine_status wasmine_vm_register_host_fn(
    wasmine_vm *vm,
    const char *module_name,
    const char *field_name,
    wasmine_host_fn callback,
    void *user_data
);

WASMINE_API wasmine_status wasmine_vm_instantiate(
    wasmine_vm *vm,
    const wasmine_module *module,
    wasmine_diagnostic *diag
);

WASMINE_API wasmine_status wasmine_vm_prepare_call(
    wasmine_vm *vm,
    const char *export_name,
    const wasmine_val *args,
    size_t arg_count,
    wasmine_diagnostic *diag
);

WASMINE_API wasmine_status wasmine_vm_run(
    wasmine_vm *vm,
    wasmine_val *results,
    size_t result_count,
    wasmine_diagnostic *diag
);

WASMINE_API wasmine_status wasmine_vm_step(
    wasmine_vm *vm,
    wasmine_diagnostic *diag
);

WASMINE_API void wasmine_vm_request_stop(wasmine_vm *vm);

WASMINE_API wasmine_status wasmine_vm_get_pc(
    const wasmine_vm *vm,
    wasmine_pc *out_pc
);

WASMINE_API wasmine_status wasmine_vm_get_pc_address(
    const wasmine_vm *vm,
    uint32_t *out_address
);

WASMINE_API wasmine_status wasmine_vm_get_func_offsets(
    const wasmine_vm *vm,
    uint32_t function_index,
    wasmine_func_offsets *out_offsets
);

WASMINE_API wasmine_status wasmine_vm_get_call_stack(
    const wasmine_vm *vm,
    wasmine_frame_info *out_frames,
    size_t frame_capacity,
    size_t *out_frame_count
);

WASMINE_API wasmine_status wasmine_vm_get_frame_locals(
    const wasmine_vm *vm,
    size_t frame_index,
    wasmine_val *out_values,
    size_t value_capacity,
    size_t *out_value_count
);

WASMINE_API wasmine_status wasmine_vm_get_function_name(
    const wasmine_vm *vm,
    uint32_t function_index,
    char *out_name,
    size_t name_capacity
);

WASMINE_API wasmine_status wasmine_vm_get_local_name(
    const wasmine_vm *vm,
    size_t frame_index,
    size_t local_index,
    char *out_name,
    size_t name_capacity
);

WASMINE_API wasmine_status wasmine_vm_get_local_type_name(
    const wasmine_vm *vm,
    size_t frame_index,
    size_t local_index,
    char *out_name,
    size_t name_capacity
);

WASMINE_API wasmine_status wasmine_vm_get_local_location(
    const wasmine_vm *vm,
    size_t frame_index,
    size_t local_index,
    wasmine_local_location *out_location
);

WASMINE_API wasmine_status wasmine_vm_get_local_type_ref(
    const wasmine_vm *vm,
    size_t frame_index,
    size_t local_index,
    uint32_t *out_type_ref
);

WASMINE_API wasmine_status wasmine_vm_get_debug_local_count(
    const wasmine_vm *vm,
    size_t frame_index,
    size_t *out_count
);

WASMINE_API wasmine_status wasmine_vm_get_debug_local_info(
    const wasmine_vm *vm,
    size_t frame_index,
    size_t local_index,
    wasmine_debug_local_info *out_info
);

WASMINE_API wasmine_status wasmine_vm_get_global(
    const wasmine_vm *vm,
    uint32_t index,
    wasmine_val *out_value
);

WASMINE_API wasmine_status wasmine_vm_get_frame_base(
    const wasmine_vm *vm,
    size_t frame_index,
    uint64_t *out_address
);

WASMINE_API wasmine_status wasmine_vm_resolve_code_address(
    const wasmine_vm *vm,
    uint32_t code_address,
    wasmine_pc *out_pc
);

WASMINE_API wasmine_status wasmine_debug_resolve_source_line(
    const wasmine_module *module,
    const char *source_path,
    uint32_t line,
    wasmine_pc *out_pc
);

WASMINE_API wasmine_status wasmine_debug_resolve_pc_line(
    const wasmine_module *module,
    wasmine_pc pc,
    wasmine_debug_location *out_location
);

WASMINE_API wasmine_status wasmine_vm_add_breakpoint(
    wasmine_vm *vm,
    wasmine_pc pc
);

WASMINE_API wasmine_status wasmine_vm_remove_breakpoint(
    wasmine_vm *vm,
    wasmine_pc pc
);

WASMINE_API const wasmine_diagnostic *wasmine_vm_last_diagnostic(
    const wasmine_vm *vm
);

WASMINE_API uint8_t *wasmine_vm_memory_data(
    wasmine_vm *vm,
    uint32_t memory_index,
    size_t *out_size
);

WASMINE_API wasmine_status wasmine_module_find_custom_section(
    const wasmine_module *module,
    const char *name,
    const uint8_t **out_bytes,
    size_t *out_size,
    uint32_t *out_file_offset
);

#ifdef __cplusplus
}
#endif

#endif /* WASMINE_H */

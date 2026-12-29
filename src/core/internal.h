#ifndef WASMINE_CORE_INTERNAL_H
#define WASMINE_CORE_INTERNAL_H

#include "wasmine.h"

static inline uint32_t wasmine_read_u32_le(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0]) |
           ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) |
           ((uint32_t)bytes[3] << 24);
}

static inline uint64_t wasmine_read_u64_le(const uint8_t *bytes)
{
    return ((uint64_t)bytes[0]) |
           ((uint64_t)bytes[1] << 8) |
           ((uint64_t)bytes[2] << 16) |
           ((uint64_t)bytes[3] << 24) |
           ((uint64_t)bytes[4] << 32) |
           ((uint64_t)bytes[5] << 40) |
           ((uint64_t)bytes[6] << 48) |
           ((uint64_t)bytes[7] << 56);
}

static inline void wasmine_write_u32_le(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)(value & 0xffu);
    bytes[1] = (uint8_t)((value >> 8) & 0xffu);
    bytes[2] = (uint8_t)((value >> 16) & 0xffu);
    bytes[3] = (uint8_t)((value >> 24) & 0xffu);
}

static inline void wasmine_write_u64_le(uint8_t *bytes, uint64_t value)
{
    bytes[0] = (uint8_t)(value & 0xffu);
    bytes[1] = (uint8_t)((value >> 8) & 0xffu);
    bytes[2] = (uint8_t)((value >> 16) & 0xffu);
    bytes[3] = (uint8_t)((value >> 24) & 0xffu);
    bytes[4] = (uint8_t)((value >> 32) & 0xffu);
    bytes[5] = (uint8_t)((value >> 40) & 0xffu);
    bytes[6] = (uint8_t)((value >> 48) & 0xffu);
    bytes[7] = (uint8_t)((value >> 56) & 0xffu);
}

typedef struct {
    char *name;
    uint8_t *bytes;
    size_t size;
    uint32_t file_offset;
} wasmine_custom_section;

typedef struct {
    char *name;
    uint32_t type_ref;
    uint32_t offset;
} wasmine_debug_member;

typedef struct {
    uint32_t die_offset;
    uint32_t tag;
    const char *name;
    uint32_t target_type_ref;
    uint32_t byte_size;
    uint32_t encoding;
    uint32_t element_count;
    wasmine_debug_member *members;
    size_t member_count;
} wasmine_debug_type;

typedef struct {
    uint32_t function_index;
    uint32_t type_index;
    uint32_t code_section_offset;
    uint32_t file_offset;
    uint32_t body_size;
    uint8_t *body;
    char *name;
    char **local_names;
    size_t local_name_count;
    char **local_types;
    uint32_t *local_type_refs;
    wasmine_local_location *local_locations;
    wasmine_local_location frame_base;
    int has_frame_base;
} wasmine_func_body;

typedef struct {
    uint8_t *params;
    size_t param_count;
    uint8_t *results;
    size_t result_count;
} wasmine_func_type;

typedef enum {
    WASMINE_IMPORT_FUNCTION = 0,
    WASMINE_IMPORT_TABLE = 1,
    WASMINE_IMPORT_MEMORY = 2,
    WASMINE_IMPORT_GLOBAL = 3
} wasmine_import_kind;

typedef struct {
    char *module_name;
    char *field_name;
    wasmine_import_kind kind;
    uint32_t type_index;
} wasmine_import;

typedef struct {
    char *name;
    uint8_t kind;
    uint32_t index;
} wasmine_export;

typedef struct {
    uint32_t offset;
    uint8_t *bytes;
    size_t size;
    int passive;
} wasmine_data_segment;

typedef struct {
    wasmine_val value;
    int mutable_value;
} wasmine_global_def;

typedef struct {
    uint32_t offset;
    uint32_t *function_indices;
    size_t function_count;
    int passive;
} wasmine_element_segment;

struct wasmine_module {
    uint8_t *raw_bytes;
    size_t raw_size;
    wasmine_custom_section *custom_sections;
    size_t custom_section_count;
    wasmine_func_body *funcs;
    size_t func_count;
    char **function_names;
    size_t function_name_count;
    uint32_t code_section_file_offset;
    uint32_t code_section_size;
    wasmine_func_type *types;
    size_t type_count;
    wasmine_import *imports;
    size_t import_count;
    uint32_t imported_func_count;
    uint32_t *function_type_indices;
    size_t function_type_count;
    wasmine_export *exports;
    size_t export_count;
    uint8_t section_seen[13];
    uint32_t memory_min_pages;
    uint32_t memory_max_pages;
    int has_memory;
    wasmine_data_segment *data_segments;
    size_t data_segment_count;
    wasmine_global_def *globals;
    size_t global_count;
    uint32_t table_min;
    uint32_t table_max;
    int has_table;
    wasmine_element_segment *elements;
    size_t element_count;
    wasmine_debug_type *debug_types;
    size_t debug_type_count;
};

typedef enum {
    WASMINE_LABEL_BLOCK,
    WASMINE_LABEL_LOOP,
    WASMINE_LABEL_IF
} wasmine_label_kind;

typedef struct {
    wasmine_label_kind kind;
    size_t start_offset;
    size_t else_offset;
    size_t end_offset;
    size_t stack_height;
    size_t arity;
} wasmine_control_label;

typedef struct {
    wasmine_func_body *function;
    size_t instruction_offset;
    size_t stack_base;
    size_t result_count;
    wasmine_val *locals;
    size_t local_count;
    wasmine_control_label *labels;
    size_t label_count;
    size_t label_capacity;
} wasmine_frame;

typedef struct {
    char *module_name;
    char *field_name;
    wasmine_host_fn callback;
    void *user_data;
} wasmine_host_binding;

struct wasmine_vm {
    const wasmine_module *module;
    wasmine_frame frame;
    wasmine_val *stack;
    size_t stack_count;
    size_t stack_capacity;
    wasmine_host_binding *host_bindings;
    size_t host_binding_count;
    wasmine_frame *call_frames;
    size_t call_frame_count;
    size_t call_frame_capacity;
    size_t max_call_frames;
    uint8_t *memory;
    size_t memory_size;
    uint32_t memory_pages;
    uint32_t memory_max_pages;
    wasmine_val *globals;
    size_t global_count;
    uint32_t *table;
    size_t table_size;
    wasmine_pc *breakpoints;
    size_t breakpoint_count;
    int stop_requested;
    int active;
    wasmine_diagnostic last_diagnostic;
};

wasmine_status wasmine_decode_module(
    const uint8_t *bytes,
    size_t size,
    wasmine_module **out_module,
    wasmine_diagnostic *diag
);

wasmine_status wasmine_debug_info_parse(wasmine_module *module);

int wasmine_read_s32_leb(const uint8_t *bytes, size_t size,
                         size_t *offset, int32_t *value);
int wasmine_read_s64_leb(const uint8_t *bytes, size_t size,
                         size_t *offset, int64_t *value);
int wasmine_read_u32_leb(const uint8_t *bytes, size_t size,
                         size_t *offset, uint32_t *value);

void wasmine_module_free(wasmine_module *module);

#endif /* WASMINE_CORE_INTERNAL_H */

#include "internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t offset;
} wasmine_reader;

static void diagnostic(wasmine_diagnostic *diag, wasmine_status status,
                       const char *message, size_t offset)
{
    if (diag == NULL) {
        return;
    }
    diag->status = status;
    diag->stop_reason = WASMINE_STOP_NONE;
    diag->pc.function_index = 0;
    diag->pc.body_offset = 0;
    diag->file_offset = offset <= UINT32_MAX ? (uint32_t)offset : 0;
    (void)snprintf(diag->message, sizeof(diag->message), "%s", message);
}

static int has(const wasmine_reader *reader, size_t count)
{
    return count <= reader->size - reader->offset;
}

static int read_u8(wasmine_reader *reader, uint8_t *value)
{
    if (!has(reader, 1)) {
        return 0;
    }
    *value = reader->data[reader->offset++];
    return 1;
}

static int read_bytes(wasmine_reader *reader, const uint8_t **value, size_t count)
{
    if (!has(reader, count)) {
        return 0;
    }
    *value = reader->data + reader->offset;
    reader->offset += count;
    return 1;
}

static int read_u32_leb(wasmine_reader *reader, uint32_t *value)
{
    uint32_t result = 0;
    unsigned int shift = 0;
    unsigned int i;

    for (i = 0; i < 5; ++i) {
        uint8_t byte;
        uint32_t part;
        if (!read_u8(reader, &byte)) {
            return 0;
        }
        part = (uint32_t)(byte & 0x7fu);
        if (shift == 28 && part > 0x0fu) {
            return 0;
        }
        result |= part << shift;
        if ((byte & 0x80u) == 0) {
            *value = result;
            return 1;
        }
        shift += 7;
    }
    return 0;
}

int wasmine_read_u32_leb(const uint8_t *bytes, size_t size,
                         size_t *offset, uint32_t *value)
{
    wasmine_reader reader = { bytes, size, *offset };
    if (!read_u32_leb(&reader, value)) {
        return 0;
    }
    *offset = reader.offset;
    return 1;
}

int wasmine_read_s32_leb(const uint8_t *bytes, size_t size,
                         size_t *offset, int32_t *value)
{
    wasmine_reader reader = { bytes, size, *offset };
    uint32_t result = 0;
    unsigned int shift = 0;
    unsigned int i;

    for (i = 0; i < 5; ++i) {
        uint8_t byte;
        if (!read_u8(&reader, &byte)) {
            return 0;
        }
        result |= (uint32_t)(byte & 0x7fu) << shift;
        if ((byte & 0x80u) == 0) {
            if (shift + 7 < 32 && (byte & 0x40u) != 0) {
                result |= UINT32_MAX << (shift + 7);
            }
            *value = (int32_t)result;
            *offset = reader.offset;
            return 1;
        }
        shift += 7;
    }
    return 0;
}

int wasmine_read_s64_leb(const uint8_t *bytes, size_t size,
                         size_t *offset, int64_t *value)
{
    wasmine_reader reader = { bytes, size, *offset };
    uint64_t result = 0;
    unsigned int shift = 0;
    unsigned int i;

    for (i = 0; i < 10; ++i) {
        uint8_t byte;
        if (!read_u8(&reader, &byte)) {
            return 0;
        }
        result |= (uint64_t)(byte & 0x7fu) << shift;
        if ((byte & 0x80u) == 0) {
            if (shift < 63 && (byte & 0x40u) != 0) {
                result |= UINT64_MAX << (shift + 7);
            }
            *value = (int64_t)result;
            *offset = reader.offset;
            return 1;
        }
        shift += 7;
    }
    return 0;
}

static void free_module(wasmine_module *module)
{
    size_t i;
    if (module == NULL) {
        return;
    }
    for (i = 0; i < module->custom_section_count; ++i) {
        free(module->custom_sections[i].name);
        free(module->custom_sections[i].bytes);
    }
    for (i = 0; i < module->func_count; ++i) {
        free(module->funcs[i].body);
        free(module->funcs[i].name);
        if (module->funcs[i].local_names != NULL) {
            size_t j;
            for (j = 0; j < module->funcs[i].local_name_count; ++j)
                free(module->funcs[i].local_names[j]);
            free(module->funcs[i].local_names);
        }
        if (module->funcs[i].local_types != NULL) {
            size_t j;
            for (j = 0; j < module->funcs[i].local_name_count; ++j)
                free(module->funcs[i].local_types[j]);
            free(module->funcs[i].local_types);
        }
        free(module->funcs[i].local_locations);
        free(module->funcs[i].local_type_refs);
    }
    for (i = 0; i < module->type_count; ++i) {
        free(module->types[i].params);
        free(module->types[i].results);
    }
    for (i = 0; i < module->import_count; ++i) {
        free(module->imports[i].module_name);
        free(module->imports[i].field_name);
    }
    for (i = 0; i < module->export_count; ++i) {
        free(module->exports[i].name);
    }
    for (i = 0; i < module->data_segment_count; ++i) {
        free(module->data_segments[i].bytes);
    }
    for (i = 0; i < module->element_count; ++i) {
        free(module->elements[i].function_indices);
    }
    free(module->custom_sections);
    free(module->funcs);
    if (module->function_names != NULL) {
        for (i = 0; i < module->function_name_count; ++i)
            free(module->function_names[i]);
        free(module->function_names);
    }
    free(module->types);
    free(module->imports);
    free(module->function_type_indices);
    free(module->exports);
    free(module->data_segments);
    free(module->globals);
    free(module->elements);
    if (module->debug_types != NULL) {
        for (i = 0; i < module->debug_type_count; ++i) {
            size_t j;
            for (j = 0; j < module->debug_types[i].member_count; ++j)
                free(module->debug_types[i].members[j].name);
            free(module->debug_types[i].members);
        }
        free(module->debug_types);
    }
    free(module->raw_bytes);
    free(module);
}

void wasmine_module_free(wasmine_module *module)
{
    free_module(module);
}

static wasmine_status decode_custom(wasmine_module *module,
                                    const uint8_t *payload, size_t size,
                                    size_t file_offset)
{
    wasmine_reader reader = { payload, size, 0 };
    const uint8_t *name;
    const uint8_t *bytes;
    uint32_t name_size;
    wasmine_custom_section *sections;
    wasmine_custom_section *section;
    size_t data_offset;
    size_t data_size;

    if (!read_u32_leb(&reader, &name_size) ||
        !read_bytes(&reader, &name, name_size)) {
        return WASMINE_ERR_DECODE;
    }
    data_offset = reader.offset;
    data_size = size - data_offset;
    if (!read_bytes(&reader, &bytes, data_size)) {
        return WASMINE_ERR_DECODE;
    }

    sections = (wasmine_custom_section *)realloc(
        module->custom_sections,
        (module->custom_section_count + 1) * sizeof(*sections)
    );
    if (sections == NULL) {
        return WASMINE_ERR_NOMEM;
    }
    module->custom_sections = sections;
    section = &sections[module->custom_section_count];
    section->name = (char *)malloc((size_t)name_size + 1);
    section->bytes = (uint8_t *)malloc(data_size == 0 ? 1 : data_size);
    if (section->name == NULL || section->bytes == NULL) {
        free(section->name);
        free(section->bytes);
        return WASMINE_ERR_NOMEM;
    }
    memcpy(section->name, name, name_size);
    section->name[name_size] = '\0';
    if (data_size != 0) {
        memcpy(section->bytes, bytes, data_size);
    }
    section->size = data_size;
    section->file_offset = file_offset + data_offset <= UINT32_MAX
        ? (uint32_t)(file_offset + data_offset) : 0;
    module->custom_section_count++;
    return WASMINE_OK;
}

static int read_name(wasmine_reader *reader, char **name)
{
    const uint8_t *bytes;
    uint32_t size;
    char *copy;

    if (!read_u32_leb(reader, &size) || !read_bytes(reader, &bytes, size)) {
        return 0;
    }
    copy = (char *)malloc((size_t)size + 1);
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, bytes, size);
    copy[size] = '\0';
    *name = copy;
    return 1;
}

static wasmine_status decode_name_section(wasmine_module *module)
{
    const uint8_t *bytes;
    size_t size;
    uint32_t file_offset;
    wasmine_reader reader;
    if (wasmine_module_find_custom_section(module, "name", &bytes, &size,
                                           &file_offset) != WASMINE_OK)
        return WASMINE_OK;
    (void)file_offset;
    reader.data = bytes;
    reader.size = size;
    reader.offset = 0;
    while (reader.offset < reader.size) {
        uint8_t subsection_id;
        uint32_t subsection_size;
        size_t subsection_end;
        if (!read_u8(&reader, &subsection_id) ||
            !read_u32_leb(&reader, &subsection_size) ||
            subsection_size > reader.size - reader.offset)
            return WASMINE_ERR_DECODE;
        subsection_end = reader.offset + subsection_size;
        if (subsection_id == 1) {
            uint32_t count;
            uint32_t i;
            if (!read_u32_leb(&reader, &count)) return WASMINE_ERR_DECODE;
            for (i = 0; i < count; ++i) {
                uint32_t function_index;
                char *name;
                char **names;
                if (!read_u32_leb(&reader, &function_index) ||
                    !read_name(&reader, &name)) return WASMINE_ERR_DECODE;
                if (function_index >= module->function_name_count) {
                    size_t old_count = module->function_name_count;
                    size_t new_count = (size_t)function_index + 1;
                    if (new_count > SIZE_MAX / sizeof(*names)) {
                        free(name);
                        return WASMINE_ERR_NOMEM;
                    }
                    names = (char **)realloc(module->function_names,
                                             new_count * sizeof(*names));
                    if (names == NULL) {
                        free(name);
                        return WASMINE_ERR_NOMEM;
                    }
                    module->function_names = names;
                    memset(names + old_count, 0,
                           (new_count - old_count) * sizeof(*names));
                    module->function_name_count = new_count;
                }
                free(module->function_names[function_index]);
                module->function_names[function_index] = name;
            }
        } else if (subsection_id == 2) {
            uint32_t function_count;
            uint32_t i;
            if (!read_u32_leb(&reader, &function_count)) return WASMINE_ERR_DECODE;
            for (i = 0; i < function_count; ++i) {
                uint32_t function_index;
                uint32_t local_count;
                uint32_t local_index;
                if (!read_u32_leb(&reader, &function_index) ||
                    !read_u32_leb(&reader, &local_count))
                    return WASMINE_ERR_DECODE;
                for (local_index = 0; local_index < local_count; ++local_index) {
                    char *name;
                    if (!read_name(&reader, &name)) return WASMINE_ERR_DECODE;
                    if (function_index >= module->imported_func_count &&
                        function_index - module->imported_func_count <
                            module->func_count) {
                        wasmine_func_body *function = &module->funcs[
                            function_index - module->imported_func_count];
                        if (local_index >= function->local_name_count) {
                            size_t new_count = (size_t)local_index + 1;
                            char **names = (char **)realloc(
                                function->local_names,
                                new_count * sizeof(*names));
                            if (names == NULL) {
                                free(name);
                                return WASMINE_ERR_NOMEM;
                            }
                            memset(names + function->local_name_count, 0,
                                   (new_count - function->local_name_count) *
                                       sizeof(*names));
                            function->local_names = names;
                            function->local_name_count = new_count;
                        }
                        free(function->local_names[local_index]);
                        function->local_names[local_index] = name;
                    } else {
                        free(name);
                    }
                }
            }
        }
        reader.offset = subsection_end;
    }
    return WASMINE_OK;
}

static int valid_value_type(uint8_t type)
{
    return type == 0x7fu || type == 0x7eu || type == 0x7du || type == 0x7cu;
}

static wasmine_status decode_type(wasmine_module *module,
                                  const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint32_t i;

    if (!read_u32_leb(&reader, &count)) {
        return WASMINE_ERR_DECODE;
    }
    module->types = (wasmine_func_type *)calloc(count == 0 ? 1 : count,
                                                sizeof(*module->types));
    if (module->types == NULL) {
        return WASMINE_ERR_NOMEM;
    }
    for (i = 0; i < count; ++i) {
        uint32_t param_count;
        uint32_t result_count;
        uint32_t j;
        uint8_t form;
        if (!read_u8(&reader, &form) || form != 0x60u ||
            !read_u32_leb(&reader, &param_count)) {
            return WASMINE_ERR_DECODE;
        }
        module->types[i].params = (uint8_t *)malloc(param_count == 0 ? 1 : param_count);
        if (module->types[i].params == NULL) {
            return WASMINE_ERR_NOMEM;
        }
        for (j = 0; j < param_count; ++j) {
            if (!read_u8(&reader, &module->types[i].params[j]) ||
                !valid_value_type(module->types[i].params[j])) {
                return WASMINE_ERR_DECODE;
            }
        }
        if (!read_u32_leb(&reader, &result_count)) {
            return WASMINE_ERR_DECODE;
        }
        module->types[i].results = (uint8_t *)malloc(result_count == 0 ? 1 : result_count);
        if (module->types[i].results == NULL) {
            return WASMINE_ERR_NOMEM;
        }
        for (j = 0; j < result_count; ++j) {
            if (!read_u8(&reader, &module->types[i].results[j]) ||
                !valid_value_type(module->types[i].results[j])) {
                return WASMINE_ERR_DECODE;
            }
        }
        module->types[i].param_count = param_count;
        module->types[i].result_count = result_count;
        module->type_count++;
    }
    return reader.offset == reader.size ? WASMINE_OK : WASMINE_ERR_DECODE;
}

static int skip_limits(wasmine_reader *reader)
{
    uint8_t flags;
    uint32_t value;
    if (!read_u8(reader, &flags) || flags > 1u ||
        !read_u32_leb(reader, &value)) {
        return 0;
    }
    if ((flags & 1u) != 0 && !read_u32_leb(reader, &value)) {
        return 0;
    }
    return 1;
}

static wasmine_status decode_import(wasmine_module *module,
                                    const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint32_t i;

    if (!read_u32_leb(&reader, &count)) {
        return WASMINE_ERR_DECODE;
    }
    module->imports = (wasmine_import *)calloc(count == 0 ? 1 : count,
                                               sizeof(*module->imports));
    if (module->imports == NULL) {
        return WASMINE_ERR_NOMEM;
    }
    for (i = 0; i < count; ++i) {
        uint8_t kind;
        if (!read_name(&reader, &module->imports[i].module_name) ||
            !read_name(&reader, &module->imports[i].field_name) ||
            !read_u8(&reader, &kind) || kind > WASMINE_IMPORT_GLOBAL) {
            return WASMINE_ERR_DECODE;
        }
        module->imports[i].kind = (wasmine_import_kind)kind;
        if (kind == WASMINE_IMPORT_FUNCTION) {
            if (!read_u32_leb(&reader, &module->imports[i].type_index)) {
                return WASMINE_ERR_DECODE;
            }
            module->imported_func_count++;
        } else if (kind == WASMINE_IMPORT_TABLE) {
            uint8_t element_type;
            if (!read_u8(&reader, &element_type) || !skip_limits(&reader)) {
                return WASMINE_ERR_DECODE;
            }
        } else if (kind == WASMINE_IMPORT_MEMORY) {
            if (!skip_limits(&reader)) {
                return WASMINE_ERR_DECODE;
            }
        } else {
            uint8_t value_type;
            uint8_t mutable_flag;
            if (!read_u8(&reader, &value_type) || !valid_value_type(value_type) ||
                !read_u8(&reader, &mutable_flag) || mutable_flag > 1u) {
                return WASMINE_ERR_DECODE;
            }
        }
        module->import_count++;
    }
    return reader.offset == reader.size ? WASMINE_OK : WASMINE_ERR_DECODE;
}

static wasmine_status decode_function(wasmine_module *module,
                                      const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint32_t i;

    if (!read_u32_leb(&reader, &count)) {
        return WASMINE_ERR_DECODE;
    }
    module->function_type_indices = (uint32_t *)calloc(
        count == 0 ? 1 : count, sizeof(*module->function_type_indices));
    if (module->function_type_indices == NULL) {
        return WASMINE_ERR_NOMEM;
    }
    for (i = 0; i < count; ++i) {
        if (!read_u32_leb(&reader, &module->function_type_indices[i])) {
            return WASMINE_ERR_DECODE;
        }
        module->function_type_count++;
    }
    return reader.offset == reader.size ? WASMINE_OK : WASMINE_ERR_DECODE;
}

static wasmine_status decode_memory(wasmine_module *module,
                                    const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint8_t flags;

    if (!read_u32_leb(&reader, &count) || count != 1 ||
        !read_u8(&reader, &flags) || flags > 1u ||
        !read_u32_leb(&reader, &module->memory_min_pages)) {
        return WASMINE_ERR_DECODE;
    }
    module->memory_max_pages = UINT32_MAX;
    if ((flags & 1u) != 0 &&
        !read_u32_leb(&reader, &module->memory_max_pages)) {
        return WASMINE_ERR_DECODE;
    }
    if (module->memory_max_pages < module->memory_min_pages ||
        reader.offset != reader.size) {
        return WASMINE_ERR_DECODE;
    }
    module->has_memory = 1;
    return WASMINE_OK;
}

static int read_const_i32_expr(wasmine_reader *reader, uint32_t *value);

static wasmine_status decode_table(wasmine_module *module,
                                   const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint8_t element_type;
    uint8_t flags;
    if (!read_u32_leb(&reader, &count) || count != 1 ||
        !read_u8(&reader, &element_type) || element_type != 0x70u ||
        !read_u8(&reader, &flags) || flags > 1u ||
        !read_u32_leb(&reader, &module->table_min)) {
        return WASMINE_ERR_DECODE;
    }
    module->table_max = UINT32_MAX;
    if ((flags & 1u) != 0 && !read_u32_leb(&reader, &module->table_max)) {
        return WASMINE_ERR_DECODE;
    }
    if (module->table_max < module->table_min || reader.offset != reader.size) {
        return WASMINE_ERR_DECODE;
    }
    module->has_table = 1;
    return WASMINE_OK;
}

static wasmine_status decode_element(wasmine_module *module,
                                     const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint32_t i;
    if (!read_u32_leb(&reader, &count)) return WASMINE_ERR_DECODE;
    module->elements = (wasmine_element_segment *)calloc(
        count == 0 ? 1 : count, sizeof(*module->elements));
    if (module->elements == NULL) return WASMINE_ERR_NOMEM;
    for (i = 0; i < count; ++i) {
        uint32_t flags;
        uint32_t table_index = 0;
        uint32_t function_count;
        if (!read_u32_leb(&reader, &flags) || flags > 2u) return WASMINE_ERR_DECODE;
        if (flags == 2u && !read_u32_leb(&reader, &table_index)) return WASMINE_ERR_DECODE;
        module->elements[i].passive = flags == 1u;
        if (!module->elements[i].passive &&
            (table_index != 0 || !read_const_i32_expr(&reader,
                                                      &module->elements[i].offset))) {
            return WASMINE_ERR_UNSUPPORTED;
        }
        if (flags == 1u) {
            uint8_t element_type;
            if (!read_u32_leb(&reader, &function_count) ||
                !read_u8(&reader, &element_type) || element_type != 0x70u) {
                return WASMINE_ERR_UNSUPPORTED;
            }
        } else {
            if (!read_u32_leb(&reader, &function_count)) return WASMINE_ERR_DECODE;
        }
        module->elements[i].function_indices = (uint32_t *)malloc(
            (function_count == 0 ? 1 : function_count) * sizeof(uint32_t));
        if (module->elements[i].function_indices == NULL) return WASMINE_ERR_NOMEM;
        for (uint32_t j = 0; j < function_count; ++j) {
            if (!read_u32_leb(&reader, &module->elements[i].function_indices[j])) {
                return WASMINE_ERR_DECODE;
            }
        }
        module->elements[i].function_count = function_count;
        module->element_count++;
    }
    return reader.offset == reader.size ? WASMINE_OK : WASMINE_ERR_DECODE;
}

static int read_const_i32_expr(wasmine_reader *reader, uint32_t *value)
{
    uint8_t opcode;
    int32_t signed_value;
    if (!read_u8(reader, &opcode) || opcode != 0x41u ||
        !wasmine_read_s32_leb(reader->data, reader->size, &reader->offset,
                              &signed_value) || !read_u8(reader, &opcode) ||
        opcode != 0x0bu) {
        return 0;
    }
    *value = (uint32_t)signed_value;
    return 1;
}

static wasmine_status decode_global(wasmine_module *module,
                                    const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint32_t i;
    if (!read_u32_leb(&reader, &count)) return WASMINE_ERR_DECODE;
    module->globals = (wasmine_global_def *)calloc(count == 0 ? 1 : count,
                                                   sizeof(*module->globals));
    if (module->globals == NULL) return WASMINE_ERR_NOMEM;
    for (i = 0; i < count; ++i) {
        uint8_t type;
        uint8_t mutable_value;
        uint32_t raw_value;
        if (!read_u8(&reader, &type) || !read_u8(&reader, &mutable_value) ||
            mutable_value > 1u || !read_const_i32_expr(&reader, &raw_value)) {
            return WASMINE_ERR_UNSUPPORTED;
        }
        if (type != 0x7fu) return WASMINE_ERR_UNSUPPORTED;
        module->globals[i].value.kind = WASMINE_VAL_I32;
        module->globals[i].value.as.i32 = (int32_t)raw_value;
        module->globals[i].mutable_value = mutable_value != 0;
        module->global_count++;
    }
    return reader.offset == reader.size ? WASMINE_OK : WASMINE_ERR_DECODE;
}

static wasmine_status decode_data(wasmine_module *module,
                                  const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint32_t i;
    if (!read_u32_leb(&reader, &count)) return WASMINE_ERR_DECODE;
    module->data_segments = (wasmine_data_segment *)calloc(
        count == 0 ? 1 : count, sizeof(*module->data_segments));
    if (module->data_segments == NULL) return WASMINE_ERR_NOMEM;
    for (i = 0; i < count; ++i) {
        uint32_t flags;
        uint32_t memory_index = 0;
        uint32_t byte_count;
        const uint8_t *bytes;
        if (!read_u32_leb(&reader, &flags) || flags > 2u) {
            return WASMINE_ERR_DECODE;
        }
        if (flags == 2u && !read_u32_leb(&reader, &memory_index)) {
            return WASMINE_ERR_DECODE;
        }
        module->data_segments[i].passive = flags == 1u;
        if (!module->data_segments[i].passive &&
            (memory_index != 0 || !read_const_i32_expr(&reader,
                                                       &module->data_segments[i].offset))) {
            return WASMINE_ERR_UNSUPPORTED;
        }
        if (!read_u32_leb(&reader, &byte_count) ||
            !read_bytes(&reader, &bytes, byte_count)) {
            return WASMINE_ERR_DECODE;
        }
        module->data_segments[i].bytes = (uint8_t *)malloc(byte_count == 0 ? 1 : byte_count);
        if (module->data_segments[i].bytes == NULL) return WASMINE_ERR_NOMEM;
        if (byte_count != 0) memcpy(module->data_segments[i].bytes, bytes, byte_count);
        module->data_segments[i].size = byte_count;
        module->data_segment_count++;
    }
    return reader.offset == reader.size ? WASMINE_OK : WASMINE_ERR_DECODE;
}

static wasmine_status decode_export(wasmine_module *module,
                                    const uint8_t *payload, size_t size)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint32_t i;

    if (!read_u32_leb(&reader, &count)) {
        return WASMINE_ERR_DECODE;
    }
    module->exports = (wasmine_export *)calloc(count == 0 ? 1 : count,
                                               sizeof(*module->exports));
    if (module->exports == NULL) {
        return WASMINE_ERR_NOMEM;
    }
    for (i = 0; i < count; ++i) {
        if (!read_name(&reader, &module->exports[i].name) ||
            !read_u8(&reader, &module->exports[i].kind) ||
            !read_u32_leb(&reader, &module->exports[i].index)) {
            return WASMINE_ERR_DECODE;
        }
        if (module->exports[i].kind > 3u) {
            return WASMINE_ERR_DECODE;
        }
        module->export_count++;
    }
    return reader.offset == reader.size ? WASMINE_OK : WASMINE_ERR_DECODE;
}

static wasmine_status decode_code(wasmine_module *module,
                                  const uint8_t *payload, size_t size,
                                  size_t file_offset)
{
    wasmine_reader reader = { payload, size, 0 };
    uint32_t count;
    uint32_t i;

    module->code_section_file_offset = file_offset <= UINT32_MAX
        ? (uint32_t)file_offset : 0;
    module->code_section_size = size <= UINT32_MAX ? (uint32_t)size : 0;
    if (!read_u32_leb(&reader, &count)) {
        return WASMINE_ERR_DECODE;
    }
    module->funcs = (wasmine_func_body *)calloc(count == 0 ? 1 : count,
                                                sizeof(*module->funcs));
    if (module->funcs == NULL) {
        return WASMINE_ERR_NOMEM;
    }

    for (i = 0; i < count; ++i) {
        const uint8_t *body;
        uint32_t body_size;
        size_t body_offset = reader.offset;
        if (!read_u32_leb(&reader, &body_size) ||
            !read_bytes(&reader, &body, body_size)) {
            return WASMINE_ERR_DECODE;
        }
        module->funcs[i].function_index = i;
        module->funcs[i].type_index = UINT32_MAX;
        module->funcs[i].code_section_offset = body_offset <= UINT32_MAX
            ? (uint32_t)body_offset : 0;
        module->funcs[i].file_offset = file_offset + body_offset <= UINT32_MAX
            ? (uint32_t)(file_offset + body_offset) : 0;
        module->funcs[i].body_size = body_size;
        module->funcs[i].body = (uint8_t *)malloc(body_size == 0 ? 1 : body_size);
        if (module->funcs[i].body == NULL) {
            return WASMINE_ERR_NOMEM;
        }
        if (body_size != 0) {
            memcpy(module->funcs[i].body, body, body_size);
        }
        module->func_count++;
    }
    return reader.offset == reader.size ? WASMINE_OK : WASMINE_ERR_DECODE;
}

wasmine_status wasmine_decode_module(const uint8_t *bytes, size_t size,
                                     wasmine_module **out_module,
                                     wasmine_diagnostic *diag)
{
    wasmine_module *module;
    size_t offset;

    if (out_module == NULL || bytes == NULL) {
        diagnostic(diag, WASMINE_ERR_INVALID_ARG, "Invalid module arguments", 0);
        return WASMINE_ERR_INVALID_ARG;
    }
    *out_module = NULL;
    if (size < 8) {
        diagnostic(diag, WASMINE_ERR_DECODE,
                   "Module is shorter than the Wasm header", 0);
        return WASMINE_ERR_DECODE;
    }
    if (bytes[0] != 0x00 || bytes[1] != 0x61 || bytes[2] != 0x73 ||
        bytes[3] != 0x6d) {
        diagnostic(diag, WASMINE_ERR_DECODE, "Invalid WebAssembly magic", 0);
        return WASMINE_ERR_DECODE;
    }
    if (bytes[4] != 0x01 || bytes[5] != 0x00 || bytes[6] != 0x00 ||
        bytes[7] != 0x00) {
        diagnostic(diag, WASMINE_ERR_UNSUPPORTED,
                   "Unsupported WebAssembly version", 4);
        return WASMINE_ERR_UNSUPPORTED;
    }

    module = (wasmine_module *)calloc(1, sizeof(*module));
    if (module == NULL) {
        diagnostic(diag, WASMINE_ERR_NOMEM, "Out of memory", 0);
        return WASMINE_ERR_NOMEM;
    }
    module->raw_bytes = (uint8_t *)malloc(size);
    if (module->raw_bytes == NULL) {
        free_module(module);
        diagnostic(diag, WASMINE_ERR_NOMEM, "Out of memory", 0);
        return WASMINE_ERR_NOMEM;
    }
    memcpy(module->raw_bytes, bytes, size);
    module->raw_size = size;

    offset = 8;
    while (offset < size) {
        wasmine_reader reader = { bytes + offset, size - offset, 0 };
        uint8_t section_id;
        uint32_t section_size;
        size_t payload_offset;
        wasmine_status status;

        if (!read_u8(&reader, &section_id) || !read_u32_leb(&reader, &section_size)) {
            diagnostic(diag, WASMINE_ERR_DECODE, "Malformed section header", offset);
            free_module(module);
            return WASMINE_ERR_DECODE;
        }
        payload_offset = offset + reader.offset;
        if (section_size > size - payload_offset) {
            diagnostic(diag, WASMINE_ERR_DECODE, "Section exceeds module bounds", offset);
            free_module(module);
            return WASMINE_ERR_DECODE;
        }
        if (section_id != 0 && section_id < 13) {
            if (module->section_seen[section_id] != 0) {
                diagnostic(diag, WASMINE_ERR_DECODE,
                           "Duplicate WebAssembly section", offset);
                free_module(module);
                return WASMINE_ERR_DECODE;
            }
            module->section_seen[section_id] = 1;
        }
        if (section_id == 0) {
            status = decode_custom(module, bytes + payload_offset, section_size,
                                   payload_offset);
        } else if (section_id == 1) {
            status = decode_type(module, bytes + payload_offset, section_size);
        } else if (section_id == 2) {
            status = decode_import(module, bytes + payload_offset, section_size);
        } else if (section_id == 3) {
            status = decode_function(module, bytes + payload_offset, section_size);
        } else if (section_id == 5) {
            status = decode_memory(module, bytes + payload_offset, section_size);
        } else if (section_id == 6) {
            status = decode_global(module, bytes + payload_offset, section_size);
        } else if (section_id == 4) {
            status = decode_table(module, bytes + payload_offset, section_size);
        } else if (section_id == 10) {
            status = decode_code(module, bytes + payload_offset, section_size,
                                 payload_offset);
        } else if (section_id == 7) {
            status = decode_export(module, bytes + payload_offset, section_size);
        } else if (section_id == 11) {
            status = decode_data(module, bytes + payload_offset, section_size);
        } else if (section_id == 9) {
            status = decode_element(module, bytes + payload_offset, section_size);
        } else {
            status = WASMINE_OK;
        }
        if (status != WASMINE_OK) {
            diagnostic(diag, status, "Malformed section payload", offset);
            free_module(module);
            return status;
        }
        offset = payload_offset + section_size;
    }
    if (module->func_count != module->function_type_count) {
        diagnostic(diag, WASMINE_ERR_DECODE,
                   "Function and code section counts do not match", 0);
        free_module(module);
        return WASMINE_ERR_DECODE;
    }
    if (module->func_count != 0) {
        size_t i;
        for (i = 0; i < module->func_count; ++i) {
            module->funcs[i].function_index = module->imported_func_count +
                                               (uint32_t)i;
            module->funcs[i].type_index = module->function_type_indices[i];
            if (module->funcs[i].type_index >= module->type_count) {
                diagnostic(diag, WASMINE_ERR_DECODE,
                           "Function type index is out of range", 0);
                free_module(module);
                return WASMINE_ERR_DECODE;
            }
        }
    }
    {
        size_t i;
        for (i = 0; i < module->import_count; ++i) {
            if (module->imports[i].kind == WASMINE_IMPORT_FUNCTION &&
                module->imports[i].type_index >= module->type_count) {
                diagnostic(diag, WASMINE_ERR_DECODE,
                           "Imported function type index is out of range", 0);
                free_module(module);
                return WASMINE_ERR_DECODE;
            }
        }
    }
    if (decode_name_section(module) != WASMINE_OK) {
        diagnostic(diag, WASMINE_ERR_DECODE, "Malformed name section", 0);
        free_module(module);
        return WASMINE_ERR_DECODE;
    }
    if (wasmine_debug_info_parse(module) != WASMINE_OK) {
        diagnostic(diag, WASMINE_ERR_DECODE, "Malformed debug info section", 0);
        free_module(module);
        return WASMINE_ERR_DECODE;
    }
    diagnostic(diag, WASMINE_OK, "", 0);
    *out_module = module;
    return WASMINE_OK;
}

#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t name;
    uint32_t form;
} debug_abbrev_attr;

typedef struct {
    uint32_t code;
    uint32_t tag;
    uint8_t children;
    size_t attr_count;
    debug_abbrev_attr attrs[16];
} debug_abbrev;

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t offset;
} debug_reader;

typedef wasmine_debug_type debug_type_name;

typedef struct {
    wasmine_func_body *function;
    size_t local_index;
    uint32_t type_ref;
} debug_pending_type;

enum {
    DW_TAG_compile_unit = 0x11,
    DW_TAG_array_type = 0x01,
    DW_TAG_subprogram = 0x2e,
    DW_TAG_variable = 0x34,
    DW_TAG_base_type = 0x24,
    DW_TAG_pointer_type = 0x0f,
    DW_TAG_structure_type = 0x13,
    DW_TAG_member = 0x0d,
    DW_TAG_subrange_type = 0x21,
    DW_AT_name = 0x03,
    DW_AT_location = 0x02,
    DW_AT_frame_base = 0x40,
    DW_AT_low_pc = 0x11,
    DW_AT_high_pc = 0x12,
    DW_AT_type = 0x49,
    DW_AT_data_member_location = 0x38,
    DW_AT_byte_size = 0x0b,
    DW_AT_encoding = 0x3e,
    DW_AT_count = 0x37,
    DW_AT_upper_bound = 0x2f,
    DW_FORM_addr = 0x01,
    DW_FORM_data1 = 0x0b,
    DW_FORM_data2 = 0x05,
    DW_FORM_data4 = 0x06,
    DW_FORM_string = 0x08,
    DW_FORM_block1 = 0x0a,
    DW_FORM_data8 = 0x07,
    DW_FORM_udata = 0x0f,
    DW_FORM_sdata = 0x0d,
    DW_FORM_strp = 0x0e,
    DW_FORM_exprloc = 0x18,
    DW_FORM_flag_present = 0x19,
    DW_FORM_sec_offset = 0x17,
    DW_FORM_ref1 = 0x11,
    DW_FORM_ref2 = 0x12,
    DW_FORM_ref4 = 0x13,
    DW_FORM_ref8 = 0x14
};

static int u8(debug_reader *reader, uint8_t *value);

static int sleb(debug_reader *reader, int64_t *value)
{
    uint64_t result = 0;
    unsigned int shift = 0;
    uint8_t byte = 0;
    while (shift < 64) {
        if (!u8(reader, &byte)) return 0;
        result |= (uint64_t)(byte & 0x7fu) << shift;
        shift += 7;
        if ((byte & 0x80u) == 0) {
            if (shift < 64 && (byte & 0x40u) != 0)
                result |= UINT64_MAX << shift;
            *value = (int64_t)result;
            return 1;
        }
    }
    return 0;
}

static int has(const debug_reader *reader, size_t count)
{
    return count <= reader->size - reader->offset;
}

static int u8(debug_reader *reader, uint8_t *value)
{
    if (!has(reader, 1)) return 0;
    *value = reader->data[reader->offset++];
    return 1;
}

static int u16(debug_reader *reader, uint16_t *value)
{
    if (!has(reader, 2)) return 0;
    *value = (uint16_t)reader->data[reader->offset] |
             (uint16_t)reader->data[reader->offset + 1] << 8;
    reader->offset += 2;
    return 1;
}

static int u32(debug_reader *reader, uint32_t *value)
{
    if (!has(reader, 4)) return 0;
    *value = wasmine_read_u32_le(reader->data + reader->offset);
    reader->offset += 4;
    return 1;
}

static int uleb(debug_reader *reader, uint32_t *value)
{
    uint32_t result = 0;
    unsigned int shift = 0;
    unsigned int index;
    for (index = 0; index < 5; ++index) {
        uint8_t byte;
        if (!u8(reader, &byte) || (shift == 28 && (byte & 0x70u) != 0))
            return 0;
        result |= (uint32_t)(byte & 0x7fu) << shift;
        if ((byte & 0x80u) == 0) {
            *value = result;
            return 1;
        }
        shift += 7;
    }
    return 0;
}

static int skip_bytes(debug_reader *reader, size_t count)
{
    if (!has(reader, count)) return 0;
    reader->offset += count;
    return 1;
}

static const char *debug_string(const uint8_t *bytes, size_t size,
                                uint32_t offset)
{
    size_t end;
    if (offset >= size) return NULL;
    for (end = offset; end < size && bytes[end] != 0; ++end) {}
    return end < size ? (const char *)(bytes + offset) : NULL;
}

static int read_form(debug_reader *reader, uint32_t form, uint8_t addr_size,
                     uint32_t *value)
{
    uint8_t byte;
    uint16_t short_value;
    uint32_t length;
    switch (form) {
    case DW_FORM_addr:
        if (addr_size == 4) return u32(reader, value);
        if (addr_size == 8) return skip_bytes(reader, 8);
        return 0;
    case DW_FORM_data1:
        if (!u8(reader, &byte)) return 0;
        *value = byte;
        return 1;
    case DW_FORM_data2:
        if (!u16(reader, &short_value)) return 0;
        *value = short_value;
        return 1;
    case DW_FORM_data4:
    case DW_FORM_strp:
    case DW_FORM_sec_offset:
    case DW_FORM_ref4:
        return u32(reader, value);
    case DW_FORM_data8:
    case DW_FORM_ref8:
        return skip_bytes(reader, 8);
    case DW_FORM_ref1:
        return u8(reader, &byte) ? (*value = byte, 1) : 0;
    case DW_FORM_ref2:
        return u16(reader, &short_value) ? (*value = short_value, 1) : 0;
    case DW_FORM_string:
        while (u8(reader, &byte)) {
            if (byte == 0) return 1;
        }
        return 0;
    case DW_FORM_block1:
        if (!u8(reader, &byte)) return 0;
        return skip_bytes(reader, byte);
    case DW_FORM_exprloc:
        return uleb(reader, &length) && skip_bytes(reader, length);
    case DW_FORM_udata:
        return uleb(reader, value);
    case DW_FORM_sdata:
        return uleb(reader, value);
    case DW_FORM_flag_present:
        *value = 1;
        return 1;
    default:
        return 0;
    }
}

static int load_abbrevs(const uint8_t *bytes, size_t size,
                        debug_abbrev *out, size_t capacity, size_t *count)
{
    debug_reader reader = { bytes, size, 0 };
    size_t used = 0;
    while (reader.offset < reader.size) {
        uint32_t code;
        uint32_t tag;
        uint8_t children;
        debug_abbrev *entry;
        if (!uleb(&reader, &code)) return 0;
        if (code == 0) break;
        if (used >= capacity || !uleb(&reader, &tag) || !u8(&reader, &children))
            return 0;
        entry = &out[used++];
        entry->code = code;
        entry->tag = tag;
        entry->children = children;
        entry->attr_count = 0;
        for (;;) {
            uint32_t name;
            uint32_t form;
            if (!uleb(&reader, &name) || !uleb(&reader, &form)) return 0;
            if (name == 0 && form == 0) break;
            if (entry->attr_count >= sizeof(entry->attrs) /
                    sizeof(entry->attrs[0])) return 0;
            entry->attrs[entry->attr_count].name = name;
            entry->attrs[entry->attr_count].form = form;
            ++entry->attr_count;
        }
    }
    *count = used;
    return 1;
}

static const debug_abbrev *find_abbrev(const debug_abbrev *entries,
                                       size_t count, uint32_t code)
{
    size_t index;
    for (index = 0; index < count; ++index)
        if (entries[index].code == code) return &entries[index];
    return NULL;
}

static wasmine_func_body *find_function(wasmine_module *module, uint32_t low_pc)
{
    size_t index;
    for (index = 0; index < module->func_count; ++index) {
        wasmine_func_body *function = &module->funcs[index];
        if ((uint64_t)low_pc >= function->code_section_offset &&
            (uint64_t)low_pc < (uint64_t)function->code_section_offset +
                function->body_size)
            return function;
    }
    return NULL;
}

static int set_name(char **slot, const char *name)
{
    char *copy;
    if (name == NULL) return 1;
    copy = (char *)malloc(strlen(name) + 1);
    if (copy == NULL) return 0;
    strcpy(copy, name);
    free(*slot);
    *slot = copy;
    return 1;
}

static int append_local(wasmine_func_body *function, const char *name,
                        uint32_t type_ref,
                        const wasmine_local_location *location,
                        debug_pending_type **pending, size_t *pending_count)
{
    size_t index = function->local_name_count;
    char **names;
    char **types;
    uint32_t *type_refs;
    wasmine_local_location *locations;
    debug_pending_type *items;
    if (index == SIZE_MAX || index + 1 > SIZE_MAX / sizeof(*names) ||
        *pending_count == SIZE_MAX ||
        *pending_count + 1 > SIZE_MAX / sizeof(*items))
        return 0;
    names = (char **)malloc((index + 1) * sizeof(*names));
    types = (char **)malloc((index + 1) * sizeof(*types));
    type_refs = (uint32_t *)malloc((index + 1) * sizeof(*type_refs));
    locations = (wasmine_local_location *)malloc(
        (index + 1) * sizeof(*locations));
    if (names == NULL || types == NULL || type_refs == NULL ||
        locations == NULL) {
        free(names);
        free(types);
        free(type_refs);
        free(locations);
        return 0;
    }
    if (index != 0) {
        memcpy(names, function->local_names, index * sizeof(*names));
        memcpy(types, function->local_types, index * sizeof(*types));
        memcpy(type_refs, function->local_type_refs,
               index * sizeof(*type_refs));
        memcpy(locations, function->local_locations,
               index * sizeof(*locations));
    }
    free(function->local_names);
    free(function->local_types);
    free(function->local_type_refs);
    function->local_names = names;
    function->local_types = types;
    function->local_type_refs = type_refs;
    function->local_locations = locations;
    function->local_names[index] = NULL;
    function->local_types[index] = NULL;
    function->local_type_refs[index] = type_ref;
    function->local_locations[index].kind = WASMINE_LOCAL_LOCATION_NONE;
    function->local_locations[index].offset = 0;
    function->local_locations[index].wasm_kind = 0;
    function->local_locations[index].wasm_index = 0;
    if (location != NULL) function->local_locations[index] = *location;
    if (!set_name(&function->local_names[index], name)) return 0;
    items = (debug_pending_type *)realloc(*pending,
                                          (*pending_count + 1) * sizeof(*items));
    if (items == NULL) return 0;
    *pending = items;
    items[*pending_count].function = function;
    items[*pending_count].local_index = index;
    items[*pending_count].type_ref = type_ref;
    ++*pending_count;
    function->local_name_count = index + 1;
    return 1;
}

static int build_type_name(const debug_type_name *types, size_t type_count,
                           uint32_t type_ref, char *output, size_t capacity,
                           unsigned int depth)
{
    size_t index;
    if (depth > 8 || capacity == 0) return 0;
    for (index = 0; index < type_count; ++index) {
        const debug_type_name *type = &types[index];
        if (type->die_offset != type_ref) continue;
        if (type->name != NULL) {
            (void)snprintf(output, capacity, "%s", type->name);
            return 1;
        }
        if (type->tag == DW_TAG_pointer_type) {
            char target[256];
            if (!build_type_name(types, type_count, type->target_type_ref,
                                 target, sizeof(target), depth + 1))
                return 0;
            (void)snprintf(output, capacity, "%s *", target);
            return 1;
        }
    }
    return 0;
}

static int parse_dies(debug_reader *reader, size_t end,
                      const debug_abbrev *abbrevs, size_t abbrev_count,
                      uint8_t addr_size, const uint8_t *strings, size_t string_size,
                      wasmine_module *module, wasmine_func_body *current,
                      size_t parent_type_index,
                      debug_type_name **types, size_t *type_count,
                      debug_pending_type **pending, size_t *pending_count)
{
    while (reader->offset < end) {
        size_t die_offset = reader->offset;
        uint32_t code;
        const debug_abbrev *abbrev;
        uint32_t name_ref = 0;
        uint32_t low_pc = 0;
        uint32_t type_ref = 0;
        uint32_t member_offset = 0;
        uint32_t byte_size = 0;
        uint32_t encoding = 0;
        uint32_t element_count = 0;
        wasmine_local_location location;
        wasmine_local_location frame_base;
        int have_name = 0;
        int have_low_pc = 0;
        int have_type = 0;
        int have_member_offset = 0;
        int have_byte_size = 0;
        int have_encoding = 0;
        int have_element_count = 0;
        int have_upper_bound = 0;
        location.kind = WASMINE_LOCAL_LOCATION_NONE;
        location.offset = 0;
        location.wasm_kind = 0;
        location.wasm_index = 0;
        frame_base.kind = WASMINE_LOCAL_LOCATION_NONE;
        frame_base.offset = 0;
        frame_base.wasm_kind = 0;
        frame_base.wasm_index = 0;
        size_t index;
        if (!uleb(reader, &code)) return 0;
        if (code == 0) return 1;
        abbrev = find_abbrev(abbrevs, abbrev_count, code);
        if (abbrev == NULL) return 0;
        for (index = 0; index < abbrev->attr_count; ++index) {
            uint32_t value = 0;
            if ((abbrev->attrs[index].name == DW_AT_location ||
                 abbrev->attrs[index].name == DW_AT_frame_base) &&
                abbrev->attrs[index].form == DW_FORM_exprloc) {
                uint32_t length;
                debug_reader expression;
                uint8_t opcode;
                if (!uleb(reader, &length) || !has(reader, length)) return 0;
                expression.data = reader->data + reader->offset;
                expression.size = length;
                expression.offset = 0;
                reader->offset += length;
                if (!u8(&expression, &opcode)) {
                    continue;
                }
                wasmine_local_location *destination =
                    abbrev->attrs[index].name == DW_AT_frame_base
                        ? &frame_base : &location;
                if (opcode == 0x91) {
                    int64_t offset;
                    if (!sleb(&expression, &offset)) return 0;
                    destination->kind = WASMINE_LOCAL_LOCATION_FBREG;
                    destination->offset = offset;
                } else if (opcode == 0xed) {
                    uint32_t kind;
                    uint32_t local_index;
                    if (!uleb(&expression, &kind) ||
                        !uleb(&expression, &local_index)) return 0;
                    destination->kind = WASMINE_LOCAL_LOCATION_WASM;
                    destination->wasm_kind = kind;
                    destination->wasm_index = local_index;
                }
                continue;
            }
            if (!read_form(reader, abbrev->attrs[index].form, addr_size, &value))
                return 0;
            if (abbrev->attrs[index].name == DW_AT_name &&
                abbrev->attrs[index].form == DW_FORM_strp) {
                name_ref = value;
                have_name = 1;
            } else if (abbrev->attrs[index].name == DW_AT_low_pc) {
                low_pc = value;
                have_low_pc = 1;
            } else if (abbrev->attrs[index].name == DW_AT_type) {
                type_ref = value;
                have_type = 1;
            } else if (abbrev->attrs[index].name == DW_AT_data_member_location) {
                member_offset = value;
                have_member_offset = 1;
            } else if (abbrev->attrs[index].name == DW_AT_byte_size) {
                byte_size = value;
                have_byte_size = 1;
            } else if (abbrev->attrs[index].name == DW_AT_encoding) {
                encoding = value;
                have_encoding = 1;
            } else if (abbrev->attrs[index].name == DW_AT_count) {
                element_count = value;
                have_element_count = 1;
            } else if (abbrev->attrs[index].name == DW_AT_upper_bound) {
                element_count = value == UINT32_MAX ? 0 : value + 1;
                have_upper_bound = 1;
            }
        }
        {
            wasmine_debug_type *node = NULL;
            if (abbrev->tag == DW_TAG_base_type ||
                abbrev->tag == DW_TAG_pointer_type ||
                abbrev->tag == DW_TAG_structure_type ||
                abbrev->tag == DW_TAG_array_type) {
            debug_type_name *items = (debug_type_name *)realloc(
                *types, (*type_count + 1) * sizeof(*items));
            const char *name = have_name
                ? debug_string(strings, string_size, name_ref) : NULL;
            if (items == NULL) return 0;
            *types = items;
            node = &items[*type_count];
            memset(node, 0, sizeof(*node));
            node->die_offset = (uint32_t)die_offset;
            node->tag = abbrev->tag;
            node->name = name;
            node->target_type_ref = have_type ? type_ref : 0;
            node->byte_size = have_byte_size ? byte_size : 0;
            node->encoding = have_encoding ? encoding : 0;
            node->element_count = (have_element_count || have_upper_bound)
                ? element_count : 0;
            ++*type_count;
            }
            if (abbrev->tag == DW_TAG_subrange_type &&
                parent_type_index != SIZE_MAX &&
                parent_type_index < *type_count &&
                (have_element_count || have_upper_bound)) {
                (*types)[parent_type_index].element_count = element_count;
            }
            if (abbrev->tag == DW_TAG_member &&
                parent_type_index != SIZE_MAX && have_name &&
                parent_type_index < *type_count) {
                wasmine_debug_type *parent_type = &(*types)[parent_type_index];
                wasmine_debug_member *members = (wasmine_debug_member *)realloc(
                    parent_type->members,
                    (parent_type->member_count + 1) * sizeof(*members));
                const char *name = debug_string(strings, string_size, name_ref);
                if (members == NULL || name == NULL) return 0;
                parent_type->members = members;
                members[parent_type->member_count].name = (char *)malloc(
                    strlen(name) + 1);
                if (members[parent_type->member_count].name == NULL) return 0;
                strcpy(members[parent_type->member_count].name, name);
                members[parent_type->member_count].type_ref =
                    have_type ? type_ref : 0;
                members[parent_type->member_count].offset =
                    have_member_offset ? member_offset : 0;
                ++parent_type->member_count;
            }
        }
        if (abbrev->tag == DW_TAG_subprogram) {
            wasmine_func_body *function = have_low_pc
                ? find_function(module, low_pc) : current;
            const char *name = have_name
                ? debug_string(strings, string_size, name_ref) : NULL;
            if (function != NULL && name != NULL) {
                if (function->function_index >= module->function_name_count) {
                    size_t old_count = module->function_name_count;
                    size_t new_count = (size_t)function->function_index + 1;
                    char **names = (char **)realloc(module->function_names,
                                                    new_count * sizeof(*names));
                    if (names == NULL) return 0;
                    module->function_names = names;
                    memset(names + old_count, 0,
                           (new_count - old_count) * sizeof(*names));
                    module->function_name_count = new_count;
                }
                if (!set_name(&module->function_names[function->function_index], name))
                    return 0;
            }
            if (function != NULL && frame_base.kind != WASMINE_LOCAL_LOCATION_NONE) {
                function->frame_base = frame_base;
                function->has_frame_base = 1;
            }
            if (abbrev->children && !parse_dies(reader, end, abbrevs,
                    abbrev_count, addr_size, strings, string_size, module,
                    function, SIZE_MAX, types, type_count, pending, pending_count))
                return 0;
        } else {
            if (abbrev->tag == DW_TAG_variable && current != NULL && have_name) {
                const char *name = debug_string(strings, string_size, name_ref);
                if (!append_local(current, name, have_type ? type_ref : 0,
                                  &location,
                                  pending, pending_count)) return 0;
            }
            {
                size_t child_parent = parent_type_index;
                if ((abbrev->tag == DW_TAG_structure_type ||
                     abbrev->tag == DW_TAG_array_type) && *type_count != 0)
                    child_parent = *type_count - 1;
            if (abbrev->children && !parse_dies(reader, end, abbrevs,
                    abbrev_count, addr_size, strings, string_size, module,
                    current, child_parent, types, type_count, pending,
                    pending_count))
                return 0;
            }
        }
    }
    return 1;
}

wasmine_status wasmine_debug_info_parse(wasmine_module *module)
{
    const uint8_t *info;
    const uint8_t *abbrev_bytes;
    const uint8_t *strings;
    size_t info_size;
    size_t abbrev_size;
    size_t string_size;
    uint32_t ignored;
    debug_abbrev abbrevs[64];
    size_t abbrev_count = 0;
    debug_type_name *types = NULL;
    size_t type_count = 0;
    debug_pending_type *pending = NULL;
    size_t pending_count = 0;
    debug_reader reader;
    if (wasmine_module_find_custom_section(module, ".debug_info", &info,
            &info_size, &ignored) != WASMINE_OK)
        return WASMINE_OK;
    if (wasmine_module_find_custom_section(module, ".debug_abbrev", &abbrev_bytes,
            &abbrev_size, &ignored) != WASMINE_OK ||
        wasmine_module_find_custom_section(module, ".debug_str", &strings,
            &string_size, &ignored) != WASMINE_OK)
        return WASMINE_OK;
    if (!load_abbrevs(abbrev_bytes, abbrev_size, abbrevs,
                      sizeof(abbrevs) / sizeof(abbrevs[0]), &abbrev_count))
        return WASMINE_ERR_DECODE;
    reader.data = info;
    reader.size = info_size;
    reader.offset = 0;
    while (reader.offset < reader.size) {
        uint32_t unit_length;
        uint16_t version;
        uint32_t abbrev_offset;
        uint8_t addr_size;
        size_t unit_end;
        if (!u32(&reader, &unit_length) || unit_length < 7 ||
            unit_length > reader.size - reader.offset ||
            !u16(&reader, &version) || !u32(&reader, &abbrev_offset) ||
            !u8(&reader, &addr_size) || version < 2 || abbrev_offset != 0)
            return WASMINE_ERR_DECODE;
        unit_end = reader.offset + unit_length - 7;
        if (unit_end > reader.size || !parse_dies(&reader, unit_end, abbrevs,
                abbrev_count, addr_size, strings, string_size, module, NULL,
                SIZE_MAX, &types, &type_count, &pending, &pending_count))
            return WASMINE_ERR_DECODE;
        reader.offset = unit_end;
    }
    {
        size_t index;
        for (index = 0; index < pending_count; ++index) {
            size_t type_index;
            for (type_index = 0; type_index < type_count; ++type_index) {
                if (types[type_index].die_offset == pending[index].type_ref) {
                    char type_name[256];
                    if (!build_type_name(types, type_count, pending[index].type_ref,
                                         type_name, sizeof(type_name), 0))
                        break;
                    if (!set_name(&pending[index].function->local_types[
                            pending[index].local_index], type_name)) {
                        free(pending);
                        free(types);
                        return WASMINE_ERR_NOMEM;
                    }
                    break;
                }
            }
        }
    }
    free(pending);
    module->debug_types = types;
    module->debug_type_count = type_count;
    return WASMINE_OK;
}

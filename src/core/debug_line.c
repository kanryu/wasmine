#include "internal.h"

#include <ctype.h>
#include <string.h>

#define LINE_MAX_FILES 256u
#define LINE_MAX_DIRS 64u
#define LINE_MAX_NAME 512u

typedef struct {
    const uint8_t *bytes;
    size_t size;
    size_t offset;
} line_reader;

typedef struct {
    char name[LINE_MAX_NAME];
} line_name;

typedef struct {
    const uint8_t *bytes;
    size_t size;
    line_name files[LINE_MAX_FILES];
    line_name dirs[LINE_MAX_DIRS];
    size_t file_count;
    size_t dir_count;
    uint8_t min_inst_length;
    uint8_t default_is_stmt;
    int8_t line_base;
    uint8_t line_range;
    uint8_t opcode_base;
    const uint8_t *standard_lengths;
    size_t standard_length_count;
    size_t program_offset;
    size_t program_end;
} line_unit;

static int read_u8(line_reader *reader, uint8_t *value)
{
    if (reader->offset >= reader->size) return 0;
    *value = reader->bytes[reader->offset++];
    return 1;
}

static int read_u16(line_reader *reader, uint16_t *value)
{
    if (reader->size - reader->offset < 2) return 0;
    *value = (uint16_t)reader->bytes[reader->offset] |
             (uint16_t)reader->bytes[reader->offset + 1] << 8;
    reader->offset += 2;
    return 1;
}

static int read_u32(line_reader *reader, uint32_t *value)
{
    if (reader->size - reader->offset < 4) return 0;
    *value = wasmine_read_u32_le(reader->bytes + reader->offset);
    reader->offset += 4;
    return 1;
}

static int read_uleb(line_reader *reader, uint32_t *value)
{
    size_t offset = reader->offset;
    if (!wasmine_read_u32_leb(reader->bytes, reader->size, &offset, value))
        return 0;
    reader->offset = offset;
    return 1;
}

static int read_sleb(line_reader *reader, int32_t *value)
{
    size_t offset = reader->offset;
    if (!wasmine_read_s32_leb(reader->bytes, reader->size, &offset, value))
        return 0;
    reader->offset = offset;
    return 1;
}

static int read_string(line_reader *reader, char *output, size_t capacity)
{
    size_t start = reader->offset;
    size_t length;
    while (reader->offset < reader->size && reader->bytes[reader->offset] != 0)
        ++reader->offset;
    if (reader->offset >= reader->size) return 0;
    length = reader->offset - start;
    if (length >= capacity) length = capacity - 1;
    memcpy(output, reader->bytes + start, length);
    output[length] = '\0';
    ++reader->offset;
    return 1;
}

static void normalize_path(const char *input, char *output, size_t capacity)
{
    size_t i;
    size_t length = strlen(input);
    if (length >= capacity) length = capacity - 1;
    for (i = 0; i < length; ++i) {
        char character = input[i];
        output[i] = character == '\\' ? '/' : (char)tolower((unsigned char)character);
    }
    output[length] = '\0';
}

static const char *basename_path(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash == NULL ? path : slash + 1;
}

static int path_matches(const char *requested, const char *candidate)
{
    char normalized_requested[LINE_MAX_NAME];
    char normalized_candidate[LINE_MAX_NAME];
    normalize_path(requested, normalized_requested, sizeof(normalized_requested));
    normalize_path(candidate, normalized_candidate, sizeof(normalized_candidate));
    if (strcmp(normalized_requested, normalized_candidate) == 0) return 1;
    return strcmp(basename_path(normalized_requested),
                  basename_path(normalized_candidate)) == 0;
}

static int parse_unit(line_reader *reader, line_unit *unit)
{
    uint32_t length;
    uint16_t version;
    uint32_t header_length;
    size_t header_end;
    uint8_t opcode;
    memset(unit, 0, sizeof(*unit));
    unit->bytes = reader->bytes;
    unit->size = reader->size;
    if (!read_u32(reader, &length) || length > reader->size - reader->offset)
        return 0;
    unit->program_end = reader->offset + length;
    if (!read_u16(reader, &version) || version < 2 || version > 4 ||
        !read_u32(reader, &header_length)) return 0;
    if (header_length > unit->program_end - reader->offset) return 0;
    header_end = reader->offset + header_length;
    if (!read_u8(reader, &unit->min_inst_length) ||
        (version >= 4 && !read_u8(reader, &opcode)) ||
        !read_u8(reader, &unit->default_is_stmt) ||
        !read_u8(reader, (uint8_t *)&unit->line_base) ||
        !read_u8(reader, &unit->line_range) ||
        !read_u8(reader, &unit->opcode_base) || unit->line_range == 0 ||
        unit->opcode_base == 0) return 0;
    unit->standard_lengths = reader->bytes + reader->offset;
    unit->standard_length_count = unit->opcode_base - 1;
    if (unit->standard_length_count > header_end - reader->offset) return 0;
    reader->offset += unit->standard_length_count;
    while (reader->offset < header_end && reader->bytes[reader->offset] != 0) {
        if (unit->dir_count >= LINE_MAX_DIRS) return 0;
        if (!read_string(reader, unit->dirs[unit->dir_count].name,
                         sizeof(unit->dirs[unit->dir_count].name))) return 0;
        ++unit->dir_count;
    }
    if (reader->offset >= header_end) return 0;
    ++reader->offset;
    while (reader->offset < header_end && reader->bytes[reader->offset] != 0) {
        uint32_t directory_index;
        uint32_t timestamp;
        uint32_t file_size;
        if (unit->file_count >= LINE_MAX_FILES ||
            !read_string(reader, unit->files[unit->file_count].name,
                         sizeof(unit->files[unit->file_count].name)) ||
            !read_uleb(reader, &directory_index) ||
            !read_uleb(reader, &timestamp) || !read_uleb(reader, &file_size))
            return 0;
        (void)directory_index;
        (void)timestamp;
        (void)file_size;
        ++unit->file_count;
    }
    if (reader->offset >= header_end) return 0;
    ++reader->offset;
    if (reader->offset != header_end) return 0;
    unit->program_offset = reader->offset;
    (void)opcode;
    return 1;
}

static void make_file_path(const line_unit *unit, uint32_t file_index,
                           char *output, size_t capacity)
{
    const char *file = file_index == 0 || file_index > unit->file_count
        ? "" : unit->files[file_index - 1].name;
    size_t length = strlen(file);
    if (length >= capacity) length = capacity - 1;
    memcpy(output, file, length);
    output[length] = '\0';
}

static int map_code_address(const wasmine_module *module, uint32_t address,
                            wasmine_pc *pc)
{
    size_t i;
    for (i = 0; i < module->func_count; ++i) {
        const wasmine_func_body *function = &module->funcs[i];
        uint64_t end = (uint64_t)function->code_section_offset +
                       function->body_size;
        if ((uint64_t)address >= function->code_section_offset &&
            (uint64_t)address < end) {
            pc->function_index = function->function_index;
            /* DWARF line addresses in Wasm are body-relative for this unit. */
            pc->body_offset = address < function->body_size
                ? address : address - function->code_section_offset;
            return 1;
        }
    }
    return 0;
}

static uint32_t code_address_for_pc(const wasmine_module *module, wasmine_pc pc)
{
    size_t i;
    for (i = 0; i < module->func_count; ++i) {
        if (module->funcs[i].function_index == pc.function_index)
            return module->funcs[i].code_section_offset + pc.body_offset;
    }
    return 0;
}

static int process_line_program(const line_unit *unit, const wasmine_module *module,
                                const char *requested_path, uint32_t requested_line,
                                uint32_t wanted_address, int reverse,
                                wasmine_debug_location *best)
{
    line_reader reader = { unit->bytes, unit->size, unit->program_offset };
    uint64_t address = 0;
    uint32_t file = 1;
    uint32_t line = 1;
    uint32_t column = 0;
    int is_stmt = unit->default_is_stmt != 0;
    int have_best = 0;
    while (reader.offset < unit->program_end) {
        uint8_t opcode;
        if (!read_u8(&reader, &opcode)) return have_best;
        if (opcode == 0) {
            uint32_t extended_length;
            uint8_t extended_opcode;
            size_t extended_end;
            if (!read_uleb(&reader, &extended_length) || extended_length == 0 ||
                extended_length > reader.size - reader.offset ||
                !read_u8(&reader, &extended_opcode)) return have_best;
            extended_end = reader.offset + extended_length - 1;
            if (extended_opcode == 1) {
                if (!reverse && have_best) return 1;
                address = 0;
                file = 1;
                line = 1;
                column = 0;
                is_stmt = unit->default_is_stmt != 0;
            } else if (extended_opcode == 2 && extended_length == 5 &&
                       reader.size - reader.offset >= 4) {
                address = wasmine_read_u32_le(reader.bytes + reader.offset);
            } else if (extended_opcode == 2 && extended_length >= 9 &&
                       reader.size - reader.offset >= 8) {
                address = wasmine_read_u64_le(reader.bytes + reader.offset);
            }
            reader.offset = extended_end;
            continue;
        }
        if (opcode < unit->opcode_base) {
            uint32_t value;
            int32_t signed_value;
            switch (opcode) {
            case 1:
                if (address <= UINT32_MAX && is_stmt && file != 0 &&
                    file <= unit->file_count &&
                    ((reverse && (uint32_t)address <= wanted_address) ||
                     (!reverse && requested_path != NULL && line >= requested_line &&
                      path_matches(requested_path, unit->files[file - 1].name)))) {
                    int better = !have_best ||
                        (reverse ? (uint32_t)address > best->code_address
                                 : line < best->line);
                    if (better) {
                        best->code_address = (uint32_t)address;
                        best->line = line;
                        best->column = column;
                        make_file_path(unit, file, best->source_path,
                                       sizeof(best->source_path));
                        if (!map_code_address(module, (uint32_t)address, &best->pc))
                            return have_best;
                        have_best = 1;
                    }
                }
                break;
            case 2:
                if (!read_uleb(&reader, &value)) return have_best;
                address += (uint64_t)value * unit->min_inst_length;
                break;
            case 3:
                if (!read_sleb(&reader, &signed_value)) return have_best;
                line = (uint32_t)((int64_t)line + signed_value);
                break;
            case 4:
                if (!read_uleb(&reader, &file)) return have_best;
                break;
            case 5:
                if (!read_uleb(&reader, &value)) return have_best;
                column = value;
                break;
            case 6:
                is_stmt = !is_stmt;
                break;
            case 8:
                address += ((255u - unit->opcode_base) / unit->line_range) *
                           unit->min_inst_length;
                break;
            case 9:
                if (!read_u16(&reader, (uint16_t *)&value)) return have_best;
                address += value;
                break;
            default:
                if ((size_t)(opcode - 1) < unit->standard_length_count) {
                    uint8_t count = unit->standard_lengths[opcode - 1];
                    while (count-- != 0 && !read_uleb(&reader, &value))
                        return have_best;
                } else return have_best;
                break;
            }
        } else {
            uint32_t adjusted = opcode - unit->opcode_base;
            address += (adjusted / unit->line_range) * unit->min_inst_length;
            line = (uint32_t)((int64_t)line + unit->line_base +
                              adjusted % unit->line_range);
            if (address <= UINT32_MAX && is_stmt && file != 0 &&
                file <= unit->file_count &&
                ((reverse && (uint32_t)address <= wanted_address) ||
                 (!reverse && requested_path != NULL && line >= requested_line &&
                  path_matches(requested_path, unit->files[file - 1].name)))) {
                int better = !have_best ||
                    (reverse ? (uint32_t)address > best->code_address
                             : line < best->line);
                if (!better) continue;
                best->code_address = (uint32_t)address;
                best->line = line;
                best->column = column;
                make_file_path(unit, file, best->source_path,
                               sizeof(best->source_path));
                if (map_code_address(module, (uint32_t)address, &best->pc))
                    have_best = 1;
            }
        }
    }
    return have_best;
}

static wasmine_status resolve_line(const wasmine_module *module,
                                   const char *path, uint32_t line,
                                   uint32_t address, int reverse,
                                   wasmine_debug_location *location)
{
    const uint8_t *bytes;
    size_t size;
    uint32_t file_offset;
    line_reader reader;
    line_unit unit;
    if (wasmine_module_find_custom_section(module, ".debug_line", &bytes, &size,
                                           &file_offset) != WASMINE_OK)
        return WASMINE_ERR_NOT_FOUND;
    (void)file_offset;
    reader.bytes = bytes;
    reader.size = size;
    reader.offset = 0;
    memset(location, 0, sizeof(*location));
    while (reader.offset < reader.size) {
        size_t before = reader.offset;
        unit.bytes = bytes;
        unit.size = size;
        if (!parse_unit(&reader, &unit)) return WASMINE_ERR_DECODE;
        if (process_line_program(&unit, module, path, line, address, reverse,
                                 location))
            return WASMINE_OK;
        if (reader.offset <= before) return WASMINE_ERR_DECODE;
    }
    return WASMINE_ERR_NOT_FOUND;
}

wasmine_status wasmine_debug_resolve_source_line(
    const wasmine_module *module, const char *source_path, uint32_t line,
    wasmine_pc *out_pc)
{
    wasmine_debug_location location;
    if (module == NULL || source_path == NULL || out_pc == NULL || line == 0)
        return WASMINE_ERR_INVALID_ARG;
    if (resolve_line(module, source_path, line, 0, 0, &location) != WASMINE_OK)
        return WASMINE_ERR_NOT_FOUND;
    *out_pc = location.pc;
    return WASMINE_OK;
}

wasmine_status wasmine_debug_resolve_pc_line(
    const wasmine_module *module, wasmine_pc pc,
    wasmine_debug_location *out_location)
{
    uint32_t address;
    if (module == NULL || out_location == NULL) return WASMINE_ERR_INVALID_ARG;
    address = code_address_for_pc(module, pc);
    if (address == 0 && pc.body_offset != 0) return WASMINE_ERR_NOT_FOUND;
    if (resolve_line(module, NULL, 0, address, 1, out_location) != WASMINE_OK)
        return WASMINE_ERR_NOT_FOUND;
    out_location->pc = pc;
    return WASMINE_OK;
}

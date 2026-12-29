#include "dap_server.h"
#include "internal.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

#define DAP_MAX_HEADER 4096u
#define DAP_MAX_BODY (1024u * 1024u)

typedef struct {
    char *data;
    size_t size;
    int seq;
    char command[64];
} dap_request;

typedef struct {
    size_t reference;
    uint32_t type_ref;
    uint32_t address;
} dap_expand_entry;

typedef struct {
    wasmine_vm *vm;
    wasmine_module *module;
    wasmine_pc *breakpoints;
    size_t breakpoint_count;
    char program_path[1024];
    char source_root[1024];
    int initialized;
    int launched;
    int configuration_done;
    int next_event_seq;
    dap_expand_entry *expand_entries;
    size_t expand_count;
} dap_context;

#define WASMINE_DAP_CODE_BASE UINT64_C(0x4000000000000000)
#define WASMINE_DAP_TYPE_REFERENCE_BASE ((size_t)200000u)

static int read_line(char *buffer, size_t capacity)
{
    size_t length = 0;
    int character;

    if (capacity == 0) return 0;
    while ((character = fgetc(stdin)) != EOF) {
        if (length + 1 < capacity) buffer[length++] = (char)character;
        if (character == '\n') break;
    }
    if (length == 0 && character == EOF) return 0;
    buffer[length] = '\0';
    return 1;
}

static int read_request(dap_request *request)
{
    char line[DAP_MAX_HEADER];
    size_t content_length = 0;
    int have_length = 0;

    memset(request, 0, sizeof(*request));
    for (;;) {
        if (!read_line(line, sizeof(line))) return 0;
        if (strcmp(line, "\r\n") == 0 || strcmp(line, "\n") == 0) break;
        if (strncmp(line, "Content-Length:", 15) == 0) {
            unsigned long value = strtoul(line + 15, NULL, 10);
            if (value > DAP_MAX_BODY) return 0;
            content_length = (size_t)value;
            have_length = 1;
        }
    }
    if (!have_length) return 0;

    request->data = (char *)malloc(content_length + 1);
    if (request->data == NULL) return 0;
    if (fread(request->data, 1, content_length, stdin) != content_length) {
        free(request->data);
        request->data = NULL;
        return 0;
    }
    request->data[content_length] = '\0';
    request->size = content_length;

    {
        const char *sequence = strstr(request->data, "\"seq\"");
        const char *command = strstr(request->data, "\"command\"");
        if (sequence != NULL) {
            sequence = strchr(sequence, ':');
            if (sequence != NULL) request->seq = (int)strtol(sequence + 1, NULL, 10);
        }
        if (command != NULL) {
            command = strchr(command, ':');
            if (command != NULL) {
                command = strchr(command, '\"');
                if (command != NULL) {
                    size_t length = 0;
                    ++command;
                    while (command[length] != '\0' && command[length] != '\"' &&
                           length + 1 < sizeof(request->command)) {
                        request->command[length] = command[length];
                        ++length;
                    }
                    request->command[length] = '\0';
                }
            }
        }
    }
    return 1;
}

static void send_json(const char *json)
{
    (void)fprintf(stdout, "Content-Length: %zu\r\n\r\n%s", strlen(json), json);
    (void)fflush(stdout);
}

static void send_response(int request_seq, const char *command, int success,
                          const char *body)
{
    char response[2048];
    (void)snprintf(response, sizeof(response),
                   "{\"seq\":0,\"type\":\"response\",\"request_seq\":%d,"
                   "\"success\":%s,\"command\":\"%s\",\"body\":%s}",
                   request_seq, success ? "true" : "false", command, body);
    send_json(response);
}

static void escape_json_string(const char *value, char *output, size_t capacity)
{
    size_t input_index = 0;
    size_t output_index = 0;
    if (capacity == 0) return;
    while (value[input_index] != '\0' && output_index + 1 < capacity) {
        char character = value[input_index++];
        const char *escape = NULL;
        if (character == '\\') escape = "\\\\";
        else if (character == '"') escape = "\\\"";
        else if (character == '\n') escape = "\\n";
        else if (character == '\r') escape = "\\r";
        else if (character == '\t') escape = "\\t";
        if (escape != NULL) {
            size_t escape_length = strlen(escape);
            if (output_index + escape_length >= capacity) break;
            memcpy(output + output_index, escape, escape_length);
            output_index += escape_length;
        } else {
            output[output_index++] = character;
        }
    }
    output[output_index] = '\0';
}

static void send_stack_trace(dap_context *context, const dap_request *request)
{
    wasmine_frame_info frames[64];
    size_t frame_count = 0;
    size_t index;
    size_t body_offset;
    char body[8192];
    if (context->vm == NULL || wasmine_vm_get_call_stack(
            context->vm, NULL, 0, &frame_count) != WASMINE_OK ||
        frame_count > sizeof(frames) / sizeof(frames[0]) ||
        wasmine_vm_get_call_stack(context->vm, frames,
                                  sizeof(frames) / sizeof(frames[0]),
                                  &frame_count) != WASMINE_OK) {
        send_response(request->seq, request->command, 0,
                      "{\"stackFrames\":[],\"totalFrames\":0}");
        return;
    }
    body_offset = (size_t)snprintf(body, sizeof(body),
                                   "{\"stackFrames\":[");
    for (index = 0; index < frame_count; ++index) {
        wasmine_debug_location location;
        wasmine_func_offsets offsets;
        const char *source_path = context->program_path;
        uint32_t line = 0;
        uint64_t address = WASMINE_DAP_CODE_BASE;
        char function_name[256];
        const char *display_name = "wasmine";
        char escaped_name[512];
        char escaped_path[2048];
        char resolved_source_path[2048];
        if (wasmine_vm_get_function_name(context->vm,
                                        frames[index].function_index,
                                        function_name, sizeof(function_name)) ==
            WASMINE_OK)
            display_name = function_name;
        if (wasmine_vm_get_func_offsets(context->vm,
                                        frames[index].function_index,
                                        &offsets) == WASMINE_OK)
            address += (uint64_t)offsets.code_section_offset +
                       frames[index].pc.body_offset;
        if (context->module != NULL &&
            wasmine_debug_resolve_pc_line(context->module, frames[index].pc,
                                          &location) == WASMINE_OK) {
            source_path = location.source_path;
            line = location.line;
        }
        if (context->source_root[0] != '\0' && source_path[0] != '\0' &&
            source_path[0] != '/' && source_path[0] != '\\' &&
            !(source_path[1] == ':' &&
              ((source_path[2] == '\\') || (source_path[2] == '/')))) {
            (void)snprintf(resolved_source_path, sizeof(resolved_source_path),
                           "%s/%s", context->source_root, source_path);
            source_path = resolved_source_path;
        }
        escape_json_string(display_name, escaped_name, sizeof(escaped_name));
        escape_json_string(source_path, escaped_path, sizeof(escaped_path));
        if (index != 0 && body_offset + 1 < sizeof(body))
            body[body_offset++] = ',';
        if (body_offset < sizeof(body))
            body_offset += (size_t)snprintf(
                body + body_offset, sizeof(body) - body_offset,
                "{\"id\":%zu,\"name\":\"%s\",\"line\":%u,"
                "\"column\":0,\"instructionPointerReference\":\"0x%llx\","
                "\"source\":{\"name\":\"wasm-module\",\"path\":\"%s\"}}",
                index + 1, escaped_name, line, (unsigned long long)address,
                escaped_path);
    }
    if (body_offset + 32 < sizeof(body)) {
        body_offset += (size_t)snprintf(body + body_offset,
                                        sizeof(body) - body_offset,
                                        "],\"totalFrames\":%zu}", frame_count);
    } else {
        (void)strcpy(body, "{\"stackFrames\":[],\"totalFrames\":0}");
    }
    send_response(request->seq, request->command, 1, body);
}

static void send_event(dap_context *context, const char *event, const char *body)
{
    char response[2048];
    (void)snprintf(response, sizeof(response),
                   "{\"seq\":%d,\"type\":\"event\",\"event\":\"%s\","
                   "\"body\":%s}", context->next_event_seq++, event, body);
    send_json(response);
}

static const char *launch_string(const char *json, const char *key,
                                 char *value, size_t capacity)
{
    const char *position = strstr(json, key);
    size_t length = 0;
    if (position == NULL) return NULL;
    position = strchr(position, ':');
    if (position == NULL) return NULL;
    position = strchr(position, '\"');
    if (position == NULL) return NULL;
    ++position;
    while (position[length] != '\0' && position[length] != '\"' &&
           length + 1 < capacity) {
        value[length] = position[length];
        ++length;
    }
    value[length] = '\0';
    return value;
}

static int request_integer(const char *json, const char *key, size_t *value)
{
    const char *position = strstr(json, key);
    char *end;
    unsigned long parsed;
    if (position == NULL) return 0;
    position = strchr(position, ':');
    if (position == NULL) return 0;
    parsed = strtoul(position + 1, &end, 10);
    if (end == position + 1) return 0;
    *value = (size_t)parsed;
    return 1;
}

static void send_scopes(dap_context *context, const dap_request *request)
{
    size_t frame_id;
    size_t local_count = 0;
    if (!request_integer(request->data, "\"frameId\"", &frame_id) ||
        frame_id == 0 || context->vm == NULL ||
        wasmine_vm_get_frame_locals(context->vm, frame_id - 1, NULL, 0,
                                    &local_count) != WASMINE_OK) {
        send_response(request->seq, request->command, 0, "{\"scopes\":[]}");
        return;
    }
    (void)local_count;
    {
        char body[256];
        (void)snprintf(body, sizeof(body),
                       "{\"scopes\":[{\"name\":\"Locals\","
                       "\"variablesReference\":%zu,\"expensive\":false}]}",
                       1000u + frame_id);
        send_response(request->seq, request->command, 1, body);
    }
}

static void format_value(const wasmine_val *value, char *output, size_t capacity)
{
    switch (value->kind) {
    case WASMINE_VAL_I32:
        (void)snprintf(output, capacity, "%ld", (long)value->as.i32);
        break;
    case WASMINE_VAL_I64:
        (void)snprintf(output, capacity, "%lld",
                       (long long)value->as.i64);
        break;
    case WASMINE_VAL_F32:
        (void)snprintf(output, capacity, "%g", (double)value->as.f32);
        break;
    case WASMINE_VAL_F64:
        (void)snprintf(output, capacity, "%g", value->as.f64);
        break;
    default:
        (void)strcpy(output, "<invalid>");
        break;
    }
}

static int evaluate_integer_operand(const dap_context *context, size_t frame_index,
                                    const char *begin, size_t length,
                                    int64_t *value)
{
    size_t local_count = 0;
    wasmine_val *locals;
    size_t index;
    char token[256];
    char *end;
    while (length != 0 && (*begin == ' ' || *begin == '\t')) {
        ++begin;
        --length;
    }
    while (length != 0 && (begin[length - 1] == ' ' ||
                           begin[length - 1] == '\t')) --length;
    if (length == 0 || length >= sizeof(token) ||
        wasmine_vm_get_frame_locals(context->vm, frame_index, NULL, 0,
                                    &local_count) != WASMINE_OK)
        return 0;
    memcpy(token, begin, length);
    token[length] = '\0';
    locals = local_count == 0 ? NULL :
        (wasmine_val *)malloc(local_count * sizeof(*locals));
    if (local_count != 0 && locals == NULL) return 0;
    if (wasmine_vm_get_frame_locals(context->vm, frame_index, locals,
                                    local_count, &local_count) != WASMINE_OK) {
        free(locals);
        return 0;
    }
    for (index = 0; index < local_count; ++index) {
        char local_name[256];
        char fallback_name[32];
        (void)snprintf(fallback_name, sizeof(fallback_name), "local%zu", index);
        if (wasmine_vm_get_local_name(context->vm, frame_index, index,
                                      local_name, sizeof(local_name)) !=
            WASMINE_OK)
            (void)strcpy(local_name, fallback_name);
        if (strcmp(token, local_name) == 0 || strcmp(token, fallback_name) == 0) {
            if (locals[index].kind == WASMINE_VAL_I32)
                *value = locals[index].as.i32;
            else if (locals[index].kind == WASMINE_VAL_I64)
                *value = locals[index].as.i64;
            else {
                free(locals);
                return 0;
            }
            free(locals);
            return 1;
        }
    }
    free(locals);
    *value = strtoll(token, &end, 0);
    return end != token && *end == '\0';
}

static int parse_integer_operand(const dap_context *context, size_t frame_index,
                                 const char **cursor, int64_t *value)
{
    const char *begin = *cursor;
    const char *end;
    while (*begin == ' ' || *begin == '\t') ++begin;
    end = begin;
    while (*end != '\0' && *end != '+' && *end != '-' && *end != '*' &&
           *end != '/') ++end;
    if (!evaluate_integer_operand(context, frame_index, begin,
                                  (size_t)(end - begin), value))
        return 0;
    *cursor = end;
    return 1;
}

static int evaluate_simple_integer_expression(const dap_context *context,
                                              size_t frame_index,
                                              const char *expression,
                                              int64_t *result)
{
    const char *cursor = expression;
    int64_t value;
    if (!parse_integer_operand(context, frame_index, &cursor, &value))
        return 0;
    for (;;) {
        char operation;
        int64_t right;
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        if (*cursor != '*' && *cursor != '/') break;
        operation = *cursor++;
        if (!parse_integer_operand(context, frame_index, &cursor, &right) ||
            (operation == '/' && right == 0))
            return 0;
        if (operation == '*') value *= right;
        else value /= right;
    }
    for (;;) {
        char operation;
        int64_t term;
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        if (*cursor != '+' && *cursor != '-') break;
        operation = *cursor++;
        if (!parse_integer_operand(context, frame_index, &cursor, &term))
            return 0;
        for (;;) {
            char term_operation;
            int64_t right;
            while (*cursor == ' ' || *cursor == '\t') ++cursor;
            if (*cursor != '*' && *cursor != '/') break;
            term_operation = *cursor++;
            if (!parse_integer_operand(context, frame_index, &cursor, &right) ||
                (term_operation == '/' && right == 0))
                return 0;
            if (term_operation == '*') term *= right;
            else term /= right;
        }
        if (operation == '+') value += term;
        else value -= term;
    }
    while (*cursor == ' ' || *cursor == '\t') ++cursor;
    if (*cursor != '\0') return 0;
    *result = value;
    return 1;
}

static const wasmine_debug_type *find_debug_type(const dap_context *context,
                                                  uint32_t type_ref)
{
    size_t index;
    if (context->module == NULL) return NULL;
    for (index = 0; index < context->module->debug_type_count; ++index)
        if (context->module->debug_types[index].die_offset == type_ref)
            return &context->module->debug_types[index];
    return NULL;
}

static size_t add_expand_entry(dap_context *context, uint32_t type_ref,
                               uint32_t address)
{
    dap_expand_entry *entries;
    size_t index = context->expand_count;
    if (index >= SIZE_MAX - WASMINE_DAP_TYPE_REFERENCE_BASE ||
        index == SIZE_MAX || index + 1 > SIZE_MAX / sizeof(*entries))
        return 0;
    entries = (dap_expand_entry *)realloc(context->expand_entries,
                                          (index + 1) * sizeof(*entries));
    if (entries == NULL) return 0;
    context->expand_entries = entries;
    entries[index].reference = WASMINE_DAP_TYPE_REFERENCE_BASE + index;
    entries[index].type_ref = type_ref;
    entries[index].address = address;
    context->expand_count = index + 1;
    return entries[index].reference;
}

static const dap_expand_entry *find_expand_entry(const dap_context *context,
                                                  size_t reference)
{
    size_t index;
    for (index = 0; index < context->expand_count; ++index)
        if (context->expand_entries[index].reference == reference)
            return &context->expand_entries[index];
    return NULL;
}

static void reset_expand_entries(dap_context *context)
{
    free(context->expand_entries);
    context->expand_entries = NULL;
    context->expand_count = 0;
}

static int read_member_value(const uint8_t *memory, size_t memory_size,
                             uint64_t address, size_t width, uint64_t *value)
{
    size_t index;
    uint64_t result = 0;
    if (width == 0 || width > sizeof(result) || address > memory_size ||
        width > memory_size - (size_t)address)
        return 0;
    for (index = 0; index < width; ++index)
        result |= (uint64_t)memory[(size_t)address + index] << (index * 8);
    *value = result;
    return 1;
}

static int resolve_fbreg_address(const dap_context *context, size_t frame_index,
                                 int64_t offset,
                                 uint64_t *out_address)
{
    uint64_t base;
    if (context == NULL || out_address == NULL ||
        wasmine_vm_get_frame_base(context->vm, frame_index, &base) != WASMINE_OK)
        return 0;
    if (offset < 0) {
        uint64_t amount = (uint64_t)(-(offset + 1)) + 1u;
        if (amount > base) return 0;
        base -= amount;
    } else {
        if ((uint64_t)offset > UINT64_MAX - base) return 0;
        base += (uint64_t)offset;
    }
    *out_address = base;
    return 1;
}

static void format_member_value(const wasmine_debug_type *type, uint64_t value,
                                char *output, size_t capacity)
{
    size_t width = type != NULL && type->byte_size != 0 ? type->byte_size : 4;
    if (type != NULL && type->encoding == 0x04u && width == 4) {
        float number;
        uint32_t bits = (uint32_t)value;
        memcpy(&number, &bits, sizeof(number));
        (void)snprintf(output, capacity, "%g", (double)number);
    } else if (type != NULL && type->encoding == 0x04u && width == 8) {
        double number;
        memcpy(&number, &value, sizeof(number));
        (void)snprintf(output, capacity, "%g", number);
    } else if (type != NULL &&
               (type->encoding == 0x05u || type->encoding == 0x06u)) {
        int64_t signed_value;
        if (width < sizeof(value) && (value & (UINT64_C(1) << (width * 8 - 1))) != 0)
            value |= UINT64_MAX << (width * 8);
        signed_value = (int64_t)value;
        (void)snprintf(output, capacity, "%lld", (long long)signed_value);
    } else {
        (void)snprintf(output, capacity, "%llu",
                       (unsigned long long)value);
    }
}

static void send_expanded_variables(dap_context *context,
                                    const dap_request *request,
                                    const dap_expand_entry *entry)
{
    const wasmine_debug_type *type = find_debug_type(context, entry->type_ref);
    uint8_t *memory;
    size_t memory_size;
    char body[8192];
    size_t body_offset;
    size_t index;
    int first = 1;
    if (type == NULL || (type->tag != 0x13u && type->tag != 0x01u) ||
        (memory = wasmine_vm_memory_data(context->vm, 0, &memory_size)) == NULL) {
        send_response(request->seq, request->command, 0, "{\"variables\":[]}");
        return;
    }
    body_offset = (size_t)snprintf(body, sizeof(body), "{\"variables\":[");
    for (index = 0; index < (type->tag == 0x13u ? type->member_count
                                                : type->element_count); ++index) {
        const wasmine_debug_member *member = type->tag == 0x13u
            ? &type->members[index] : NULL;
        uint32_t child_type_ref = type->tag == 0x13u
            ? member->type_ref : type->target_type_ref;
        const wasmine_debug_type *member_type = find_debug_type(context,
                                                                 child_type_ref);
        uint64_t child_offset = type->tag == 0x13u
            ? member->offset
            : (uint64_t)index * (member_type != NULL ? member_type->byte_size : 0);
        uint64_t address = (uint64_t)entry->address + child_offset;
        uint64_t value = 0;
        char value_text[128];
        size_t width = member_type != NULL && member_type->byte_size != 0
            ? member_type->byte_size : sizeof(uint32_t);
        size_t variable_reference = 0;
        char escaped_name[512];
        char escaped_type[256];
        char element_name[32];
        const char *member_name;
        const char *member_type_name = member_type != NULL &&
            member_type->name != NULL ? member_type->name : "";
        if (type->tag == 0x13u)
            member_name = member->name == NULL ? "member" : member->name;
        else {
            (void)snprintf(element_name, sizeof(element_name), "[%zu]", index);
            member_name = element_name;
        }
        if (address >= memory_size || address > UINT32_MAX)
            continue;
        if (member_type != NULL && (member_type->tag == 0x13u ||
                                    member_type->tag == 0x01u)) {
            variable_reference = add_expand_entry(context, child_type_ref,
                                                  (uint32_t)address);
            (void)strcpy(value_text, "{...}");
        } else {
            if (!read_member_value(memory, memory_size, address, width, &value))
                continue;
            format_member_value(member_type, value, value_text,
                                sizeof(value_text));
            if (member_type != NULL && member_type->tag == 0x0fu) {
                const wasmine_debug_type *target = find_debug_type(
                    context, member_type->target_type_ref);
                if (target != NULL && (target->tag == 0x13u ||
                                       target->tag == 0x01u) &&
                    value <= UINT32_MAX && value < memory_size) {
                    variable_reference = add_expand_entry(
                        context, member_type->target_type_ref,
                        (uint32_t)value);
                }
            }
        }
        escape_json_string(member_name, escaped_name, sizeof(escaped_name));
        escape_json_string(member_type_name, escaped_type, sizeof(escaped_type));
        if (!first && body_offset + 1 < sizeof(body)) body[body_offset++] = ',';
        first = 0;
        body_offset += (size_t)snprintf(body + body_offset,
                                        sizeof(body) - body_offset,
                                        "{\"name\":\"%s\",\"value\":\"%s\","
                                        "\"type\":\"%s\",\"memoryReference\":\"0x%x\","
                                        "\"variablesReference\":%zu}",
                                        escaped_name,
                                        value_text,
                                        escaped_type, (unsigned int)address,
                                        variable_reference);
    }
    if (body_offset + 3 < sizeof(body)) {
        body[body_offset++] = ']';
        body[body_offset++] = '}';
        body[body_offset] = '\0';
    } else {
        (void)strcpy(body, "{\"variables\":[]}");
    }
    send_response(request->seq, request->command, 1, body);
}

static void send_variables(dap_context *context, const dap_request *request)
{
    size_t reference;
    size_t frame_index;
    size_t count = 0;
    size_t runtime_count;
    size_t debug_count = 0;
    size_t total_count;
    wasmine_val *values;
    size_t index;
    size_t body_offset;
    char body[8192];
    uint8_t *memory;
    size_t memory_size;
    if (!request_integer(request->data, "\"variablesReference\"",
                         &reference) || reference < 1001 ||
        context->vm == NULL) {
        send_response(request->seq, request->command, 0,
                      "{\"variables\":[]}");
        return;
    }
    if (reference >= WASMINE_DAP_TYPE_REFERENCE_BASE) {
        const dap_expand_entry *entry = find_expand_entry(context, reference);
        if (entry != NULL) {
            send_expanded_variables(context, request, entry);
            return;
        }
    }
    frame_index = reference - 1001;
    if (wasmine_vm_get_frame_locals(context->vm, frame_index, NULL, 0,
                                    &count) != WASMINE_OK) {
        send_response(request->seq, request->command, 0,
                      "{\"variables\":[]}");
        return;
    }
    runtime_count = count;
    if (wasmine_vm_get_debug_local_count(context->vm, frame_index,
                                         &debug_count) != WASMINE_OK)
        debug_count = runtime_count;
    total_count = runtime_count > debug_count ? runtime_count : debug_count;
    values = count == 0 ? NULL : (wasmine_val *)malloc(count * sizeof(*values));
    if (count != 0 && values == NULL) {
        send_response(request->seq, request->command, 0,
                      "{\"variables\":[]}");
        return;
    }
    if (wasmine_vm_get_frame_locals(context->vm, frame_index, values, count,
                                    &count) != WASMINE_OK) {
        free(values);
        send_response(request->seq, request->command, 0,
                      "{\"variables\":[]}");
        return;
    }
    memory = wasmine_vm_memory_data(context->vm, 0, &memory_size);
    body_offset = (size_t)snprintf(body, sizeof(body), "{\"variables\":[");
    for (index = 0; index < total_count; ++index) {
        char value_text[128];
        char local_name[256];
        char variable_name[256];
        char type_name[128];
        char escaped_name[512];
        char escaped_type[256];
        char location_text[128];
        char escaped_location[256];
        size_t variable_reference = 0;
        uint32_t type_ref;
        uint64_t debug_value;
        const wasmine_debug_type *debug_type;
        wasmine_debug_local_info debug_local;
        int has_debug_local = wasmine_vm_get_debug_local_info(
            context->vm, frame_index, index, &debug_local) == WASMINE_OK;
        if (index < runtime_count)
            format_value(&values[index], value_text, sizeof(value_text));
        else
            (void)strcpy(value_text, "<unavailable>");
        if (index >= runtime_count && has_debug_local) {
            (void)strncpy(variable_name, debug_local.name,
                          sizeof(variable_name) - 1);
            variable_name[sizeof(variable_name) - 1] = '\0';
            (void)strncpy(type_name, debug_local.type_name,
                          sizeof(type_name) - 1);
            type_name[sizeof(type_name) - 1] = '\0';
        } else if (wasmine_vm_get_local_name(context->vm, frame_index, index,
                                      local_name, sizeof(local_name)) ==
            WASMINE_OK)
            (void)strncpy(variable_name, local_name,
                          sizeof(variable_name) - 1);
        else
            (void)snprintf(variable_name, sizeof(variable_name), "local%zu",
                           index);
        variable_name[sizeof(variable_name) - 1] = '\0';
        if (index < runtime_count &&
            wasmine_vm_get_local_type_name(context->vm, frame_index, index,
                                           type_name, sizeof(type_name)) !=
            WASMINE_OK)
            (void)strcpy(type_name, "");
        escape_json_string(variable_name, escaped_name, sizeof(escaped_name));
        escape_json_string(type_name, escaped_type, sizeof(escaped_type));
        location_text[0] = '\0';
        {
            wasmine_local_location location;
            if (index >= runtime_count && has_debug_local) {
                location = debug_local.location;
                if (location.kind == WASMINE_LOCAL_LOCATION_FBREG)
                    (void)snprintf(location_text, sizeof(location_text),
                                   "fbreg%+lld", (long long)location.offset);
                else if (location.kind == WASMINE_LOCAL_LOCATION_WASM)
                    (void)snprintf(location_text, sizeof(location_text),
                                   "wasm:%u:%u", location.wasm_kind,
                                   location.wasm_index);
            } else if (wasmine_vm_get_local_location(context->vm, frame_index, index,
                                              &location) == WASMINE_OK) {
                if (location.kind == WASMINE_LOCAL_LOCATION_FBREG)
                    (void)snprintf(location_text, sizeof(location_text),
                                   "fbreg%+lld", (long long)location.offset);
                else if (location.kind == WASMINE_LOCAL_LOCATION_WASM)
                    (void)snprintf(location_text, sizeof(location_text),
                                   "wasm:%u:%u", location.wasm_kind,
                                   location.wasm_index);
            }
        }
        escape_json_string(location_text, escaped_location,
                           sizeof(escaped_location));
        if (index < runtime_count && values[index].kind == WASMINE_VAL_I32 &&
            wasmine_vm_get_local_type_ref(context->vm, frame_index, index,
                                          &type_ref) == WASMINE_OK) {
            debug_type = find_debug_type(context, type_ref);
            if (debug_type != NULL && (debug_type->tag == 0x13u ||
                                       debug_type->tag == 0x01u))
                variable_reference = add_expand_entry(context, type_ref,
                                                      (uint32_t)values[index].as.i32);
            else if (debug_type != NULL && debug_type->tag == 0x0fu) {
                const wasmine_debug_type *target = find_debug_type(
                    context, debug_type->target_type_ref);
                uint32_t address = (uint32_t)values[index].as.i32;
                if (target != NULL && (target->tag == 0x13u ||
                                       target->tag == 0x01u) &&
                    address < memory_size)
                    variable_reference = add_expand_entry(
                        context, debug_type->target_type_ref, address);
            }
        }
        if (has_debug_local && memory != NULL &&
            debug_local.type_ref != UINT32_MAX) {
            uint64_t address;
            debug_type = find_debug_type(context, debug_local.type_ref);
            if (debug_type != NULL &&
                debug_local.location.kind == WASMINE_LOCAL_LOCATION_FBREG &&
                resolve_fbreg_address(context, frame_index,
                                      debug_local.location.offset,
                                      &address) && address < memory_size) {
                type_ref = debug_local.type_ref;
                if (debug_type->tag == 0x13u || debug_type->tag == 0x01u) {
                    variable_reference = add_expand_entry(
                        context, type_ref, (uint32_t)address);
                    (void)strcpy(value_text, "{...}");
                } else if (read_member_value(
                               memory, memory_size, address,
                               debug_type->byte_size == 0 ? 4 :
                                   debug_type->byte_size, &debug_value)) {
                    format_member_value(debug_type, debug_value,
                                        value_text, sizeof(value_text));
                    if (debug_type->tag == 0x0fu) {
                        const wasmine_debug_type *target = find_debug_type(
                            context, debug_type->target_type_ref);
                        if (target != NULL && (target->tag == 0x13u ||
                                               target->tag == 0x01u) &&
                            debug_value <= UINT32_MAX &&
                            debug_value < memory_size)
                            variable_reference = add_expand_entry(
                                context, debug_type->target_type_ref,
                                (uint32_t)debug_value);
                    }
                }
            }
        }
        if (index != 0 && body_offset + 1 < sizeof(body)) body[body_offset++] = ',';
        if (body_offset < sizeof(body))
            body_offset += (size_t)snprintf(
                body + body_offset, sizeof(body) - body_offset,
                "{\"name\":\"%s\",\"value\":\"%s\","
                "\"type\":\"%s\",\"memoryReference\":\"%s\","
                "\"variablesReference\":%zu}", escaped_name, value_text,
                escaped_type, escaped_location, variable_reference);
    }
    if (body_offset + 3 < sizeof(body)) {
        body[body_offset++] = ']';
        body[body_offset++] = '}';
        body[body_offset] = '\0';
    } else {
        (void)strcpy(body, "{\"variables\":[]}");
    }
    free(values);
    send_response(request->seq, request->command, 1, body);
}

static int evaluate_access_expression(const dap_context *context,
                                      size_t frame_index,
                                      const char *expression,
                                      char *output, size_t output_capacity)
{
    const char *cursor = expression;
    char base_name[256];
    size_t base_length = 0;
    size_t local_count = 0;
    size_t debug_count = 0;
    size_t total_count;
    wasmine_val *locals;
    size_t local_index;
    uint32_t type_ref;
    uint64_t value;
    int is_address = 1;
    const wasmine_debug_type *type;
    uint8_t *memory;
    size_t memory_size;
    while (*cursor == ' ' || *cursor == '\t') ++cursor;
    while ((*cursor >= 'a' && *cursor <= 'z') ||
           (*cursor >= 'A' && *cursor <= 'Z') || *cursor == '_' ||
           (*cursor >= '0' && *cursor <= '9')) {
        if (base_length + 1 >= sizeof(base_name)) return 0;
        base_name[base_length++] = *cursor++;
    }
    if (base_length == 0) return 0;
    base_name[base_length] = '\0';
    if (wasmine_vm_get_frame_locals(context->vm, frame_index, NULL, 0,
                                    &local_count) != WASMINE_OK)
        return 0;
    if (wasmine_vm_get_debug_local_count(context->vm, frame_index,
                                         &debug_count) != WASMINE_OK)
        debug_count = local_count;
    total_count = local_count > debug_count ? local_count : debug_count;
    locals = local_count == 0 ? NULL :
        (wasmine_val *)malloc(local_count * sizeof(*locals));
    if (local_count != 0 && locals == NULL) return 0;
    if (wasmine_vm_get_frame_locals(context->vm, frame_index, locals,
                                    local_count, &local_count) != WASMINE_OK) {
        free(locals);
        return 0;
    }
    for (local_index = 0; local_index < total_count; ++local_index) {
        char name[256];
        wasmine_debug_local_info debug_local;
        if (wasmine_vm_get_debug_local_info(context->vm, frame_index,
                                            local_index, &debug_local) ==
            WASMINE_OK) {
            (void)strncpy(name, debug_local.name, sizeof(name) - 1);
            name[sizeof(name) - 1] = '\0';
        } else if (wasmine_vm_get_local_name(context->vm, frame_index, local_index,
                                      name, sizeof(name)) != WASMINE_OK)
            (void)snprintf(name, sizeof(name), "local%zu", local_index);
        if (strcmp(name, base_name) == 0) break;
    }
    if (local_index == total_count) {
        free(locals);
        return 0;
    }
    {
        wasmine_debug_local_info debug_local;
        if (wasmine_vm_get_debug_local_info(context->vm, frame_index,
                                            local_index, &debug_local) ==
            WASMINE_OK && debug_local.type_ref != UINT32_MAX) {
            type_ref = debug_local.type_ref;
        } else if (local_index >= local_count ||
                   wasmine_vm_get_local_type_ref(context->vm, frame_index,
                                                 local_index,
                                                 &type_ref) != WASMINE_OK) {
            free(locals);
            return 0;
        }
    }
    type = find_debug_type(context, type_ref);
    memory = wasmine_vm_memory_data(context->vm, 0, &memory_size);
    {
        wasmine_debug_local_info debug_local;
        uint64_t address;
        int resolved_from_memory = 0;
        if (memory != NULL &&
            wasmine_vm_get_debug_local_info(context->vm, frame_index,
                                            local_index, &debug_local) ==
                WASMINE_OK &&
            debug_local.location.kind == WASMINE_LOCAL_LOCATION_FBREG &&
            resolve_fbreg_address(context, frame_index,
                                  debug_local.location.offset,
                                  &address) && address < memory_size) {
            if (type->tag == 0x13u || type->tag == 0x01u) {
                value = address;
                resolved_from_memory = 1;
            } else if (read_member_value(
                           memory, memory_size, address,
                           type->byte_size == 0 ? 4 : type->byte_size,
                           &value)) {
                resolved_from_memory = 1;
            }
        }
        if (!resolved_from_memory) {
            if (local_index >= local_count) {
                free(locals);
                return 0;
            }
            value = locals[local_index].kind == WASMINE_VAL_I64
                ? (uint64_t)locals[local_index].as.i64
                : (uint32_t)locals[local_index].as.i32;
        }
    }
    free(locals);
    for (;;) {
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        if (*cursor == '\0') break;
        if (*cursor == '[') {
            char *end;
            long index = strtol(cursor + 1, &end, 0);
            const wasmine_debug_type *target;
            if (end == cursor + 1 || *end != ']' || index < 0 ||
                type == NULL || (type->tag != 0x0fu && type->tag != 0x01u))
                return 0;
            target = find_debug_type(context, type->target_type_ref);
            if (target == NULL || target->byte_size == 0) return 0;
            value += (uint64_t)index * target->byte_size;
            type = target;
            cursor = end + 1;
            continue;
        }
        if (*cursor == '-' && cursor[1] == '>') {
            if (type == NULL || type->tag != 0x0fu) return 0;
            type = find_debug_type(context, type->target_type_ref);
            cursor += 2;
        } else if (*cursor == '.') {
            ++cursor;
        } else {
            return 0;
        }
        {
            char member_name[256];
            size_t length = 0;
            size_t member_index;
            const wasmine_debug_member *member = NULL;
            while ((*cursor >= 'a' && *cursor <= 'z') ||
                   (*cursor >= 'A' && *cursor <= 'Z') || *cursor == '_' ||
                   (*cursor >= '0' && *cursor <= '9')) {
                if (length + 1 >= sizeof(member_name)) return 0;
                member_name[length++] = *cursor++;
            }
            member_name[length] = '\0';
            if (type == NULL || type->tag != 0x13u) return 0;
            for (member_index = 0; member_index < type->member_count;
                 ++member_index)
                if (strcmp(type->members[member_index].name, member_name) == 0) {
                    member = &type->members[member_index];
                    break;
                }
            if (member == NULL || memory == NULL) return 0;
            value += member->offset;
            type = find_debug_type(context, member->type_ref);
            if (type == NULL) return 0;
            if (type->tag == 0x13u) continue;
            if (!read_member_value(memory, memory_size, value,
                                   type->byte_size == 0 ? 4 : type->byte_size,
                                   &value)) return 0;
            is_address = 0;
        }
    }
    if (is_address && type != NULL && type->tag != 0x13u) {
        if (memory == NULL || !read_member_value(
                memory, memory_size, value,
                type->byte_size == 0 ? 4 : type->byte_size, &value))
            return 0;
    }
    if (type != NULL && type->tag == 0x13u) {
        (void)strcpy(output, "{...}");
    } else {
        format_member_value(type, value, output, output_capacity);
    }
    return 1;
}

static void send_evaluate(dap_context *context, const dap_request *request)
{
    char expression[256];
    size_t frame_id = 1;
    size_t local_count = 0;
    wasmine_val *values;
    size_t index;
    char value_text[128];
    int found = 0;
    if (context->vm == NULL ||
        launch_string(request->data, "\"expression\"", expression,
                      sizeof(expression)) == NULL) {
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    (void)request_integer(request->data, "\"frameId\"", &frame_id);
    if (frame_id == 0 || wasmine_vm_get_frame_locals(
            context->vm, frame_id - 1, NULL, 0, &local_count) != WASMINE_OK) {
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    if (strchr(expression, '.') != NULL || strchr(expression, '[') != NULL ||
        strstr(expression, "->") != NULL) {
        char access_value[128];
        char escaped_value[256];
        if (evaluate_access_expression(context, frame_id - 1, expression,
                                       access_value, sizeof(access_value))) {
            escape_json_string(access_value, escaped_value,
                               sizeof(escaped_value));
            {
                char body[512];
                (void)snprintf(body, sizeof(body),
                               "{\"result\":\"%s\","
                               "\"variablesReference\":0}", escaped_value);
                send_response(request->seq, request->command, 1, body);
            }
            return;
        }
    }
    values = local_count == 0 ? NULL :
        (wasmine_val *)malloc(local_count * sizeof(*values));
    if (local_count != 0 && values == NULL) {
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    if (wasmine_vm_get_frame_locals(context->vm, frame_id - 1, values,
                                    local_count, &local_count) != WASMINE_OK) {
        free(values);
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    for (index = 0; index < local_count; ++index) {
        char local_name[256];
        char fallback_name[32];
        (void)snprintf(fallback_name, sizeof(fallback_name), "local%zu", index);
        if (wasmine_vm_get_local_name(context->vm, frame_id - 1, index,
                                      local_name, sizeof(local_name)) !=
            WASMINE_OK)
            (void)strcpy(local_name, fallback_name);
        if (strcmp(expression, local_name) == 0 ||
            strcmp(expression, fallback_name) == 0) {
            format_value(&values[index], value_text, sizeof(value_text));
            found = 1;
            break;
        }
    }
    free(values);
    if (!found) {
        char *end;
        long long literal = strtoll(expression, &end, 0);
        if (end != expression && *end == '\0') {
            (void)snprintf(value_text, sizeof(value_text), "%lld", literal);
            found = 1;
        }
    }
    if (!found) {
        int64_t arithmetic;
        if (evaluate_simple_integer_expression(context, frame_id - 1,
                                               expression, &arithmetic)) {
            (void)snprintf(value_text, sizeof(value_text), "%lld",
                           (long long)arithmetic);
            found = 1;
        }
    }
    if (found) {
        char escaped_value[256];
        char body[512];
        escape_json_string(value_text, escaped_value, sizeof(escaped_value));
        (void)snprintf(body, sizeof(body),
                       "{\"result\":\"%s\",\"type\":\"value\","
                       "\"variablesReference\":0}", escaped_value);
        send_response(request->seq, request->command, 1, body);
    } else {
        send_response(request->seq, request->command, 0, "{}");
    }
}

static char base64_digit(size_t value)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    return alphabet[value & 63u];
}

static size_t encode_base64(const uint8_t *bytes, size_t size, char *output,
                            size_t capacity)
{
    size_t input = 0;
    size_t output_index = 0;
    while (input < size && output_index + 4 < capacity) {
        uint32_t value = (uint32_t)bytes[input++] << 16;
        int remaining = 1;
        if (input < size) {
            value |= (uint32_t)bytes[input++] << 8;
            remaining = 2;
        }
        if (input < size) {
            value |= bytes[input++];
            remaining = 3;
        }
        output[output_index++] = base64_digit(value >> 18);
        output[output_index++] = base64_digit(value >> 12);
        output[output_index++] = remaining >= 2 ? base64_digit(value >> 6) : '=';
        output[output_index++] = remaining == 3 ? base64_digit(value) : '=';
    }
    if (capacity != 0) output[output_index < capacity ? output_index : capacity - 1] = '\0';
    return output_index;
}

static void send_read_memory(dap_context *context, const dap_request *request)
{
    char reference[64];
    char *end;
    unsigned long long address;
    size_t count;
    uint8_t *memory;
    size_t memory_size;
    size_t available;
    char *encoded;
    char body[8192];
    if (context->vm == NULL ||
        launch_string(request->data, "\"memoryReference\"", reference,
                      sizeof(reference)) == NULL ||
        !request_integer(request->data, "\"count\"", &count)) {
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    address = strtoull(reference, &end, 0);
    if (end == reference) address = strtoull(reference, &end, 16);
    memory = wasmine_vm_memory_data(context->vm, 0, &memory_size);
    if (*end != '\0' || memory == NULL || address > SIZE_MAX) {
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    if ((size_t)address >= memory_size) available = 0;
    else {
        available = memory_size - (size_t)address;
        if (available > count) available = count;
    }
    if (available > (sizeof(body) - 128) / 2)
        available = (sizeof(body) - 128) / 2;
    encoded = (char *)malloc(((available + 2) / 3) * 4 + 1);
    if (encoded == NULL) {
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    (void)encode_base64(memory + (size_t)address, available, encoded,
                        ((available + 2) / 3) * 4 + 1);
    (void)snprintf(body, sizeof(body),
                   "{\"address\":\"0x%llx\",\"data\":\"%s\","
                   "\"unreadableBytes\":%zu}", address, encoded,
                   count - available);
    free(encoded);
    send_response(request->seq, request->command, 1, body);
}

static void clear_dap_breakpoints(dap_context *context)
{
    size_t index;
    for (index = 0; index < context->breakpoint_count; ++index)
        (void)wasmine_vm_remove_breakpoint(context->vm,
                                           context->breakpoints[index]);
    free(context->breakpoints);
    context->breakpoints = NULL;
    context->breakpoint_count = 0;
}

static void send_breakpoints(dap_context *context, const dap_request *request)
{
    char source_path[1024];
    char body[4096];
    size_t body_offset;
    size_t search_offset = 0;
    size_t response_count = 0;
    int first = 1;
    if (context->module == NULL ||
        launch_string(request->data, "\"path\"", source_path,
                      sizeof(source_path)) == NULL) {
        send_response(request->seq, request->command, 0,
                      "{\"breakpoints\":[]}");
        return;
    }
    clear_dap_breakpoints(context);
    body_offset = (size_t)snprintf(body, sizeof(body),
                                   "{\"breakpoints\":[");
    while (search_offset < request->size) {
        const char *line_key = strstr(request->data + search_offset, "\"line\"");
        char *end;
        unsigned long requested_line;
        wasmine_pc pc;
        if (line_key == NULL) break;
        search_offset = (size_t)(line_key - request->data) + 6;
        line_key = strchr(line_key, ':');
        if (line_key == NULL) break;
        requested_line = strtoul(line_key + 1, &end, 10);
        if (end == line_key + 1 || requested_line == 0 ||
            wasmine_debug_resolve_source_line(context->module, source_path,
                                               (uint32_t)requested_line,
                                               &pc) != WASMINE_OK)
            continue;
        if (wasmine_vm_add_breakpoint(context->vm, pc) != WASMINE_OK)
            continue;
        {
            wasmine_pc *updated = (wasmine_pc *)realloc(
                context->breakpoints,
                (context->breakpoint_count + 1) * sizeof(*updated));
            if (updated == NULL) {
                (void)wasmine_vm_remove_breakpoint(context->vm, pc);
                continue;
            }
            context->breakpoints = updated;
            context->breakpoints[context->breakpoint_count++] = pc;
        }
        if (!first && body_offset + 1 < sizeof(body)) body[body_offset++] = ',';
        body_offset += (size_t)snprintf(body + body_offset,
                                        sizeof(body) - body_offset,
                                        "{\"verified\":true,\"line\":%lu}",
                                        requested_line);
        first = 0;
        ++response_count;
    }
    (void)response_count;
    if (body_offset + 3 < sizeof(body)) {
        body[body_offset++] = ']';
        body[body_offset++] = '}';
        body[body_offset] = '\0';
    } else {
        (void)strcpy(body, "{\"breakpoints\":[]}");
    }
    send_response(request->seq, request->command, 1, body);
}

static int skip_current_breakpoint(dap_context *context, wasmine_pc *pc,
                                   int *removed)
{
    size_t index;
    *removed = 0;
    if (wasmine_vm_get_pc(context->vm, pc) != WASMINE_OK) return 1;
    for (index = 0; index < context->breakpoint_count; ++index) {
        if (context->breakpoints[index].function_index == pc->function_index &&
            context->breakpoints[index].body_offset == pc->body_offset) {
            if (wasmine_vm_remove_breakpoint(context->vm, *pc) != WASMINE_OK)
                return 0;
            *removed = 1;
            return 1;
        }
    }
    return 1;
}

static void restore_current_breakpoint(dap_context *context, wasmine_pc pc,
                                       int removed)
{
    if (removed) (void)wasmine_vm_add_breakpoint(context->vm, pc);
}

static int current_source_line(const dap_context *context, uint32_t *line)
{
    wasmine_pc pc;
    wasmine_debug_location location;
    if (context->module == NULL || wasmine_vm_get_pc(context->vm, &pc) !=
        WASMINE_OK || wasmine_debug_resolve_pc_line(context->module, pc,
                                                     &location) != WASMINE_OK)
        return 0;
    *line = location.line;
    return 1;
}

static int current_frame_depth(const dap_context *context, size_t *depth)
{
    size_t frame_count;
    if (context->vm == NULL || wasmine_vm_get_call_stack(
            context->vm, NULL, 0, &frame_count) != WASMINE_OK)
        return 0;
    *depth = frame_count;
    return 1;
}

static void send_stopped(dap_context *context, const dap_request *request,
                         const char *reason)
{
    reset_expand_entries(context);
    wasmine_diagnostic diagnostic;
    wasmine_stop_reason stop_reason;
    wasmine_pc pc;
    int removed;
    wasmine_status status;
    uint32_t initial_line = 0;
    uint32_t current_line = 0;
    int have_initial_line;
    size_t initial_depth = 0;
    size_t current_depth = 0;
    int is_continue;
    int is_next;
    int is_step_out;
    if (context->vm == NULL || !context->launched) {
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    if (!skip_current_breakpoint(context, &pc, &removed)) {
        send_response(request->seq, request->command, 0, "{}");
        return;
    }
    is_continue = strcmp(request->command, "continue") == 0;
    is_next = strcmp(request->command, "next") == 0;
    is_step_out = strcmp(request->command, "stepOut") == 0;
    have_initial_line = current_source_line(context, &initial_line);
    (void)current_frame_depth(context, &initial_depth);
    if (is_continue) {
        status = wasmine_vm_run(context->vm, NULL, 0, &diagnostic);
    } else {
        do {
            status = wasmine_vm_step(context->vm, &diagnostic);
            if (status != WASMINE_OK ||
                diagnostic.stop_reason != WASMINE_STOP_STEP)
                break;
            (void)current_frame_depth(context, &current_depth);
            if (is_step_out && current_depth < initial_depth)
                break;
            if (is_next && current_depth <= initial_depth &&
                (!have_initial_line ||
                 !current_source_line(context, &current_line) ||
                 current_line != initial_line))
                break;
            if (!is_next && !is_step_out &&
                (!have_initial_line ||
                 !current_source_line(context, &current_line) ||
                 current_line != initial_line))
                break;
        } while (context->vm != NULL);
    }
    restore_current_breakpoint(context, pc, removed);
    stop_reason = diagnostic.stop_reason;
    send_response(request->seq, request->command, status == WASMINE_OK,
                  strcmp(request->command, "continue") == 0
                      ? "{\"allThreadsContinued\":true}" : "{}");
    if (status != WASMINE_OK || stop_reason == WASMINE_STOP_TRAP ||
        stop_reason == WASMINE_STOP_HOST_ERROR) {
        send_event(context, "stopped",
                   "{\"reason\":\"exception\",\"threadId\":1,"
                   "\"allThreadsStopped\":true}");
        return;
    }
    if (stop_reason == WASMINE_STOP_EXITED) {
        send_event(context, "terminated", "{}");
        return;
    }
    send_event(context, "stopped",
               reason[0] == '\0'
                   ? "{\"reason\":\"step\",\"threadId\":1,\"allThreadsStopped\":true}"
                   : (stop_reason == WASMINE_STOP_BREAKPOINT
                          ? "{\"reason\":\"breakpoint\",\"threadId\":1,\"allThreadsStopped\":true}"
                          : "{\"reason\":\"step\",\"threadId\":1,\"allThreadsStopped\":true}"));
}

static void handle_request(dap_context *context, const dap_request *request)
{
    if (strcmp(request->command, "initialize") == 0) {
        send_response(request->seq, request->command, 1,
                      "{\"supportsConfigurationDoneRequest\":true,"
                      "\"supportsTerminateRequest\":true,"
                      "\"supportsStepInRequest\":true,"
                      "\"supportsStepOut\":true,"
                      "\"supportsSteppingOver\":true,"
                      "\"supportsEvaluateForHovers\":true,"
                      "\"supportsReadMemoryRequest\":true,"
                      "\"supportsSteppingGranularity\":false}");
        context->initialized = 1;
        send_event(context, "initialized", "{}");
    } else if (strcmp(request->command, "launch") == 0) {
        char path[1024];
        char source_root[1024];
        char entry[128];
        wasmine_diagnostic diagnostic;
        if (!context->initialized || launch_string(request->data, "\"program\"",
                                                   path, sizeof(path)) == NULL) {
            send_response(request->seq, request->command, 0, "{}");
            return;
        }
        if (launch_string(request->data, "\"entry\"", entry, sizeof(entry)) ==
            NULL)
            (void)strcpy(entry, "_start");
        if (wasmine_module_load_file(context->vm, path, &context->module,
                                     &diagnostic) != WASMINE_OK ||
            wasmine_vm_instantiate(context->vm, context->module, &diagnostic) !=
                WASMINE_OK ||
            wasmine_vm_prepare_call(context->vm, entry, NULL, 0, &diagnostic) !=
                WASMINE_OK) {
            wasmine_module_destroy(context->module);
            context->module = NULL;
            send_response(request->seq, request->command, 0, "{}");
            return;
        }
        (void)strncpy(context->program_path, path,
                      sizeof(context->program_path) - 1);
        context->program_path[sizeof(context->program_path) - 1] = '\0';
        if (launch_string(request->data, "\"sourceRoot\"", source_root,
                          sizeof(source_root)) != NULL) {
            (void)strncpy(context->source_root, source_root,
                          sizeof(context->source_root) - 1);
            context->source_root[sizeof(context->source_root) - 1] = '\0';
        }
        context->launched = 1;
        send_response(request->seq, request->command, 1, "{}");
    } else if (strcmp(request->command, "configurationDone") == 0) {
        context->configuration_done = 1;
        send_response(request->seq, request->command, 1, "{}");
        if (context->launched)
            send_event(context, "stopped",
                       "{\"reason\":\"entry\",\"threadId\":1,"
                       "\"allThreadsStopped\":true}");
    } else if (strcmp(request->command, "threads") == 0) {
        send_response(request->seq, request->command, 1,
                      "{\"threads\":[{\"id\":1,\"name\":\"main\"}]}");
    } else if (strcmp(request->command, "setBreakpoints") == 0) {
        send_breakpoints(context, request);
    } else if (strcmp(request->command, "stackTrace") == 0) {
        send_stack_trace(context, request);
    } else if (strcmp(request->command, "scopes") == 0) {
        send_scopes(context, request);
    } else if (strcmp(request->command, "variables") == 0) {
        send_variables(context, request);
    } else if (strcmp(request->command, "evaluate") == 0) {
        send_evaluate(context, request);
    } else if (strcmp(request->command, "readMemory") == 0) {
        send_read_memory(context, request);
    } else if (strcmp(request->command, "continue") == 0) {
        send_stopped(context, request, "continue");
    } else if (strcmp(request->command, "stepIn") == 0 ||
               strcmp(request->command, "next") == 0) {
        send_stopped(context, request, "step");
    } else if (strcmp(request->command, "stepOut") == 0) {
        send_stopped(context, request, "step");
    } else if (strcmp(request->command, "disconnect") == 0 ||
               strcmp(request->command, "terminate") == 0) {
        send_response(request->seq, request->command, 1, "{}");
        send_event(context, "terminated", "{}");
    } else {
        send_response(request->seq, request->command, 0, "{}");
    }
}

int wasmine_dap_serve_stdio(wasmine_vm *vm)
{
    dap_context context;
    dap_request request;

    if (vm == NULL) return 1;
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    memset(&context, 0, sizeof(context));
    context.vm = vm;
    context.next_event_seq = 1;
    while (read_request(&request)) {
        handle_request(&context, &request);
        if (strcmp(request.command, "disconnect") == 0 ||
            strcmp(request.command, "terminate") == 0) {
            free(request.data);
            break;
        }
        free(request.data);
    }
    wasmine_module_destroy(context.module);
    clear_dap_breakpoints(&context);
    free(context.expand_entries);
    return 0;
}

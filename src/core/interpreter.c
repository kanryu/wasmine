#include "internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_diag(wasmine_vm *vm, wasmine_status status,
                     wasmine_stop_reason reason, const char *message)
{
    wasmine_diagnostic *diag = &vm->last_diagnostic;
    diag->status = status;
    diag->stop_reason = reason;
    diag->pc.function_index = vm->frame.function == NULL
        ? 0 : vm->frame.function->function_index;
    diag->pc.body_offset = vm->frame.instruction_offset <= UINT32_MAX
        ? (uint32_t)vm->frame.instruction_offset : 0;
    diag->file_offset = vm->frame.function == NULL
        ? 0 : vm->frame.function->file_offset + diag->pc.body_offset;
    (void)snprintf(diag->message, sizeof(diag->message), "%s", message);
}

static int push(wasmine_vm *vm, wasmine_val value)
{
    wasmine_val *values;
    size_t capacity;

    if (vm->stack_count == vm->stack_capacity) {
        capacity = vm->stack_capacity == 0 ? 16 : vm->stack_capacity * 2;
        if (capacity > SIZE_MAX / sizeof(*values)) {
            return 0;
        }
        values = (wasmine_val *)realloc(vm->stack, capacity * sizeof(*values));
        if (values == NULL) {
            return 0;
        }
        vm->stack = values;
        vm->stack_capacity = capacity;
    }
    vm->stack[vm->stack_count++] = value;
    return 1;
}

static int pop_i32(wasmine_vm *vm, int32_t *value)
{
    if (vm->stack_count == 0 ||
        vm->stack[vm->stack_count - 1].kind != WASMINE_VAL_I32) {
        return 0;
    }
    *value = vm->stack[--vm->stack_count].as.i32;
    return 1;
}

static int pop_value(wasmine_vm *vm, wasmine_val *value)
{
    if (vm->stack_count == 0 || value == NULL) return 0;
    *value = vm->stack[--vm->stack_count];
    return 1;
}

#define WASMINE_PAGE_SIZE ((size_t)65536)

static int memory_size_for_pages(uint32_t pages, size_t *size)
{
    uint64_t byte_count = (uint64_t)pages * (uint64_t)WASMINE_PAGE_SIZE;
    if (byte_count > (uint64_t)SIZE_MAX) {
        return 0;
    }
    *size = (size_t)byte_count;
    return 1;
}

static int memory_range(const wasmine_vm *vm, uint32_t address,
                        uint32_t offset, size_t width, size_t *effective)
{
    uint64_t start = (uint64_t)address + (uint64_t)offset;
    uint64_t end = start + (uint64_t)width;
    if (end > (uint64_t)vm->memory_size) {
        return 0;
    }
    *effective = (size_t)start;
    return 1;
}

static int grow_memory(wasmine_vm *vm, uint32_t pages, uint32_t *previous)
{
    uint64_t new_pages = (uint64_t)vm->memory_pages + pages;
    size_t new_size;
    uint8_t *memory;

    *previous = vm->memory_pages;
    if (new_pages > vm->memory_max_pages || new_pages > UINT32_MAX ||
        !memory_size_for_pages((uint32_t)new_pages, &new_size)) {
        return 0;
    }
    memory = (uint8_t *)realloc(vm->memory, new_size == 0 ? 1 : new_size);
    if (memory == NULL && new_size != 0) {
        return 0;
    }
    if (new_size > vm->memory_size) {
        memset(memory + vm->memory_size, 0, new_size - vm->memory_size);
    }
    vm->memory = memory;
    vm->memory_size = new_size;
    vm->memory_pages = (uint32_t)new_pages;
    return 1;
}

static wasmine_val_kind value_kind_from_type(uint8_t type)
{
    return type == 0x7fu ? WASMINE_VAL_I32 :
        type == 0x7eu ? WASMINE_VAL_I64 :
        type == 0x7du ? WASMINE_VAL_F32 : WASMINE_VAL_F64;
}

static int function_types_equal(const wasmine_func_type *left,
                                const wasmine_func_type *right)
{
    if (left == NULL || right == NULL || left->param_count != right->param_count ||
        left->result_count != right->result_count) return 0;
    return (left->param_count == 0 ||
            memcmp(left->params, right->params, left->param_count) == 0) &&
        (left->result_count == 0 ||
         memcmp(left->results, right->results, left->result_count) == 0);
}

static wasmine_status prepare_locals(wasmine_vm *vm, const wasmine_val *args,
                                     size_t arg_count);

static const wasmine_func_type *function_type(const wasmine_module *module,
                                              uint32_t function_index,
                                              const wasmine_import **out_import)
{
    size_t i;
    if (out_import != NULL) *out_import = NULL;
    for (i = 0; i < module->import_count; ++i) {
        if (module->imports[i].kind == WASMINE_IMPORT_FUNCTION) {
            if (function_index == 0) {
                if (out_import != NULL) *out_import = &module->imports[i];
                return module->imports[i].type_index < module->type_count
                    ? &module->types[module->imports[i].type_index] : NULL;
            }
            --function_index;
        }
    }
    for (i = 0; i < module->func_count; ++i) {
        if (module->funcs[i].function_index == function_index +
            module->imported_func_count) {
            return module->funcs[i].type_index < module->type_count
                ? &module->types[module->funcs[i].type_index] : NULL;
        }
    }
    return NULL;
}

static wasmine_status invoke_host(wasmine_vm *vm, uint32_t function_index,
                                  const wasmine_func_type *type,
                                  const wasmine_import *import)
{
    wasmine_host_fn callback = NULL;
    void *user_data = NULL;
    wasmine_val *args;
    wasmine_val *results;
    size_t i;
    wasmine_status status;

    if (type == NULL || import == NULL || vm->stack_count < type->param_count) {
        return WASMINE_ERR_HOST_CALL;
    }
    for (i = 0; i < vm->host_binding_count; ++i) {
        if (strcmp(vm->host_bindings[i].module_name, import->module_name) == 0 &&
            strcmp(vm->host_bindings[i].field_name, import->field_name) == 0) {
            callback = vm->host_bindings[i].callback;
            user_data = vm->host_bindings[i].user_data;
            break;
        }
    }
    if (callback == NULL) {
        return WASMINE_ERR_NOT_FOUND;
    }
    if (type->param_count > SIZE_MAX / sizeof(*args) ||
        type->result_count > SIZE_MAX / sizeof(*results)) {
        return WASMINE_ERR_NOMEM;
    }
    args = (wasmine_val *)malloc((type->param_count == 0 ? 1 : type->param_count) *
                                 sizeof(*args));
    results = (wasmine_val *)calloc(type->result_count == 0 ? 1 : type->result_count,
                                    sizeof(*results));
    if (args == NULL || results == NULL) {
        free(args);
        free(results);
        return WASMINE_ERR_NOMEM;
    }
    memcpy(args, vm->stack + vm->stack_count - type->param_count,
           type->param_count * sizeof(*args));
    for (i = 0; i < type->param_count; ++i) {
        if (args[i].kind != value_kind_from_type(type->params[i])) {
            free(args);
            free(results);
            return WASMINE_ERR_TYPE_MISMATCH;
        }
    }
    status = callback(vm, user_data, args, type->param_count,
                      results, type->result_count);
    free(args);
    if (status != WASMINE_OK) {
        free(results);
        return WASMINE_ERR_HOST_CALL;
    }
    vm->stack_count -= type->param_count;
    for (i = 0; i < type->result_count; ++i) {
        if (results[i].kind != value_kind_from_type(type->results[i]) ||
            !push(vm, results[i])) {
            free(results);
            return WASMINE_ERR_HOST_CALL;
        }
    }
    free(results);
    (void)function_index;
    return WASMINE_OK;
}

static wasmine_status invoke_defined(wasmine_vm *vm, uint32_t function_index,
                                     const wasmine_func_type *type)
{
    wasmine_func_body *function = NULL;
    wasmine_frame saved;
    wasmine_val *args;
    size_t i;
    wasmine_status status;

    if (vm->call_frame_count >= vm->max_call_frames ||
        type == NULL || vm->stack_count < type->param_count) {
        return WASMINE_ERR_TRAP;
    }
    for (i = 0; i < vm->module->func_count; ++i) {
        if (vm->module->funcs[i].function_index == function_index) {
            function = &vm->module->funcs[i];
            break;
        }
    }
    if (function == NULL) return WASMINE_ERR_NOT_FOUND;
    if (type->param_count > SIZE_MAX / sizeof(*args)) {
        return WASMINE_ERR_NOMEM;
    }
    args = (wasmine_val *)malloc((type->param_count == 0 ? 1 : type->param_count) *
                                 sizeof(*args));
    if (args == NULL) return WASMINE_ERR_NOMEM;
    memcpy(args, vm->stack + vm->stack_count - type->param_count,
           type->param_count * sizeof(*args));
    for (i = 0; i < type->param_count; ++i) {
        if (args[i].kind != value_kind_from_type(type->params[i])) {
            free(args);
            return WASMINE_ERR_TYPE_MISMATCH;
        }
    }
    vm->stack_count -= type->param_count;
    if (vm->call_frame_count == vm->call_frame_capacity) {
        size_t capacity = vm->call_frame_capacity == 0 ? 8 : vm->call_frame_capacity * 2;
        if (capacity > SIZE_MAX / sizeof(*vm->call_frames)) {
            vm->stack_count += type->param_count;
            free(args);
            return WASMINE_ERR_NOMEM;
        }
        wasmine_frame *frames = (wasmine_frame *)realloc(
            vm->call_frames, capacity * sizeof(*frames));
        if (frames == NULL) {
            vm->stack_count += type->param_count;
            free(args);
            return WASMINE_ERR_NOMEM;
        }
        vm->call_frames = frames;
        vm->call_frame_capacity = capacity;
    }
    saved = vm->frame;
    vm->call_frames[vm->call_frame_count++] = saved;
    memset(&vm->frame, 0, sizeof(vm->frame));
    vm->frame.function = function;
    vm->frame.result_count = type->result_count;
    status = prepare_locals(vm, args, type->param_count);
    free(args);
    if (status != WASMINE_OK) {
        vm->frame = vm->call_frames[--vm->call_frame_count];
        return status;
    }
    return WASMINE_OK;
}

static int skip_leb(const uint8_t *body, size_t size, size_t *offset)
{
    while (*offset < size) {
        if ((body[(*offset)++] & 0x80u) == 0) return 1;
    }
    return 0;
}

static int find_label(const uint8_t *body, size_t size, size_t start,
                      size_t *else_offset, size_t *end_offset)
{
    size_t offset = start;
    size_t depth = 0;
    while (offset < size) {
        uint8_t opcode = body[offset++];
        if (opcode == 0x02 || opcode == 0x03 || opcode == 0x04) {
            if (offset >= size) return 0;
            ++offset;
            ++depth;
        } else if (opcode == 0x05 && depth == 0) {
            *else_offset = offset - 1;
        } else if (opcode == 0x0b) {
            if (depth == 0) {
                *end_offset = offset - 1;
                return 1;
            }
            --depth;
        } else if (opcode == 0x41 || opcode == 0x20 || opcode == 0x21 ||
                   opcode == 0x22 || opcode == 0x10 || opcode == 0x23 ||
                   opcode == 0x24 || opcode == 0x0c || opcode == 0x0d) {
            if (!skip_leb(body, size, &offset)) return 0;
        } else if ((opcode >= 0x28 && opcode <= 0x2f) ||
                   (opcode >= 0x36 && opcode <= 0x3b) ||
                   opcode == 0x3f || opcode == 0x40) {
            if (!skip_leb(body, size, &offset) ||
                (((opcode >= 0x28 && opcode <= 0x2f) ||
                  (opcode >= 0x36 && opcode <= 0x3b)) &&
                 !skip_leb(body, size, &offset))) return 0;
        } else if (opcode == 0x42) {
            if (!skip_leb(body, size, &offset)) return 0;
        } else if (opcode == 0x44) {
            if (offset + 8 > size) return 0;
            offset += 8;
        } else if (opcode == 0x43) {
            if (offset + 4 > size) return 0;
            offset += 4;
        }
    }
    return 0;
}

static int push_label(wasmine_vm *vm, wasmine_label_kind kind,
                      size_t start, size_t else_offset, size_t end,
                      size_t arity)
{
    wasmine_control_label *labels;
    size_t capacity;
    if (vm->frame.label_count == vm->frame.label_capacity) {
        capacity = vm->frame.label_capacity == 0 ? 8 : vm->frame.label_capacity * 2;
        if (capacity > SIZE_MAX / sizeof(*labels)) return 0;
        labels = (wasmine_control_label *)realloc(vm->frame.labels,
                                                   capacity * sizeof(*labels));
        if (labels == NULL) return 0;
        vm->frame.labels = labels;
        vm->frame.label_capacity = capacity;
    }
    vm->frame.labels[vm->frame.label_count++] = (wasmine_control_label){
        kind, start, else_offset, end, vm->stack_count, arity
    };
    return 1;
}

static int branch_to(wasmine_vm *vm, uint32_t depth)
{
    wasmine_control_label label;
    wasmine_val result;
    size_t index;
    if (depth >= vm->frame.label_count) return 0;
    index = vm->frame.label_count - 1 - depth;
    label = vm->frame.labels[index];
    if (label.arity != 0) {
        if (vm->stack_count < label.stack_height + label.arity) return 0;
        result = vm->stack[vm->stack_count - 1];
    }
    vm->stack_count = label.stack_height;
    if (label.arity != 0 && !push(vm, result)) return 0;
    if (label.kind == WASMINE_LABEL_LOOP) {
        vm->frame.label_count = index + 1;
        vm->frame.instruction_offset = label.start_offset;
    } else {
        vm->frame.label_count = index;
        vm->frame.instruction_offset = label.end_offset + 1;
    }
    return 1;
}

static int breakpoint_exists(const wasmine_vm *vm, wasmine_pc pc)
{
    size_t i;
    for (i = 0; i < vm->breakpoint_count; ++i) {
        if (vm->breakpoints[i].function_index == pc.function_index &&
            vm->breakpoints[i].body_offset == pc.body_offset) {
            return 1;
        }
    }
    return 0;
}

static void clear_frame(wasmine_vm *vm)
{
    size_t i;
    free(vm->frame.locals);
    free(vm->frame.labels);
    vm->frame.labels = NULL;
    vm->frame.label_count = 0;
    vm->frame.label_capacity = 0;
    vm->frame.locals = NULL;
    vm->frame.local_count = 0;
    vm->frame.function = NULL;
    vm->frame.instruction_offset = 0;
    vm->frame.stack_base = 0;
    vm->frame.result_count = 0;
    for (i = 0; i < vm->call_frame_count; ++i) {
        free(vm->call_frames[i].locals);
        free(vm->call_frames[i].labels);
    }
    free(vm->call_frames);
    vm->call_frames = NULL;
    vm->call_frame_count = 0;
    vm->call_frame_capacity = 0;
    vm->stack_count = 0;
    vm->active = 0;
}

wasmine_vm *wasmine_vm_create(void)
{
    wasmine_vm *vm = (wasmine_vm *)calloc(1, sizeof(*vm));
    if (vm != NULL) {
        vm->max_call_frames = 256;
        set_diag(vm, WASMINE_OK, WASMINE_STOP_NONE, "");
    }
    return vm;
}

void wasmine_vm_destroy(wasmine_vm *vm)
{
    size_t i;
    if (vm == NULL) {
        return;
    }
    clear_frame(vm);
    for (i = 0; i < vm->host_binding_count; ++i) {
        free(vm->host_bindings[i].module_name);
        free(vm->host_bindings[i].field_name);
    }
    free(vm->host_bindings);
    free(vm->breakpoints);
    free(vm->stack);
    free(vm->memory);
    free(vm->globals);
    free(vm->table);
    free(vm);
}

wasmine_status wasmine_vm_register_host_fn(wasmine_vm *vm,
                                           const char *module_name,
                                           const char *field_name,
                                           wasmine_host_fn callback,
                                           void *user_data)
{
    wasmine_host_binding *bindings;
    wasmine_host_binding *binding;
    size_t module_size;
    size_t field_size;

    if (vm == NULL || module_name == NULL || field_name == NULL ||
        callback == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    module_size = strlen(module_name);
    field_size = strlen(field_name);
    bindings = (wasmine_host_binding *)realloc(
        vm->host_bindings,
        (vm->host_binding_count + 1) * sizeof(*bindings));
    if (bindings == NULL) {
        return WASMINE_ERR_NOMEM;
    }
    vm->host_bindings = bindings;
    binding = &bindings[vm->host_binding_count];
    binding->module_name = (char *)malloc(module_size + 1);
    binding->field_name = (char *)malloc(field_size + 1);
    if (binding->module_name == NULL || binding->field_name == NULL) {
        free(binding->module_name);
        free(binding->field_name);
        return WASMINE_ERR_NOMEM;
    }
    memcpy(binding->module_name, module_name, module_size + 1);
    memcpy(binding->field_name, field_name, field_size + 1);
    binding->callback = callback;
    binding->user_data = user_data;
    vm->host_binding_count++;
    return WASMINE_OK;
}

wasmine_status wasmine_vm_instantiate(wasmine_vm *vm,
                                      const wasmine_module *module,
                                      wasmine_diagnostic *diag)
{
    if (vm == NULL || module == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    clear_frame(vm);
    free(vm->memory);
    vm->memory = NULL;
    vm->memory_size = 0;
    vm->memory_pages = 0;
    vm->module = module;
    vm->memory_max_pages = module->has_memory ? module->memory_max_pages : 0;
    free(vm->table);
    vm->table = NULL;
    vm->table_size = 0;
    if (module->has_table) {
        if ((uint64_t)module->table_min * sizeof(*vm->table) >
            (uint64_t)SIZE_MAX) {
            set_diag(vm, WASMINE_ERR_NOMEM, WASMINE_STOP_TRAP,
                     "Table storage size overflow");
            if (diag != NULL) *diag = vm->last_diagnostic;
            return WASMINE_ERR_NOMEM;
        }
        vm->table = (uint32_t *)malloc((module->table_min == 0 ? 1 :
                                        module->table_min) * sizeof(*vm->table));
        if (vm->table == NULL) {
            set_diag(vm, WASMINE_ERR_NOMEM, WASMINE_STOP_TRAP,
                     "Unable to allocate table");
            if (diag != NULL) *diag = vm->last_diagnostic;
            return WASMINE_ERR_NOMEM;
        }
        vm->table_size = module->table_min;
        for (size_t i = 0; i < vm->table_size; ++i) vm->table[i] = UINT32_MAX;
    }
    free(vm->globals);
    vm->globals = NULL;
    vm->global_count = 0;
    if (module->global_count != 0) {
        if (module->global_count > SIZE_MAX / sizeof(*vm->globals)) {
            set_diag(vm, WASMINE_ERR_NOMEM, WASMINE_STOP_TRAP,
                     "Global storage size overflow");
            if (diag != NULL) *diag = vm->last_diagnostic;
            return WASMINE_ERR_NOMEM;
        }
        vm->globals = (wasmine_val *)malloc(module->global_count * sizeof(*vm->globals));
        if (vm->globals == NULL) {
            set_diag(vm, WASMINE_ERR_NOMEM, WASMINE_STOP_TRAP,
                     "Unable to allocate globals");
            if (diag != NULL) *diag = vm->last_diagnostic;
            return WASMINE_ERR_NOMEM;
        }
        for (size_t i = 0; i < module->global_count; ++i) {
            vm->globals[i] = module->globals[i].value;
        }
        vm->global_count = module->global_count;
    }
    if (module->has_memory) {
        uint32_t previous;
        if (!grow_memory(vm, module->memory_min_pages, &previous)) {
            set_diag(vm, WASMINE_ERR_NOMEM, WASMINE_STOP_TRAP,
                     "Unable to allocate linear memory");
            if (diag != NULL) *diag = vm->last_diagnostic;
            return WASMINE_ERR_NOMEM;
        }
    }
    for (size_t i = 0; i < module->data_segment_count; ++i) {
        const wasmine_data_segment *segment = &module->data_segments[i];
        uint64_t end = (uint64_t)segment->offset + (uint64_t)segment->size;
        if (!segment->passive) {
            if (!module->has_memory || end > (uint64_t)vm->memory_size) {
                set_diag(vm, WASMINE_ERR_TRAP, WASMINE_STOP_TRAP,
                         "Data segment exceeds linear memory");
                if (diag != NULL) *diag = vm->last_diagnostic;
                return WASMINE_ERR_TRAP;
            }
            memcpy(vm->memory + segment->offset, segment->bytes, segment->size);
        }
    }
    for (size_t i = 0; i < module->element_count; ++i) {
        const wasmine_element_segment *segment = &module->elements[i];
        uint64_t end = (uint64_t)segment->offset + (uint64_t)segment->function_count;
        if (!segment->passive) {
            if (!module->has_table || end > (uint64_t)vm->table_size) {
                set_diag(vm, WASMINE_ERR_TRAP, WASMINE_STOP_TRAP,
                         "Element segment exceeds table");
                if (diag != NULL) *diag = vm->last_diagnostic;
                return WASMINE_ERR_TRAP;
            }
            for (size_t j = 0; j < segment->function_count; ++j) {
                vm->table[segment->offset + j] = segment->function_indices[j];
            }
        }
    }
    vm->stop_requested = 0;
    set_diag(vm, WASMINE_OK, WASMINE_STOP_NONE, "Instance created");
    if (diag != NULL) {
        *diag = vm->last_diagnostic;
    }
    return WASMINE_OK;
}

static wasmine_status prepare_locals(wasmine_vm *vm, const wasmine_val *args,
                                     size_t arg_count)
{
    wasmine_func_body *function = vm->frame.function;
    size_t offset = 0;
    uint32_t declaration_count;
    size_t local_count;
    size_t i;

    if (function->body_size == 0 || !wasmine_read_u32_leb(
            function->body, function->body_size, &offset, &declaration_count)) {
        return WASMINE_ERR_DECODE;
    }
    local_count = arg_count;
    for (i = 0; i < declaration_count; ++i) {
        uint32_t count;
        if (!wasmine_read_u32_leb(function->body, function->body_size,
                                  &offset, &count) ||
            offset >= function->body_size) {
            return WASMINE_ERR_DECODE;
        }
        if ((size_t)count > SIZE_MAX - local_count) {
            return WASMINE_ERR_DECODE;
        }
        local_count += (size_t)count;
        ++offset;
    }
    vm->frame.locals = (wasmine_val *)calloc(local_count == 0 ? 1 : local_count,
                                             sizeof(*vm->frame.locals));
    if (vm->frame.locals == NULL) {
        return WASMINE_ERR_NOMEM;
    }
    vm->frame.local_count = local_count;
    vm->frame.stack_base = vm->stack_count;
    for (i = 0; i < arg_count; ++i) {
        vm->frame.locals[i] = args[i];
    }
    vm->frame.instruction_offset = offset;
    return WASMINE_OK;
}

wasmine_status wasmine_vm_prepare_call(wasmine_vm *vm, const char *export_name,
                                       const wasmine_val *args, size_t arg_count,
                                       wasmine_diagnostic *diag)
{
    size_t i;
    uint32_t function_index = UINT32_MAX;
    wasmine_func_body *function = NULL;
    wasmine_func_type *type;
    wasmine_status status;

    if (vm == NULL || vm->module == NULL || export_name == NULL ||
        (args == NULL && arg_count != 0)) {
        return WASMINE_ERR_INVALID_ARG;
    }
    for (i = 0; i < vm->module->export_count; ++i) {
        if (strcmp(vm->module->exports[i].name, export_name) == 0) {
            if (vm->module->exports[i].kind != 0) {
                return WASMINE_ERR_UNSUPPORTED;
            }
            function_index = vm->module->exports[i].index;
            break;
        }
    }
    if (function_index == UINT32_MAX || function_index < vm->module->imported_func_count) {
        return WASMINE_ERR_NOT_FOUND;
    }
    for (i = 0; i < vm->module->func_count; ++i) {
        if (vm->module->funcs[i].function_index == function_index) {
            function = &vm->module->funcs[i];
            break;
        }
    }
    if (function == NULL || function->type_index >= vm->module->type_count) {
        return WASMINE_ERR_NOT_FOUND;
    }
    type = &vm->module->types[function->type_index];
    if (arg_count != type->param_count) {
        return WASMINE_ERR_TYPE_MISMATCH;
    }
    for (i = 0; i < arg_count; ++i) {
        uint8_t expected = type->params[i];
        wasmine_val_kind kind = expected == 0x7fu ? WASMINE_VAL_I32 :
            expected == 0x7eu ? WASMINE_VAL_I64 :
            expected == 0x7du ? WASMINE_VAL_F32 : WASMINE_VAL_F64;
        if (args[i].kind != kind) {
            return WASMINE_ERR_TYPE_MISMATCH;
        }
    }
    clear_frame(vm);
    vm->frame.function = function;
    vm->frame.result_count = type->result_count;
    status = prepare_locals(vm, args, arg_count);
    if (status != WASMINE_OK) {
        clear_frame(vm);
        return status;
    }
    vm->active = 1;
    vm->stop_requested = 0;
    set_diag(vm, WASMINE_OK, WASMINE_STOP_NONE, "Call prepared");
    if (diag != NULL) {
        *diag = vm->last_diagnostic;
    }
    return WASMINE_OK;
}

static wasmine_status execute_one(wasmine_vm *vm, wasmine_stop_reason *reason)
{
    const uint8_t *body = vm->frame.function->body;
    wasmine_func_body *executing_function = vm->frame.function;
    size_t size = vm->frame.function->body_size;
    size_t offset = vm->frame.instruction_offset;
    uint8_t opcode;
    wasmine_val value;

    *reason = WASMINE_STOP_STEP;
    if (offset >= size) {
        return WASMINE_ERR_DECODE;
    }
    opcode = body[offset++];
    if (opcode == 0x02 || opcode == 0x03 || opcode == 0x04) {
        uint8_t block_type;
        size_t else_offset = SIZE_MAX;
        size_t end_offset;
        wasmine_label_kind kind = opcode == 0x02 ? WASMINE_LABEL_BLOCK :
            opcode == 0x03 ? WASMINE_LABEL_LOOP : WASMINE_LABEL_IF;
        size_t arity;
        if (offset >= size) {
            return WASMINE_ERR_UNSUPPORTED;
        }
        block_type = body[offset++];
        if (block_type != 0x40u && block_type != 0x7fu &&
            block_type != 0x7eu && block_type != 0x7du && block_type != 0x7cu) {
            return WASMINE_ERR_UNSUPPORTED;
        }
        arity = block_type == 0x40u ? 0 : 1;
        if (!find_label(body, size, offset, &else_offset, &end_offset) ||
            !push_label(vm, kind, offset, else_offset, end_offset, arity)) {
            return WASMINE_ERR_DECODE;
        }
        if (opcode == 0x04) {
            int32_t condition;
            if (!pop_i32(vm, &condition)) return WASMINE_ERR_TRAP;
            if (condition == 0) {
                vm->frame.instruction_offset = else_offset != SIZE_MAX
                    ? else_offset + 1 : end_offset + 1;
            } else {
                vm->frame.instruction_offset = offset;
            }
        } else {
            vm->frame.instruction_offset = offset;
        }
        return WASMINE_OK;
    } else if (opcode == 0x05) {
        if (vm->frame.label_count == 0 ||
            vm->frame.labels[vm->frame.label_count - 1].kind != WASMINE_LABEL_IF) {
            return WASMINE_ERR_TRAP;
        }
        vm->frame.instruction_offset =
            vm->frame.labels[vm->frame.label_count - 1].end_offset + 1;
        --vm->frame.label_count;
        return WASMINE_OK;
    } else if (opcode == 0x0c || opcode == 0x0d) {
        uint32_t depth;
        int32_t condition = 1;
        if (!wasmine_read_u32_leb(body, size, &offset, &depth) ||
            (opcode == 0x0d && !pop_i32(vm, &condition))) {
            return WASMINE_ERR_TRAP;
        }
        if (condition != 0 && !branch_to(vm, depth)) return WASMINE_ERR_TRAP;
        if (condition != 0) return WASMINE_OK;
        vm->frame.instruction_offset = offset;
        return WASMINE_OK;
    } else if (opcode == 0x0e) {
        return WASMINE_ERR_UNSUPPORTED;
    } else if (opcode == 0x41) {
        int32_t immediate;
        if (!wasmine_read_s32_leb(body, size, &offset, &immediate)) {
            return WASMINE_ERR_DECODE;
        }
        value.kind = WASMINE_VAL_I32;
        value.as.i32 = immediate;
        if (!push(vm, value)) {
            return WASMINE_ERR_NOMEM;
        }
    } else if (opcode == 0x42) {
        int64_t immediate;
        if (!wasmine_read_s64_leb(body, size, &offset, &immediate))
            return WASMINE_ERR_DECODE;
        value.kind = WASMINE_VAL_I64;
        value.as.i64 = immediate;
        if (!push(vm, value)) return WASMINE_ERR_NOMEM;
    } else if (opcode == 0x43 || opcode == 0x44) {
        uint64_t bits = 0;
        size_t width = opcode == 0x43 ? 4 : 8;
        if (offset > size || width > size - offset) return WASMINE_ERR_DECODE;
        if (width == 4) bits = wasmine_read_u32_le(body + offset);
        else bits = wasmine_read_u64_le(body + offset);
        offset += width;
        if (opcode == 0x43) {
            value.kind = WASMINE_VAL_F32;
            memcpy(&value.as.f32, &bits, sizeof(value.as.f32));
        } else {
            value.kind = WASMINE_VAL_F64;
            memcpy(&value.as.f64, &bits, sizeof(value.as.f64));
        }
        if (!push(vm, value)) return WASMINE_ERR_NOMEM;
    } else if (opcode == 0x20) {
        uint32_t index;
        if (offset >= size || !wasmine_read_u32_leb(body, size, &offset,
                                                    &index)) {
            return WASMINE_ERR_TRAP;
        }
        if (index >= vm->frame.local_count ||
            !push(vm, vm->frame.locals[index])) {
            return WASMINE_ERR_TRAP;
        }
    } else if (opcode == 0x21 || opcode == 0x22) {
        uint32_t index;
        wasmine_val local_value;
        if (!wasmine_read_u32_leb(body, size, &offset, &index) ||
            index >= vm->frame.local_count || vm->stack_count == vm->frame.stack_base) {
            return WASMINE_ERR_TRAP;
        }
        local_value = vm->stack[--vm->stack_count];
        vm->frame.locals[index] = local_value;
        if (opcode == 0x22 && !push(vm, local_value)) return WASMINE_ERR_NOMEM;
    } else if (opcode == 0x6a) {
        int32_t left;
        int32_t right;
        if (!pop_i32(vm, &right) || !pop_i32(vm, &left)) {
            return WASMINE_ERR_TRAP;
        }
        value.kind = WASMINE_VAL_I32;
        value.as.i32 = (int32_t)((uint32_t)left + (uint32_t)right);
        if (!push(vm, value)) {
            return WASMINE_ERR_NOMEM;
        }
    } else if (opcode == 0x6b || opcode == 0x6c) {
        int32_t left;
        int32_t right;
        if (!pop_i32(vm, &right) || !pop_i32(vm, &left)) return WASMINE_ERR_TRAP;
        value.kind = WASMINE_VAL_I32;
        value.as.i32 = opcode == 0x6b
            ? (int32_t)((uint32_t)left - (uint32_t)right)
            : (int32_t)((uint32_t)left * (uint32_t)right);
        if (!push(vm, value)) return WASMINE_ERR_NOMEM;
    } else if (opcode >= 0x45 && opcode <= 0x4f) {
        int32_t left = 0;
        int32_t right = 0;
        uint32_t result;
        if (opcode == 0x45) {
            if (!pop_i32(vm, &left)) return WASMINE_ERR_TRAP;
            result = left == 0;
        } else if (!pop_i32(vm, &right) || !pop_i32(vm, &left)) {
            return WASMINE_ERR_TRAP;
        } else {
            switch (opcode) {
            case 0x46: result = left == right; break;
            case 0x47: result = left != right; break;
            case 0x48: result = left < right; break;
            case 0x49: result = (uint32_t)left < (uint32_t)right; break;
            case 0x4a: result = left > right; break;
            case 0x4b: result = (uint32_t)left > (uint32_t)right; break;
            case 0x4c: result = left <= right; break;
            case 0x4d: result = (uint32_t)left <= (uint32_t)right; break;
            case 0x4e: result = left >= right; break;
            default: result = (uint32_t)left >= (uint32_t)right; break;
            }
        }
        value.kind = WASMINE_VAL_I32;
        value.as.i32 = (int32_t)result;
        if (!push(vm, value)) return WASMINE_ERR_NOMEM;
    } else if (opcode >= 0x6d && opcode <= 0x76) {
        int32_t left;
        int32_t right;
        uint32_t result;
        if (!pop_i32(vm, &right) || !pop_i32(vm, &left)) return WASMINE_ERR_TRAP;
        if ((opcode == 0x6d || opcode == 0x6e || opcode == 0x6f ||
             opcode == 0x70) && right == 0)
            return WASMINE_ERR_TRAP;
        switch (opcode) {
        case 0x6d:
            if (left == INT32_MIN && right == -1) return WASMINE_ERR_TRAP;
            result = (uint32_t)(left / right); break;
        case 0x6e: result = (uint32_t)left / (uint32_t)right; break;
        case 0x6f: result = (uint32_t)(left % right); break;
        case 0x70: result = (uint32_t)left % (uint32_t)right; break;
        case 0x71: result = (uint32_t)left & (uint32_t)right; break;
        case 0x72: result = (uint32_t)left | (uint32_t)right; break;
        case 0x73: result = (uint32_t)left ^ (uint32_t)right; break;
        case 0x74: result = (uint32_t)left << ((uint32_t)right & 31u); break;
        case 0x75: result = (uint32_t)left >> ((uint32_t)right & 31u); break;
        default: result = (uint32_t)left >> ((uint32_t)right & 31u); break;
        }
        if (opcode == 0x75)
            result = (uint32_t)((int32_t)left >> ((uint32_t)right & 31u));
        value.kind = WASMINE_VAL_I32;
        value.as.i32 = (int32_t)result;
        if (!push(vm, value)) return WASMINE_ERR_NOMEM;
    } else if (opcode == 0x1b) {
        int32_t condition;
        wasmine_val false_value;
        wasmine_val true_value;
        if (!pop_i32(vm, &condition) || !pop_value(vm, &true_value) ||
            !pop_value(vm, &false_value) ||
            true_value.kind != false_value.kind)
            return WASMINE_ERR_TRAP;
        if (!push(vm, condition != 0 ? true_value : false_value))
            return WASMINE_ERR_NOMEM;
    } else if (opcode == 0x1a) {
        if (vm->stack_count <= vm->frame.stack_base) return WASMINE_ERR_TRAP;
        --vm->stack_count;
    } else if (opcode >= 0x28 && opcode <= 0x2f) {
        uint32_t align;
        uint32_t memory_offset;
        int32_t address;
        size_t effective;
        size_t width = opcode == 0x2c || opcode == 0x2d ? 1 :
            opcode == 0x2e || opcode == 0x2f ? 2 :
            opcode == 0x28 ? 4 : opcode == 0x29 ? 8 :
            opcode == 0x2a ? 4 : 8;
        if (!wasmine_read_u32_leb(body, size, &offset, &align) ||
            !wasmine_read_u32_leb(body, size, &offset, &memory_offset) ||
            !pop_i32(vm, &address) ||
            !memory_range(vm, (uint32_t)address, memory_offset, width, &effective)) {
            return WASMINE_ERR_TRAP;
        }
        if (opcode == 0x28 || opcode == 0x2c || opcode == 0x2d ||
            opcode == 0x2e || opcode == 0x2f) {
            uint32_t bits = 0;
            bits = vm->memory[effective];
            if (width > 1) bits |= (uint32_t)vm->memory[effective + 1] << 8;
            if (width > 2) bits |= (uint32_t)vm->memory[effective + 2] << 16;
            if (width > 3) bits |= (uint32_t)vm->memory[effective + 3] << 24;
            value.kind = WASMINE_VAL_I32;
            if (opcode == 0x2c && (bits & 0x80u) != 0)
                bits |= UINT32_C(0xffffff00);
            if (opcode == 0x2e && (bits & 0x8000u) != 0)
                bits |= UINT32_C(0xffff0000);
            value.as.i32 = (int32_t)bits;
        } else if (opcode == 0x29) {
            value.kind = WASMINE_VAL_I64;
            value.as.i64 = (int64_t)wasmine_read_u64_le(vm->memory + effective);
        } else if (opcode == 0x2a) {
            uint32_t bits = wasmine_read_u32_le(vm->memory + effective);
            value.kind = WASMINE_VAL_F32;
            memcpy(&value.as.f32, &bits, sizeof(value.as.f32));
        } else {
            uint64_t bits = wasmine_read_u64_le(vm->memory + effective);
            value.kind = WASMINE_VAL_F64;
            memcpy(&value.as.f64, &bits, sizeof(value.as.f64));
        }
        if (!push(vm, value)) return WASMINE_ERR_NOMEM;
        (void)align;
    } else if (opcode >= 0x36 && opcode <= 0x3b) {
        uint32_t align;
        uint32_t memory_offset;
        int32_t address;
        wasmine_val stored;
        size_t effective;
        size_t width = opcode == 0x3a ? 1 : opcode == 0x3b ? 2 :
            opcode == 0x36 ? 4 : opcode == 0x37 ? 8 :
            opcode == 0x38 ? 4 : 8;
        if (!wasmine_read_u32_leb(body, size, &offset, &align) ||
            !wasmine_read_u32_leb(body, size, &offset, &memory_offset) ||
            !pop_value(vm, &stored) || !pop_i32(vm, &address) ||
            !memory_range(vm, (uint32_t)address, memory_offset, width, &effective)) {
            return WASMINE_ERR_TRAP;
        }
        if (opcode == 0x36 || opcode == 0x3a || opcode == 0x3b) {
            uint32_t bits = (uint32_t)stored.as.i32;
            for (size_t i = 0; i < width; ++i)
                vm->memory[effective + i] = (uint8_t)(bits >> (i * 8));
        } else if (opcode == 0x37) {
            wasmine_write_u64_le(vm->memory + effective,
                                 (uint64_t)stored.as.i64);
        } else if (opcode == 0x38) {
            uint32_t bits;
            memcpy(&bits, &stored.as.f32, sizeof(bits));
            wasmine_write_u32_le(vm->memory + effective, bits);
        } else {
            uint64_t bits;
            memcpy(&bits, &stored.as.f64, sizeof(bits));
            wasmine_write_u64_le(vm->memory + effective, bits);
        }
        (void)align;
    } else if (opcode == 0x3f || opcode == 0x40) {
        uint8_t memory_index;
        wasmine_val memory_result;
        uint32_t previous;
        if (offset >= size) {
            return WASMINE_ERR_TRAP;
        }
        memory_index = body[offset++];
        if (memory_index != 0 || !vm->module->has_memory) {
            return WASMINE_ERR_TRAP;
        }
        memory_result.kind = WASMINE_VAL_I32;
        if (opcode == 0x3f) {
            memory_result.as.i32 = (int32_t)vm->memory_pages;
        } else {
            int32_t requested;
            if (!pop_i32(vm, &requested) || requested < 0 ||
                !grow_memory(vm, (uint32_t)requested, &previous)) {
                memory_result.as.i32 = -1;
            } else {
                memory_result.as.i32 = (int32_t)previous;
            }
        }
        if (!push(vm, memory_result)) return WASMINE_ERR_NOMEM;
    } else if (opcode == 0x23) {
        uint32_t index;
        if (!wasmine_read_u32_leb(body, size, &offset, &index) ||
            index >= vm->global_count || !push(vm, vm->globals[index])) {
            return WASMINE_ERR_TRAP;
        }
    } else if (opcode == 0x24) {
        uint32_t index;
        int32_t global_value;
        if (!wasmine_read_u32_leb(body, size, &offset, &index) ||
            index >= vm->global_count || index >= vm->module->global_count ||
            !vm->module->globals[index].mutable_value ||
            !pop_i32(vm, &global_value)) {
            return WASMINE_ERR_TRAP;
        }
        vm->globals[index].kind = WASMINE_VAL_I32;
        vm->globals[index].as.i32 = global_value;
    } else if (opcode == 0x11) {
        uint32_t type_index;
        uint8_t table_index;
        int32_t signed_element_index;
        uint32_t element_index;
        uint32_t function_index;
        const wasmine_import *import = NULL;
        const wasmine_func_type *type;
        const wasmine_func_type *actual_type;
        if (!wasmine_read_u32_leb(body, size, &offset, &type_index) ||
            offset >= size || (table_index = body[offset++]) != 0 ||
            !pop_i32(vm, &signed_element_index) || vm->table == NULL) {
            set_diag(vm, WASMINE_ERR_TRAP, WASMINE_STOP_TRAP,
                     "Invalid call_indirect table access");
            return WASMINE_ERR_TRAP;
        }
        element_index = (uint32_t)signed_element_index;
        if (element_index >= vm->table_size) {
            set_diag(vm, WASMINE_ERR_TRAP, WASMINE_STOP_TRAP,
                     "Invalid call_indirect table access");
            return WASMINE_ERR_TRAP;
        }
        function_index = vm->table[element_index];
        if (function_index == UINT32_MAX || type_index >= vm->module->type_count) {
            set_diag(vm, WASMINE_ERR_TRAP, WASMINE_STOP_TRAP,
                     "Null call_indirect table entry");
            return WASMINE_ERR_TRAP;
        }
        type = &vm->module->types[type_index];
        actual_type = function_type(vm->module, function_index, &import);
        if (!function_types_equal(actual_type, type)) {
            set_diag(vm, WASMINE_ERR_TRAP, WASMINE_STOP_TRAP,
                     "call_indirect type mismatch");
            return WASMINE_ERR_TRAP;
        }
        vm->frame.instruction_offset = offset;
        if (import != NULL) {
            return invoke_host(vm, function_index, type, import);
        }
        return invoke_defined(vm, function_index, type);
    } else if (opcode == 0x10) {
        uint32_t function_index;
        const wasmine_import *import = NULL;
        const wasmine_func_type *type;
        if (!wasmine_read_u32_leb(body, size, &offset, &function_index)) {
            return WASMINE_ERR_DECODE;
        }
        vm->frame.instruction_offset = offset;
        type = function_type(vm->module, function_index, &import);
        if (type == NULL) return WASMINE_ERR_TRAP;
        if (import != NULL) {
            wasmine_status call_status = invoke_host(vm, function_index, type, import);
            if (call_status != WASMINE_OK) return call_status;
        } else {
            wasmine_status call_status = invoke_defined(vm, function_index, type);
            if (call_status != WASMINE_OK) return call_status;
        }
        return WASMINE_OK;
    } else if (opcode == 0x0f || opcode == 0x0b) {
        vm->frame.instruction_offset = offset;
        if (opcode == 0x0b && vm->frame.label_count != 0) {
            --vm->frame.label_count;
            return WASMINE_OK;
        }
        if (vm->call_frame_count != 0) {
            wasmine_frame previous;
            if (vm->stack_count < vm->frame.stack_base + vm->frame.result_count) {
                return WASMINE_ERR_TRAP;
            }
            free(vm->frame.locals);
            free(vm->frame.labels);
            previous = vm->call_frames[--vm->call_frame_count];
            vm->frame = previous;
            return WASMINE_OK;
        }
        *reason = WASMINE_STOP_EXITED;
        return WASMINE_OK;
    } else {
        (void)snprintf(vm->last_diagnostic.message,
                       sizeof(vm->last_diagnostic.message),
                       "Unsupported opcode 0x%02x", opcode);
        vm->last_diagnostic.status = WASMINE_ERR_UNSUPPORTED;
        return WASMINE_ERR_UNSUPPORTED;
    }
    if (vm->frame.function == executing_function) {
        vm->frame.instruction_offset = offset;
    }
    return WASMINE_OK;
}

wasmine_status wasmine_vm_step(wasmine_vm *vm, wasmine_diagnostic *diag)
{
    wasmine_stop_reason reason;
    wasmine_status status;

    if (vm == NULL || !vm->active || vm->frame.function == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    if (vm->stop_requested) {
        set_diag(vm, WASMINE_ERR_INTERRUPTED, WASMINE_STOP_INTERRUPT,
                 "Execution interrupted");
        if (diag != NULL) *diag = vm->last_diagnostic;
        return WASMINE_ERR_INTERRUPTED;
    }
    if (breakpoint_exists(vm, (wasmine_pc){
            vm->frame.function->function_index,
            (uint32_t)vm->frame.instruction_offset })) {
        set_diag(vm, WASMINE_OK, WASMINE_STOP_BREAKPOINT,
                 "Breakpoint reached");
        if (diag != NULL) *diag = vm->last_diagnostic;
        return WASMINE_OK;
    }
    status = execute_one(vm, &reason);
    if (status != WASMINE_OK) {
        wasmine_stop_reason error_reason = status == WASMINE_ERR_HOST_CALL ||
            status == WASMINE_ERR_NOT_FOUND ? WASMINE_STOP_HOST_ERROR
                                            : WASMINE_STOP_TRAP;
        if (status == WASMINE_ERR_UNSUPPORTED &&
            vm->last_diagnostic.status == WASMINE_ERR_UNSUPPORTED) {
            vm->last_diagnostic.stop_reason = error_reason;
        } else {
            set_diag(vm, status, error_reason, "Interpreter stopped on an error");
        }
        if (diag != NULL) *diag = vm->last_diagnostic;
        return status;
    }
    if (reason == WASMINE_STOP_EXITED) {
        vm->active = 0;
    }
    set_diag(vm, WASMINE_OK, reason, reason == WASMINE_STOP_EXITED
             ? "Function returned" : "Instruction stepped");
    if (diag != NULL) *diag = vm->last_diagnostic;
    return WASMINE_OK;
}

wasmine_status wasmine_vm_run(wasmine_vm *vm, wasmine_val *results,
                              size_t result_count, wasmine_diagnostic *diag)
{
    wasmine_status status;
    while (vm != NULL && vm->active) {
        status = wasmine_vm_step(vm, NULL);
        if (status != WASMINE_OK || vm->last_diagnostic.stop_reason != WASMINE_STOP_STEP) {
            break;
        }
    }
    if (vm == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    if (vm->last_diagnostic.stop_reason == WASMINE_STOP_EXITED &&
        result_count > vm->stack_count) {
        set_diag(vm, WASMINE_ERR_TYPE_MISMATCH, WASMINE_STOP_TRAP,
                 "Insufficient values for function results");
        if (diag != NULL) *diag = vm->last_diagnostic;
        return WASMINE_ERR_TYPE_MISMATCH;
    }
    if (vm->last_diagnostic.stop_reason == WASMINE_STOP_EXITED &&
        results != NULL && result_count != 0) {
        memcpy(results, vm->stack + vm->stack_count - result_count,
               result_count * sizeof(*results));
    }
    if (diag != NULL) *diag = vm->last_diagnostic;
    return vm->last_diagnostic.status;
}

void wasmine_vm_request_stop(wasmine_vm *vm)
{
    if (vm != NULL) {
        vm->stop_requested = 1;
    }
}

wasmine_status wasmine_vm_get_pc(const wasmine_vm *vm, wasmine_pc *out_pc)
{
    if (vm == NULL || out_pc == NULL || vm->frame.function == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    out_pc->function_index = vm->frame.function->function_index;
    out_pc->body_offset = vm->frame.instruction_offset <= UINT32_MAX
        ? (uint32_t)vm->frame.instruction_offset : 0;
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_pc_address(const wasmine_vm *vm,
                                         uint32_t *out_address)
{
    wasmine_pc pc;
    wasmine_func_offsets offsets;
    if (out_address == NULL || wasmine_vm_get_pc(vm, &pc) != WASMINE_OK ||
        wasmine_vm_get_func_offsets(vm, pc.function_index, &offsets) != WASMINE_OK) {
        return WASMINE_ERR_NOT_FOUND;
    }
    if ((uint64_t)offsets.code_section_offset + pc.body_offset > UINT32_MAX) {
        return WASMINE_ERR_NOT_FOUND;
    }
    *out_address = offsets.code_section_offset + pc.body_offset;
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_func_offsets(const wasmine_vm *vm,
                                           uint32_t function_index,
                                           wasmine_func_offsets *out_offsets)
{
    size_t i;
    if (vm == NULL || vm->module == NULL || out_offsets == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    for (i = 0; i < vm->module->func_count; ++i) {
        const wasmine_func_body *function = &vm->module->funcs[i];
        if (function->function_index == function_index) {
            out_offsets->function_index = function->function_index;
            out_offsets->code_section_offset = function->code_section_offset;
            out_offsets->file_offset = function->file_offset;
            out_offsets->body_size = function->body_size;
            return WASMINE_OK;
        }
    }
    return WASMINE_ERR_NOT_FOUND;
}

wasmine_status wasmine_vm_resolve_code_address(const wasmine_vm *vm,
                                               uint32_t code_address,
                                               wasmine_pc *out_pc)
{
    size_t i;
    if (vm == NULL || vm->module == NULL || out_pc == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    for (i = 0; i < vm->module->func_count; ++i) {
        const wasmine_func_body *function = &vm->module->funcs[i];
        uint64_t start = function->code_section_offset;
        uint64_t end = start + function->body_size;
        if ((uint64_t)code_address >= start && (uint64_t)code_address < end) {
            out_pc->function_index = function->function_index;
            out_pc->body_offset = code_address - function->code_section_offset;
            return WASMINE_OK;
        }
    }
    return WASMINE_ERR_NOT_FOUND;
}

wasmine_status wasmine_vm_add_breakpoint(wasmine_vm *vm, wasmine_pc pc)
{
    wasmine_pc *breakpoints;
    if (vm == NULL) return WASMINE_ERR_INVALID_ARG;
    if (breakpoint_exists(vm, pc)) return WASMINE_OK;
    breakpoints = (wasmine_pc *)realloc(vm->breakpoints,
        (vm->breakpoint_count + 1) * sizeof(*breakpoints));
    if (breakpoints == NULL) return WASMINE_ERR_NOMEM;
    vm->breakpoints = breakpoints;
    vm->breakpoints[vm->breakpoint_count++] = pc;
    return WASMINE_OK;
}

static const wasmine_frame *frame_at(const wasmine_vm *vm, size_t frame_index)
{
    if (frame_index == 0) return &vm->frame;
    if (frame_index - 1 >= vm->call_frame_count) return NULL;
    return &vm->call_frames[vm->call_frame_count - frame_index];
}

wasmine_status wasmine_vm_get_call_stack(const wasmine_vm *vm,
                                         wasmine_frame_info *out_frames,
                                         size_t frame_capacity,
                                         size_t *out_frame_count)
{
    size_t count;
    size_t index;
    if (vm == NULL || out_frame_count == NULL) return WASMINE_ERR_INVALID_ARG;
    count = vm->call_frame_count +
        (vm->frame.function == NULL ? 0u : 1u);
    *out_frame_count = count;
    if (out_frames == NULL) return WASMINE_OK;
    if (frame_capacity < count) return WASMINE_ERR_INVALID_ARG;
    for (index = 0; index < count; ++index) {
        const wasmine_frame *frame = frame_at(vm, index);
        if (frame == NULL || frame->function == NULL) return WASMINE_ERR_TRAP;
        out_frames[index].function_index = frame->function->function_index;
        out_frames[index].pc.function_index = frame->function->function_index;
        out_frames[index].pc.body_offset = frame->instruction_offset <= UINT32_MAX
            ? (uint32_t)frame->instruction_offset : 0;
        out_frames[index].local_count = frame->local_count;
    }
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_frame_locals(const wasmine_vm *vm,
                                           size_t frame_index,
                                           wasmine_val *out_values,
                                           size_t value_capacity,
                                           size_t *out_value_count)
{
    const wasmine_frame *frame;
    if (vm == NULL || out_value_count == NULL) return WASMINE_ERR_INVALID_ARG;
    frame = frame_at(vm, frame_index);
    if (frame == NULL) return WASMINE_ERR_NOT_FOUND;
    *out_value_count = frame->local_count;
    if (out_values == NULL) return WASMINE_OK;
    if (value_capacity < frame->local_count) return WASMINE_ERR_INVALID_ARG;
    if (frame->local_count != 0)
        memcpy(out_values, frame->locals,
               frame->local_count * sizeof(*out_values));
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_function_name(const wasmine_vm *vm,
                                            uint32_t function_index,
                                            char *out_name,
                                            size_t name_capacity)
{
    const char *name;
    size_t length;
    if (vm == NULL || vm->module == NULL || out_name == NULL ||
        name_capacity == 0)
        return WASMINE_ERR_INVALID_ARG;
    if (function_index >= vm->module->function_name_count ||
        vm->module->function_names[function_index] == NULL)
        return WASMINE_ERR_NOT_FOUND;
    name = vm->module->function_names[function_index];
    length = strlen(name);
    if (length >= name_capacity) length = name_capacity - 1;
    memcpy(out_name, name, length);
    out_name[length] = '\0';
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_local_name(const wasmine_vm *vm,
                                         size_t frame_index,
                                         size_t local_index,
                                         char *out_name,
                                         size_t name_capacity)
{
    const wasmine_frame *frame;
    size_t length;
    if (vm == NULL || out_name == NULL || name_capacity == 0)
        return WASMINE_ERR_INVALID_ARG;
    frame = frame_at(vm, frame_index);
    if (frame == NULL || frame->function == NULL ||
        local_index >= frame->function->local_name_count ||
        frame->function->local_names[local_index] == NULL)
        return WASMINE_ERR_NOT_FOUND;
    length = strlen(frame->function->local_names[local_index]);
    if (length >= name_capacity) length = name_capacity - 1;
    memcpy(out_name, frame->function->local_names[local_index], length);
    out_name[length] = '\0';
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_local_type_name(const wasmine_vm *vm,
                                              size_t frame_index,
                                              size_t local_index,
                                              char *out_name,
                                              size_t name_capacity)
{
    const wasmine_frame *frame;
    size_t length;
    if (vm == NULL || out_name == NULL || name_capacity == 0)
        return WASMINE_ERR_INVALID_ARG;
    frame = frame_at(vm, frame_index);
    if (frame == NULL || frame->function == NULL ||
        frame->function->local_types == NULL ||
        local_index >= frame->function->local_name_count ||
        frame->function->local_types[local_index] == NULL)
        return WASMINE_ERR_NOT_FOUND;
    length = strlen(frame->function->local_types[local_index]);
    if (length >= name_capacity) length = name_capacity - 1;
    memcpy(out_name, frame->function->local_types[local_index], length);
    out_name[length] = '\0';
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_local_location(const wasmine_vm *vm,
                                             size_t frame_index,
                                             size_t local_index,
                                             wasmine_local_location *out_location)
{
    const wasmine_frame *frame;
    if (vm == NULL || out_location == NULL) return WASMINE_ERR_INVALID_ARG;
    frame = frame_at(vm, frame_index);
    if (frame == NULL || frame->function == NULL ||
        frame->function->local_locations == NULL ||
        local_index >= frame->function->local_name_count)
        return WASMINE_ERR_NOT_FOUND;
    *out_location = frame->function->local_locations[local_index];
    return out_location->kind == WASMINE_LOCAL_LOCATION_NONE
        ? WASMINE_ERR_NOT_FOUND : WASMINE_OK;
}

wasmine_status wasmine_vm_get_local_type_ref(const wasmine_vm *vm,
                                             size_t frame_index,
                                             size_t local_index,
                                             uint32_t *out_type_ref)
{
    const wasmine_frame *frame;
    if (vm == NULL || out_type_ref == NULL) return WASMINE_ERR_INVALID_ARG;
    frame = frame_at(vm, frame_index);
    if (frame == NULL || frame->function == NULL ||
        frame->function->local_type_refs == NULL ||
        local_index >= frame->function->local_name_count)
        return WASMINE_ERR_NOT_FOUND;
    *out_type_ref = frame->function->local_type_refs[local_index];
    return *out_type_ref == UINT32_MAX ? WASMINE_ERR_NOT_FOUND : WASMINE_OK;
}

wasmine_status wasmine_vm_get_debug_local_count(const wasmine_vm *vm,
                                                size_t frame_index,
                                                size_t *out_count)
{
    const wasmine_frame *frame;
    if (vm == NULL || out_count == NULL) return WASMINE_ERR_INVALID_ARG;
    frame = frame_at(vm, frame_index);
    if (frame == NULL || frame->function == NULL) return WASMINE_ERR_NOT_FOUND;
    *out_count = frame->function->local_name_count;
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_debug_local_info(const wasmine_vm *vm,
                                               size_t frame_index,
                                               size_t local_index,
                                               wasmine_debug_local_info *out_info)
{
    const wasmine_frame *frame;
    const wasmine_func_body *function;
    const char *name;
    const char *type_name;
    size_t length;
    if (vm == NULL || out_info == NULL) return WASMINE_ERR_INVALID_ARG;
    frame = frame_at(vm, frame_index);
    if (frame == NULL || frame->function == NULL) return WASMINE_ERR_NOT_FOUND;
    function = frame->function;
    if (local_index >= function->local_name_count) return WASMINE_ERR_NOT_FOUND;
    memset(out_info, 0, sizeof(*out_info));
    name = function->local_names[local_index];
    type_name = function->local_types == NULL ? NULL :
        function->local_types[local_index];
    if (name != NULL) {
        length = strlen(name);
        if (length >= sizeof(out_info->name)) length = sizeof(out_info->name) - 1;
        memcpy(out_info->name, name, length);
        out_info->name[length] = '\0';
    }
    if (type_name != NULL) {
        length = strlen(type_name);
        if (length >= sizeof(out_info->type_name))
            length = sizeof(out_info->type_name) - 1;
        memcpy(out_info->type_name, type_name, length);
        out_info->type_name[length] = '\0';
    }
    out_info->type_ref = function->local_type_refs == NULL
        ? UINT32_MAX : function->local_type_refs[local_index];
    if (function->local_locations != NULL)
        out_info->location = function->local_locations[local_index];
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_global(const wasmine_vm *vm, uint32_t index,
                                     wasmine_val *out_value)
{
    if (vm == NULL || out_value == NULL || index >= vm->global_count ||
        vm->globals == NULL)
        return WASMINE_ERR_NOT_FOUND;
    *out_value = vm->globals[index];
    return WASMINE_OK;
}

wasmine_status wasmine_vm_get_frame_base(const wasmine_vm *vm,
                                         size_t frame_index,
                                         uint64_t *out_address)
{
    const wasmine_frame *frame;
    wasmine_val value;
    uint64_t base = 0;
    int have_base = 0;
    if (vm == NULL || out_address == NULL) return WASMINE_ERR_INVALID_ARG;
    frame = frame_at(vm, frame_index);
    if (frame == NULL || frame->function == NULL)
        return WASMINE_ERR_NOT_FOUND;
    if (frame->function->has_frame_base &&
        frame->function->frame_base.kind == WASMINE_LOCAL_LOCATION_WASM) {
        if (frame->function->frame_base.wasm_kind == 0 &&
            frame->function->frame_base.wasm_index < frame->local_count) {
            value = frame->locals[frame->function->frame_base.wasm_index];
            if (value.kind == WASMINE_VAL_I32 && value.as.i32 != 0) {
                base = (uint32_t)value.as.i32;
                have_base = 1;
            }
        } else if (frame->function->frame_base.wasm_kind == 1 &&
                   frame->function->frame_base.wasm_index < vm->global_count &&
                   vm->globals != NULL) {
            value = vm->globals[frame->function->frame_base.wasm_index];
            if (value.kind == WASMINE_VAL_I32 && value.as.i32 != 0) {
                base = (uint32_t)value.as.i32;
                have_base = 1;
            }
        }
    }
    if (!have_base && vm->global_count != 0 && vm->globals != NULL &&
        vm->globals[0].kind == WASMINE_VAL_I32) {
        base = (uint32_t)vm->globals[0].as.i32;
        have_base = 1;
    }
    if (!have_base) return WASMINE_ERR_NOT_FOUND;
    *out_address = base;
    return WASMINE_OK;
}

wasmine_status wasmine_vm_remove_breakpoint(wasmine_vm *vm, wasmine_pc pc)
{
    size_t i;
    if (vm == NULL) return WASMINE_ERR_INVALID_ARG;
    for (i = 0; i < vm->breakpoint_count; ++i) {
        if (vm->breakpoints[i].function_index == pc.function_index &&
            vm->breakpoints[i].body_offset == pc.body_offset) {
            vm->breakpoints[i] = vm->breakpoints[--vm->breakpoint_count];
            return WASMINE_OK;
        }
    }
    return WASMINE_ERR_NOT_FOUND;
}

const wasmine_diagnostic *wasmine_vm_last_diagnostic(const wasmine_vm *vm)
{
    return vm == NULL ? NULL : &vm->last_diagnostic;
}

uint8_t *wasmine_vm_memory_data(wasmine_vm *vm, uint32_t memory_index,
                                size_t *out_size)
{
    if (vm == NULL || memory_index != 0 || !vm->module ||
        !vm->module->has_memory) {
        if (out_size != NULL) *out_size = 0;
        return NULL;
    }
    if (out_size != NULL) *out_size = vm->memory_size;
    return vm->memory;
}

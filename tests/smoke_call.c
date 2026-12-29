#include "wasmine.h"

#include <stdint.h>

static wasmine_status add_one(wasmine_vm *vm, void *user_data,
                              const wasmine_val *args, size_t arg_count,
                              wasmine_val *results, size_t result_count)
{
    (void)vm;
    (void)user_data;
    if (arg_count != 1 || result_count != 1 || args[0].kind != WASMINE_VAL_I32) {
        return WASMINE_ERR_TYPE_MISMATCH;
    }
    results[0].kind = WASMINE_VAL_I32;
    results[0].as.i32 = args[0].as.i32 + 1;
    return WASMINE_OK;
}

int main(void)
{
    static const uint8_t module_bytes[] = {
        0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
        0x01, 0x0a, 0x02, 0x60, 0x01, 0x7f, 0x01, 0x7f,
        0x60, 0x00, 0x01, 0x7f,
        0x02, 0x0b, 0x01, 0x03, 'e', 'n', 'v', 0x03, 'a', 'd', 'd', 0x00, 0x00,
        0x03, 0x02, 0x01, 0x01,
        0x07, 0x07, 0x01, 0x03, 'r', 'u', 'n', 0x00, 0x01,
        0x0a, 0x08, 0x01, 0x06, 0x00, 0x41, 0x05, 0x10, 0x00, 0x0b
    };
    wasmine_vm *vm = wasmine_vm_create();
    wasmine_module *module = NULL;
    wasmine_diagnostic diagnostic;
    wasmine_val result;
    wasmine_status status;

    if (vm == NULL) return 1;
    status = wasmine_module_load_memory(vm, module_bytes, sizeof(module_bytes),
                                        &module, &diagnostic);
    if (status == WASMINE_OK) {
        status = wasmine_vm_register_host_fn(vm, "env", "add", add_one, NULL);
    }
    if (status == WASMINE_OK) {
        status = wasmine_vm_instantiate(vm, module, &diagnostic);
    }
    if (status == WASMINE_OK) {
        status = wasmine_vm_prepare_call(vm, "run", NULL, 0, &diagnostic);
    }
    if (status == WASMINE_OK) {
        status = wasmine_vm_run(vm, &result, 1, &diagnostic);
    }
    wasmine_module_destroy(module);
    wasmine_vm_destroy(vm);
    return status == WASMINE_OK && result.kind == WASMINE_VAL_I32 &&
        result.as.i32 == 6 ? 0 : 2;
}

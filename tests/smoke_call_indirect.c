#include "wasmine.h"

#include <stdint.h>

int main(void)
{
    static const uint8_t module_bytes[] = {
        0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
        0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7f,
        0x03, 0x03, 0x02, 0x00, 0x00,
        0x04, 0x04, 0x01, 0x70, 0x00, 0x01,
        0x07, 0x07, 0x01, 0x03, 'r', 'u', 'n', 0x00, 0x01,
        0x09, 0x07, 0x01, 0x00, 0x41, 0x00, 0x0b, 0x01, 0x00,
        0x0a, 0x0e, 0x02,
        0x04, 0x00, 0x41, 0x07, 0x0b,
        0x07, 0x00, 0x41, 0x00, 0x11, 0x00, 0x00, 0x0b
    };
    wasmine_vm *vm = wasmine_vm_create();
    wasmine_module *module = NULL;
    wasmine_diagnostic diagnostic;
    wasmine_val result = { 0 };
    wasmine_status status;

    if (vm == NULL) return 1;
    status = wasmine_module_load_memory(vm, module_bytes, sizeof(module_bytes),
                                        &module, &diagnostic);
    if (status == WASMINE_OK) status = wasmine_vm_instantiate(vm, module, &diagnostic);
    if (status == WASMINE_OK) status = wasmine_vm_prepare_call(vm, "run", NULL, 0, &diagnostic);
    if (status == WASMINE_OK) status = wasmine_vm_run(vm, &result, 1, &diagnostic);
    wasmine_module_destroy(module);
    wasmine_vm_destroy(vm);
    return status == WASMINE_OK && result.kind == WASMINE_VAL_I32 &&
        result.as.i32 == 7 ? 0 : 2;
}

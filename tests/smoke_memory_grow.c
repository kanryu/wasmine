#include "wasmine.h"

#include <stdint.h>
#include <string.h>

static int run_case(int32_t pages, int32_t expected)
{
    static const uint8_t prefix[] = {
        0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
        0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7f,
        0x03, 0x02, 0x01, 0x00,
        0x05, 0x04, 0x01, 0x01, 0x01, 0x02,
        0x07, 0x07, 0x01, 0x03, 'r', 'u', 'n', 0x00, 0x00,
        0x0a, 0x0b, 0x01, 0x09, 0x00, 0x41
    };
    const uint8_t suffix[] = { 0x40, 0x00, 0x1a, 0x3f, 0x00, 0x0b };
    uint8_t bytes[sizeof(prefix) + 1 + sizeof(suffix)];
    wasmine_vm *vm;
    wasmine_module *module = NULL;
    wasmine_diagnostic diagnostic;
    wasmine_val result;
    wasmine_status status;
    size_t i;

    memcpy(bytes, prefix, sizeof(prefix));
    i = sizeof(prefix);
    if (pages == 1) {
        bytes[i++] = 0x01;
    } else {
        bytes[i++] = 0x02;
    }
    memcpy(bytes + i, suffix, sizeof(suffix));
    vm = wasmine_vm_create();
    if (vm == NULL) return 0;
    status = wasmine_module_load_memory(vm, bytes, sizeof(bytes), &module, &diagnostic);
    if (status == WASMINE_OK) status = wasmine_vm_instantiate(vm, module, &diagnostic);
    if (status == WASMINE_OK) status = wasmine_vm_prepare_call(vm, "run", NULL, 0, &diagnostic);
    if (status == WASMINE_OK) status = wasmine_vm_run(vm, &result, 1, &diagnostic);
    wasmine_module_destroy(module);
    wasmine_vm_destroy(vm);
    return status == WASMINE_OK && result.kind == WASMINE_VAL_I32 &&
        result.as.i32 == expected;
}

int main(void)
{
    return run_case(1, 2) && run_case(2, 1) ? 0 : 1;
}

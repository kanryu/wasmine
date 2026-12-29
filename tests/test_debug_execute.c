#include "wasmine.h"

#include <stdio.h>

int main(int argc, char **argv)
{
    wasmine_vm *vm;
    wasmine_module *module = NULL;
    wasmine_diagnostic diagnostic;
    wasmine_val result = { 0 };
    wasmine_status status;

    if (argc != 2) return 2;
    vm = wasmine_vm_create();
    if (vm == NULL) return 2;
    status = wasmine_module_load_file(vm, argv[1], &module, &diagnostic);
    if (status == WASMINE_OK) status = wasmine_vm_instantiate(vm, module, &diagnostic);
    if (status == WASMINE_OK) {
        status = wasmine_vm_prepare_call(vm, "debug_answer", NULL, 0, &diagnostic);
    }
    if (status == WASMINE_OK) status = wasmine_vm_run(vm, &result, 1, &diagnostic);
    if (status != WASMINE_OK) {
        fprintf(stderr, "status=%d reason=%d message=%s\n", status,
                diagnostic.stop_reason, diagnostic.message);
    }
    wasmine_module_destroy(module);
    wasmine_vm_destroy(vm);
    return status == WASMINE_OK && result.kind == WASMINE_VAL_I32 &&
        result.as.i32 == 7 ? 0 : 1;
}

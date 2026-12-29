#include "wasmine.h"

#include <string.h>

int main(int argc, char **argv)
{
    wasmine_vm *vm;
    wasmine_module *module = NULL;
    wasmine_diagnostic diagnostic;
    wasmine_pc pc;
    wasmine_debug_location location;
    wasmine_frame_info frame;
    wasmine_val local;
    size_t frame_count;
    size_t local_count;

    if (argc != 2) return 2;
    vm = wasmine_vm_create();
    if (vm == NULL) return 2;
    if (wasmine_module_load_file(vm, argv[1], &module, &diagnostic) != WASMINE_OK)
        return 1;
    if (wasmine_vm_instantiate(vm, module, &diagnostic) != WASMINE_OK) return 1;
    if (wasmine_vm_prepare_call(vm, "debug_answer", NULL, 0, &diagnostic) !=
        WASMINE_OK)
        return 1;
    if (wasmine_vm_get_call_stack(vm, &frame, 1, &frame_count) != WASMINE_OK ||
        frame_count != 1 || frame.local_count == 0)
        return 1;
    if (wasmine_vm_get_frame_locals(vm, 0, &local, 1, &local_count) !=
            WASMINE_OK || local_count != 1 || local.kind != WASMINE_VAL_I32)
        return 1;
    if (wasmine_debug_resolve_source_line(module, "debug_min.c", 2, &pc) !=
        WASMINE_OK)
        return 1;
    if (wasmine_debug_resolve_pc_line(module, pc, &location) != WASMINE_OK)
        return 1;
    wasmine_module_destroy(module);
    wasmine_vm_destroy(vm);
    return location.line == 2 && strcmp(location.source_path, "debug_min.c") == 0
        ? 0 : 1;
}

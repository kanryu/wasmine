#include "wasmine.h"

#include <stddef.h>

int main(int argc, char **argv)
{
    wasmine_vm *vm;
    wasmine_module *module = NULL;
    wasmine_diagnostic diagnostic;
    const uint8_t *bytes;
    size_t size;
    uint32_t file_offset;
    wasmine_status status;

    if (argc != 2) return 2;
    vm = wasmine_vm_create();
    if (vm == NULL) return 2;
    status = wasmine_module_load_file(vm, argv[1], &module, &diagnostic);
    if (status == WASMINE_OK) {
        status = wasmine_module_find_custom_section(
            module, ".debug_info", &bytes, &size, &file_offset);
    }
    if (status == WASMINE_OK && (bytes == NULL || size == 0 || file_offset == 0)) {
        status = WASMINE_ERR_DECODE;
    }
    if (status == WASMINE_OK) {
        status = wasmine_module_find_custom_section(
            module, ".debug_line", &bytes, &size, &file_offset);
    }
    wasmine_module_destroy(module);
    wasmine_vm_destroy(vm);
    return status == WASMINE_OK && bytes != NULL && size != 0 ? 0 : 1;
}

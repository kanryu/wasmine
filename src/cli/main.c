#include "wasmine.h"
#if defined(WASMINE_ENABLE_RSP)
#include "rsp_server.h"
#endif
#if defined(WASMINE_ENABLE_DAP)
#include "dap_server.h"
#endif

#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
#if defined(WASMINE_ENABLE_DAP)
    if (argc == 2 && strcmp(argv[1], "--dap") == 0) {
        wasmine_vm *vm = wasmine_vm_create();
        int result;
        if (vm == NULL) return 2;
        result = wasmine_dap_serve_stdio(vm);
        wasmine_vm_destroy(vm);
        return result;
    }
#endif
#if defined(WASMINE_ENABLE_RSP)
    wasmine_vm *vm;
    wasmine_module *module = NULL;
    wasmine_diagnostic diagnostic;
    unsigned long port;

    if ((argc == 4 || argc == 6 || argc == 7) &&
        (strcmp(argv[1], "--rsp") == 0 || strcmp(argv[1], "--rsp-trace") == 0)) {
        const char *entry = "_start";
        int trace = strcmp(argv[1], "--rsp-trace") == 0;
        port = strtoul(argv[2], NULL, 10);
        if (port > 65535) return 2;
        if (argc >= 6 && strcmp(argv[4], "--entry") == 0) entry = argv[5];
        else if (argc >= 6 && !trace) return 2;
        if (argc == 7 && strcmp(argv[6], "--rsp-trace") != 0) return 2;
        vm = wasmine_vm_create();
        if (vm == NULL) return 2;
        if (wasmine_module_load_file(vm, argv[3], &module, &diagnostic) != WASMINE_OK ||
            wasmine_vm_instantiate(vm, module, &diagnostic) != WASMINE_OK) {
            wasmine_module_destroy(module);
            wasmine_vm_destroy(vm);
            return 2;
        }
        if (wasmine_vm_prepare_call(vm, entry, NULL, 0, &diagnostic) != WASMINE_OK) {
            wasmine_module_destroy(module);
            wasmine_vm_destroy(vm);
            return 2;
        }
        (void)wasmine_rsp_serve(vm, (uint16_t)port, trace || argc == 7, argv[3]);
        wasmine_module_destroy(module);
        wasmine_vm_destroy(vm);
        return 0;
    }
#else
    (void)argc;
    (void)argv;
#endif
    return 0;
}

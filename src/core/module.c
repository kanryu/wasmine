#include "internal.h"

#include <stdlib.h>
#include <string.h>

#if !defined(WASMINE_NO_STDIO)
#include <stdio.h>
#endif

wasmine_status wasmine_module_load_memory(wasmine_vm *vm,
                                          const uint8_t *bytes, size_t size,
                                          wasmine_module **out_module,
                                          wasmine_diagnostic *diag)
{
    (void)vm;
    return wasmine_decode_module(bytes, size, out_module, diag);
}

wasmine_status wasmine_module_load_file(wasmine_vm *vm, const char *path,
                                        wasmine_module **out_module,
                                        wasmine_diagnostic *diag)
{
#if defined(WASMINE_NO_STDIO)
    (void)vm;
    (void)path;
    (void)out_module;
    (void)diag;
    return WASMINE_ERR_UNSUPPORTED;
#else
    FILE *file;
    long file_size;
    uint8_t *bytes;
    size_t size;
    wasmine_status status;

    (void)vm;
    if (path == NULL || out_module == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    *out_module = NULL;
    file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) {
            fclose(file);
        }
        return WASMINE_ERR_IO;
    }
    file_size = ftell(file);
    if (file_size < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return WASMINE_ERR_IO;
    }
    size = (size_t)file_size;
    bytes = (uint8_t *)malloc(size == 0 ? 1 : size);
    if (bytes == NULL) {
        fclose(file);
        return WASMINE_ERR_NOMEM;
    }
    if (fread(bytes, 1, size, file) != size || fclose(file) != 0) {
        free(bytes);
        return WASMINE_ERR_IO;
    }
    status = wasmine_decode_module(bytes, size, out_module, diag);
    free(bytes);
    return status;
#endif
}

void wasmine_module_destroy(wasmine_module *module)
{
    wasmine_module_free(module);
}

wasmine_status wasmine_module_find_custom_section(
    const wasmine_module *module, const char *name,
    const uint8_t **out_bytes, size_t *out_size, uint32_t *out_file_offset)
{
    size_t i;

    if (module == NULL || name == NULL || out_bytes == NULL ||
        out_size == NULL || out_file_offset == NULL) {
        return WASMINE_ERR_INVALID_ARG;
    }
    for (i = 0; i < module->custom_section_count; ++i) {
        const wasmine_custom_section *section = &module->custom_sections[i];
        if (strcmp(section->name, name) == 0) {
            *out_bytes = section->bytes;
            *out_size = section->size;
            *out_file_offset = section->file_offset;
            return WASMINE_OK;
        }
    }
    return WASMINE_ERR_NOT_FOUND;
}

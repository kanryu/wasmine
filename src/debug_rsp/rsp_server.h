#ifndef WASMINE_RSP_SERVER_H
#define WASMINE_RSP_SERVER_H

#include "wasmine.h"

int wasmine_rsp_serve(wasmine_vm *vm, uint16_t port, int trace,
                      const char *module_path);

#endif /* WASMINE_RSP_SERVER_H */

#include "rsp_server.h"
#include "pal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *wasmine_rsp_target_description(void);
static int rsp_no_ack_mode;
static int rsp_trace_enabled;

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char hex_digit(unsigned int value)
{
    return (char)(value < 10 ? '0' + value : 'a' + value - 10);
}

static void append_u64_le_hex(char *output, uint64_t value)
{
    size_t i;
    for (i = 0; i < sizeof(value); ++i) {
        unsigned int byte = (unsigned int)((value >> (i * 8u)) & 0xffu);
        output[i * 2] = hex_digit(byte >> 4);
        output[i * 2 + 1] = hex_digit(byte & 0x0fu);
    }
    output[sizeof(value) * 2] = '\0';
}

static const char *module_basename(const char *path)
{
    const char *slash;
    const char *backslash;
    if (path == NULL || *path == '\0') return "wasmine.wasm";
    slash = strrchr(path, '/');
    backslash = strrchr(path, '\\');
    if (slash == NULL) return backslash == NULL ? path : backslash + 1;
    if (backslash == NULL || slash > backslash) return slash + 1;
    return backslash + 1;
}

static int receive_byte(wasmine_socket socket, char *value, const char *phase)
{
    int result = wasmine_pal_recv(socket, value, 1);
    if (rsp_trace_enabled) {
        if (result == 1) {
            (void)fprintf(stderr, "RSP recv phase=%s result=1 byte=%02x (%c)\n",
                          phase, (unsigned char)*value,
                          *value >= 32 && *value <= 126 ? *value : '.');
        } else {
            (void)fprintf(stderr, "RSP recv phase=%s result=%d\n", phase, result);
        }
        (void)fflush(stderr);
    }
    return result;
}

static int send_packet(wasmine_socket socket, const char *payload)
{
    char packet[4096];
    size_t length = strlen(payload);
    unsigned int checksum = 0;
    size_t i;
    if (length + 4 >= sizeof(packet)) return 0;
    for (i = 0; i < length; ++i) checksum += (unsigned char)payload[i];
    checksum &= 0xffu;
    if (rsp_trace_enabled) {
        (void)fprintf(stderr, "RSP -> %s\n", payload);
        (void)fflush(stderr);
    }
    packet[0] = '$';
    memcpy(packet + 1, payload, length);
    packet[length + 1] = '#';
    packet[length + 2] = hex_digit(checksum >> 4);
    packet[length + 3] = hex_digit(checksum & 0xf);
    {
        size_t sent = 0;
        while (sent < length + 4) {
            int count = wasmine_pal_send(socket, packet + sent, length + 4 - sent);
            if (count <= 0) {
                if (rsp_trace_enabled) {
                    (void)fprintf(stderr, "RSP !! send failed (%d)\n", count);
                    (void)fflush(stderr);
                }
                return 0;
            }
            sent += (size_t)count;
        }
        if (rsp_trace_enabled) {
            (void)fprintf(stderr, "RSP -> bytes=%zu/%zu checksum=%02x\n",
                          sent, length + 4, checksum);
            (void)fflush(stderr);
        }
    }
    return 1;
}

static int receive_packet(wasmine_socket socket, char *payload, size_t capacity)
{
    char c;
    unsigned int checksum = 0;
    unsigned int received;
    size_t length = 0;
    int overflow = 0;
    int digit;
    do {
        if (receive_byte(socket, &c, "search") != 1) return 0;
    } while (c != '$');
    for (;;) {
        if (receive_byte(socket, &c, "payload") != 1) return 0;
        if (c == '#') break;
        if (length + 1 < capacity) payload[length++] = c;
        else overflow = 1;
        checksum += (unsigned char)c;
    }
    payload[length] = '\0';
    if (receive_byte(socket, &c, "checksum-hi") != 1) return 0;
    digit = hex_value(c);
    if (digit < 0) return 0;
    received = (unsigned int)digit << 4;
    if (receive_byte(socket, &c, "checksum-lo") != 1) return 0;
    digit = hex_value(c);
    if (digit < 0) return 0;
    received |= (unsigned int)digit;
    checksum &= 0xffu;
    c = !overflow && checksum == received ? '+' : '-';
    if (!rsp_no_ack_mode) (void)wasmine_pal_send(socket, &c, 1);
    return !overflow && checksum == received ? 1 : -1;
}

static void stop_reply(const wasmine_vm *vm, char *reply, size_t capacity)
{
    const wasmine_diagnostic *diag = wasmine_vm_last_diagnostic(vm);
    unsigned int signal = diag != NULL &&
        diag->stop_reason == WASMINE_STOP_INTERRUPT ? 2 : 5;
    (void)snprintf(reply, capacity, "T%02xthread:01;threads:01;", signal);
}

static void serve_client(wasmine_vm *vm, wasmine_socket client, int trace,
                         const char *module_path)
{
    char request[4096];
    char response[4096];
    for (;;) {
        int packet_status = receive_packet(client, request, sizeof(request));
        if (packet_status == 0) {
            if (trace) (void)fprintf(stderr, "RSP !! client disconnected\n");
            break;
        }
        if (packet_status < 0) {
            if (trace) (void)fprintf(stderr, "RSP !! invalid packet discarded\n");
            continue;
        }
        if (trace) {
            (void)fprintf(stderr, "RSP <- %s\n", request);
            (void)fflush(stderr);
        }
        unsigned int address;
        unsigned int length;
        if (strncmp(request, "qSupported", 10) == 0) {
            send_packet(client, "PacketSize=1000;qXfer:features:read+;qXfer:exec-file:read+;qXfer:libraries:read+");
        } else if (strcmp(request, "QStartNoAckMode") == 0) {
            send_packet(client, "OK");
            rsp_no_ack_mode = 1;
        } else if (strcmp(request, "QThreadSuffixSupported") == 0 ||
                   strcmp(request, "QListThreadsInStopReply") == 0 ||
                   strcmp(request, "QEnableErrorStrings") == 0 ||
                   strcmp(request, "qVAttachOrWaitSupported") == 0) {
            send_packet(client, "OK");
        } else if (strcmp(request, "qShlibInfoAddr") == 0 ||
                   strcmp(request, "qStructuredDataPlugins") == 0) {
            send_packet(client, "");
        } else if (strncmp(request, "qMemoryRegionInfo:", 18) == 0) {
            send_packet(client, "start:0;size:10000;permissions:rwx;");
        } else if (strcmp(request, "jThreadsInfo") == 0) {
            send_packet(client, "[{\"tid\":1,\"name\":\"main\",\"reason\":\"signal\",\"signal\":5}]");
        } else if (strncmp(request, "jThreadExtendedInfo:", 20) == 0) {
            send_packet(client, "{}");
        } else if (strncmp(request, "qHostInfo", 9) == 0) {
            send_packet(client, "triple:wasm32-unknown-unknown;endian:little;ptrsize:4;");
        } else if (strncmp(request, "qWasmCallStack:", 15) == 0) {
            uint32_t code_address;
            if (wasmine_vm_get_pc_address(vm, &code_address) != WASMINE_OK) {
                send_packet(client, "E01");
            } else {
                append_u64_le_hex(response,
                                  (UINT64_C(1) << 62) | (uint64_t)code_address);
                send_packet(client, response);
            }
        } else if (strncmp(request, "qXfer:libraries:read:", 21) == 0) {
            const char *cursor = strrchr(request, ':');
            size_t offset = cursor == NULL ? 0 : (size_t)strtoul(cursor + 1, NULL, 16);
            const char *comma = cursor == NULL ? NULL : strchr(cursor + 1, ',');
            unsigned int requested = comma == NULL ? 0 :
                (unsigned int)strtoul(comma + 1, NULL, 16);
            int xml_length = snprintf(response + 1, sizeof(response) - 1,
                "<library-list><library name=\"%s\"><section address=\"%llu\"/></library></library-list>",
                module_basename(module_path),
                (unsigned long long)(UINT64_C(1) << 62));
            if (xml_length < 0 || (size_t)xml_length >= sizeof(response) - 1) {
                send_packet(client, "E01");
            } else if (offset >= (size_t)xml_length) {
                send_packet(client, "l");
            } else {
                size_t available = (size_t)xml_length - offset;
                if (requested != 0 && available > requested) available = requested;
                response[0] = offset + available < (size_t)xml_length ? 'm' : 'l';
                memmove(response + 1, response + 1 + offset, available);
                response[available + 1] = '\0';
                send_packet(client, response);
            }
        } else if (strncmp(request, "qProcessInfo", 12) == 0) {
            send_packet(client, "pid:1;triple:7761736d33322d756e6b6e6f776e2d756e6b6e6f776e;endian:little;ptrsize:4;");
        } else if (strcmp(request, "qfThreadInfo") == 0) {
            send_packet(client, "m1");
        } else if (strcmp(request, "qsThreadInfo") == 0) {
            send_packet(client, "l");
        } else if (strcmp(request, "qC") == 0) {
            send_packet(client, "QC1");
        } else if (strcmp(request, "qOffsets") == 0) {
            send_packet(client, "Text=0;Data=0;Bss=0");
        } else if (strncmp(request, "qThreadStopInfo", 15) == 0) {
            send_packet(client, "T05thread:01;threads:01;");
        } else if (request[0] == 'H' && (request[1] == 'g' || request[1] == 'c')) {
            send_packet(client, "OK");
        } else if (strcmp(request, "vCont?") == 0) {
            send_packet(client, "vCont;c;s");
        } else if (strncmp(request, "qRegisterInfo0", 14) == 0) {
            send_packet(client, "name:pc;bitsize:64;offset:0;encoding:uint;format:hex;set:general;generic:pc;");
        } else if (strncmp(request, "qRegisterInfo1", 14) == 0) {
            send_packet(client, "name:pc_function;bitsize:32;offset:8;encoding:uint;format:hex;set:general;");
        } else if (strncmp(request, "qRegisterInfo2", 14) == 0) {
            send_packet(client, "name:pc_offset;bitsize:32;offset:12;encoding:uint;format:hex;set:general;");
        } else if (strncmp(request, "qRegisterInfo", 13) == 0) {
            send_packet(client, "E45");
        } else if (strcmp(request, "?") == 0) {
            stop_reply(vm, response, sizeof(response));
            send_packet(client, response);
        } else if (strncmp(request, "qXfer:features:read:", 20) == 0) {
            const char *xml = wasmine_rsp_target_description();
            const char *cursor = strrchr(request, ':');
            size_t offset = cursor == NULL ? 0 : (size_t)strtoul(cursor + 1, NULL, 16);
            const char *comma = cursor == NULL ? NULL : strchr(cursor + 1, ',');
            length = comma == NULL ? 0 : (unsigned int)strtoul(comma + 1, NULL, 16);
            if (offset >= strlen(xml)) send_packet(client, "l");
            else {
                size_t available = strlen(xml) - offset;
                if (length != 0 && available > length) available = length;
                response[0] = offset + available < strlen(xml) ? 'm' : 'l';
                memcpy(response + 1, xml + offset, available);
                response[available + 1] = '\0';
                send_packet(client, response);
            }
        } else if (strncmp(request, "qXfer:exec-file:read:", 21) == 0) {
            const char *cursor = strrchr(request, ':');
            size_t offset = cursor == NULL ? 0 : (size_t)strtoul(cursor + 1, NULL, 16);
            const char *comma = cursor == NULL ? NULL : strchr(cursor + 1, ',');
            unsigned int requested = comma == NULL ? 0 :
                (unsigned int)strtoul(comma + 1, NULL, 16);
            size_t available = module_path == NULL ? 0 : strlen(module_path);
            if (offset >= available) {
                send_packet(client, "l");
            } else {
                if (requested != 0 && available - offset > requested) {
                    available = offset + requested;
                }
                response[0] = available < (module_path == NULL ? 0 : strlen(module_path)) ? 'm' : 'l';
                if (module_path != NULL) memcpy(response + 1, module_path + offset,
                                                available - offset);
                response[available - offset + 1] = '\0';
                send_packet(client, response);
            }
        } else if (request[0] == 'm' && sscanf(request + 1, "%x,%x", &address, &length) == 2) {
            size_t memory_size;
            uint8_t *memory = wasmine_vm_memory_data(vm, 0, &memory_size);
            if (memory == NULL || (uint64_t)address + length > memory_size ||
                (size_t)length * 2 + 1 >= sizeof(response)) {
                send_packet(client, "E01");
            } else {
                size_t i;
                for (i = 0; i < length; ++i) {
                    response[i * 2] = hex_digit(memory[address + i] >> 4);
                    response[i * 2 + 1] = hex_digit(memory[address + i] & 0xf);
                }
                response[length * 2] = '\0';
                send_packet(client, response);
            }
        } else if (request[0] == 'M') {
            unsigned int write_address;
            unsigned int write_length;
            char *colon = strchr(request, ':');
            size_t memory_size;
            uint8_t *memory = wasmine_vm_memory_data(vm, 0, &memory_size);
            if (colon == NULL || sscanf(request + 1, "%x,%x", &write_address,
                                        &write_length) != 2 || memory == NULL ||
                (uint64_t)write_address + write_length > memory_size ||
                strlen(colon + 1) != (size_t)write_length * 2) {
                send_packet(client, "E01");
            } else {
                size_t i;
                int high;
                int low;
                for (i = 0; i < write_length; ++i) {
                    high = hex_value(colon[1 + i * 2]);
                    low = hex_value(colon[2 + i * 2]);
                    if (high < 0 || low < 0) break;
                    memory[write_address + i] = (uint8_t)((high << 4) | low);
                }
                send_packet(client, i == write_length ? "OK" : "E01");
            }
        } else if (request[0] == 'c' || request[0] == 's') {
            wasmine_diagnostic diagnostic;
            if (request[0] == 'c') {
                wasmine_pc current_pc;
                if (wasmine_vm_get_pc(vm, &current_pc) == WASMINE_OK &&
                    wasmine_vm_remove_breakpoint(vm, current_pc) == WASMINE_OK) {
                    (void)wasmine_vm_step(vm, &diagnostic);
                    (void)wasmine_vm_add_breakpoint(vm, current_pc);
                }
                (void)wasmine_vm_run(vm, NULL, 0, &diagnostic);
            } else {
                wasmine_pc current_pc;
                int had_breakpoint = wasmine_vm_get_pc(vm, &current_pc) == WASMINE_OK &&
                    wasmine_vm_remove_breakpoint(vm, current_pc) == WASMINE_OK;
                (void)wasmine_vm_step(vm, &diagnostic);
                if (had_breakpoint) (void)wasmine_vm_add_breakpoint(vm, current_pc);
            }
            stop_reply(vm, response, sizeof(response));
            send_packet(client, response);
        } else if (request[0] == 'Z' || request[0] == 'z') {
            unsigned int type;
            if (sscanf(request + 1, "%u,%x", &type, &address) == 2 && type == 0) {
                wasmine_pc pc;
                wasmine_status status = wasmine_vm_resolve_code_address(vm, address, &pc);
                if (status == WASMINE_OK) {
                    status = request[0] == 'Z'
                        ? wasmine_vm_add_breakpoint(vm, pc)
                        : wasmine_vm_remove_breakpoint(vm, pc);
                }
                send_packet(client, status == WASMINE_OK ? "OK" : "E01");
            } else send_packet(client, "");
        } else if (request[0] == 'g') {
            wasmine_pc pc;
            if (wasmine_vm_get_pc(vm, &pc) == WASMINE_OK) {
                uint32_t code_address;
                if (wasmine_vm_get_pc_address(vm, &code_address) != WASMINE_OK) {
                    send_packet(client, "E01");
                    continue;
                }
                (void)snprintf(response, sizeof(response),
                               "%02x%02x%02x%02x%02x%02x%02x%02x"
                               "%02x%02x%02x%02x"
                               "%02x%02x%02x%02x",
                               (unsigned int)((UINT64_C(1) << 62 | code_address) & 0xff),
                               (unsigned int)(((UINT64_C(1) << 62 | code_address) >> 8) & 0xff),
                               (unsigned int)(((UINT64_C(1) << 62 | code_address) >> 16) & 0xff),
                               (unsigned int)(((UINT64_C(1) << 62 | code_address) >> 24) & 0xff),
                               0u, 0u, 0u, 0x40u,
                               pc.function_index & 0xff,
                               (pc.function_index >> 8) & 0xff,
                               (pc.function_index >> 16) & 0xff,
                               (pc.function_index >> 24) & 0xff,
                               pc.body_offset & 0xff,
                               (pc.body_offset >> 8) & 0xff,
                               (pc.body_offset >> 16) & 0xff,
                               (pc.body_offset >> 24) & 0xff);
                send_packet(client, response);
            } else send_packet(client, "00000000000000000000000000000000");
        } else if (request[0] == 'p') {
            unsigned int register_index;
            wasmine_pc pc;
            if (sscanf(request + 1, "%x", &register_index) == 1 &&
                register_index < 3 && wasmine_vm_get_pc(vm, &pc) == WASMINE_OK) {
                uint32_t value;
                if (register_index == 0) {
                    if (wasmine_vm_get_pc_address(vm, &value) != WASMINE_OK) {
                        send_packet(client, "E01");
                        continue;
                    }
                    append_u64_le_hex(response,
                                      (UINT64_C(1) << 62) | (uint64_t)value);
                    send_packet(client, response);
                    continue;
                }
                value = register_index == 1 ? pc.function_index : pc.body_offset;
                (void)snprintf(response, sizeof(response), "%02x%02x%02x%02x",
                               value & 0xff, (value >> 8) & 0xff,
                               (value >> 16) & 0xff, (value >> 24) & 0xff);
                send_packet(client, response);
            } else send_packet(client, "E45");
        } else if (request[0] == 'G') {
            send_packet(client, "OK");
        } else if (request[0] == 'D') {
            send_packet(client, "OK");
        } else {
            send_packet(client, "");
        }
    }
}

int wasmine_rsp_serve(wasmine_vm *vm, uint16_t port, int trace,
                      const char *module_path)
{
    wasmine_socket listener;
    wasmine_socket client;
    rsp_no_ack_mode = 0;
    rsp_trace_enabled = trace;
    (void)setvbuf(stderr, NULL, _IONBF, 0);
    if (vm == NULL || wasmine_pal_socket_init() != 0) return -1;
    listener = wasmine_pal_listen(port);
    if (listener == WASMINE_SOCKET_INVALID) {
        wasmine_pal_socket_shutdown();
        return -1;
    }
    client = wasmine_pal_accept(listener);
    if (client != WASMINE_SOCKET_INVALID) {
        serve_client(vm, client, trace, module_path);
        wasmine_pal_close(client);
    }
    wasmine_pal_close(listener);
    wasmine_pal_socket_shutdown();
    return 0;
}

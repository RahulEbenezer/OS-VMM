#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#ifdef _MSC_VER
#pragma comment(lib, "Ws2_32.lib")
#endif

#define PORT 8080
#define REQUEST_BUFFER_SIZE 8192
#define HEADER_BUFFER_SIZE 512
#define RESPONSE_BUFFER_SIZE 32768
#define MAX_VMS 128
#define MAX_VM_NAME 63

#define SYSTEM_CPU_CORES 16
#define SYSTEM_MEMORY_MB 32768

typedef struct {
    int in_use;
    int id;
    char name[MAX_VM_NAME + 1];
    int cpu;
    int memory;
    int priority;
    int running;
    int cpu_usage;
    int memory_usage;
} VM;

typedef struct {
    int total_cpu_cores;
    int total_memory_mb;
    int allocated_cpu_cores;
    int allocated_memory_mb;
    int running_vms;
} ResourcePool;

static VM vm_store[MAX_VMS];
static int next_vm_id = 0;
static ResourcePool resource_pool = {
    SYSTEM_CPU_CORES,
    SYSTEM_MEMORY_MB,
    0,
    0,
    0
};

static const char *content_type_for(const char *path) {
    const char *ext = strrchr(path, '.');
    if (!ext) return "text/plain; charset=UTF-8";
    if (strcmp(ext, ".html") == 0) return "text/html; charset=UTF-8";
    if (strcmp(ext, ".css") == 0) return "text/css; charset=UTF-8";
    if (strcmp(ext, ".js") == 0) return "application/javascript; charset=UTF-8";
    if (strcmp(ext, ".json") == 0) return "application/json; charset=UTF-8";
    return "application/octet-stream";
}

static void send_bytes(SOCKET client, const char *bytes, int len) {
    int sent = 0;
    while (sent < len) {
        int n = send(client, bytes + sent, len - sent, 0);
        if (n <= 0) return;
        sent += n;
    }
}

static void send_response(SOCKET client, const char *status, const char *content_type, const char *body, int body_len) {
    char header[HEADER_BUFFER_SIZE];
    int header_len = snprintf(
        header,
        sizeof(header),
        "HTTP/1.1 %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %d\r\n"
        "Connection: close\r\n"
        "\r\n",
        status,
        content_type,
        body_len
    );

    if (header_len > 0) {
        send_bytes(client, header, header_len);
        if (body_len > 0) {
            send_bytes(client, body, body_len);
        }
    }
}

static void send_text_response(SOCKET client, const char *status, const char *body) {
    send_response(client, status, "text/plain; charset=UTF-8", body, (int)strlen(body));
}

static void send_json_response(SOCKET client, const char *status, const char *body) {
    send_response(client, status, "application/json; charset=UTF-8", body, (int)strlen(body));
}

static void send_file_response(SOCKET client, const char *file_path) {
    FILE *file = fopen(file_path, "rb");
    if (!file) {
        send_text_response(client, "404 Not Found", "File not found");
        return;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        send_text_response(client, "500 Internal Server Error", "Failed to read file");
        return;
    }

    long file_size = ftell(file);
    if (file_size < 0) {
        fclose(file);
        send_text_response(client, "500 Internal Server Error", "Failed to read file");
        return;
    }
    rewind(file);

    char *data = (char *)malloc((size_t)file_size);
    if (!data && file_size > 0) {
        fclose(file);
        send_text_response(client, "500 Internal Server Error", "Out of memory");
        return;
    }

    if (file_size > 0 && fread(data, 1, (size_t)file_size, file) != (size_t)file_size) {
        free(data);
        fclose(file);
        send_text_response(client, "500 Internal Server Error", "Failed to read file");
        return;
    }
    fclose(file);

    send_response(client, "200 OK", content_type_for(file_path), data, (int)file_size);
    free(data);
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void url_decode(const char *src, char *dst, size_t dst_size) {
    size_t di = 0;
    for (size_t i = 0; src[i] != '\0' && di + 1 < dst_size; ++i) {
        if (src[i] == '+' ) {
            dst[di++] = ' ';
            continue;
        }
        if (src[i] == '%' && src[i + 1] != '\0' && src[i + 2] != '\0') {
            int hi = hex_value(src[i + 1]);
            int lo = hex_value(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[di++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        dst[di++] = src[i];
    }
    dst[di] = '\0';
}

static int get_query_param(const char *path, const char *key, char *out, size_t out_size) {
    const char *query = strchr(path, '?');
    if (!query) return 0;
    query++;

    size_t key_len = strlen(key);
    while (*query != '\0') {
        const char *amp = strchr(query, '&');
        if (!amp) amp = query + strlen(query);

        const char *eq = NULL;
        for (const char *p = query; p < amp; ++p) {
            if (*p == '=') {
                eq = p;
                break;
            }
        }

        if (eq) {
            size_t name_len = (size_t)(eq - query);
            if (name_len == key_len && strncmp(query, key, key_len) == 0) {
                char encoded_value[512];
                size_t value_len = (size_t)(amp - (eq + 1));
                if (value_len >= sizeof(encoded_value)) value_len = sizeof(encoded_value) - 1;
                memcpy(encoded_value, eq + 1, value_len);
                encoded_value[value_len] = '\0';
                url_decode(encoded_value, out, out_size);
                return 1;
            }
        }

        query = (*amp == '&') ? amp + 1 : amp;
    }
    return 0;
}

static int parse_int(const char *input, int *value_out) {
    char *end = NULL;
    long value = strtol(input, &end, 10);
    if (input[0] == '\0' || end == NULL || *end != '\0') return 0;
    if (value < -2147483647L - 1L || value > 2147483647L) return 0;
    *value_out = (int)value;
    return 1;
}

static void json_escape(const char *src, char *dst, size_t dst_size) {
    size_t di = 0;
    for (size_t si = 0; src[si] != '\0' && di + 1 < dst_size; ++si) {
        char c = src[si];
        if (c == '"' || c == '\\') {
            if (di + 2 >= dst_size) break;
            dst[di++] = '\\';
            dst[di++] = c;
        } else if ((unsigned char)c < 0x20) {
            dst[di++] = ' ';
        } else {
            dst[di++] = c;
        }
    }
    dst[di] = '\0';
}

static VM *find_vm(int id) {
    for (int i = 0; i < MAX_VMS; ++i) {
        if (vm_store[i].in_use && vm_store[i].id == id) {
            return &vm_store[i];
        }
    }
    return NULL;
}

static int get_available_cpu_cores(void) {
    return resource_pool.total_cpu_cores - resource_pool.allocated_cpu_cores;
}

static int get_available_memory_mb(void) {
    return resource_pool.total_memory_mb - resource_pool.allocated_memory_mb;
}

static int can_allocate_resources(int cpu, int memory) {
    return cpu <= get_available_cpu_cores() && memory <= get_available_memory_mb();
}

static void update_cpu_scheduling(void) {
    int total_weight = 0;
    for (int i = 0; i < MAX_VMS; ++i) {
        if (vm_store[i].in_use && vm_store[i].running) {
            int priority_weight = 11 - vm_store[i].priority;
            if (priority_weight < 1) {
                priority_weight = 1;
            }
            total_weight += vm_store[i].cpu * priority_weight;
        }
    }

    if (total_weight == 0) {
        for (int i = 0; i < MAX_VMS; ++i) {
            if (vm_store[i].in_use) {
                vm_store[i].cpu_usage = 0;
                vm_store[i].memory_usage = 0;
            }
        }
        return;
    }

    for (int i = 0; i < MAX_VMS; ++i) {
        if (vm_store[i].in_use && vm_store[i].running) {
            int priority_weight = 11 - vm_store[i].priority;
            if (priority_weight < 1) {
                priority_weight = 1;
            }
            vm_store[i].cpu_usage = (vm_store[i].cpu * priority_weight * 100) / total_weight;
            vm_store[i].memory_usage = vm_store[i].memory;
        } else if (vm_store[i].in_use) {
            vm_store[i].cpu_usage = 0;
            vm_store[i].memory_usage = 0;
        }
    }
}

static VM *create_vm(const char *name, int cpu, int memory, int priority) {
    if (!can_allocate_resources(cpu, memory)) {
        return NULL;
    }

    for (int i = 0; i < MAX_VMS; ++i) {
        if (!vm_store[i].in_use) {
            vm_store[i].in_use = 1;
            vm_store[i].id = next_vm_id++;
            strncpy(vm_store[i].name, name, MAX_VM_NAME);
            vm_store[i].name[MAX_VM_NAME] = '\0';
            vm_store[i].cpu = cpu;
            vm_store[i].memory = memory;
            vm_store[i].priority = priority;
            vm_store[i].running = 0;
            vm_store[i].cpu_usage = 0;
            vm_store[i].memory_usage = 0;

            resource_pool.allocated_cpu_cores += cpu;
            resource_pool.allocated_memory_mb += memory;

            return &vm_store[i];
        }
    }
    return NULL;
}

static int delete_vm(int id) {
    VM *vm = find_vm(id);
    if (!vm) return 0;

    int was_running = vm->running;
    resource_pool.allocated_cpu_cores -= vm->cpu;
    resource_pool.allocated_memory_mb -= vm->memory;
    if (was_running && resource_pool.running_vms > 0) {
        resource_pool.running_vms--;
    }

    vm->running = 0;
    vm->cpu_usage = 0;
    vm->memory_usage = 0;
    vm->in_use = 0;

    if (was_running) {
        update_cpu_scheduling();
    }

    return 1;
}

static int build_vm_list_json(char *out, size_t out_size) {
    size_t used = 0;
    int first = 1;

    if (out_size < 16) return 0;
    out[used++] = '{';
    out[used++] = '"';
    out[used++] = 'v';
    out[used++] = 'm';
    out[used++] = 's';
    out[used++] = '"';
    out[used++] = ':';
    out[used++] = '[';
    out[used] = '\0';

    for (int i = 0; i < MAX_VMS; ++i) {
        if (!vm_store[i].in_use) continue;

        char safe_name[256];
        char item[612];
        json_escape(vm_store[i].name, safe_name, sizeof(safe_name));
        int item_len = snprintf(
            item,
            sizeof(item),
            "%s{\"id\":%d,\"name\":\"%s\",\"cpu\":%d,\"memory\":%d,\"priority\":%d,\"status\":\"%s\",\"cpu_usage\":%d,\"memory_usage\":%d}",
            first ? "" : ",",
            vm_store[i].id,
            safe_name,
            vm_store[i].cpu,
            vm_store[i].memory,
            vm_store[i].priority,
            vm_store[i].running ? "Running" : "Stopped",
            vm_store[i].cpu_usage,
            vm_store[i].memory_usage
        );
        if (item_len <= 0) return 0;
        if (used + (size_t)item_len + 3 > out_size) return 0;

        memcpy(out + used, item, (size_t)item_len);
        used += (size_t)item_len;
        out[used] = '\0';
        first = 0;
    }

    if (used + 3 > out_size) return 0;
    out[used++] = ']';
    out[used++] = '}';
    out[used] = '\0';
    return 1;
}

static int build_resources_json(char *out, size_t out_size) {
    int available_cpu = get_available_cpu_cores();
    int available_memory = get_available_memory_mb();
    
    int len = snprintf(
        out,
        out_size,
        "{\"total_cpu\":%d,\"total_memory\":%d,\"allocated_cpu\":%d,\"allocated_memory\":%d,"
        "\"available_cpu\":%d,\"available_memory\":%d,\"running_vms\":%d}",
        resource_pool.total_cpu_cores,
        resource_pool.total_memory_mb,
        resource_pool.allocated_cpu_cores,
        resource_pool.allocated_memory_mb,
        available_cpu,
        available_memory,
        resource_pool.running_vms
    );
    return len > 0 && (size_t)len < out_size;
}

static int build_vm_usage_json(int vm_id, char *out, size_t out_size) {
    VM *vm = find_vm(vm_id);
    if (!vm) return 0;

    char safe_name[256];
    json_escape(vm->name, safe_name, sizeof(safe_name));

    int len = snprintf(
        out,
        out_size,
        "{\"id\":%d,\"name\":\"%s\",\"cpu_allocated\":%d,\"memory_allocated\":%d,"
        "\"cpu_usage\":%d,\"memory_usage\":%d,\"status\":\"%s\"}",
        vm->id,
        safe_name,
        vm->cpu,
        vm->memory,
        vm->cpu_usage,
        vm->memory_usage,
        vm->running ? "Running" : "Stopped"
    );
    return len > 0 && (size_t)len < out_size;
}

static void extract_route(const char *path, char *route, size_t route_size) {
    const char *query = strchr(path, '?');
    size_t len = query ? (size_t)(query - path) : strlen(path);
    if (len >= route_size) len = route_size - 1;
    memcpy(route, path, len);
    route[len] = '\0';
}

int main(void) {
    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }

    SOCKET server_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server_socket == INVALID_SOCKET) {
        fprintf(stderr, "socket creation failed\n");
        WSACleanup();
        return 1;
    }

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(PORT);

    if (bind(server_socket, (struct sockaddr *)&server_addr, sizeof(server_addr)) == SOCKET_ERROR) {
        fprintf(stderr, "bind failed (port %d may already be in use)\n", PORT);
        closesocket(server_socket);
        WSACleanup();
        return 1;
    }

    if (listen(server_socket, SOMAXCONN) == SOCKET_ERROR) {
        fprintf(stderr, "listen failed\n");
        closesocket(server_socket);
        WSACleanup();
        return 1;
    }

    printf("Mini VMM backend running at http://localhost:%d\n", PORT);

    while (1) {
        SOCKET client_socket = accept(server_socket, NULL, NULL);
        if (client_socket == INVALID_SOCKET) {
            continue;
        }

        char request[REQUEST_BUFFER_SIZE + 1];
        int received = recv(client_socket, request, REQUEST_BUFFER_SIZE, 0);
        if (received <= 0) {
            closesocket(client_socket);
            continue;
        }
        request[received] = '\0';

        char method[8] = {0};
        char path[1024] = {0};
        if (sscanf(request, "%7s %1023s", method, path) != 2) {
            send_text_response(client_socket, "400 Bad Request", "Invalid request");
            closesocket(client_socket);
            continue;
        }

        char route[1024];
        extract_route(path, route, sizeof(route));

        if (strcmp(method, "GET") == 0 && strcmp(route, "/health") == 0) {
            send_text_response(client_socket, "200 OK", "OK");
            closesocket(client_socket);
            continue;
        }

        if (strcmp(method, "GET") == 0 && strcmp(route, "/api/vms") == 0) {
            char response[RESPONSE_BUFFER_SIZE];
            if (!build_vm_list_json(response, sizeof(response))) {
                send_text_response(client_socket, "500 Internal Server Error", "Failed to serialize VMs");
            } else {
                send_json_response(client_socket, "200 OK", response);
            }
            closesocket(client_socket);
            continue;
        }

        if (strcmp(method, "POST") == 0 && strcmp(route, "/api/vms") == 0) {
            char name[256];
            char cpu_text[32];
            char memory_text[32];
            char priority_text[32];
            int cpu = 0;
            int memory = 0;
            int priority = 0;

            if (!get_query_param(path, "name", name, sizeof(name)) ||
                !get_query_param(path, "cpu", cpu_text, sizeof(cpu_text)) ||
                !get_query_param(path, "memory", memory_text, sizeof(memory_text)) ||
                !get_query_param(path, "priority", priority_text, sizeof(priority_text))) {
                send_text_response(client_socket, "400 Bad Request", "Missing required query parameters");
                closesocket(client_socket);
                continue;
            }

            if (name[0] == '\0' ||
                !parse_int(cpu_text, &cpu) || cpu < 1 ||
                !parse_int(memory_text, &memory) || memory < 1 ||
                !parse_int(priority_text, &priority) || priority < 1) {
                send_text_response(client_socket, "400 Bad Request", "Invalid VM values");
                closesocket(client_socket);
                continue;
            }

            VM *vm = create_vm(name, cpu, memory, priority);
            if (!vm) {
                send_text_response(client_socket, "507 Insufficient Storage", 
                    "Cannot allocate resources: insufficient CPU or memory available");
                closesocket(client_socket);
                continue;
            }

            send_json_response(client_socket, "201 Created", "{\"message\":\"VM created\"}");
            closesocket(client_socket);
            continue;
        }

        if (strcmp(method, "POST") == 0 && strcmp(route, "/api/vms/start") == 0) {
            char id_text[32];
            int id = 0;
            if (!get_query_param(path, "id", id_text, sizeof(id_text)) || !parse_int(id_text, &id)) {
                send_text_response(client_socket, "400 Bad Request", "Invalid VM id");
                closesocket(client_socket);
                continue;
            }

            VM *vm = find_vm(id);
            if (!vm) {
                send_text_response(client_socket, "404 Not Found", "VM not found");
                closesocket(client_socket);
                continue;
            }

            if (!vm->running) {
                vm->running = 1;
                resource_pool.running_vms++;
                update_cpu_scheduling();
            }
            send_json_response(client_socket, "200 OK", "{\"message\":\"VM started\"}");
            closesocket(client_socket);
            continue;
        }

        if (strcmp(method, "DELETE") == 0 && strcmp(route, "/api/vms") == 0) {
            char id_text[32];
            int id = 0;
            if (!get_query_param(path, "id", id_text, sizeof(id_text)) || !parse_int(id_text, &id)) {
                send_text_response(client_socket, "400 Bad Request", "Invalid VM id");
                closesocket(client_socket);
                continue;
            }

            if (!delete_vm(id)) {
                send_text_response(client_socket, "404 Not Found", "VM not found");
                closesocket(client_socket);
                continue;
            }

            send_json_response(client_socket, "200 OK", "{\"message\":\"VM deleted\"}");
            closesocket(client_socket);
            continue;
        }

        if (strcmp(method, "GET") == 0 && strcmp(route, "/api/resources") == 0) {
            char response[RESPONSE_BUFFER_SIZE];
            if (!build_resources_json(response, sizeof(response))) {
                send_text_response(client_socket, "500 Internal Server Error", "Failed to serialize resources");
            } else {
                send_json_response(client_socket, "200 OK", response);
            }
            closesocket(client_socket);
            continue;
        }

        if (strcmp(method, "GET") == 0 && strstr(route, "/api/vms/") == route) {
            int id = 0;
            const char *id_start = route + 9;
            if (sscanf(id_start, "%d/usage", &id) == 1) {
                char response[RESPONSE_BUFFER_SIZE];
                if (!build_vm_usage_json(id, response, sizeof(response))) {
                    send_text_response(client_socket, "404 Not Found", "VM not found");
                } else {
                    send_json_response(client_socket, "200 OK", response);
                }
                closesocket(client_socket);
                continue;
            }
        }

        if (strcmp(method, "GET") != 0) {
            send_text_response(client_socket, "405 Method Not Allowed", "Only GET/POST/DELETE are supported");
            closesocket(client_socket);
            continue;
        }

        if (strstr(route, "..") != NULL) {
            send_text_response(client_socket, "400 Bad Request", "Invalid path");
            closesocket(client_socket);
            continue;
        }

        const char *normalized_path = route;
        if (strcmp(route, "/") == 0) {
            normalized_path = "/index.html";
        }

        if (normalized_path[0] == '/') {
            normalized_path++;
        }

        send_file_response(client_socket, normalized_path);
        closesocket(client_socket);
    }

    closesocket(server_socket);
    WSACleanup();
    return 0;
}

#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef void *esp_http_client_handle_t;
typedef enum { HTTP_METHOD_GET } esp_http_client_method_t;
typedef struct {
    const char *url;
    esp_http_client_method_t method;
    int (*crt_bundle_attach)(void *);
    bool disable_auto_redirect;
    int timeout_ms, buffer_size, buffer_size_tx;
} esp_http_client_config_t;
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
esp_err_t esp_http_client_open(esp_http_client_handle_t handle, int write_length);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t handle);
int esp_http_client_get_status_code(esp_http_client_handle_t handle);
int esp_http_client_read(esp_http_client_handle_t handle, char *out, int size);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t handle);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t handle);

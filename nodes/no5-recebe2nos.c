/*
 * NÓ 5 - GATEWAY CAN MULTI-NO (COM LOGS DETALHADOS)
 * Integração: Nó 1 (Válvulas) + Nó 2 (Motores)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "driver/twai.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "nvs_flash.h"

#define TAG "NO5_GW"

// --- CONFIGURAÇÕES DE REDE ---
// Ajuste conforme seu Wi-Fi se necessário
#define WIFI_SSID           "larcos"
#define WIFI_PASSWORD       "12345678"
#define SERVER_IP           "18.116.33.88"
#define SERVER_PORT         3000

#define TX_GPIO 21
#define RX_GPIO 22

// --- IDs CAN ---
// Origem Nó 1
#define CAN_ID_NO1_TEMP     0x101
#define CAN_ID_NO1_PRESS    0x102
// Origem Nó 2
#define CAN_ID_NO2_RPM1     0x201
#define CAN_ID_NO2_RPM2     0x202
// Comandos (Saída do Gateway)
#define CAN_ID_CMD_NO1      0x501 // Válvulas
#define CAN_ID_CMD_NO2      0x502 // Motores

static EventGroupHandle_t wifi_event_group;
#define WIFI_CONNECTED_BIT  BIT0

// Estrutura unificada com dados de TODOS os nós
typedef struct {
    float temperatura;      // Nó 1
    float pressao;          // Nó 1
    uint16_t rpm_motor1;    // Nó 2
    uint16_t rpm_motor2;    // Nó 2
} DadosSistema_t;

static DadosSistema_t sistema = {0};
static SemaphoreHandle_t mutex_sistema;

// Estado dos comandos (Cache local)
static volatile bool cmd_valvula1 = false;
static volatile bool cmd_valvula2 = false;
static volatile bool cmd_motor1 = false;
static volatile bool cmd_motor2 = false;

static char http_buffer[512];
static int http_len;

// ============= CAN HELPER =============

static void enviar_comando_can(uint32_t id, bool ch1, bool ch2)
{
    twai_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.identifier = id;
    msg.data_length_code = 2;
    msg.data[0] = ch1 ? 1 : 0;
    msg.data[1] = ch2 ? 1 : 0;

    if (twai_transmit(&msg, pdMS_TO_TICKS(100)) == ESP_OK) {
        ESP_LOGI(TAG, "[CAN TX] Cmd enviado ID 0x%03X -> P1=%d P2=%d", (unsigned int)id, ch1, ch2);
    } else {
        ESP_LOGW(TAG, "[CAN FAIL] Falha ao enviar ID 0x%03X", (unsigned int)id);
    }
}

// ============= HTTP & JSON PARSING =============

static bool json_get_bool(const char *json, const char *key, bool default_val) {
    char search[32];
    snprintf(search, sizeof(search), "\"%s\":true", key);
    if (strstr(json, search)) return true;
    
    snprintf(search, sizeof(search), "\"%s\":false", key);
    if (strstr(json, search)) return false;
    
    return default_val;
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_DATA && !esp_http_client_is_chunked_response(evt->client)) {
        if (http_len + evt->data_len < sizeof(http_buffer) - 1) {
            memcpy(http_buffer + http_len, evt->data, evt->data_len);
            http_len += evt->data_len;
            http_buffer[http_len] = '\0';
        }
    }
    return ESP_OK;
}

static void http_sincronizar(void)
{
    // ==========================================================
    // 1. POST: Enviar dados ao servidor
    // ==========================================================
    
    if (xSemaphoreTake(mutex_sistema, pdMS_TO_TICKS(100)) == pdTRUE) {
        char json_payload[256];
        
        // Monta o JSON
        snprintf(json_payload, sizeof(json_payload), 
            "{\"temperatura\":%.2f,\"pressao\":%.2f,\"rpm1\":%d,\"rpm2\":%d}", 
            sistema.temperatura, sistema.pressao, sistema.rpm_motor1, sistema.rpm_motor2);
        
        xSemaphoreGive(mutex_sistema);

        // LOGS DETALHADOS PARA DEBUG ------
        ESP_LOGW(TAG, "--------------------------------------------------");
        ESP_LOGW(TAG, ">> [HTTP TX] Enviando JSON ao Servidor:");
        ESP_LOGW(TAG, "%s", json_payload);
        ESP_LOGW(TAG, "--------------------------------------------------");
        // ---------------------------------

        char url[64];
        snprintf(url, sizeof(url), "http://%s:%d/api/dados", SERVER_IP, SERVER_PORT);
        
        esp_http_client_config_t config_post = { .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 4000 };
        esp_http_client_handle_t client = esp_http_client_init(&config_post);
        
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_post_field(client, json_payload, strlen(json_payload));
        
        esp_err_t err = esp_http_client_perform(client);
        if (err == ESP_OK) {
            int status_code = esp_http_client_get_status_code(client);
            ESP_LOGI(TAG, "[HTTP] POST Status = %d", status_code);
        } else {
            ESP_LOGE(TAG, "[HTTP] Falha no POST: %s", esp_err_to_name(err));
        }
        esp_http_client_cleanup(client);
    }

    // ==========================================================
    // 2. GET: Buscar comandos
    // ==========================================================
    
    http_len = 0;
    http_buffer[0] = '\0';
    char url_cmd[64];
    snprintf(url_cmd, sizeof(url_cmd), "http://%s:%d/api/comando", SERVER_IP, SERVER_PORT);

    esp_http_client_config_t config_get = { 
        .url = url_cmd, 
        .method = HTTP_METHOD_GET, 
        .event_handler = http_event_handler,
        .timeout_ms = 4000 
    };
    esp_http_client_handle_t client_get = esp_http_client_init(&config_get);
    
    if (esp_http_client_perform(client_get) == ESP_OK) {
        // Parse manual do JSON
        bool server_v1 = json_get_bool(http_buffer, "valvula1", cmd_valvula1);
        bool server_v2 = json_get_bool(http_buffer, "valvula2", cmd_valvula2);
        bool server_m1 = json_get_bool(http_buffer, "motor1", cmd_motor1);
        bool server_m2 = json_get_bool(http_buffer, "motor2", cmd_motor2);

        // NÓ 1 (Válvulas)
        if (server_v1 != cmd_valvula1 || server_v2 != cmd_valvula2) {
            cmd_valvula1 = server_v1;
            cmd_valvula2 = server_v2;
            ESP_LOGI(TAG, "[CMD UPDATE] Válvulas alteradas -> V1:%d V2:%d", cmd_valvula1, cmd_valvula2);
            enviar_comando_can(CAN_ID_CMD_NO1, cmd_valvula1, cmd_valvula2);
        }

        // NÓ 2 (Motores)
        if (server_m1 != cmd_motor1 || server_m2 != cmd_motor2) {
            cmd_motor1 = server_m1;
            cmd_motor2 = server_m2;
            ESP_LOGI(TAG, "[CMD UPDATE] Motores alterados -> M1:%d M2:%d", cmd_motor1, cmd_motor2);
            enviar_comando_can(CAN_ID_CMD_NO2, cmd_motor1, cmd_motor2);
        }
    }
    esp_http_client_cleanup(client_get);
}

// ============= TASKS =============

static void task_can_rx(void *pvParameters)
{
    twai_message_t rx_msg;
    while (1) {
        if (twai_receive(&rx_msg, pdMS_TO_TICKS(100)) == ESP_OK) {
            if (xSemaphoreTake(mutex_sistema, pdMS_TO_TICKS(50)) == pdTRUE) {
                switch (rx_msg.identifier) {
                    // --- NÓ 1 ---
                    case CAN_ID_NO1_TEMP:
                        memcpy(&sistema.temperatura, rx_msg.data, sizeof(float));
                        ESP_LOGI(TAG, "<< [CAN RX] Nó 1 Temp: %.2f", sistema.temperatura);
                        break;
                    case CAN_ID_NO1_PRESS:
                        memcpy(&sistema.pressao, rx_msg.data, sizeof(float));
                        ESP_LOGI(TAG, "<< [CAN RX] Nó 1 Pressao: %.2f", sistema.pressao);
                        break;
                    
                    // --- NÓ 2 ---
                    case CAN_ID_NO2_RPM1:
                        sistema.rpm_motor1 = rx_msg.data[0] | (rx_msg.data[1] << 8);
                        ESP_LOGI(TAG, "<< [CAN RX] Nó 2 RPM1: %d", sistema.rpm_motor1);
                        break;
                    case CAN_ID_NO2_RPM2:
                        sistema.rpm_motor2 = rx_msg.data[0] | (rx_msg.data[1] << 8);
                        ESP_LOGI(TAG, "<< [CAN RX] Nó 2 RPM2: %d", sistema.rpm_motor2);
                        break;
                }
                xSemaphoreGive(mutex_sistema);
            }
        }
    }
}

static void task_http_manager(void *pvParameters)
{
    ESP_LOGI(TAG, "Aguardando conexao WiFi...");
    xEventGroupWaitBits(wifi_event_group, WIFI_CONNECTED_BIT, pdFALSE, pdFALSE, portMAX_DELAY);
    ESP_LOGI(TAG, "WiFi Conectado! Iniciando loops HTTP...");
    
    while (1) {
        http_sincronizar();
        // Aumentei um pouco o delay para dar tempo de ler os logs com calma (3 segundos)
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

// ============= SETUP WIFI =============
static void wifi_event_handler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) esp_wifi_connect();
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) esp_wifi_connect();
    else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
}

static void wifi_init(void) {
    wifi_event_group = xEventGroupCreate();
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL);
    wifi_config_t wifi_config = { .sta = { .ssid = WIFI_SSID, .password = WIFI_PASSWORD } };
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    esp_wifi_start();
}

// ============= MAIN =============

void app_main(void)
{
    ESP_LOGI(TAG, "=== GATEWAY CENTRAL (DEBUG VERSION) ===");
    nvs_flash_init();
    mutex_sistema = xSemaphoreCreateMutex();
    wifi_init();

    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(TX_GPIO, RX_GPIO, TWAI_MODE_NORMAL);
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_1MBITS();
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    twai_driver_install(&g_config, &t_config, &f_config);
    twai_start();

    xTaskCreate(task_can_rx, "can_rx", 4096, NULL, 10, NULL);
    xTaskCreate(task_http_manager, "http_mgr", 8192, NULL, 5, NULL);
}
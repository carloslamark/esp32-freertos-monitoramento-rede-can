/*
 * NÓ 5 - GATEWAY CAN → SERVIDOR
 * Controle individual de válvulas V1 e V2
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
#include "soc/soc.h"
#include "soc/rtc_cntl_reg.h"

#define TAG "NO5"

#define WIFI_SSID           "larcos"
#define WIFI_PASSWORD       "12345678"
#define SERVER_IP           "18.116.33.88"
#define SERVER_PORT         3000

// INTERVALOS AJUSTADOS
#define INTERVALO_ENVIO_MS      5000   // Envia dados a cada 5s
#define INTERVALO_COMANDO_MS    1000   // Busca comandos a cada 1s (era 3s)

#define TX_GPIO 21
#define RX_GPIO 22

#define CAN_ID_NO1_TEMPERATURA      0x101
#define CAN_ID_NO1_PRESSAO          0x102
#define CAN_ID_NO1_STATUS_VALVULAS  0x103
#define CAN_ID_CMD_VALVULAS         0x501

#define CAN_MAX_TENTATIVAS          5

static EventGroupHandle_t wifi_event_group;
#define WIFI_CONNECTED_BIT  BIT0

typedef struct {
    float temperatura;
    float pressao;
    bool atualizado;
} DadosSensores_t;

static DadosSensores_t sensores = {0};
static SemaphoreHandle_t mutex_sensores;
static volatile bool cmd_valvula1 = false;
static volatile bool cmd_valvula2 = false;
static volatile bool reenviar_comando = false;

static char http_response[256];
static int http_response_len;

// ============= CAN =============

static void can_reiniciar_driver(void)
{
    twai_stop();
    twai_driver_uninstall();
    vTaskDelay(pdMS_TO_TICKS(100));
    
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(TX_GPIO, RX_GPIO, TWAI_MODE_NORMAL);
    g_config.rx_queue_len = 20;
    g_config.tx_queue_len = 5;
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_1MBITS();
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    
    if (twai_driver_install(&g_config, &t_config, &f_config) == ESP_OK) {
        twai_start();
    }
}

static void enviar_comando_valvulas(void)
{
    twai_message_t msg;
    twai_status_info_t status;
    
    memset(&msg, 0, sizeof(msg));
    msg.identifier = CAN_ID_CMD_VALVULAS;
    msg.data_length_code = 2;
    msg.data[0] = cmd_valvula1 ? 1 : 0;
    msg.data[1] = cmd_valvula2 ? 1 : 0;
    
    for (int i = 0; i < CAN_MAX_TENTATIVAS; i++) {
        twai_get_status_info(&status);
        
        if (status.state == TWAI_STATE_BUS_OFF) {
            twai_initiate_recovery();
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        
        if (status.state == TWAI_STATE_STOPPED) {
            can_reiniciar_driver();
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        
        if (status.state == TWAI_STATE_RECOVERING) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        
        if (status.state == TWAI_STATE_RUNNING) {
            esp_err_t ret = twai_transmit(&msg, pdMS_TO_TICKS(100));
            
            if (ret == ESP_OK) {
                ESP_LOGI(TAG, "[TX] V1=%d V2=%d", msg.data[0], msg.data[1]);
                reenviar_comando = false;
                return;
            }
            
            twai_clear_transmit_queue();
        }
        
        // Backoff após falha
        vTaskDelay(pdMS_TO_TICKS(50 + (i * 50)));
    }
    
    reenviar_comando = true;
}

// ============= WIFI =============

static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                               int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT) {
        if (event_id == WIFI_EVENT_STA_START) {
            esp_wifi_connect();
        } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
            xEventGroupClearBits(wifi_event_group, WIFI_CONNECTED_BIT);
            esp_wifi_connect();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init(void)
{
    wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_config = { .sta = { .ssid = WIFI_SSID, .password = WIFI_PASSWORD } };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_max_tx_power(40);
}

// ============= HTTP =============

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_DATA && !esp_http_client_is_chunked_response(evt->client)) {
        if (http_response_len + evt->data_len < sizeof(http_response) - 1) {
            memcpy(http_response + http_response_len, evt->data, evt->data_len);
            http_response_len += evt->data_len;
            http_response[http_response_len] = '\0';
        }
    }
    return ESP_OK;
}

static void http_buscar_estado_inicial(void)
{
    http_response_len = 0;
    http_response[0] = '\0';
    
    char url[64];
    snprintf(url, sizeof(url), "http://%s:%d/api/comando", SERVER_IP, SERVER_PORT);
    
    esp_http_client_config_t config = { .url = url, .method = HTTP_METHOD_GET, .timeout_ms = 5000, .event_handler = http_event_handler };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return;
    
    if (esp_http_client_perform(client) == ESP_OK && esp_http_client_get_status_code(client) == 200) {
        if (strstr(http_response, "\"valvula1\":true")) cmd_valvula1 = true;
        else if (strstr(http_response, "\"valvula1\":false")) cmd_valvula1 = false;
        
        if (strstr(http_response, "\"valvula2\":true")) cmd_valvula2 = true;
        else if (strstr(http_response, "\"valvula2\":false")) cmd_valvula2 = false;
        
        ESP_LOGI(TAG, "[INIT] V1=%d V2=%d", cmd_valvula1, cmd_valvula2);
        enviar_comando_valvulas();
    }
    
    esp_http_client_cleanup(client);
}

static void http_enviar_dados(void)
{
    if (xSemaphoreTake(mutex_sensores, pdMS_TO_TICKS(100)) != pdTRUE) return;
    if (!sensores.atualizado) { xSemaphoreGive(mutex_sensores); return; }
    
    float temp = sensores.temperatura;
    float press = sensores.pressao;
    sensores.atualizado = false;
    xSemaphoreGive(mutex_sensores);
    
    char json[128];
    snprintf(json, sizeof(json), "{\"temperatura\":%.2f,\"pressao\":%.2f}", temp, press);
    
    char url[64];
    snprintf(url, sizeof(url), "http://%s:%d/api/dados", SERVER_IP, SERVER_PORT);
    
    esp_http_client_config_t config = { .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 5000 };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return;
    
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, json, strlen(json));
    esp_http_client_perform(client);
    esp_http_client_cleanup(client);
}

static void http_buscar_comando(void)
{
    http_response_len = 0;
    http_response[0] = '\0';
    
    char url[64];
    snprintf(url, sizeof(url), "http://%s:%d/api/comando", SERVER_IP, SERVER_PORT);
    
    esp_http_client_config_t config = { .url = url, .method = HTTP_METHOD_GET, .timeout_ms = 5000, .event_handler = http_event_handler };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return;
    
    if (esp_http_client_perform(client) == ESP_OK && esp_http_client_get_status_code(client) == 200) {
        bool novo_v1 = cmd_valvula1;
        bool novo_v2 = cmd_valvula2;
        
        if (strstr(http_response, "\"valvula1\":true")) novo_v1 = true;
        else if (strstr(http_response, "\"valvula1\":false")) novo_v1 = false;
        
        if (strstr(http_response, "\"valvula2\":true")) novo_v2 = true;
        else if (strstr(http_response, "\"valvula2\":false")) novo_v2 = false;
        
        if (novo_v1 != cmd_valvula1 || novo_v2 != cmd_valvula2) {
            cmd_valvula1 = novo_v1;
            cmd_valvula2 = novo_v2;
            ESP_LOGW(TAG, "[CMD] V1=%d V2=%d", cmd_valvula1, cmd_valvula2);
            enviar_comando_valvulas();
        }
    }
    esp_http_client_cleanup(client);
}

// ============= TASKS =============

static void task_can_rx(void *pvParameters)
{
    twai_message_t rx_msg;
    
    while (1) {
        if (twai_receive(&rx_msg, pdMS_TO_TICKS(100)) == ESP_OK) {
            if (xSemaphoreTake(mutex_sensores, pdMS_TO_TICKS(50)) == pdTRUE) {
                switch (rx_msg.identifier) {
                    case CAN_ID_NO1_TEMPERATURA:
                        memcpy(&sensores.temperatura, rx_msg.data, sizeof(float));
                        sensores.atualizado = true;
                        break;
                    case CAN_ID_NO1_PRESSAO:
                        memcpy(&sensores.pressao, rx_msg.data, sizeof(float));
                        sensores.atualizado = true;
                        break;
                }
                xSemaphoreGive(mutex_sensores);
            }
        } else {
            twai_status_info_t status;
            if (twai_get_status_info(&status) == ESP_OK) {
                if (status.state == TWAI_STATE_BUS_OFF) {
                    twai_initiate_recovery();
                    vTaskDelay(pdMS_TO_TICKS(500));
                } else if (status.state == TWAI_STATE_STOPPED) {
                    can_reiniciar_driver();
                }
                
                if (reenviar_comando && status.state == TWAI_STATE_RUNNING) {
                    vTaskDelay(pdMS_TO_TICKS(200));
                    enviar_comando_valvulas();
                }
            }
        }
    }
}

static void task_http(void *pvParameters)
{
    xEventGroupWaitBits(wifi_event_group, WIFI_CONNECTED_BIT, pdFALSE, pdFALSE, portMAX_DELAY);
    
    vTaskDelay(pdMS_TO_TICKS(1000));
    http_buscar_estado_inicial();
    
    TickType_t ultimo_envio = xTaskGetTickCount();
    TickType_t ultima_busca = xTaskGetTickCount();
    
    while (1) {
        TickType_t agora = xTaskGetTickCount();
        
        // Busca comandos a cada 1s (PRIORIDADE)
        if ((agora - ultima_busca) >= pdMS_TO_TICKS(INTERVALO_COMANDO_MS)) {
            http_buscar_comando();
            ultima_busca = xTaskGetTickCount();
        }
        
        // Envia dados a cada 5s
        if ((agora - ultimo_envio) >= pdMS_TO_TICKS(INTERVALO_ENVIO_MS)) {
            http_enviar_dados();
            ultimo_envio = xTaskGetTickCount();
        }
        
        // Delay curto entre iterações
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

// ============= MAIN =============

void app_main(void)
{
    WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);
    vTaskDelay(pdMS_TO_TICKS(500));
    
    ESP_LOGI(TAG, "=== NO5 GATEWAY ===");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    mutex_sensores = xSemaphoreCreateMutex();

    wifi_init();
    
    EventBits_t bits = xEventGroupWaitBits(wifi_event_group, WIFI_CONNECTED_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(15000));
    vTaskDelay(pdMS_TO_TICKS(2000));

    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(TX_GPIO, RX_GPIO, TWAI_MODE_NORMAL);
    g_config.rx_queue_len = 20;
    g_config.tx_queue_len = 5;
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_1MBITS();
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g_config, &t_config, &f_config) == ESP_OK) {
        twai_start();
        xTaskCreate(task_can_rx, "can_rx", 4096, NULL, 10, NULL);
        if (bits & WIFI_CONNECTED_BIT) {
            xTaskCreate(task_http, "http", 6144, NULL, 5, NULL);
        }
    }
}
/*
 * NÓ 1 - SENSORES COM CONTROLE DE EMISSÃO
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/twai.h"
#include "esp_log.h"
#include "esp_random.h"
#include <string.h>

#define TAG "NO1"

#define TX_GPIO 21
#define RX_GPIO 22

#define CAN_ID_TEMPERATURA      0x101
#define CAN_ID_PRESSAO          0x102
#define CAN_ID_STATUS_VALVULAS  0x103
#define CAN_ID_CMD_VALVULAS     0x501

#define TX_TIMEOUT_MS           500
#define TX_RETRY_COUNT          3
#define TX_INTER_MSG_DELAY_MS   50
#define TX_CYCLE_DELAY_MS       2000

// Estado com volatile para acesso entre tasks
static volatile bool valvula1 = false;
static volatile bool valvula2 = false;
static volatile bool emissao_ativa = false;

static float temperatura = 25.0f;
static float pressao = 1.0f;

// ============= FUNÇÕES AUXILIARES =============

static float gerar_temperatura(void)
{
    return 15.0f + ((float)(esp_random() % 3001) / 100.0f);
}

static float gerar_pressao(void)
{
    return 0.5f + ((float)(esp_random() % 951) / 100.0f);
}

static esp_err_t can_transmit_safe(twai_message_t *msg)
{
    twai_status_info_t status;
    
    for (int i = 0; i < TX_RETRY_COUNT; i++) {
        if (twai_get_status_info(&status) != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        
        if (status.state == TWAI_STATE_BUS_OFF) {
            twai_initiate_recovery();
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        
        if (status.state == TWAI_STATE_RECOVERING) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        
        if (status.state == TWAI_STATE_RUNNING) {
            if (twai_transmit(msg, pdMS_TO_TICKS(TX_TIMEOUT_MS)) == ESP_OK) {
                return ESP_OK;
            }
            twai_clear_transmit_queue();
        }
        
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    
    return ESP_FAIL;
}

// ============= TASK DE RECEPÇÃO (PRIORIDADE ALTA) =============

static void task_receber_comandos(void *pvParameters)
{
    twai_message_t rx_msg;
    
    while (1) {
        if (twai_receive(&rx_msg, pdMS_TO_TICKS(50)) == ESP_OK) {
            
            if (rx_msg.identifier == CAN_ID_CMD_VALVULAS && rx_msg.data_length_code >= 2) {
                
                bool v1 = (rx_msg.data[0] != 0);
                bool v2 = (rx_msg.data[1] != 0);
                
                valvula1 = v1;
                valvula2 = v2;
                emissao_ativa = (v1 || v2);
                
                ESP_LOGI(TAG, "[RX] V1=%d V2=%d -> Emissao=%d", v1, v2, emissao_ativa);
            }
        }
    }
}

// ============= TASK DE ENVIO (PRIORIDADE NORMAL) =============

static void task_enviar_sensores(void *pvParameters)
{
    twai_message_t msg;
    uint32_t ciclo = 0;
    
    vTaskDelay(pdMS_TO_TICKS(2000));
    
    while (1) {
        if (!emissao_ativa) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        
        ciclo++;
        
        temperatura = gerar_temperatura();
        pressao = gerar_pressao();
        
        bool v1_atual = valvula1;
        bool v2_atual = valvula2;
        
        ESP_LOGI(TAG, "[TX] Ciclo %lu: T=%.1f P=%.2f V1=%d V2=%d", 
                 ciclo, temperatura, pressao, v1_atual, v2_atual);
        
        // TEMPERATURA (0x101)
        memset(&msg, 0, sizeof(msg));
        msg.identifier = CAN_ID_TEMPERATURA;
        msg.data_length_code = 4;
        memcpy(msg.data, &temperatura, sizeof(float));
        can_transmit_safe(&msg);
        
        vTaskDelay(pdMS_TO_TICKS(TX_INTER_MSG_DELAY_MS));
        
        // PRESSÃO (0x102)
        memset(&msg, 0, sizeof(msg));
        msg.identifier = CAN_ID_PRESSAO;
        msg.data_length_code = 4;
        memcpy(msg.data, &pressao, sizeof(float));
        can_transmit_safe(&msg);
        
        vTaskDelay(pdMS_TO_TICKS(TX_INTER_MSG_DELAY_MS));
        
        // STATUS VÁLVULAS (0x103)
        memset(&msg, 0, sizeof(msg));
        msg.identifier = CAN_ID_STATUS_VALVULAS;
        msg.data_length_code = 2;
        msg.data[0] = v1_atual ? 1 : 0;
        msg.data[1] = v2_atual ? 1 : 0;
        can_transmit_safe(&msg);
        
        vTaskDelay(pdMS_TO_TICKS(TX_CYCLE_DELAY_MS));
    }
}

// ============= MAIN =============

void app_main(void)
{
    ESP_LOGI(TAG, "=== NO1 SENSORES ===");
    
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(TX_GPIO, RX_GPIO, TWAI_MODE_NORMAL);
    g_config.tx_queue_len = 10;
    g_config.rx_queue_len = 10;
    
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_1MBITS();
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g_config, &t_config, &f_config) != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao instalar TWAI");
        return;
    }

    if (twai_start() != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao iniciar TWAI");
        return;
    }
    
    ESP_LOGI(TAG, "CAN OK");

    xTaskCreate(task_receber_comandos, "rx_cmd", 3072, NULL, 10, NULL);
    xTaskCreate(task_enviar_sensores, "tx_sens", 3072, NULL, 5, NULL);
}
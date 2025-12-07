/*
 * NÓ 2 - MOTORES E ROTAÇÃO (Estilo robusto do Nó 1)
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/twai.h"
#include "esp_log.h"
#include "esp_random.h"
#include <string.h>

#define TAG "NO2"

#define TX_GPIO 21
#define RX_GPIO 22

// IDs definidos
#define CAN_ID_ROTACAO_M1       0x201
#define CAN_ID_ROTACAO_M2       0x202
#define CAN_ID_STATUS_MOTORES   0x203
#define CAN_ID_CMD_MOTORES      0x502 // Recebido do Nó 5

// Configurações de Transmissão (Iguais ao Nó 1)
#define TX_TIMEOUT_MS           500
#define TX_RETRY_COUNT          3
#define TX_INTER_MSG_DELAY_MS   50
#define TX_CYCLE_DELAY_MS       1000

// Estado com volatile para acesso seguro entre tasks
static volatile bool motor1_ligado = false;
static volatile bool motor2_ligado = false;

static uint16_t rpm_motor1 = 0;
static uint16_t rpm_motor2 = 0;

// ============= FUNÇÕES AUXILIARES =============

static uint16_t gerar_rpm(bool ligado)
{
    if (!ligado) return 0;
    // Gera entre 800 e 3000 RPM
    return (uint16_t)(800 + (esp_random() % 2201));
}

// Função de envio seguro (Idêntica ao Nó 1 para padronização)
static esp_err_t can_transmit_safe(twai_message_t *msg)
{
    twai_status_info_t status;
    
    for (int i = 0; i < TX_RETRY_COUNT; i++) {
        twai_get_status_info(&status);
        
        if (status.state == TWAI_STATE_BUS_OFF) {
            twai_initiate_recovery();
            vTaskDelay(pdMS_TO_TICKS(500));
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
            
            // Filtra comando específico para este nó (0x502)
            if (rx_msg.identifier == CAN_ID_CMD_MOTORES && rx_msg.data_length_code >= 2) {
                
                bool m1 = (rx_msg.data[0] != 0);
                bool m2 = (rx_msg.data[1] != 0);
                
                motor1_ligado = m1;
                motor2_ligado = m2;
                
                ESP_LOGI(TAG, "[RX CMD] M1=%d M2=%d", m1, m2);
            }
        }
    }
}

// ============= TASK DE ENVIO (PRIORIDADE NORMAL) =============

static void task_enviar_sensores(void *pvParameters)
{
    twai_message_t msg;
    
    vTaskDelay(pdMS_TO_TICKS(2000));
    
    while (1) {
        // Atualiza simulação
        rpm_motor1 = gerar_rpm(motor1_ligado);
        rpm_motor2 = gerar_rpm(motor2_ligado);
        
        ESP_LOGI(TAG, "[TX] RPM1=%d RPM2=%d | M1=%d M2=%d", 
                 rpm_motor1, rpm_motor2, motor1_ligado, motor2_ligado);
        
        // --- ENVIA RPM MOTOR 1 (0x201) ---
        memset(&msg, 0, sizeof(msg));
        msg.identifier = CAN_ID_ROTACAO_M1;
        msg.data_length_code = 2;
        // Little Endian
        msg.data[0] = rpm_motor1 & 0xFF;
        msg.data[1] = (rpm_motor1 >> 8) & 0xFF;
        can_transmit_safe(&msg);
        
        vTaskDelay(pdMS_TO_TICKS(TX_INTER_MSG_DELAY_MS));
        
        // --- ENVIA RPM MOTOR 2 (0x202) ---
        memset(&msg, 0, sizeof(msg));
        msg.identifier = CAN_ID_ROTACAO_M2;
        msg.data_length_code = 2;
        msg.data[0] = rpm_motor2 & 0xFF;
        msg.data[1] = (rpm_motor2 >> 8) & 0xFF;
        can_transmit_safe(&msg);

        vTaskDelay(pdMS_TO_TICKS(TX_INTER_MSG_DELAY_MS));

        // --- ENVIA STATUS MOTORES (0x203) ---
        // Opcional, mas útil para o Gateway confirmar se o comando foi acatado
        memset(&msg, 0, sizeof(msg));
        msg.identifier = CAN_ID_STATUS_MOTORES;
        msg.data_length_code = 2;
        msg.data[0] = motor1_ligado ? 1 : 0;
        msg.data[1] = motor2_ligado ? 1 : 0;
        can_transmit_safe(&msg);
        
        vTaskDelay(pdMS_TO_TICKS(TX_CYCLE_DELAY_MS));
    }
}

// ============= MAIN =============

void app_main(void)
{
    ESP_LOGI(TAG, "=== NO2 MOTORES INICIADO ===");
    
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(TX_GPIO, RX_GPIO, TWAI_MODE_NORMAL);
    g_config.tx_queue_len = 10;
    g_config.rx_queue_len = 10;
    
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_1MBITS();
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g_config, &t_config, &f_config) == ESP_OK) {
        twai_start();
        ESP_LOGI(TAG, "CAN Driver OK");
        
        xTaskCreate(task_receber_comandos, "rx_cmd", 3072, NULL, 10, NULL);
        xTaskCreate(task_enviar_sensores, "tx_rpm", 3072, NULL, 5, NULL);
    } else {
        ESP_LOGE(TAG, "Erro CAN Driver");
    }
}
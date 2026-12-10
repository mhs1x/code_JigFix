#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "nvs_flash.h"

static const char *TAG = "JIGFIX_FILHO";

// ============================================================
// AJUSTAR CONFORME O PINOUT REAL DO ESP32 NA PLACA VERMELHA (DUT)
// ============================================================
#define FILHO_RELE_1_GPIO       GPIO_NUM_25   // Exemplo: ajustar para o pino real do relé 1
#define FILHO_RELE_2_GPIO       GPIO_NUM_26   // Exemplo: ajustar para o pino real do relé 2
#define FILHO_LED_LOCAL_GPIO    GPIO_NUM_2    // Exemplo: indicador local da placa sob teste

typedef enum {
    FILHO_IDLE = 0,
    FILHO_EXEC_AZUL,
    FILHO_EXEC_VERDE,
    FILHO_EXEC_AMARELO,
    FILHO_EXEC_ROSA,
    FILHO_EXEC_LARANJA,
    FILHO_RESPONDER
} filho_estado_t;

// ============================================================
// ENVIO DE RESPOSTA VIA BLUETOOTH (SUBSTITUIR PELA STACK BT)
// ============================================================
static void bt_filho_enviar(const char *msg)
{
    // TODO: Enviar 'msg' (com '\n') via Bluetooth (SPP / BLE) para o ESP Pai
    ESP_LOGI(TAG, "[BT -> PAI] %s", msg);
}

// ============================================================
// EXECUÇÃO POR SETOR NO ESP FILHO
// ============================================================
static void tratar_comando(const char *cmd, char *resp, size_t tam_resp)
{
    if (strcmp(cmd, "CMD:AZUL:CHECK") == 0) {
        snprintf(resp, tam_resp, "RES:AZUL:BOOT=OK:V33=OK");
    }
    else if (strncmp(cmd, "CMD:VERDE:CH=", 13) == 0) {
        int ch = atoi(cmd + 13);
        // TODO: Ler entrada/sinal correspondente ao canal 'ch' na placa de desenvolvimento
        int estado_lido = 1;
        snprintf(resp, tam_resp, "RES:VERDE:CH=%d:VAL=%d", ch, estado_lido);
    }
    else if (strncmp(cmd, "CMD:AMARELO:OUT=", 16) == 0) {
        int out_idx = atoi(cmd + 16);
        // TODO: Acionar/testar saída/relé 'out_idx' (ex.: RELE_1 / RELE_2) na placa
        (void)out_idx;
        snprintf(resp, tam_resp, "RES:AMARELO:OUT=%d:OK=1", out_idx);
    }
    else if (strcmp(cmd, "CMD:ROSA:SCAN") == 0) {
        // TODO: Ler/varrer chaves/matriz no lado do ESP Filho e reportar estado
        snprintf(resp, tam_resp, "RES:ROSA:KEY=NONE:OK=1");
    }
    else if (strcmp(cmd, "CMD:LARANJA:LCD") == 0) {
        // TODO: Inicializar/escrever padrão no LCD e verificar resposta/ajuste
        snprintf(resp, tam_resp, "RES:LARANJA:LCD=OK");
    }
    else {
        snprintf(resp, tam_resp, "RES:ERR:UNKNOWN_CMD");
    }
}

static void init_hw_filho(void)
{
    gpio_config_t out_conf = {
        .pin_bit_mask = (1ULL << FILHO_RELE_1_GPIO) |
                        (1ULL << FILHO_RELE_2_GPIO) |
                        (1ULL << FILHO_LED_LOCAL_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&out_conf);

    // Garante relés e saídas desligados na partida
    gpio_set_level(FILHO_RELE_1_GPIO, 0);
    gpio_set_level(FILHO_RELE_2_GPIO, 0);
    gpio_set_level(FILHO_LED_LOCAL_GPIO, 0);
}

void app_main(void)
{
    nvs_flash_init();
    init_hw_filho();

    filho_estado_t estado = FILHO_IDLE;
    char cmd_buf[128] = {0};
    char resp_buf[128] = {0};

    ESP_LOGI(TAG, "ESP Filho iniciado. Aguardando comandos via Bluetooth...");

    while (true) {
        switch (estado) {
            case FILHO_IDLE:
                // TODO: Ler linha recebida via Bluetooth em 'cmd_buf' (com timeout curto)
                if (cmd_buf[0] != '\0') {
                    ESP_LOGI(TAG, "[BT <- PAI] %s", cmd_buf);
                    if (strncmp(cmd_buf, "CMD:AZUL", 8) == 0) {
                        estado = FILHO_EXEC_AZUL;
                    } else if (strncmp(cmd_buf, "CMD:VERDE", 9) == 0) {
                        estado = FILHO_EXEC_VERDE;
                    } else if (strncmp(cmd_buf, "CMD:AMARELO", 11) == 0) {
                        estado = FILHO_EXEC_AMARELO;
                    } else if (strncmp(cmd_buf, "CMD:ROSA", 8) == 0) {
                        estado = FILHO_EXEC_ROSA;
                    } else if (strncmp(cmd_buf, "CMD:LARANJA", 11) == 0) {
                        estado = FILHO_EXEC_LARANJA;
                    } else {
                        estado = FILHO_RESPONDER;
                    }
                }
                break;

            case FILHO_EXEC_AZUL:
            case FILHO_EXEC_VERDE:
            case FILHO_EXEC_AMARELO:
            case FILHO_EXEC_ROSA:
            case FILHO_EXEC_LARANJA:
                tratar_comando(cmd_buf, resp_buf, sizeof(resp_buf));
                estado = FILHO_RESPONDER;
                break;

            case FILHO_RESPONDER:
                bt_filho_enviar(resp_buf);
                cmd_buf[0] = '\0';
                resp_buf[0] = '\0';
                estado = FILHO_IDLE;
                break;
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
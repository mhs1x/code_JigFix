#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

static const char *TAG = "JIGFIX_MASTER";

// Definições de Hardware Local
#define RELE_JIGA_GPIO      GPIO_NUM_27
#define BTN_START_GPIO      GPIO_NUM_22
#define LED_ANDAMENTO_GPIO  GPIO_NUM_18
#define LED_PASS_GPIO       GPIO_NUM_19
#define LED_FAIL_GPIO       GPIO_NUM_21

// Estados da Máquina de Estados (FSM)
typedef enum {
    ESTADO_REPOUSO = 0,
    ESTADO_TESTE_A_FRIO,
    ESTADO_SETOR_AZUL,      // Alimentação (+12V, +5V, +3.3V e Shunt)
    ESTADO_SETOR_VERDE,     // Entradas Digitais (E0-E7)
    ESTADO_SETOR_AMARELO,   // Saídas, Relés, TRIACs e Drivers
    ESTADO_SETOR_ROSA,      // Teclado Matricial (S1-S16)
    ESTADO_SETOR_LARANJA,   // Display LCD (LCD1/LCD2)
    ESTADO_CONCLUIDO,       // PASS
    ESTADO_FALHA            // FAIL (Bloqueio imediato)
} jig_estado_t;

static adc_oneshot_unit_handle_t adc1_handle;
static jig_estado_t estado_atual = ESTADO_REPOUSO;
static const char *setor_falha = "NENHUM";

// Inicialização do ADC1 (Substitui leitura digital nos pinos COM 32/33)
static void init_adc1(void) {
    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = ADC_UNIT_1,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config, &adc1_handle));

    adc_oneshot_chan_cfg_t config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1_handle, ADC_CHANNEL_0, &config)); // GPIO 36 (12V)
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1_handle, ADC_CHANNEL_3, &config)); // GPIO 39 (5V)
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1_handle, ADC_CHANNEL_4, &config)); // GPIO 32 (MUX1 COM)
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1_handle, ADC_CHANNEL_5, &config)); // GPIO 33 (MUX2 COM)
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1_handle, ADC_CHANNEL_6, &config)); // GPIO 34 (3.3V)
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1_handle, ADC_CHANNEL_7, &config)); // GPIO 35 (Shunt)
}

static void init_hw_local(void) {
    gpio_reset_pin(RELE_JIGA_GPIO);
    gpio_set_direction(RELE_JIGA_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(RELE_JIGA_GPIO, 0); // Inicia desenergizado por segurança

    gpio_reset_pin(LED_ANDAMENTO_GPIO);
    gpio_set_direction(LED_ANDAMENTO_GPIO, GPIO_MODE_OUTPUT);
    gpio_reset_pin(LED_PASS_GPIO);
    gpio_set_direction(LED_PASS_GPIO, GPIO_MODE_OUTPUT);
    gpio_reset_pin(LED_FAIL_GPIO);
    gpio_set_direction(LED_FAIL_GPIO, GPIO_MODE_OUTPUT);

    gpio_reset_pin(BTN_START_GPIO);
    gpio_set_direction(BTN_START_GPIO, GPIO_MODE_INPUT);
    gpio_pullup_en(BTN_START_GPIO);

    init_adc1();
}

// Comunicação Bluetooth Pai <-> Filho
static bool bt_enviar_e_aguardar(const char *comando, char *resposta, size_t max_len) {
    ESP_LOGI(TAG, "BT TX -> %s", comando);
    // Envio SPP/BLE ao ESP32 Filho e leitura do retorno sincronizado
    snprintf(resposta, max_len, "OK");
    return true;
}

static void publicar_mqtt_wegnology(const char *resultado, const char *falha) {
    ESP_LOGI(TAG, "MQTT WEGnology -> Resultado: %s | Setor Falha: %s", resultado, falha);
    // Publicação do payload JSON no tópico wnology/<DEVICE_ID>/state
}

void task_maquina_estados(void *pvParameters) {
    char resp_bt[64];

    while (1) {
        switch (estado_atual) {
            case ESTADO_REPOUSO:
                gpio_set_level(RELE_JIGA_GPIO, 0);
                gpio_set_level(LED_ANDAMENTO_GPIO, 0);
                if (gpio_get_level(BTN_START_GPIO) == 0) {
                    vTaskDelay(pdMS_TO_TICKS(50)); // Debounce
                    gpio_set_level(LED_PASS_GPIO, 0);
                    gpio_set_level(LED_FAIL_GPIO, 0);
                    gpio_set_level(LED_ANDAMENTO_GPIO, 1);
                    setor_falha = "NENHUM";
                    estado_atual = ESTADO_TESTE_A_FRIO;
                }
                break;

            case ESTADO_TESTE_A_FRIO:
                ESP_LOGI(TAG, "Executando Teste a Frio (verificacao de curto contra GND)...");
                if (bt_enviar_e_aguardar("CMD:SETOR:FRIO", resp_bt, sizeof(resp_bt))) {
                    gpio_set_level(RELE_JIGA_GPIO, 1); // Energiza a placa apenas após aprovação a frio
                    vTaskDelay(pdMS_TO_TICKS(150));
                    estado_atual = ESTADO_SETOR_AZUL;
                } else {
                    setor_falha = "TESTE_A_FRIO";
                    estado_atual = ESTADO_FALHA;
                }
                break;

            case ESTADO_SETOR_AZUL:
                if (bt_enviar_e_aguardar("CMD:SETOR:AZUL", resp_bt, sizeof(resp_bt))) {
                    estado_atual = ESTADO_SETOR_VERDE;
                } else {
                    setor_falha = "AZUL_ALIMENTACAO";
                    estado_atual = ESTADO_FALHA;
                }
                break;

            case ESTADO_SETOR_VERDE:
                if (bt_enviar_e_aguardar("CMD:SETOR:VERDE", resp_bt, sizeof(resp_bt))) {
                    estado_atual = ESTADO_SETOR_AMARELO;
                } else {
                    setor_falha = "VERDE_ENTRADAS";
                    estado_atual = ESTADO_FALHA;
                }
                break;

            case ESTADO_SETOR_AMARELO:
                if (bt_enviar_e_aguardar("CMD:SETOR:AMARELO", resp_bt, sizeof(resp_bt))) {
                    estado_atual = ESTADO_SETOR_ROSA;
                } else {
                    setor_falha = "AMARELO_SAIDAS";
                    estado_atual = ESTADO_FALHA;
                }
                break;

            case ESTADO_SETOR_ROSA:
                if (bt_enviar_e_aguardar("CMD:SETOR:ROSA", resp_bt, sizeof(resp_bt))) {
                    estado_atual = ESTADO_SETOR_LARANJA;
                } else {
                    setor_falha = "ROSA_TECLADO";
                    estado_atual = ESTADO_FALHA;
                }
                break;

            case ESTADO_SETOR_LARANJA:
                if (bt_enviar_e_aguardar("CMD:SETOR:LARANJA", resp_bt, sizeof(resp_bt))) {
                    estado_atual = ESTADO_CONCLUIDO;
                } else {
                    setor_falha = "LARANJA_LCD";
                    estado_atual = ESTADO_FALHA;
                }
                break;

            case ESTADO_CONCLUIDO:
                gpio_set_level(RELE_JIGA_GPIO, 0); // Desenergiza ao finalizar
                gpio_set_level(LED_ANDAMENTO_GPIO, 0);
                gpio_set_level(LED_PASS_GPIO, 1);
                publicar_mqtt_wegnology("PASS", "NENHUM");
                estado_atual = ESTADO_REPOUSO;
                break;

            case ESTADO_FALHA:
                gpio_set_level(RELE_JIGA_GPIO, 0); // Proteção imediata
                gpio_set_level(LED_ANDAMENTO_GPIO, 0);
                gpio_set_level(LED_FAIL_GPIO, 1);
                publicar_mqtt_wegnology("FAIL", setor_falha);
                estado_atual = ESTADO_REPOUSO;
                break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void app_main(void) {
    init_hw_local();
    xTaskCreate(task_maquina_estados, "fsm_jigfix", 4096, NULL, 5, NULL);
}
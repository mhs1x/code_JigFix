#include <stdio.h>
#include <stdbool.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

static const char *TAG = "JIGFIX_PAI_LOCAL";

// ============================================================
// PINOUT OFICIAL DO ESP32 MESTRE (JIGFIX)
// ============================================================
#define LED_ANDAMENTO_GPIO      GPIO_NUM_2
#define LED_PASS_GPIO           GPIO_NUM_5
#define LED_FAIL_GPIO           GPIO_NUM_21
#define BTN_START_GPIO          GPIO_NUM_14
#define RELE_JIGA_GPIO          GPIO_NUM_27

#define MUX_S0_GPIO             GPIO_NUM_4
#define MUX_S1_GPIO             GPIO_NUM_13
#define MUX_S2_GPIO             GPIO_NUM_18
#define MUX_S3_GPIO             GPIO_NUM_19

#define CD4067_1_INH_GPIO       GPIO_NUM_23
#define CD4067_2_INH_GPIO       GPIO_NUM_22
#define MC14051_INH_GPIO        GPIO_NUM_26

#define CD4067_1_COM_GPIO       GPIO_NUM_32   // ADC1_CH4
#define CD4067_2_COM_GPIO       GPIO_NUM_33   // ADC1_CH5
#define MC14051_COM_GPIO        GPIO_NUM_25   // Digital

// ============================================================
// ENUMERAÇÃO DOS MULTIPLEXADORES E SETORES
// ============================================================
typedef enum {
    MUX_DEV_NONE = 0,
    MUX_DEV_CD4067_1,
    MUX_DEV_CD4067_2,
    MUX_DEV_MC14051
} mux_device_t;

typedef enum {
    SETOR_AZUL = 0,
    SETOR_VERDE,
    SETOR_AMARELO,
    SETOR_ROSA,
    SETOR_LARANJA,
    SETOR_CONCLUIDO,
    SETOR_FALHA
} setor_id_t;

// ============================================================
// CONTROLE DOS MULTIPLEXADORES (S0-S3 + INH)
// ============================================================
static void mux_desabilitar_todos(void)
{
    gpio_set_level(CD4067_1_INH_GPIO, 1);
    gpio_set_level(CD4067_2_INH_GPIO, 1);
    gpio_set_level(MC14051_INH_GPIO, 1);
}

static void mux_selecionar(mux_device_t dev, uint8_t canal)
{
    mux_desabilitar_todos();

    if (dev == MUX_DEV_NONE) {
        return;
    }

    // S0..S2 são comuns aos 3 CIs; S3 é usado nos CD4067 (0..15) e ignorado no MC14051 (0..7)
    gpio_set_level(MUX_S0_GPIO, (canal & 0x01) ? 1 : 0);
    gpio_set_level(MUX_S1_GPIO, (canal & 0x02) ? 1 : 0);
    gpio_set_level(MUX_S2_GPIO, (canal & 0x04) ? 1 : 0);
    gpio_set_level(MUX_S3_GPIO, (canal & 0x08) ? 1 : 0);

    switch (dev) {
        case MUX_DEV_CD4067_1:
            gpio_set_level(CD4067_1_INH_GPIO, 0);
            break;
        case MUX_DEV_CD4067_2:
            gpio_set_level(CD4067_2_INH_GPIO, 0);
            break;
        case MUX_DEV_MC14051:
            gpio_set_level(MC14051_INH_GPIO, 0);
            break;
        default:
            break;
    }

    // Tempo curto para estabilização de chaveamento e capacitância
    vTaskDelay(pdMS_TO_TICKS(2));
}

// ============================================================
// COMUNICAÇÃO BLUETOOTH COM O ESP FILHO (STUBS LOCAIS)
// ============================================================
static bool bt_enviar_e_aguardar(const char *cmd, char *resp, size_t tam_resp)
{
    // TODO: Enviar 'cmd' ao ESP Filho via Bluetooth e aguardar resposta até '\n'
    ESP_LOGI(TAG, "[BT -> FILHO] %s", cmd);
    (void)tam_resp;
    snprintf(resp, tam_resp, "OK");
    ESP_LOGI(TAG, "[BT <- FILHO] %s", resp);
    return true;
}

// ============================================================
// MÁQUINAS DE ESTADOS POR SETOR (BLOQUEIO SEQUENCIAL)
// ============================================================
static bool rodar_setor_azul(void)
{
    ESP_LOGI(TAG, "=== INICIANDO SETOR AZUL (Alimentação / Regulação) ===");
    // Exemplo: varrer canais C8..C11 do CD4067(1) + conferir divisores ADC1
    for (uint8_t ch = 8; ch <= 11; ch++) {
        mux_selecionar(MUX_DEV_CD4067_1, ch);
        // TODO: Ler ADC1 no GPIO 32 e validar faixa de tensão esperada
    }
    mux_desabilitar_todos();

    char resp[32] = {0};
    bool ok = bt_enviar_e_aguardar("CMD:AZUL:CHECK", resp, sizeof(resp)) &&
              (strstr(resp, "OK") != NULL);

    ESP_LOGI(TAG, "[SETOR AZUL] %s", ok ? "PASS" : "FAIL");
    return ok;
}

static bool rodar_setor_verde(void)
{
    ESP_LOGI(TAG, "=== INICIANDO SETOR VERDE (8 Entradas Isoladas) ===");
    // Canais C0..C7 do CD4067(1)
    for (uint8_t ch = 0; ch < 8; ch++) {
        mux_selecionar(MUX_DEV_CD4067_1, ch);

        char cmd[48], resp[32] = {0};
        snprintf(cmd, sizeof(cmd), "CMD:VERDE:CH=%d", ch);
        if (!bt_enviar_e_aguardar(cmd, resp, sizeof(resp)) || strstr(resp, "OK") == NULL) {
            mux_desabilitar_todos();
            ESP_LOGE(TAG, "[SETOR VERDE] FAIL no canal %d", ch);
            return false;
        }
        // TODO: Ler resposta/nível no CD4067(1) COM (GPIO 32) e validar isolamento
    }
    mux_desabilitar_todos();
    ESP_LOGI(TAG, "[SETOR VERDE] PASS");
    return true;
}

static bool rodar_setor_amarelo(void)
{
    ESP_LOGI(TAG, "=== INICIANDO SETOR AMARELO (Saídas de Potência / Relés) ===");
    // Canais C0..C7 do CD4067(2) + relé da jiga (GPIO 27)
    for (uint8_t ch = 0; ch < 8; ch++) {
        mux_selecionar(MUX_DEV_CD4067_2, ch);

        char cmd[48], resp[32] = {0};
        snprintf(cmd, sizeof(cmd), "CMD:AMARELO:OUT=%d", ch);
        if (!bt_enviar_e_aguardar(cmd, resp, sizeof(resp)) || strstr(resp, "OK") == NULL) {
            mux_desabilitar_todos();
            ESP_LOGE(TAG, "[SETOR AMARELO] FAIL na saída %d", ch);
            return false;
        }
        // TODO: Ler comutação/estado no CD4067(2) COM (GPIO 33)
    }
    mux_desabilitar_todos();
    ESP_LOGI(TAG, "[SETOR AMARELO] PASS");
    return true;
}

static bool rodar_setor_rosa(void)
{
    ESP_LOGI(TAG, "=== INICIANDO SETOR ROSA (Teclado Matricial / Chaves) ===");
    // 8 canais (0..7) do MC14051 (COM no GPIO 25)
    for (uint8_t ch = 0; ch < 8; ch++) {
        mux_selecionar(MUX_DEV_MC14051, ch);
        int nivel = gpio_get_level(MC14051_COM_GPIO);

        char cmd[48], resp[32] = {0};
        snprintf(cmd, sizeof(cmd), "CMD:ROSA:CH=%d:LVL=%d", ch, nivel);
        if (!bt_enviar_e_aguardar(cmd, resp, sizeof(resp)) || strstr(resp, "OK") == NULL) {
            mux_desabilitar_todos();
            ESP_LOGE(TAG, "[SETOR ROSA] FAIL no canal %d", ch);
            return false;
        }
    }
    mux_desabilitar_todos();
    ESP_LOGI(TAG, "[SETOR ROSA] PASS");
    return true;
}

static bool rodar_setor_laranja(void)
{
    ESP_LOGI(TAG, "=== INICIANDO SETOR LARANJA (Display LCD) ===");
    // Ajuste/sinais nos canais C12..C13 do CD4067(1) e C8..C11 do CD4067(2)
    mux_selecionar(MUX_DEV_CD4067_1, 12);
    vTaskDelay(pdMS_TO_TICKS(5));
    mux_selecionar(MUX_DEV_CD4067_2, 8);
    mux_desabilitar_todos();

    char resp[32] = {0};
    bool ok = bt_enviar_e_aguardar("CMD:LARANJA:LCD", resp, sizeof(resp)) &&
              (strstr(resp, "OK") != NULL);

    ESP_LOGI(TAG, "[SETOR LARANJA] %s", ok ? "PASS" : "FAIL");
    return ok;
}

// ============================================================
// INICIALIZAÇÃO DE HARDWARE LOCAL
// ============================================================
static void init_hw_local(void)
{
    gpio_config_t out_conf = {
        .pin_bit_mask = (1ULL << LED_ANDAMENTO_GPIO) |
                        (1ULL << LED_PASS_GPIO) |
                        (1ULL << LED_FAIL_GPIO) |
                        (1ULL << RELE_JIGA_GPIO) |
                        (1ULL << MUX_S0_GPIO) |
                        (1ULL << MUX_S1_GPIO) |
                        (1ULL << MUX_S2_GPIO) |
                        (1ULL << MUX_S3_GPIO) |
                        (1ULL << CD4067_1_INH_GPIO) |
                        (1ULL << CD4067_2_INH_GPIO) |
                        (1ULL << MC14051_INH_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&out_conf);

    gpio_config_t in_conf = {
        .pin_bit_mask = (1ULL << BTN_START_GPIO) |
                        (1ULL << CD4067_1_COM_GPIO) |
                        (1ULL << CD4067_2_COM_GPIO) |
                        (1ULL << MC14051_COM_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&in_conf);

    // Pull-up interno apenas no botão Start (GPIO 14)
    gpio_set_pull_mode(BTN_START_GPIO, GPIO_PULLUP_ONLY);

    mux_desabilitar_todos();
    gpio_set_level(RELE_JIGA_GPIO, 0);
    gpio_set_level(LED_ANDAMENTO_GPIO, 0);
    gpio_set_level(LED_PASS_GPIO, 0);
    gpio_set_level(LED_FAIL_GPIO, 0);
}

void app_main(void)
{
    init_hw_local();

    while (true) {
        // Aguarda botão Start (GPIO 14 -> GND)
        while (gpio_get_level(BTN_START_GPIO) != 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        vTaskDelay(pdMS_TO_TICKS(50)); // debounce simples

        gpio_set_level(LED_ANDAMENTO_GPIO, 1);
        gpio_set_level(LED_PASS_GPIO, 0);
        gpio_set_level(LED_FAIL_GPIO, 0);

        setor_id_t estado = SETOR_AZUL;

        while (estado != SETOR_CONCLUIDO && estado != SETOR_FALHA) {
            switch (estado) {
                case SETOR_AZUL:
                    estado = rodar_setor_azul() ? SETOR_VERDE : SETOR_FALHA;
                    break;
                case SETOR_VERDE:
                    estado = rodar_setor_verde() ? SETOR_AMARELO : SETOR_FALHA;
                    break;
                case SETOR_AMARELO:
                    estado = rodar_setor_amarelo() ? SETOR_ROSA : SETOR_FALHA;
                    break;
                case SETOR_ROSA:
                    estado = rodar_setor_rosa() ? SETOR_LARANJA : SETOR_FALHA;
                    break;
                case SETOR_LARANJA:
                    estado = rodar_setor_laranja() ? SETOR_CONCLUIDO : SETOR_FALHA;
                    break;
                default:
                    estado = SETOR_FALHA;
                    break;
            }
        }

        gpio_set_level(LED_ANDAMENTO_GPIO, 0);
        if (estado == SETOR_CONCLUIDO) {
            gpio_set_level(LED_PASS_GPIO, 1);
            gpio_set_level(LED_FAIL_GPIO, 0);
        } else {
            gpio_set_level(LED_PASS_GPIO, 0);
            gpio_set_level(LED_FAIL_GPIO, 1);
        }

        // Aguarda soltar o botão para novo ciclo
        while (gpio_get_level(BTN_START_GPIO) == 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}
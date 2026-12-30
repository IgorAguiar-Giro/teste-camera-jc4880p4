/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Caminho do video: OV02C10 -> MIPI-CSI (1 via) -> ISP (RAW10 para RGB565) -> PSRAM.
 *
 * Os enderecos dos registradores vieram do driver OV02C10 da Espressif distribuido
 * pela Guition. A ordem de montagem CSI + ISP segue os exemplos do ESP-IDF e foi
 * conferida com o projeto HomeTiles (https://github.com/GalusPeres/HomeTiles).
 */
#include "camera.h"

#include <math.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/i2c_master.h"
#include "driver/isp.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_csi.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "ov02c10_regs.h"

static const char *TAG = "camera";

#define PINO_SDA 7
#define PINO_SCL 8

#define BYTES_QUADRO ((size_t)CAMERA_LARGURA * CAMERA_ALTURA * 2)
#define N_BUFFERS    3
#define ALINHAMENTO  128 /* maior linha de cache do ESP32-P4 */

#define EXPOSICAO_MIN 4
#define EXPOSICAO_MAX 1132 /* linhas; acima disso o quadro fica mais lento */
#define GANHO_MIN     16   /* 16 = 1x */
#define GANHO_MAX     248  /* 15,5x */
#define BRILHO_ALVO   110.0f

static i2c_master_bus_handle_t s_i2c;
static i2c_master_dev_handle_t s_sensor;

static esp_cam_ctlr_handle_t s_csi;
static isp_proc_handle_t     s_isp;
static bool s_csi_ativo, s_csi_rodando, s_isp_ativo;
static const char *s_etapa = "";

static float s_exposicao, s_ganho, s_ganho_r, s_ganho_b;

/* Estado usado na interrupcao: precisa ficar na RAM interna. */
static DRAM_ATTR portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static DRAM_ATTR uint8_t *s_buffers[N_BUFFERS];
static DRAM_ATTR volatile int s_gravando = -1, s_pronto = -1, s_em_uso = -1;
static DRAM_ATTR volatile uint32_t s_total;
static DRAM_ATTR SemaphoreHandle_t s_aviso;

/* ---------------------------------------------------------------- I2C */

esp_err_t camera_i2c_iniciar(void)
{
    i2c_master_bus_config_t bus = {
        .i2c_port                     = I2C_NUM_0,
        .sda_io_num                   = PINO_SDA,
        .scl_io_num                   = PINO_SCL,
        .clk_source                   = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt            = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus, &s_i2c), TAG, "barramento I2C");

    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = CAMERA_ENDERECO,
        .scl_speed_hz    = 100000,
    };
    return i2c_master_bus_add_device(s_i2c, &dev, &s_sensor);
}

size_t camera_i2c_varrer(uint8_t *enderecos, size_t maximo)
{
    size_t n = 0;
    if (!s_i2c) return 0;
    for (uint8_t e = 0x08; e < 0x78 && n < maximo; e++) {
        if (i2c_master_probe(s_i2c, e, 20) == ESP_OK) enderecos[n++] = e;
    }
    return n;
}

static esp_err_t gravar(uint16_t reg, uint8_t valor)
{
    const uint8_t b[3] = { reg >> 8, reg & 0xFF, valor };
    return i2c_master_transmit(s_sensor, b, sizeof(b), 50);
}

static esp_err_t ler(uint16_t reg, uint8_t *valor)
{
    const uint8_t b[2] = { reg >> 8, reg & 0xFF };
    return i2c_master_transmit_receive(s_sensor, b, sizeof(b), valor, 1, 50);
}

esp_err_t camera_ler_id(uint16_t *id)
{
    uint8_t alto = 0, baixo = 0;
    *id = 0;
    if (!s_sensor) return ESP_ERR_INVALID_STATE;
    ESP_RETURN_ON_ERROR(ler(0x300A, &alto), TAG, "ID (parte alta)");
    ESP_RETURN_ON_ERROR(ler(0x300B, &baixo), TAG, "ID (parte baixa)");
    *id = ((uint16_t)alto << 8) | baixo;
    return ESP_OK;
}

static esp_err_t gravar_tabela(const ov02c10_reginfo_t *t)
{
    for (; t->reg != OV02C10_REG_END; t++) {
        if (t->reg == OV02C10_REG_DELAY) {
            vTaskDelay(pdMS_TO_TICKS(t->val));
            continue;
        }
        ESP_RETURN_ON_ERROR(gravar(t->reg, t->val), TAG, "registrador 0x%04X", t->reg);
    }
    return ESP_OK;
}

static esp_err_t gravar_exposicao(void)
{
    const uint16_t linhas = (uint16_t)s_exposicao;
    const uint16_t ganho  = (uint16_t)s_ganho << 4;
    ESP_RETURN_ON_ERROR(gravar(0x3501, linhas >> 8), TAG, "exposicao");
    ESP_RETURN_ON_ERROR(gravar(0x3502, linhas & 0xFF), TAG, "exposicao");
    ESP_RETURN_ON_ERROR(gravar(0x3508, ganho >> 8), TAG, "ganho");
    return gravar(0x3509, ganho & 0xFF);
}

/* ---------------------------------------------------------- CSI e ISP */

/* O driver chama esta funcao ao fim de cada quadro para saber onde gravar o
 * proximo. Com tres buffers sempre sobra um fora de uso. */
static IRAM_ATTR bool ao_pedir_buffer(esp_cam_ctlr_handle_t h, esp_cam_ctlr_trans_t *t, void *ctx)
{
    portENTER_CRITICAL_SAFE(&s_mux);
    int livre = 0;
    while (livre == s_gravando || livre == s_em_uso) livre++;
    if (livre == s_pronto) s_pronto = -1;
    s_gravando = livre;
    portEXIT_CRITICAL_SAFE(&s_mux);
    t->buffer = s_buffers[livre];
    t->buflen = BYTES_QUADRO;
    return false;
}

static IRAM_ATTR bool ao_terminar_quadro(esp_cam_ctlr_handle_t h, esp_cam_ctlr_trans_t *t, void *ctx)
{
    BaseType_t acordou = pdFALSE;
    portENTER_CRITICAL_SAFE(&s_mux);
    for (int i = 0; i < N_BUFFERS; i++) {
        if (t->buffer == s_buffers[i]) s_pronto = i;
    }
    s_total = s_total + 1;
    portEXIT_CRITICAL_SAFE(&s_mux);
    xSemaphoreGiveFromISR(s_aviso, &acordou);
    return acordou == pdTRUE;
}

static uint32_t curva_gama(uint32_t x)
{
    return (uint32_t)(255.0f * powf((float)x / 255.0f, 1.0f / 2.2f) + 0.5f);
}

static esp_err_t gravar_cores(void)
{
    esp_isp_ccm_config_t ccm = {
        .matrix = {
            { s_ganho_r, 0.0f, 0.0f },
            { 0.0f, 1.0f, 0.0f },
            { 0.0f, 0.0f, s_ganho_b },
        },
        .saturation = true,
        .flags.update_once_configured = 1,
    };
    return esp_isp_ccm_configure(s_isp, &ccm);
}

static esp_err_t montar_receptor(bool sync_linha)
{
    s_etapa = "memória PSRAM";
    for (int i = 0; i < N_BUFFERS; i++) {
        if (!s_buffers[i]) {
            s_buffers[i] = heap_caps_aligned_calloc(ALINHAMENTO, 1, BYTES_QUADRO, MALLOC_CAP_SPIRAM);
        }
        ESP_RETURN_ON_FALSE(s_buffers[i], ESP_ERR_NO_MEM, TAG, "sem PSRAM para o quadro %d", i);
        ESP_RETURN_ON_ERROR(esp_cache_msync(s_buffers[i], BYTES_QUADRO, ESP_CACHE_MSYNC_FLAG_DIR_C2M),
                            TAG, "cache");
    }

    s_etapa = "receptor CSI";
    /* O ISP entrega RGB565 para a ponte CSI, por isso entrada e saida sao iguais. */
    esp_cam_ctlr_csi_config_t csi = {
        .ctlr_id                = 0,
        .clk_src                = MIPI_CSI_PHY_CLK_SRC_DEFAULT,
        .h_res                  = CAMERA_LARGURA,
        .v_res                  = CAMERA_ALTURA,
        .data_lane_num          = 1,
        .lane_bit_rate_mbps     = 400,
        .input_data_color_type  = CAM_CTLR_COLOR_RGB565,
        .output_data_color_type = CAM_CTLR_COLOR_RGB565,
        .queue_items            = 1,
        .bk_buffer_dis          = 1,
    };
    ESP_RETURN_ON_ERROR(esp_cam_new_csi_ctlr(&csi, &s_csi), TAG, "novo CSI");
    esp_cam_ctlr_evt_cbs_t cbs = {
        .on_get_new_trans  = ao_pedir_buffer,
        .on_trans_finished = ao_terminar_quadro,
    };
    ESP_RETURN_ON_ERROR(esp_cam_ctlr_register_event_callbacks(s_csi, &cbs, NULL), TAG, "eventos CSI");
    ESP_RETURN_ON_ERROR(esp_cam_ctlr_enable(s_csi), TAG, "ativar CSI");
    s_csi_ativo = true;

    s_etapa = "processador ISP";
    esp_isp_processor_cfg_t isp = {
        .clk_src                = ISP_CLK_SRC_DEFAULT,
        .clk_hz                 = 80 * 1000 * 1000,
        .input_data_source      = ISP_INPUT_DATA_SOURCE_CSI,
        .input_data_color_type  = ISP_COLOR_RAW10,
        .output_data_color_type = ISP_COLOR_RGB565,
        .yuv_range              = ISP_COLOR_RANGE_FULL,
        .yuv_std                = ISP_YUV_CONV_STD_BT601,
        .has_line_start_packet  = sync_linha,
        .has_line_end_packet    = sync_linha,
        .h_res                  = CAMERA_LARGURA,
        .v_res                  = CAMERA_ALTURA,
        .bayer_order            = COLOR_RAW_ELEMENT_ORDER_GBRG,
    };
    ESP_RETURN_ON_ERROR(esp_isp_new_processor(&isp, &s_isp), TAG, "novo ISP");
    ESP_RETURN_ON_ERROR(esp_isp_enable(s_isp), TAG, "ativar ISP");
    s_isp_ativo = true;

    s_etapa = "ajuste de imagem";
    esp_isp_demosaic_config_t demosaic = {
        .grad_ratio   = { .integer = 1, .decimal = 8 },
        .padding_mode = ISP_DEMOSAIC_EDGE_PADDING_MODE_SRND_DATA,
    };
    ESP_RETURN_ON_ERROR(esp_isp_demosaic_configure(s_isp, &demosaic), TAG, "demosaic");
    ESP_RETURN_ON_ERROR(esp_isp_demosaic_enable(s_isp), TAG, "demosaic");

    ESP_RETURN_ON_ERROR(gravar_cores(), TAG, "cores");
    ESP_RETURN_ON_ERROR(esp_isp_ccm_enable(s_isp), TAG, "cores");

    isp_gamma_curve_points_t curva = {};
    ESP_RETURN_ON_ERROR(esp_isp_gamma_fill_curve_points(curva_gama, &curva), TAG, "gama");
    ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(s_isp, COLOR_COMPONENT_R, &curva), TAG, "gama");
    ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(s_isp, COLOR_COMPONENT_G, &curva), TAG, "gama");
    ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(s_isp, COLOR_COMPONENT_B, &curva), TAG, "gama");
    return esp_isp_gamma_enable(s_isp);
}

static esp_err_t iniciar(bool sync_linha)
{
    s_exposicao = 600;
    s_ganho     = 32;
    s_ganho_r   = 1.5f;
    s_ganho_b   = 1.5f;

    s_etapa = "aviso de quadro";
    if (!s_aviso) s_aviso = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_aviso, ESP_ERR_NO_MEM, TAG, "semaforo");
    xSemaphoreTake(s_aviso, 0);
    s_gravando = s_pronto = s_em_uso = -1;
    s_total = 0;

    s_etapa = "configuração do sensor";
    ESP_RETURN_ON_ERROR(gravar_tabela(ov02c10_mipi_reset_regs), TAG, "reset");
    ESP_RETURN_ON_ERROR(gravar_tabela(ov02c10_input_24M_MIPI_1lane_raw10_1288x728_30fps), TAG, "modo");
    ESP_RETURN_ON_ERROR(gravar_exposicao(), TAG, "exposicao");

    ESP_RETURN_ON_ERROR(montar_receptor(sync_linha), TAG, "receptor");

    s_etapa = "início do vídeo";
    ESP_RETURN_ON_ERROR(esp_cam_ctlr_start(s_csi), TAG, "iniciar CSI");
    s_csi_rodando = true;
    ESP_RETURN_ON_ERROR(gravar(0x4800, 0x64), TAG, "saida MIPI");
    return gravar(0x0100, 0x01);
}

esp_err_t camera_iniciar(bool sync_linha)
{
    esp_err_t e = iniciar(sync_linha);
    if (e != ESP_OK) camera_parar();
    return e;
}

void camera_parar(void)
{
    if (s_sensor) gravar(0x0100, 0x00);
    vTaskDelay(pdMS_TO_TICKS(50));
    if (s_csi_rodando) esp_cam_ctlr_stop(s_csi);
    if (s_isp_ativo) esp_isp_disable(s_isp);
    if (s_isp) esp_isp_del_processor(s_isp);
    if (s_csi_ativo) esp_cam_ctlr_disable(s_csi);
    if (s_csi) esp_cam_ctlr_del(s_csi);
    s_csi = NULL;
    s_isp = NULL;
    s_csi_ativo = s_csi_rodando = s_isp_ativo = false;
}

const char *camera_etapa(void) { return s_etapa; }

uint32_t camera_quadros(void) { return s_total; }

const uint16_t *camera_pegar(uint32_t prazo_ms)
{
    if (!s_aviso || xSemaphoreTake(s_aviso, pdMS_TO_TICKS(prazo_ms)) != pdTRUE) return NULL;
    portENTER_CRITICAL(&s_mux);
    s_em_uso = s_pronto;
    s_pronto = -1;
    const int i = s_em_uso;
    portEXIT_CRITICAL(&s_mux);
    if (i < 0) return NULL;
    /* A camera gravou direto na PSRAM; descarta o que a CPU tinha em cache. */
    esp_cache_msync(s_buffers[i], BYTES_QUADRO, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    return (const uint16_t *)s_buffers[i];
}

void camera_devolver(void)
{
    portENTER_CRITICAL(&s_mux);
    s_em_uso = -1;
    portEXIT_CRITICAL(&s_mux);
}

/* ------------------------------------------------------------- medida */

void camera_medir(const uint16_t *quadro, camera_medida_t *m)
{
    uint64_t sr = 0, sg = 0, sb = 0, sl = 0, sl2 = 0;
    uint32_t n = 0, h = 2166136261u; /* FNV-1a */

    for (int y = 4; y < CAMERA_ALTURA - 4; y += 9) {
        const uint16_t *linha = quadro + (size_t)y * CAMERA_LARGURA;
        for (int x = 4; x < CAMERA_LARGURA - 4; x += 9) {
            const uint16_t p = linha[x];
            const uint32_t r = ((p >> 11) & 0x1F) * 255 / 31;
            const uint32_t g = ((p >> 5) & 0x3F) * 255 / 63;
            const uint32_t b = (p & 0x1F) * 255 / 31;
            const uint32_t l = (r * 77 + g * 150 + b * 29) >> 8;
            sr += r; sg += g; sb += b;
            sl += l; sl2 += l * l;
            h = (h ^ p) * 16777619u;
            n++;
        }
    }
    const float media = (float)sl / n;
    const float var   = (float)sl2 / n - media * media;
    m->r = (float)sr / n;
    m->g = (float)sg / n;
    m->b = (float)sb / n;
    m->brilho     = (uint8_t)media;
    m->contraste  = (uint8_t)sqrtf(var > 0 ? var : 0);
    m->assinatura = h;
}

static float limitar(float v, float min, float max)
{
    return v < min ? min : (v > max ? max : v);
}

bool camera_no_limite(void)
{
    return s_exposicao >= EXPOSICAO_MAX && s_ganho >= GANHO_MAX;
}

void camera_ajustar(const camera_medida_t *m)
{
    /* A medida vem depois da curva de gama; a conta volta para luz linear. */
    const float atual = m->brilho < 4 ? 4.0f : (float)m->brilho;
    if (fabsf(atual - BRILHO_ALVO) > 10.0f) {
        float total = s_exposicao * s_ganho * limitar(powf(BRILHO_ALVO / atual, 2.2f), 0.5f, 2.0f);
        s_exposicao = limitar(total / GANHO_MIN, EXPOSICAO_MIN, EXPOSICAO_MAX);
        s_ganho     = limitar(total / s_exposicao, GANHO_MIN, GANHO_MAX);
        gravar_exposicao();
    }

    /* Mundo cinza: aproxima as medias de vermelho e azul da media de verde. */
    if (m->brilho > 25 && m->brilho < 220 && m->r > 1 && m->g > 1 && m->b > 1) {
        s_ganho_r = limitar(s_ganho_r * limitar(m->g / m->r, 0.9f, 1.1f), 0.8f, 3.5f);
        s_ganho_b = limitar(s_ganho_b * limitar(m->g / m->b, 0.9f, 1.1f), 0.8f, 3.5f);
        gravar_cores();
    }
}

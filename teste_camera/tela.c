/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 ultramcu
 *
 * Sequencia de inicializacao da tela adaptada de guition-jc4880p4-bsp
 * (https://github.com/ultramcu/guition-jc4880p4-bsp), src/board_p4.c.
 * Mudancas: um framebuffer so, sem touch, texto com fonte 8x8 e video via PPA.
 */
#include "tela.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_idf_version.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"

#include "board_p4_st7701_init.h"
#include "fonte8x8.h"

static const char *TAG = "tela";

#define PINO_RESET     5
#define PINO_LUZ       23
#define LDO_MIPI_CANAL 3
#define LDO_MIPI_MV    2500

#define BYTES_QUADRO ((size_t)TELA_LARGURA * TELA_ALTURA * sizeof(uint16_t))

static esp_ldo_channel_handle_t  s_ldo;
static esp_lcd_dsi_bus_handle_t  s_dsi;
static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t    s_painel;
static ppa_client_handle_t       s_ppa;
static uint16_t                 *s_fb;

static void saida(int pino, int nivel)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << pino,
        .mode         = GPIO_MODE_OUTPUT,
    };
    gpio_config(&cfg);
    gpio_set_level(pino, nivel);
}

esp_err_t tela_iniciar(void)
{
    /* O LDO 3 alimenta o PHY MIPI da tela e tambem o da camera. */
    esp_ldo_channel_config_t ldo = {
        .chan_id    = LDO_MIPI_CANAL,
        .voltage_mv = LDO_MIPI_MV,
    };
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo, &s_ldo), TAG, "LDO MIPI");

    esp_lcd_dsi_bus_config_t dsi = {
        .bus_id             = 0,
        .num_data_lanes     = 2,
        .lane_bit_rate_mbps = 500,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&dsi, &s_dsi), TAG, "barramento DSI");

    esp_lcd_dbi_io_config_t dbi = {
        .virtual_channel = 0,
        .lcd_cmd_bits    = 8,
        .lcd_param_bits  = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(s_dsi, &dbi, &s_io), TAG, "comandos DSI");

    esp_lcd_dpi_panel_config_t dpi = {
        .virtual_channel    = 0,
        .dpi_clk_src        = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = 34,
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
        .pixel_format       = LCD_COLOR_PIXEL_FORMAT_RGB565,
#endif
        .in_color_format    = LCD_COLOR_FMT_RGB565,
        .out_color_format   = LCD_COLOR_FMT_RGB565,
        .num_fbs            = 1,
        .video_timing = {
            .h_size            = TELA_LARGURA,
            .v_size            = TELA_ALTURA,
            .hsync_pulse_width = 12,
            .hsync_back_porch  = 42,
            .hsync_front_porch = 42,
            .vsync_pulse_width = 2,
            .vsync_back_porch  = 8,
            .vsync_front_porch = 166,
        },
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_dpi(s_dsi, &dpi, &s_painel), TAG, "painel DPI");

    saida(PINO_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PINO_RESET, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    for (size_t i = 0; i < BOARD_P4_PANEL_INIT_CMDS_SIZE; i++) {
        const board_p4_panel_init_cmd_t *c = &board_p4_panel_init_cmds[i];
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_io, c->cmd, c->data, c->len),
                            TAG, "comando 0x%02X", c->cmd);
        if (c->delay_ms) {
            vTaskDelay(pdMS_TO_TICKS(c->delay_ms));
        }
    }
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_painel), TAG, "inicio do painel");

    void *fb = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(s_painel, 1, &fb), TAG, "framebuffer");
    memset(fb, 0, BYTES_QUADRO);
    esp_cache_msync(fb, BYTES_QUADRO, ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    ppa_client_config_t ppa = {
        .oper_type             = PPA_OPERATION_SRM,
        .max_pending_trans_num = 1,
    };
    ESP_RETURN_ON_ERROR(ppa_register_client(&ppa, &s_ppa), TAG, "PPA");

    s_fb = fb;
    saida(PINO_LUZ, 1);
    return ESP_OK;
}

void tela_retangulo(int x, int y, int w, int h, uint16_t cor)
{
    if (!s_fb) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > TELA_LARGURA) w = TELA_LARGURA - x;
    if (y + h > TELA_ALTURA)  h = TELA_ALTURA - y;
    for (int l = y; l < y + h; l++) {
        uint16_t *p = s_fb + (size_t)l * TELA_LARGURA + x;
        for (int c = 0; c < w; c++) p[c] = cor;
    }
}

/* Le um caractere UTF-8 de 1 ou 2 bytes; o portugues inteiro cabe nisso. */
static uint32_t proximo_caractere(const char **p)
{
    uint8_t a = (uint8_t)*(*p)++;
    if ((a & 0xE0) == 0xC0 && ((uint8_t)**p & 0xC0) == 0x80) {
        uint8_t b = (uint8_t)*(*p)++;
        return ((uint32_t)(a & 0x1F) << 6) | (b & 0x3F);
    }
    return a;
}

void tela_texto(int x, int y, int escala, uint16_t cor, const char *texto)
{
    while (*texto) {
        uint32_t c = proximo_caractere(&texto);
        const uint8_t *letra = fonte_basica['?'];
        if (c < 128) letra = fonte_basica[c];
        else if (c >= 0xA0 && c <= 0xFF) letra = fonte_latina[c - 0xA0];
        for (int l = 0; l < 8; l++) {
            for (int b = 0; b < 8; b++) {
                if (letra[l] & (1u << b)) {
                    tela_retangulo(x + b * escala, y + l * escala, escala, escala, cor);
                }
            }
        }
        x += 8 * escala;
    }
}

void tela_atualizar(int y0, int y1)
{
    if (!s_fb || y1 <= y0) return;
    esp_cache_msync(s_fb + (size_t)y0 * TELA_LARGURA,
                    (size_t)(y1 - y0) * TELA_LARGURA * sizeof(uint16_t),
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

esp_err_t tela_video(const uint16_t *quadro, int largura, int altura)
{
    if (!s_fb) return ESP_ERR_INVALID_STATE;

    /* Recorte central de 736x640, escala 0,75 e giro: vira 480x552 na tela. */
    const uint32_t bw = 736, bh = 640;
    if (largura < (int)bw || altura < (int)bh) return ESP_ERR_INVALID_SIZE;

    ppa_srm_oper_config_t op = {
        .in = {
            .buffer         = quadro,
            .pic_w          = largura,
            .pic_h          = altura,
            .block_w        = bw,
            .block_h        = bh,
            .block_offset_x = (largura - bw) / 2,
            .block_offset_y = (altura - bh) / 2,
            .srm_cm         = PPA_SRM_COLOR_MODE_RGB565,
        },
        .out = {
            .buffer         = s_fb,
            .buffer_size    = BYTES_QUADRO,
            .pic_w          = TELA_LARGURA,
            .pic_h          = TELA_ALTURA,
            .block_offset_x = 0,
            .block_offset_y = TELA_ALTURA_TEXTO,
            .srm_cm         = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_270,
        .scale_x        = 0.75f,
        .scale_y        = 0.75f,
        .mode           = PPA_TRANS_MODE_BLOCKING,
    };
    return ppa_do_scale_rotate_mirror(s_ppa, &op);
}

/* Tela ST7701S 480x800 (MIPI-DSI) da Guition JC4880P443C: texto e video. */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TELA_LARGURA 480
#define TELA_ALTURA  800

/* Faixa de cima para o texto; o video ocupa o resto da tela. */
#define TELA_ALTURA_TEXTO 248

#define COR_PRETO    0x0000
#define COR_BRANCO   0xFFFF
#define COR_CINZA    0xBDF7
#define COR_VERDE    0x07E8
#define COR_VERMELHO 0xF9A6
#define COR_AMARELO  0xFEA0

/* Liga a alimentacao MIPI (tela e camera usam a mesma), a tela e a luz de fundo. */
esp_err_t tela_iniciar(void);

/* Pinta um retangulo no framebuffer. Chame tela_atualizar() depois de desenhar. */
void tela_retangulo(int x, int y, int w, int h, uint16_t cor);

/* Escreve texto UTF-8. escala 1 = 8x8 pixels por letra. */
void tela_texto(int x, int y, int escala, uint16_t cor, const char *texto);

/* Envia as linhas [y0, y1) desenhadas pela CPU para a memoria que a tela le. */
void tela_atualizar(int y0, int y1);

/* Mostra o centro de um quadro RGB565, girado 270 graus, abaixo do texto. */
esp_err_t tela_video(const uint16_t *quadro, int largura, int altura);

#ifdef __cplusplus
}
#endif

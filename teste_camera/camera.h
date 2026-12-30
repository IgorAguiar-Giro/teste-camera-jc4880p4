/* Camera OV02C10 no conector CSI da Guition JC4880P443C. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CAMERA_LARGURA  1288
#define CAMERA_ALTURA   728
#define CAMERA_ENDERECO 0x36
#define CAMERA_ID       0x5602 /* OV02C10 */

/* Resumo de um quadro, calculado em uma amostra dos pixels. */
typedef struct {
    uint8_t  brilho;    /* media de 0 a 255 */
    uint8_t  contraste; /* desvio padrao de 0 a 255 */
    uint32_t assinatura;
    float    r, g, b;   /* media de cada cor, 0 a 255 */
} camera_medida_t;

/* Abre o I2C da placa (SDA 7, SCL 8), dividido entre camera, touch e audio. */
esp_err_t camera_i2c_iniciar(void);

/* Lista os enderecos que responderam; devolve a quantidade. */
size_t camera_i2c_varrer(uint8_t *enderecos, size_t maximo);

/* Le o numero de identificacao gravado no sensor. */
esp_err_t camera_ler_id(uint16_t *id);

/* Configura o sensor e comeca o video. sync_linha escolhe se o receptor espera
 * pacotes de inicio e fim de linha. */
esp_err_t camera_iniciar(bool sync_linha);
void camera_parar(void);

/* Etapa em que camera_iniciar() parou, para o relatorio. */
const char *camera_etapa(void);

/* Total de quadros recebidos desde camera_iniciar(). */
uint32_t camera_quadros(void);

/* Pega o quadro mais recente (RGB565) ou NULL no fim do prazo. Devolva depois. */
const uint16_t *camera_pegar(uint32_t prazo_ms);
void camera_devolver(void);

void camera_medir(const uint16_t *quadro, camera_medida_t *m);

/* Corrige exposicao, ganho e balanco de branco a partir da medida. */
void camera_ajustar(const camera_medida_t *m);

/* true quando a exposicao e o ganho ja estao no maximo. */
bool camera_no_limite(void);

#ifdef __cplusplus
}
#endif

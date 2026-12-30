/*
 * SPDX-License-Identifier: MIT
 *
 * Teste da camera da Guition JC4880P443C (ESP32-P4, tela de 4,3").
 *
 * O teste segue o caminho da imagem, do cabo ate a tela:
 *   1. o barramento I2C da placa responde?
 *   2. a camera responde no endereco 0x36?
 *   3. o sensor se identifica como OV02C10?
 *   4. os quadros de video chegam pelo CSI?
 *   5. os quadros tem imagem de verdade e mudam com o tempo?
 *
 * O resultado aparece na tela e no Monitor Serial (115200).
 */
#include <Arduino.h>

#include "camera.h"
#include "tela.h"

#ifndef BOARD_HAS_PSRAM
#error "No menu Ferramentas da IDE, ligue PSRAM: Enabled."
#endif

static const uint32_t PRAZO_PRIMEIRO_QUADRO_MS = 2500;
static const uint32_t PRAZO_VIDEO_PARADO_MS    = 2000;
static const uint32_t QUADROS_PARA_AJUSTE      = 60;  // exposicao e cor assentam
static const uint32_t QUADROS_IGUAIS_MAX       = 30;
static const uint8_t  CONTRASTE_MINIMO         = 6;

static bool g_tela_ok = false;
static bool g_i2c_ok  = false;

// Fica antes da primeira funcao porque a IDE poe os prototipos nesse ponto.
struct Linha {
  uint16_t cor;
  const char *texto;
};

// ------------------------------------------------------------------ relatorio

// Escreve nas duas portas: a USB nativa e a UART0. Assim qualquer uma das
// entradas USB-C mostra o relatorio.
static void relatar(const char *formato, ...) {
  char texto[200];
  va_list args;
  va_start(args, formato);
  vsnprintf(texto, sizeof(texto), formato, args);
  va_end(args);
  Serial.println(texto);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.println(texto);
#endif
}

// Tela inteira com um titulo e linhas de orientacao (ate 29 letras cada).
static void tela_aviso(uint16_t cor, const char *titulo, const Linha *linhas, size_t n) {
  relatar("");
  relatar("=== %s ===", titulo);
  for (size_t i = 0; i < n; i++) {
    if (linhas[i].texto[0]) relatar("  %s", linhas[i].texto);
  }
  if (!g_tela_ok) return;
  tela_retangulo(0, 0, TELA_LARGURA, TELA_ALTURA, COR_PRETO);
  tela_retangulo(0, 0, TELA_LARGURA, 8, cor);
  tela_texto(8, 28, 3, cor, titulo);
  int y = 80;
  for (size_t i = 0; i < n; i++) {
    tela_texto(8, y, 2, linhas[i].cor, linhas[i].texto);
    y += 26;
  }
  tela_atualizar(0, TELA_ALTURA);
}

// Faixa de cima, com o video correndo embaixo.
static void tela_painel(uint16_t cor, const char *titulo, const char *const *linhas, size_t n) {
  if (!g_tela_ok) return;
  tela_retangulo(0, 0, TELA_LARGURA, TELA_ALTURA_TEXTO, COR_PRETO);
  tela_retangulo(0, 0, TELA_LARGURA, 8, cor);
  tela_texto(8, 24, 4, cor, titulo);
  int y = 72;
  for (size_t i = 0; i < n; i++) {
    tela_texto(8, y, 2, COR_BRANCO, linhas[i]);
    y += 26;
  }
  tela_atualizar(0, TELA_ALTURA_TEXTO);
}

// ---------------------------------------------------------------- etapas 1 a 3

static const char *nome_i2c(uint8_t e) {
  switch (e) {
    case 0x10: return "outra câmera (IMX?)";
    case 0x14:
    case 0x5D: return "touch GT911";
    case 0x18: return "áudio ES8311";
    case 0x30: return "outra câmera (SC?)";
    case 0x36: return "câmera";
    default:   return "outro";
  }
}

// Devolve true quando o OV02C10 foi encontrado e pode comecar o video.
static bool procurar_camera() {
  uint8_t achados[16];
  const size_t n = g_i2c_ok ? camera_i2c_varrer(achados, sizeof(achados)) : 0;

  bool camera = false, vizinhos = false;
  char lista[4][30] = {};
  relatar("");
  relatar("I2C (SDA 7, SCL 8): %u dispositivo(s)", (unsigned)n);
  for (size_t i = 0; i < n; i++) {
    relatar("  0x%02X  %s", achados[i], nome_i2c(achados[i]));
    if (i < 4) snprintf(lista[i], sizeof(lista[i]), "0x%02X %s", achados[i], nome_i2c(achados[i]));
    if (achados[i] == CAMERA_ENDERECO) camera = true;
    if (achados[i] == 0x14 || achados[i] == 0x5D || achados[i] == 0x18) vizinhos = true;
  }

  if (!camera && !vizinhos) {
    const Linha linhas[] = {
      {COR_BRANCO, "O I2C da placa está mudo: nem"},
      {COR_BRANCO, "touch nem áudio respondem."},
      {COR_BRANCO, ""},
      {COR_BRANCO, "Assim fica sem conclusão"},
      {COR_BRANCO, "sobre a câmera."},
      {COR_BRANCO, ""},
      {COR_AMARELO, "Confira se a placa é a"},
      {COR_AMARELO, "JC4880P443C, desligue da"},
      {COR_AMARELO, "energia e ligue de novo."},
    };
    tela_aviso(COR_AMARELO, "I2C SEM RESPOSTA", linhas, sizeof(linhas) / sizeof(linhas[0]));
    return false;
  }

  if (!camera) {
    const Linha linhas[] = {
      {COR_BRANCO, "A placa funciona, mas a"},
      {COR_BRANCO, "câmera (0x36) está muda."},
      {COR_BRANCO, ""},
      {COR_AMARELO, "1. Tire a placa da energia."},
      {COR_AMARELO, "2. Abra a trava do conector"},
      {COR_AMARELO, "   da câmera (CSI)."},
      {COR_AMARELO, "3. Encaixe o cabo reto, até"},
      {COR_AMARELO, "   o fundo, e feche a trava."},
      {COR_AMARELO, "4. Ligue e teste de novo."},
      {COR_BRANCO, ""},
      {COR_BRANCO, "Se repetir com o cabo bem"},
      {COR_BRANCO, "encaixado, o defeito está na"},
      {COR_BRANCO, "câmera, cabo ou conector."},
      {COR_BRANCO, ""},
      {COR_CINZA, "Responderam no I2C:"},
      {COR_CINZA, lista[0]},
      {COR_CINZA, lista[1]},
      {COR_CINZA, lista[2]},
      {COR_CINZA, lista[3]},
    };
    tela_aviso(COR_VERMELHO, "CÂMERA SEM RESPOSTA", linhas, sizeof(linhas) / sizeof(linhas[0]));
    return false;
  }

  uint16_t id = 0;
  const esp_err_t erro = camera_ler_id(&id);
  relatar("ID do sensor: 0x%04X (%s)", id, esp_err_to_name(erro));
  if (erro == ESP_OK && id == CAMERA_ID) return true;

  if (erro != ESP_OK) {
    const Linha linhas[] = {
      {COR_BRANCO, "A câmera aparece no I2C, mas"},
      {COR_BRANCO, "a leitura do sensor falhou."},
      {COR_BRANCO, ""},
      {COR_AMARELO, "Tire a placa da energia,"},
      {COR_AMARELO, "encaixe o cabo da câmera de"},
      {COR_AMARELO, "novo e repita o teste."},
    };
    tela_aviso(COR_VERMELHO, "LEITURA FALHOU", linhas, sizeof(linhas) / sizeof(linhas[0]));
    return false;
  }

  char linha_id[30];
  snprintf(linha_id, sizeof(linha_id), "ID lido: 0x%04X", id);
  const Linha linhas[] = {
    {COR_BRANCO, "A câmera responde, mas o"},
    {COR_BRANCO, "sensor é de outro modelo."},
    {COR_BRANCO, linha_id},
    {COR_BRANCO, "ID do OV02C10: 0x5602"},
    {COR_BRANCO, id == 0x5647 ? "0x5647 é o sensor OV5647." : ""},
    {COR_BRANCO, ""},
    {COR_AMARELO, "Este teste só mostra vídeo"},
    {COR_AMARELO, "do sensor OV02C10."},
  };
  tela_aviso(COR_AMARELO, "OUTRO SENSOR", linhas, sizeof(linhas) / sizeof(linhas[0]));
  return false;
}

// -------------------------------------------------------------------- etapa 4

static bool esperar_primeiro_quadro() {
  const uint32_t inicio = millis();
  while (millis() - inicio < PRAZO_PRIMEIRO_QUADRO_MS) {
    if (camera_pegar(100)) {
      camera_devolver();
      return true;
    }
  }
  return false;
}

static bool iniciar_video() {
  char detalhe[30] = "Quadros recebidos: 0";
  // Os projetos que usam este sensor divergem sobre os pacotes de linha,
  // entao o teste tenta os dois modos antes de culpar a camera.
  for (int modo = 0; modo < 2; modo++) {
    const bool sync_linha = modo == 1;
    const esp_err_t erro = camera_iniciar(sync_linha);
    if (erro != ESP_OK) {
      relatar("Vídeo, modo %d: erro em \"%s\": %s", modo + 1, camera_etapa(), esp_err_to_name(erro));
      snprintf(detalhe, sizeof(detalhe), "Erro 0x%x no modo %d", (unsigned)erro, modo + 1);
      continue;
    }
    if (esperar_primeiro_quadro()) {
      relatar("Vídeo, modo %d: quadros chegando", modo + 1);
      return true;
    }
    relatar("Vídeo, modo %d: nenhum quadro em %u ms", modo + 1, (unsigned)PRAZO_PRIMEIRO_QUADRO_MS);
    camera_parar();
  }

  const Linha linhas[] = {
    {COR_BRANCO, "O sensor OV02C10 responde,"},
    {COR_BRANCO, "mas o vídeo não chega."},
    {COR_BRANCO, detalhe},
    {COR_BRANCO, ""},
    {COR_AMARELO, "Tire a placa da energia,"},
    {COR_AMARELO, "encaixe o cabo da câmera de"},
    {COR_AMARELO, "novo e repita o teste."},
    {COR_BRANCO, ""},
    {COR_BRANCO, "Se repetir, mande o texto do"},
    {COR_BRANCO, "Monitor Serial para quem"},
    {COR_BRANCO, "está te ajudando."},
  };
  tela_aviso(COR_VERMELHO, "SEM VÍDEO", linhas, sizeof(linhas) / sizeof(linhas[0]));
  return false;
}

// -------------------------------------------------------------------- etapa 5

// Mostra o video ate ele parar de chegar.
static void acompanhar_video() {
  camera_medida_t m = {};
  uint32_t vistos = 0, iguais = 0, assinatura = 0;
  uint32_t ultimo_quadro = millis(), ultima_tela = 0, ultimo_relato = 0;
  uint32_t fps_inicio = millis(), fps_quadros = camera_quadros();
  float fps = 0;
  bool aprovada = false;

  if (g_tela_ok) {
    tela_retangulo(0, 0, TELA_LARGURA, TELA_ALTURA, COR_PRETO);
    tela_atualizar(0, TELA_ALTURA);
  }

  while (millis() - ultimo_quadro < PRAZO_VIDEO_PARADO_MS) {
    const uint16_t *quadro = camera_pegar(200);
    if (!quadro) continue;
    ultimo_quadro = millis();
    vistos++;
    camera_medir(quadro, &m);
    if (g_tela_ok) tela_video(quadro, CAMERA_LARGURA, CAMERA_ALTURA);
    camera_devolver();

    iguais = (m.assinatura == assinatura) ? iguais + 1 : 0;
    assinatura = m.assinatura;
    if (vistos % 4 == 0) camera_ajustar(&m);

    const uint32_t agora = millis();
    if (agora - fps_inicio >= 1000) {
      const uint32_t total = camera_quadros();
      fps = (total - fps_quadros) * 1000.0f / (agora - fps_inicio);
      fps_quadros = total;
      fps_inicio = agora;
    }
    if (agora - ultima_tela < 500) continue;
    ultima_tela = agora;

    const char *titulo = "TESTANDO";
    const char *dica1 = "Aponte a câmera para um";
    const char *dica2 = "lugar claro e com objetos.";
    uint16_t cor = COR_AMARELO;
    const bool tem_imagem = m.contraste >= CONTRASTE_MINIMO;
    const bool congelada = tem_imagem && iguais >= QUADROS_IGUAIS_MAX;

    if (vistos >= QUADROS_PARA_AJUSTE && tem_imagem && iguais == 0) aprovada = true;

    if (congelada) {
      titulo = "CONGELADA";
      cor = COR_VERMELHO;
      dica1 = "Os quadros chegam iguais.";
      dica2 = "Desligue, ligue e repita.";
    } else if (aprovada) {
      titulo = "CÂMERA OK";
      cor = COR_VERDE;
      dica1 = "Passe a mão na frente da";
      dica2 = "lente e veja a imagem mudar.";
    } else if (vistos >= QUADROS_PARA_AJUSTE) {
      titulo = "SEM IMAGEM";
      dica1 = camera_no_limite() ? "Está tudo escuro. Tire a" : "Está tudo liso. Tire a";
      dica2 = "película e mude a cena.";
    }

    char l1[32], l2[32], l3[32];
    snprintf(l1, sizeof(l1), "Sensor OV02C10 (0x%04X)", CAMERA_ID);
    snprintf(l2, sizeof(l2), "%dx%d a %.0f quadros/s", CAMERA_LARGURA, CAMERA_ALTURA, fps);
    snprintf(l3, sizeof(l3), "Brilho %u  Contraste %u", m.brilho, m.contraste);
    const char *linhas[] = {l1, l2, l3, "", dica1, dica2};
    tela_painel(cor, titulo, linhas, sizeof(linhas) / sizeof(linhas[0]));

    if (agora - ultimo_relato >= 2000) {
      ultimo_relato = agora;
      relatar("[%s] %.1f quadros/s, brilho %u, contraste %u, total %u", titulo, fps, m.brilho,
              m.contraste, (unsigned)camera_quadros());
    }
  }

  camera_parar();
  const Linha linhas[] = {
    {COR_BRANCO, aprovada ? "A câmera funcionou e depois" : "O vídeo começou e depois"},
    {COR_BRANCO, "parou de mandar imagem."},
    {COR_BRANCO, ""},
    {COR_AMARELO, "Confira o cabo da câmera e a"},
    {COR_AMARELO, "fonte USB. O teste recomeça"},
    {COR_AMARELO, "em alguns segundos."},
  };
  tela_aviso(COR_VERMELHO, "O VÍDEO PAROU", linhas, sizeof(linhas) / sizeof(linhas[0]));
}

// ----------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.begin(115200);
#endif
  delay(1500);  // tempo para o Monitor Serial conectar

  relatar("");
  relatar("Teste da câmera, Guition JC4880P443C");
  relatar("ESP32-P4 revisão v%u.%u, PSRAM %u MB, núcleo Arduino %s",
          (unsigned)(ESP.getChipRevision() / 100), (unsigned)(ESP.getChipRevision() % 100),
          (unsigned)(ESP.getPsramSize() / (1024 * 1024)), ESP_ARDUINO_VERSION_STR);

  const esp_err_t erro_tela = tela_iniciar();
  g_tela_ok = erro_tela == ESP_OK;
  relatar("Tela: %s", esp_err_to_name(erro_tela));

  const esp_err_t erro_i2c = camera_i2c_iniciar();
  g_i2c_ok = erro_i2c == ESP_OK;
  relatar("I2C: %s", esp_err_to_name(erro_i2c));
}

void loop() {
  if (procurar_camera() && iniciar_video()) acompanhar_video();
  delay(5000);  // repete o teste, util depois de mexer no cabo
}

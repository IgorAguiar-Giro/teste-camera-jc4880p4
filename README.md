# Teste da câmera da Guition JC4880P443C

Programa para descobrir se a câmera da placa funciona. Ele procura o sensor, liga o vídeo e mostra a imagem ao vivo na tela, com o resultado escrito em cima.

Feito para a placa **Guition JC4880P443C** (ESP32-P4, tela de 4,3 polegadas, 480x800) com a câmera **OV02C10** no conector CSI.

> **Situação do projeto:** o código compila nas versões 3.3.13 e 4.0.0 do núcleo ESP32 para Arduino. O primeiro teste em uma placa de verdade ainda está por fazer. Se o resultado for "SEM VÍDEO", mande o texto do Monitor Serial em uma [issue](../../issues) antes de concluir que a câmera está com defeito.

## Antes de gravar

O programa de fábrica da Guition é uma demonstração com cara de celular. Se a sua placa ainda tem essa tela, procure o aplicativo de câmera nela. Se a imagem aparecer ali, a câmera funciona e o teste acabou.

Gravar este teste apaga o programa de fábrica. Para guardar uma cópia antes, com o [esptool](https://docs.espressif.com/projects/esptool/) instalado:

```
esptool --chip esp32p4 read-flash 0 0x1000000 copia-de-fabrica.bin
```

## Jeito 1: gravar pelo navegador

1. Ligue a placa no computador pela USB e abra o [esptool-js](https://espressif.github.io/esptool-js/) no Chrome ou no Edge.
2. Clique em **Connect** e escolha a porta da placa. O texto da conexão mostra a revisão do chip, por exemplo `ESP32-P4 (revision v1.3)`.
3. Baixe o arquivo da sua revisão:

   | Revisão do chip | Arquivo |
   |---|---|
   | v0.x ou v1.x | [teste-camera-chip-antes-da-v3.bin](firmware/teste-camera-chip-antes-da-v3.bin) |
   | v3.0 ou mais nova | [teste-camera-chip-v3-ou-mais-novo.bin](firmware/teste-camera-chip-v3-ou-mais-novo.bin) |

4. Em **Flash Address**, escreva `0x0`. Escolha o arquivo e clique em **Program**.
5. Quando terminar, aperte o botão de reset da placa.

Se a porta não aparecer, troque para a outra entrada USB-C da placa.

O gravador aceita qualquer um dos dois arquivos, então confira a revisão antes. Com o arquivo trocado, a tela pode ficar apagada. Nesse caso, grave o arquivo certo por cima.

## Jeito 2: gravar pela IDE do Arduino

1. Em **Ferramentas > Placa > Gerenciador de placas**, instale **esp32**, da Espressif.
2. Baixe este repositório em **Code > Download ZIP**, extraia e abra `teste_camera/teste_camera.ino`.
3. Em **Ferramentas**, deixe assim:

   | Opção | Valor |
   |---|---|
   | Placa | ESP32P4 Dev Module |
   | Chip Variant | Before v3.00 (ou v3.00 or newer, conforme a revisão) |
   | PSRAM | Enabled |
   | Flash Size | 16MB |
   | Flash Mode | DIO |
   | Partition Scheme | 16M Flash (3MB APP/9.9MB FATFS) |
   | USB Mode | Hardware CDC and JTAG |
   | USB CDC On Boot | Enabled |

4. Clique em **Carregar**.

O teste usa só o que já vem no pacote da Espressif.

## Como ler o resultado

| Na tela | O que quer dizer |
|---|---|
| **CÂMERA OK** (verde) | O sensor respondeu e os quadros chegam com imagem que muda. Confira o vídeo embaixo: passe a mão na frente da lente. |
| **CÂMERA SEM RESPOSTA** (vermelho) | A placa funciona e a câmera está muda. Reencaixe o cabo com a placa desligada e repita. Se continuar, o defeito está na câmera, no cabo ou no conector. |
| **LEITURA FALHOU** (vermelho) | A câmera aparece, mas a comunicação falha. Reencaixe o cabo e repita. |
| **SEM VÍDEO** (vermelho) | O sensor responde e o vídeo não chega. Reencaixe o cabo e repita. |
| **CONGELADA** ou **O VÍDEO PAROU** (vermelho) | O vídeo começou e travou. Confira o cabo e a fonte USB. |
| **SEM IMAGEM** (amarelo) | Os quadros chegam pretos ou lisos. Tire a película da lente e aponte para um lugar claro. |
| **OUTRO SENSOR** (amarelo) | A câmera responde, mas é de outro modelo. |
| **I2C SEM RESPOSTA** (amarelo) | Nem touch nem áudio respondem. O teste fica sem conclusão; confira se a placa é a JC4880P443C. |

A imagem pode aparecer girada, espelhada ou com a cor um pouco diferente do real. O teste avalia se a câmera funciona, e a cor recebe só um ajuste básico.

Se a tela ficar apagada, abra o **Monitor Serial** em 115200. O mesmo relatório sai nas duas entradas USB-C.

**Sempre tire a placa da energia antes de mexer no cabo da câmera.**

## Como o teste funciona

1. Procura os aparelhos do I2C da placa (SDA 7, SCL 8). O touch e o áudio estão no mesmo barramento, então servem de comparação: se eles respondem e a câmera fica muda, o problema está do lado da câmera.
2. Lê a identificação do sensor no endereço `0x36`. O OV02C10 responde `0x5602`.
3. Liga o vídeo em 1288x728, com uma via MIPI a 400 Mbit/s, e espera os quadros. Se o primeiro modo de sincronismo falhar, tenta o segundo.
4. Mede brilho, contraste e mudança entre quadros, ajusta a exposição e mostra o vídeo.

O pacote da Espressif traz drivers de várias câmeras, e o OV02C10 ficou de fora. Por isso ela falta nas listas prontas da IDE, e o driver vem junto neste projeto.

## Arquivos

- `teste_camera/teste_camera.ino`: as etapas do teste e as mensagens.
- `teste_camera/camera.c`: sensor, receptor CSI e processador de imagem.
- `teste_camera/tela.c`: tela, texto e vídeo.
- `firmware/`: os arquivos prontos para gravar, gerados pelo [GitHub Actions](../../actions) deste repositório.

## Créditos e licenças

- Tela: adaptada de [ultramcu/guition-jc4880p4-bsp](https://github.com/ultramcu/guition-jc4880p4-bsp) (MIT).
- Registradores do OV02C10: driver da Espressif distribuído pela Guition (Apache-2.0).
- Montagem do vídeo conferida com [GalusPeres/HomeTiles](https://github.com/GalusPeres/HomeTiles) (MIT) e [kdmukai/esp-board-common](https://github.com/kdmukai/esp-board-common).
- Dados da placa: [seobaeksol/JC4880P443C_I_W](https://github.com/seobaeksol/JC4880P443C_I_W).
- Fonte: [dhepper/font8x8](https://github.com/dhepper/font8x8) (domínio público).

O código deste projeto usa a licença MIT, exceto `camera.c` e `ov02c10_regs.h`, que seguem a Apache-2.0. Os textos estão em [LICENSE](LICENSE) e [licencas/](licencas/).

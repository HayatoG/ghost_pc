# Como o jogo controla o ritmo dos quadros

> **Estudo de caso / Case study:** o projeto é só um estudo de caso, desenvolvido no tempo disponível do autor, quando possível. / The project is only a case study, developed in the author's available time, when possible.

Análise de 01/12/2026 no Ghidra (ReVa, `r5900:LE:32:default`), sobre o `SLES_530.20`. Os endereços são do executável do jogo; nenhum byte dele está aqui.

## Peças

| Endereço | Papel | Como foi visto |
|---|---|---|
| `0x00265794` | inicialização do laço principal: chama `0x19bfb4(0x391138)` e grava `2` em `0x39117c` (instrução em `0x265828`) | decompilação e xref de escrita |
| `0x0019bfb4` | cria o semáforo do quadro, zera a estrutura em `0x391138`, define o intervalo inicial `1` e registra o tratador de VBlank | decompilação |
| `0x0019c070` | `sceGsSyncVCallback(0x19c0ec)` | decompilação |
| `0x0019c11c` | tratador de VBlank: conta vsyncs e libera o quadro | decompilação |
| `0x0019c0c8` | `WaitSema` do quadro (a espera do laço principal) | decompilação |
| `0x0019c3a4` | fim do quadro: espera o semáforo e calcula o fator de tempo | decompilação |

## Estrutura em `0x391138`

| Deslocamento | Endereço | Conteúdo |
|---|---|---|
| `+0x00` | `0x391138` | total de VBlanks |
| `+0x04` | `0x39113c` | total de quadros entregues |
| `+0x14` | `0x39114c` | intervalo em vigor (VBlanks por quadro) |
| `+0x18` | `0x391150` | VBlanks já passados neste quadro |
| `+0x1c` | `0x391154` | VBlanks de atraso |
| `+0x34` | `0x39116c` | VBlanks que o último quadro levou |
| `+0x44` | `0x39117c` | intervalo pedido (`2` no laço principal) |
| `+0x48` | `0x391180` | orçamento de tempo, lido só pelo fim do quadro |

## Regra

A cada VBlank o tratador soma 1 em `+0x18`. Antes de chegar ao intervalo, nada é liberado. Ao chegar, se a thread principal está esperando o semáforo, o quadro é entregue; se não está, o atraso é contado e o quadro espera o próximo VBlank.

Com intervalo 2 e vídeo PAL (50 Hz), o teto é **25 quadros por segundo**: é o desenho do jogo, não uma limitação do port.

## Fator de tempo

No fim do quadro (`0x19c3a4`):

```
fator (0x4802ec, copiado em 0x4802f0) = VBlanks do último quadro (0x39116c) / divisor (0x4802e8)
```

O fator tem muitas leituras em outras funções (por exemplo `0x25c7b8`, `0x28c3e0`, `0x298768`), então a lógica compensa quadros atrasados. O divisor é escrito por `0x001be010` com acesso relativo a `gp` (por isso o xref direto não o mostra). Valor medido com `PS2X_MEMWATCH` no boot PAL: **50,0**; o fator fica em 0,04 (2 VBlanks) e sobe para 0,06 ou 0,08 em quadros atrasados.

## O caminho de 60 Hz do próprio jogo

`0x001be010(modo)` grava o modo e os valores de tempo (acesso relativo a `gp = 0x484470`):

| Endereço | Conteúdo | Modo 1 (PAL) | Outros modos |
|---|---|---|---|
| `0x4802dc` | modo de vídeo | 1 | 0 ou 2 |
| `0x4802e4` | frequência (inteiro) | 50 | 60 |
| `0x4802e8` | frequência (float), o divisor | 50,0 | 60,0 |
| `0x4802ec`, `0x4802f0` | passo de tempo | 1/50 | 1/60 |
| `0x4802f4` | escala de tempo | 1,0 | 1,0 |

Quem chama (funções de configuração de vídeo, alcançadas por tabela):

| Função | Vídeo pedido | Modo |
|---|---|---|
| `0x0026559c` (boot), `0x00265650` | PAL | 1 |
| `0x00265440`, `0x002654f4` | NTSC | 0 |
| `0x002656ec` | progressivo 480p (menu em `0x00228004`) | 2 |

Quem lê o modo: `0x00126660` (posição da tela; 0 e 1 seguem o mesmo ramo), `0x0016db14` (limite de 625 ou 525 linhas) e `0x0024cfc0` (no modo 1 multiplica dois tempos lidos de texto por **5/6**, ou seja, dados escritos em quadros de 60 Hz; pelo uso parecem ser legendas, **não confirmado**). Quem lê a frequência inteira (durações de efeitos): `0x00244350`, `0x00244380`, `0x002446ac`, `0x0024546c`, `0x002665cc`, `0x00275ed8`, `0x0027cd44`, `0x00281820`.

## Ajuste aplicado no port (01/12/2026)

`ghost_overrides.cpp` troca `0x001be010` por um envoltório quando `PS2X_VIDEO_HZ=60`: se o jogo pede o modo 1 (PAL), o argumento vira 0 (NTSC) e a função original roda. Nada mais muda; a 50 Hz o envoltório não é instalado. Se o menu de vídeo do jogo pedir PAL de novo, o envoltório vale também.

Verificado na cena 3D: divisor gravado como **60,0** no boot (`PS2X_MEMWATCH`); **59,94 / 59,95 vsync/s** na janela 7530-7640 (~30 quadros/s); oráculo a 50 Hz idêntico; a mesma sequência de eventos (aviso de chamada, abertura da caixa de diálogo, texto) acontece alguns vsyncs mais tarde que sem o ajuste, como esperado com a lógica em tempo real. Não verificado: durações cronometradas contra o console, vídeos pré-gravados e partes do jogo fora dessa cena.

## 60 quadros por segundo de verdade (experimental, 01/12/2026)

Meta do usuário: 60 imagens novas por segundo, não só 60 vsyncs. O tratador de VBlank (`0x19c11c`) copia o
intervalo pedido (`+0x44`, `0x39117c`) para o intervalo em vigor (`+0x14`) a cada quadro, e o único lugar que
grava o pedido é a inicialização (com `2`). `ghost_overrides.cpp` envolve a espera de quadro (`0x19c0c8`):

- sempre: conta um quadro do jogo (`ps2_frame_flips::onGameFrame`), que vira a coluna `game_fps` do CSV de
  `PS2X_FPS_LOG` e o `game_fps` do resumo `[perf]`. O jogo não troca o `DISPFB` (fica em `0x9400`: desenha
  num buffer e copia para a tela), então a heurística genérica por `DISPFB` daria 0;
- com `PS2X_GHOST_FPS=60` (e `PS2X_VIDEO_HZ=60`): troca o `2` por `1` antes de cada espera. O fator de tempo
  passa a ser 1 vsync / 60 sozinho.

Medido na rota longa (`pad_scripts/gameplay_30fps.txt`, depois de 45 s de jogo):

| Modo | Imagens novas/s (média / pior segundo) | Relógio do jogo |
|---|---|---|
| sem limitador, relógio do convidado | 47,3 / 32 | — |
| modo normal, limite de 60 | — (contador ainda sem a contagem do jogo) | 49,7 vsync/s = 85 % do tempo real |

Ou seja: funciona, mas o computador ainda não acompanha; o jogo fica ~15 % lento. Falta desempenho (~1,3x na
média, ~1,9x nos piores trechos). Não verificado ainda: física, animações e vídeos a 1 vsync por quadro.

## O que isso significa para a meta de 30 quadros

- A 50 Hz e intervalo 2 não há como passar de 25.
- Com `PS2X_VIDEO_HZ=60` o teto vira 30. Se o jogo continuar no modo PAL, cada quadro avança 0,04 s de jogo em 0,033 s reais: **20 % rápido demais**.
- O ajuste certo é fazer o jogo tomar o caminho de 60 Hz dele (modo diferente de 1), e não escrever o divisor por fora: assim os tempos em quadros também acompanham.
- Vídeos pré-gravados (25 quadros/s) não passam por esses valores; a 60 Hz tendem a tocar mais rápido (**não medido**).
- O vsync do convidado nunca "atrasa" por causa do computador: o relógio do convidado anda com os ciclos executados. Se o computador não dá conta, o jogo fica mais lento, não pula quadros.

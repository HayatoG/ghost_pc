# STATUS

> **Estudo de caso / Case study.** Ver `README.md`.

Só números medidos. Máximo de 120 linhas.

## Arquitetura
Tier 2, recompilação estática (aprovada em 08/12/2026). Lifter: PS2Recomp `ccc1655` (`lifter.lock.json`); alterações nossas só em cópia, ancoradas (`tools/patch_lifter.py`, `tools/build_runtime.py`).

## Binário (medido em 08/12/2026, leitura do cabeçalho ELF)
`SLES_530.20`, ELF32 MIPS little-endian, entrada `0x00100008`, 3 742 404 bytes.
`.text` `0x00100000` + `0x233190`; `.vutext` `0x1300`; `.vudata` `0xe500`; várias seções `.DVP.overlay.*` (microcódigo de VU); sem notas ELF.
SHA-256 `9ddec62618d6770261ae87cb53eec04552d8f67ba794e3c5e8689b7523e258f7`.

## Inventário e levantamento (08/12/2026)
Ghidra 12.1.4 + ghidra-emotionengine-reloaded 2.1.39, projeto novo; exportador do PS2Recomp + `tools/ghidra/CreateGapFunctions.java`.
- Análise automática sozinha: 7462 funções, 845 vãos, 83 368 bytes não nulos de `.text` de fora.
- Com a regra dos vãos: +2315 funções (9777), 32 570 rótulos, **0 bytes não nulos fora de corpos de função**.
- `make.py gen`: 42 347 entradas; 42 294 recompiladas, 53 stubs, 0 puladas, 0 falhas de decodificação, 0 instruções não tratadas; 42 350 arquivos, 358 MB; duas execuções com o mesmo digest.
- 4546 avisos de salto indireto não resolvido (400 740 entradas de reserva).

## Marcos
| Marco | Estado |
|---|---|
| M0 | em andamento: hashes, ignore, lifter fixado e `make.py check` prontos; **falta o oráculo** |
| M1 | parcial: cobertura de funções ok; ULA e memória inteiras conferidas; FPU conferida na faixa normal salvo sinal de zero; MMI conferida salvo `PMADDW/PMSUBW`; VU0 conferido na faixa normal, com flags MAC; desvios sem ligação conferidos; chamadas, saltos indiretos e VU1 **não medidos** |
| M2–M5 | não iniciados (M3: só a medição do Q9, com diferenças) |

## Conformidade (`make.py diff`, 08/12/2026)
C++ do lifter compilado com `/fp:strict`. Todos com **0 divergências**:

| Oráculo | Referência | Codificações | Vetores |
|---|---|---:|---:|
| ULA 32 bits | Unicorn 2.1.2 MIPS32 | 82 | 26 109 |
| Memória até 32 bits | Unicorn 2.1.2 MIPS32 | 120 | 5 400 |
| ULA 64 bits, divisão por zero, `INT_MIN/-1` | PCSX2 2.8.2 interpretador | 123 | 34 503 |
| Memória até 64 bits (`LD/SD/LDL/LDR/SDL/SDR/LWU`) | PCSX2 2.8.2 interpretador | 216 | 5 400 |

Sensibilidade conferida com erro injetado (Unicorn: 299 acusados; PCSX2: 288). O PCSX2 é emulador, não hardware.
**Não coberto:** desvios e saltos, parte alta de 128 bits (`LQ/SQ`: só a metade baixa), estouro de `ADD/SUB/ADDI`, MULT com `rd`, `*1`, endereços especiais, VU1.

### FPU (24 codificações, 15 744 vetores, PCSX2 interpretador): **com divergências**
| C++ levantado rodando com | Faixa normal | das quais 1 ULP | Especiais* | Só flags do FCR31 |
|---|---:|---:|---:|---:|
| arredondamento padrão do host (como o runtime está) | 3332 | 3077 | 1261 | 257 |
| arredondamento para zero (experimento) | 14 | 0 | 998 | 457 |

\* denormais, expoente 255 e saturação: o PCSX2 satura expoente 255, então aqui é referência fraca.
Restantes na faixa normal com truncamento: `MAX/MIN` entre `+0` e `-0` (2) e `SQRT(-0)` (12; o comentário do lifter diz que o hardware dá `+0`, não verificado). Corrigido no Q6b; o `diff` segue vermelho pelos casos restantes.

### MMI (126 codificações, 12 600 vetores, PCSX2 interpretador)
Lifter original: **34 instruções divergiam** (7 usadas pelo jogo). Com `src/ee/ghost_mmi.h` (Q5b): **2 divergem**, `PMADDW` e `PMSUBW`, nenhuma no `.text` do jogo.

### VU0 macro (114 codificações, 13 680 vetores, PCSX2 interpretador)
| | Faixa normal | Especiais |
|---|---:|---:|
| Lifter original | 505 | 2046 |
| Com `src/ee/ghost_vu0.h` (`VDIV`, `VSQRT`, `VRSQRT`, `VCLIP`) | 5 | 1929 |

Restam: sinal de zero em `MAX/MIN` (3) e 1 ULP em `VRSQRT` (2). Flags MAC/status (Q7b): o lifter não as calculava (mais de 10 mil vetores diferiam); agora em `ghost_vu0::flags`. Faixa normal: **0** diferenças em MAC e status (Z S U O e sticky) nas FMAC; especiais: 57.
`OPMULA/OPMSUB` preservam os bits de `w` da MAC anterior (comportamento observado no PCSX2). 13 902 chamadas no código do jogo; digest `b476c998…`; boot de 60 s com captura idêntica byte a byte à anterior.
`VF00` constante (Q5c): o lifter o gravava (163 escritas no código do jogo); corrigido em `src/lifter/ghost_vf0.h`. Com 4 casos de destino `vf0` (118 codificações, 14 160 vetores): `vf0` alterado em 0; sem a correção o teste acusa os 4. Faixa normal e especiais iguais (5 e 1929).
Relevantado: digest `838dd22b…`, duas execuções iguais; build e boot seguintes mostram o mesmo menu.
Não coberto: `LQC2/QMTC2` com `vf0`, inteiros VI, transferências, `LQI/SQI`, `VCALLMS`, `CTC2/CFC2` do R (gerador `VR*` coberto; ver Q-C).

### Fluxo de controle (Q11: 66 funções, 2640 vetores, PCSX2 interpretador): **0 divergências**
Funções inteiras pelo gerador do lifter: desvios condicionais e *likely*, `BC1x`, `J`, laços para trás, `JR $ra`, delay slot que altera operando do desvio ou `$ra`. Uma codificação errada no próprio teste foi acusada (128 divergências), o que mostra que ele enxerga o fluxo.
Não coberto: `JAL/JALR/B..AL`, `JR` indireto, `BC0x/BC2x`, saída no meio de um laço pedida pelo escalonador.

### Metade alta dos registradores (118 codificações, 3540 vetores, PCSX2 interpretador): **0 divergências**
`MOVZ/MOVN` copiavam 128 bits; no R5900 copiam 64 (`src/lifter/ghost_special_override.h`). Achado pelo Q8. Digest `86eb2309…`.

### Funções reais do jogo (Q8, `make.py verify`): **395 reexecutadas, 0 divergentes**
Estado de entrada capturado no port, código original reexecutado no PCSX2; compara registradores e toda a RAM acima de `0x00100000` + scratchpad.
Só o caminho boot → menu de idioma (90 s, pedidas até 2000). Descartadas: 72 por stub do HLE, 41 hardware, 21 não voltaram ao chamador, 14 troca de thread, 12 syscall (tentativas, não funções distintas).
Não coberto: funções descartadas, memória do kernel, `$k0/$k1`, bits do FCR31 além da condição, ordem entre threads.

## Build (08/12/2026)
MSVC 2022, 1434 unidades, 0 com `/fp:fast`, 1373 com `/fp:strict`; link concluído (137 MB). Sem LTCG (o `link.exe` estoura a pilha com `/GL`).
A thread do jogo trunca (`src/ee/ghost_fp_mode.h`, Q6b): FPU na faixa normal sem diferença de 1 ULP; restam 14 casos de sinal de zero (`MAX`, `MIN`, `SQRT(-0)`). O link usa `/FORCE:MULTIPLE` (do projeto original): símbolos duplicados não falham.

## Boot (Q7, 08/12/2026)
Primeiro executável (sem correções), 20–30 s: o ELF carrega e executa; 0 alvos ausentes e 0 syscalls desconhecidas no log; **nenhum quadro**.
Parava em `sceSifInitRpc` (`0x002D1588`), esperando o IOP, porque o SDK não estava identificado.
O analisador do próprio PS2Recomp reconhece o SDK por assinatura; ligamos só a fronteira com IOP/periféricos (115 funções, `tools/sdk_stubs.py`).
Boot seguinte (30 s): `sceSifInitRpc` passa; parava em `0x002D6340`, esperando o `LOADFILE` da BIOS.
`sceSifLoadModule` ligado à mão (`0x002D6C80`, evidência em `tools/sdk_stubs.py`): 116 funções. Relevantado: digest `d316b368…`, duas execuções iguais.
Boot seguinte: 9 módulos IOP, `GsSetCrt` PAL e os 7 arquivos do disco; parava em `WaitSema` (`ra=0x19CA18`).
Causa: o runtime só concluía (e interrompia) um DMA em cadeia que transportasse dados; corrigido por alteração ancorada (`patch_empty_dma_chain`).
**Primeiro quadro** (60 s, com janela, não headless): menu de idioma desenhado, 5 opções legíveis; 0 alvos ausentes, 0 syscalls desconhecidas, 0 linhas de não implementado ou erro no log.
A captura é só da janela (`tools/window_shot.py`, em `logs/`, não versionada). Sem comparação com referência (Q9) e sem entrada testada.

## Primeiro quadro (Q9, `make.py frame --seconds 35`, 08/12/2026): **diferente**
Menu de idioma, 639×511: quadro apresentado pelo port × framebuffer na VRAM de um savestate do PCSX2 (GS em software).
326 529 pixels; 66 266 diferentes (20,3%), 33 526 com diferença > 8 em algum canal; erro médio absoluto 3,17 de 255; 1444 nas colunas `x % 64 == 63` (U7).
As diferenças se concentram em bordas e texturas; o fundo liso é igual. Deslocar 1 pixel inteiro não resolve (medido em linhas alternadas).
Não coberto: DISPFB da referência (suposto igual ao do port), alfa, saída de vídeo, outras telas.

## Entrada e telas seguintes (Q10, 08/12/2026)
`--pad <roteiro>`: botões do controle 1 por tick de vsync do guest (`tests/pads/`); teclado e gamepad do host são ignorados.
O jogo descartava os botões: só aceita o pacote `0x73` (`0x101E30`) e o runtime listava um único modo de pad. PCSX2 2.8.2 com o PADMAN do disco: 2 modos `[4, 7]`; corrigido por alteração ancorada (`patch_pad_mode_table`).
Com `CROSS` a cada 300 ticks: idioma → carga do memory card → logos → abertura → **título** ("Press START"); 0 alvos ausentes e 0 syscalls desconhecidas. Telas vistas, não comparadas com referência.
`NEW GAME` (`tests/pads/new_game.pad`) travava no vídeo com chamada nula em `0x192E20`: o HLE punha descritores RPC falsos em `0x01F10000`, o jogo os sobrescrevia e 8 KB iam para `0x80362A23`. Pools movidos para a área do kernel (`patch_hle_pools`).
Depois: vídeo completo e cenas da primeira missão em 3D (0 alvos ausentes). **Com o controle do jogador, o cenário some e vem `CONTINUE`/`EXIT` sozinho** (sem nenhum botão); causa não medida (ver U10).

## Desconhecidos abertos
- U10: o cenário some na jogabilidade da primeira missão. Corrigido o alinhamento de `LQ/SQ` (colisão lia o ponto errado), mas o cenário continua sumindo. Ver `records/001-missao-colisao.md`.
- U2: alvos reais dos 4546 saltos indiretos (só aparecem em execução).
- U3: stubs (53 de syscall por nome do exportador + 115 do SDK por assinatura) substituem código do jogo pelo HLE do runtime; sem prova de equivalência.
- U5: o PCSX2 para em `SUB` com `rt = 0x80000000` mesmo sem estouro matemático; comportamento no PS2 não verificado.
- U1: quanto o PCSX2 reproduz o FPU não-IEEE e as VUs do R5900 (sem PS2 real para conferir).

- U6: `PMADDW/PMSUBW`: o PCSX2 dá 1 a mais na palavra alta em parte dos vetores; seguimos a acumulação de 64 bits. O jogo não usa.
- U7: riscos pretos verticais no menu, espaçados em 64 pixels do original; causa não investigada (rasterização do GS do runtime é suspeita).

- U8: causa das diferenças do Q9 em bordas e texturas; suspeita (não verificada) de amostragem/subpixel no rasterizador do runtime.
- U9: a VRAM do port lida logo após a apresentação traz no fbp 0 restos de outro desenho que não aparecem no quadro apresentado; causa não investigada.

## Item atual
Ver `QUEUE.md`.

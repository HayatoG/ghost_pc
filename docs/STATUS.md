# STATUS

> **Estudo de caso / Case study.** Ver `README.md`.

Só números medidos. Máximo de 120 linhas.

## Arquitetura
Tier 2, recompilação estática (aprovada em 08/12/2026). Lifter: PS2Recomp `ccc1655` (`lifter.lock.json`), sem patches.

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
| M1 | parcial: cobertura de funções ok; ULA inteira de 32 bits conferida; resto **não medido** |
| M2–M5 | não iniciados |

## Conformidade (`make.py diff`, 08/12/2026)
C++ do lifter compilado com `/fp:strict` x Unicorn 2.1.2 MIPS32: 82 codificações, 26 109 vetores, **0 divergências**. Sensibilidade conferida: referência trocada de `addu` para `subu` acusa 299.
Loads/stores de até 32 bits (inclui `LWL/LWR/SWL/SWR`): 120 codificações, 5 400 vetores, **0 divergências** (registrador e janela de 16 bytes).
**Não coberto:** operações `d*`, operandos de 64 bits, `LD/SD/LQ/SQ/LDL/LDR/SDL/SDR`, endereços especiais, desvios, MULT com `rd`, `*1`, divisão por zero, `INT_MIN/-1`, estouro, FPU, MMI, VU0, VU1.

## Desconhecidos abertos
- U2: alvos reais dos 4546 saltos indiretos (só aparecem em execução).
- U3: 53 stubs do TOML são classificados por nome; sem prova de equivalência.
- U4: referência para 64 bits (o modo MIPS64 do Unicorn 2.1.2 neste host levanta exceção 12 em qualquer instrução).
- U1: qual referência independente cobre as instruções específicas do R5900 (MMI, FPU não-IEEE) e as VUs.

## Item atual
Ver `QUEUE.md`.

# STATUS

> **Estudo de caso / Case study.** Ver `README.md`.

Só números medidos. Máximo de 120 linhas.

## Arquitetura
Tier 2, recompilação estática (aprovada em 08/12/2026). Lifter: PS2Recomp `ccc1655` (`lifter.lock.json`), sem patches.

## Binário (medido em 08/12/2026, leitura do cabeçalho ELF)
`SLES_530.20`, ELF32 MIPS little-endian, entrada `0x00100008`, 3 742 404 bytes.
`.text` `0x00100000` + `0x233190`; `.vutext` `0x1300`; `.vudata` `0xe500`; várias seções `.DVP.overlay.*` (microcódigo de VU); sem notas ELF.
SHA-256 `9ddec62618d6770261ae87cb53eec04552d8f67ba794e3c5e8689b7523e258f7`.

## Inventário do zero (08/12/2026, `make.py inventory`)
Ghidra 12.1.4 + ghidra-emotionengine-reloaded 2.1.39, projeto novo, script de exportação do PS2Recomp.
7462 funções e 31583 rótulos (39045 linhas); 53 stubs. `.text`: 2 306 448 bytes; 2 217 588 cobertos pelas linhas do CSV (otimista: inclui rótulos); 5 492 de nop fora; **83 368 não nulos fora**, em 845 vãos (808 contêm `jr ra`).

## Marcos
| Marco | Estado |
|---|---|
| M0 | em andamento: hashes, ignore, lifter fixado e `make.py check` prontos; **falta o oráculo** |
| M1–M5 | não iniciados |

## Desconhecidos abertos
- U1: qual referência independente cobre as instruções específicas do R5900 (MMI, FPU não-IEEE) e as VUs.

## Item atual
Ver `QUEUE.md`.

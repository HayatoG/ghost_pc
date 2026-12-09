# 002 — VRNEXT não gravava o destino, 09/12/2026

> **Estudo de caso / Case study.** Ver `README.md`.

## Como apareceu
`make.py verify --from-tick 9900` na primeira missão: 112 de 1082 funções com diferença. `tools/localize.py` (reexecução
avulsa do C++ gerado, comparada com o PCSX2 parado em endereços do traço) apontou, em `0x24A824`, a instrução
`0x4B01043C`: `vrnext.x $vf1, $R`. O lifter fixado avançava um estado próprio e **não escrevia `$vf1`**, nem mantinha o
registrador R de 23 bits (valor lido 1,0 a 2,0). O jogo recebia o que já estava no registrador. Há 509 `VRNEXT` no ELF.

## Correção
`ghost_vu0::vrnext/vrget/vrinit/vrxor` (`src/ee/ghost_vu0.h`, desvio em `src/lifter/ghost_vu0_override.h`). R é
`0x3F800000 | 23 bits`; `VRNEXT` desloca e realimenta com os bits 4 e 22. O `verify` agora captura, restaura e compara R.
Oráculo `tests/differential/test_ee_vu0.py`: `vrinit`, `vrnext`, `vrxor`, `vrnext.5` com 0 divergências em 120 vetores
cada; `vrget` depois de `vrnext>vf0` diverge por causa da pergunta **Q-C** (`QUESTIONS.md`).

## Não medido
Se isso explica o U10. A sequência de R no hardware real não foi comparada (só o PCSX2).

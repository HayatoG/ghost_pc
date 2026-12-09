# 001 — Cenário some na primeira missão (U10), 08/12/2026

> **Estudo de caso / Case study.** Ver `README.md`.

## Sintoma
`tests/pads/new_game.pad`: as cenas em motor mostram o cenário. Quando o controle passa ao jogador (perto do tick
10000) sobra o HUD sobre fundo azul e, sem nenhum botão, vem `CONTINUE`/`EXIT`. Queda da personagem é suspeita, não
medida.

## Medição (`make.py verify --samples 3000 --from-tick 10000 --seconds 760 --pad tests/pads/new_game.pad`)
990 funções capturadas e reexecutadas no PCSX2 interpretador: 80 com diferença. Descontando o sinal de zero em
registradores de ponto flutuante, sobram 12:

| Funções | Diferença |
|---|---|
| `0x26623C`, `0x101C5C` | não voltam no PCSX2 em 20 s (região do pad) |
| `0x1085B4`, `0x1A2138`, `0x250478`, `0x16D348`, `0x16689C` | `Q`: port `7fffffff`, PCSX2 `7f7fffff` |
| `0x142778`, `0x142554` | 1 ULP em `Q` e em resultados derivados |
| `0x2C5828` | resultado e pilha diferentes |
| `0x12F618` | matriz em memória diferente, `HI/LO` diferentes |
| `0x11CAE0` | muitos `VF`, `ACC` e flags diferentes |

`0x11CAE0` chama `0x1BF940`, um teste de raio contra malha: decide com `CFC2 $vi17` (flags MAC). Pelos registradores
de saída, port e PCSX2 seguem caminhos diferentes ali. O primeiro ponto de divergência **não foi localizado**.

## Descartado
- Destino `vf0` nas comparações: o C++ calcula as flags antes de restaurar o registrador.
- Latência das flags MAC: sonda no PCSX2 (`vsub.xy`, `vadd.z`, 0 a 4 `vnop`, `CFC2`) dá `0000`, como o port; sozinho,
  o `vsub.xy` dá `00c0`. PCSX2 é emulador: o hardware real não foi medido.

## Próximo passo
Comparar o estado dentro de `0x1BF940` em cada `CFC2`: traço no port (cópia em `work/`) e reexecução no PCSX2
parando nos mesmos endereços.

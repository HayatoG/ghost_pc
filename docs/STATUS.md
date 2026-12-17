# STATUS — ghost_pc

> **Estudo de caso / Case study.** PT-BR: projeto de estudo pessoal, desenvolvido no tempo disponível, quando possível. EN: personal case study, developed in the author's available time, when possible.

Máximo de 120 linhas. Só números medidos, com a fonte. Atualizar ao fechar um item da `QUEUE.md`.

## Arquitetura
**Tier 2: recompilação estática** do EE com PS2Recomp + runtime HLE (decisão já registrada no `AGENTS.md` da base). Lógica do jogo não é reescrita à mão.

## Gates (padrão 1:1)

| Marco | Gate | Estado | Evidência |
|---|---|---|---|
| M0 | Hashes fixados, nada do jogo no git | parcial | `binary-manifest.json`, `tools/check.py` |
| M0 | Oráculo independente | parcial | há apoio para dirigir o PCSX2 (`pcsx2_drive.ps1`, `pine.py` na base), sem gate automático; `gs_oracle.ps1` só mede determinismo do próprio port |
| M1 | 100% das funções levantadas mecanicamente | não verificado nesta árvore | 8890 funções no total (`ps2recomp-spike.md`) |
| M1 | Fuzz de instruções EE/VU contra referência (0 divergências) | **ausente** | não há fuzzer do R5900/MMI/VU0 |
| M2 | Lockstep `--verify N` de registradores e RAM | **ausente** | há verificações locais (`PS2X_THREADS=vu-verify`, modo de verificação do `localize_guest_functions.py`) |
| M2 | Determinismo e regressão de imagem | existe, não rodado nesta sessão | `regress.md`: referência é o **próprio port**, então detecta regressão, não prova paridade com o PS2 |
| M3 | Pixel 1× contra referência externa; áudio | aberto | som ainda não implementado |
| M4 | Controles, saves, opções com A/B | parcial | pad virtual; memory card pendente |

## Medições (não repetidas nesta sessão)
- Cena 3D: **28,3 vsync/s** com GS por hardware; alvo 50 (`relatorio-performance.md`, 05/11/2026, uma corrida).

## Divergências conhecidas em relação ao padrão
1. Runtime e código gerado compilam com **`/fp:fast`** (`ReleaseMode.cmake` e `CMakeLists.txt` via `patches/ps2xRuntime-modified.patch`); o padrão pede ponto flutuante estrito. Partes do rasterizador dependem da fusão de FMA desse modo. Ver `QUESTIONS.md` Q2.
2. `tools/lazy_vu0_mac.py` (base) **reescreve o C++ gerado** sem conferir a contagem exata de ocorrências. Na árvore em `C:` há 8543 chamadas marcadas em 889 arquivos.

## Árvores de trabalho
`F:\ghost_pc` é um clone sem `work/`, ISO nem a base como pasta-pai. Build e dump ficam em `C:\Users\guilh\Documents\ps2decomp`.

## Desconhecidos abertos
- U1: comportamento de arredondamento/denormal do FPU do EE e das VUs sob `/fp:fast` não medido contra referência.
- U2: ordem de carga dos módulos IOP não confirmada por xref (`iop-boot.md`).

## Item atual
Aguardando o dono aprovar a ordem da `QUEUE.md`.

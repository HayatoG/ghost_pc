# Architecture — Ghost in the Shell: Stand Alone Complex (ghost_pc)

> **Estudo de caso / Case study.** PT-BR: projeto de estudo pessoal; o desenvolvimento só continua no meu tempo disponível, quando possível (sem prazos nem garantia de conclusão). EN: personal case study; development only continues in my available time, when possible (no deadlines, no guarantee of completion). Ver/see `README.md`.

Complementa `../../docs/ARCHITECTURE.md` (base genérica). Aqui só o que é específico deste jogo.

## Identidade
- PS2, Europa (PAL), serial `SLES_530.20`; o launcher valida o serial (BOOT2) e o sha256 do ELF
  (`game.toml`). Região PAL: o launcher define `PS2X_VIDEO_HZ=50`.
- SDK Sony 2.8.0. Contêiner de dados "fpk"; compressão V3a (LHA lh5); texturas "zim" baseadas em
  pacotes GS (`fpk-format.md`, `v3a-zim-format.md`).

## Arquivos do jogo (resumo)
| caminho | o que guarda |
|---|---|
| `game.toml` | serial, região, hash do ELF, lista de extração, executável e ambiente de execução |
| `recomp/ghost.toml` | configuração do `ps2_recomp`: caminhos relativos, `guest_prefixes`, stubs por endereço |
| `patches/` | `ps2xRuntime-modified.patch` + arquivos novos, sobre um commit fixo (`patches/README.md`) |
| `pad_scripts/` | scripts de gamepad virtual (boot, menu, vídeo, cena 3D, regressão) |
| `docs/` | RE (`iop-*`, `fpk-format`, `v3a-zim-format`, `game-research`, `dma-irq-analysis`, `symbols*.csv`) e desempenho (`gs-*`, `vu1-*`, `threading-design`, `pcsx2-comparison`, `relatorio-performance`) |
| `tools/` | relatório (`make_report.ps1`), regressão visual (`regress.ps1`), `sync_patches.ps1`, replay do GS |
| `work/` | **não versionado**: arquivos extraídos, projeto Ghidra, C++ gerado, árvore de build, imagens de referência |

## Particularidades do jogo no runtime
- **Pad:** só aceita DualShock analógico (id `0x73`); `scePadInfoMode` precisa anunciá-lo.
- **DMA:** depende do latch de conclusão do DMAC (aviso antes do handler registrado).
- **Overrides** (`patches/ps2xRuntime/src/lib/ghost_overrides.cpp`), registrados para
  `ghost_in_the_shell_sac_pal` / `SLES_530.20`: `fioInit` e `fioIoctl` retornam 0;
  `_sceCdSCmd` e `_sceCdNCmd` retornam 1 (endereços no próprio arquivo).
- **Funções do SDK no código do jogo:** `guest_prefixes` no `ghost.toml` faz `sceVu0*` e a
  matemática (`cos`, `sin`, `__ieee754_*`…) rodarem do ELF em vez de stubs do runtime.
- **Funções só alcançadas por ponteiro** (tabelas de dispatch) não eram vistas pelo Ghidra; a
  varredura de ponteiros (`tools/ghidra/CreateFunctionsFromPointers.java`, via
  `recomp_cycle.ps1 -PointerScan`) acrescentou 349 funções e eliminou as paradas por "alvo ausente".
- **Vídeos:** o jogo lê `MOV*.BIN` do disco; eles são extraídos para `work/`. O vídeo de abertura
  toca pelo HLE de MPEG do runtime (FFmpeg); o heap do IOP precisou começar em `0xA0000`
  (`handoff-2026-11-04.md`).
- **IOP:** os 9 IRX reais são carregados pelo `ps2xIOP` na ordem do jogo; roda na thread do jogo
  (`iop-scheduler-opt.md`, `iop-thread-design.md`).

## Semântica do R5900/VU corrigida por causa deste jogo
Erros do recompilador/runtime que quebravam a cena 3D, hoje no patch: escrita em `vf0` ignorada,
instruções MMI, `MAX`/`MINI` do VU1 sobre bits crus, UNPACK do VIF0 e origem de DMA em memória de
VU. Funções do jogo que expuseram os erros: `FUN_001ab924`, `FUN_001abfb4`, `FUN_001ac594` e
`FUN_001acb38` copiam a saída do VU0 de `0x110049E0` por DMA; o filtro `FUN_0014f03c` usa `PMULTH`
(via `FUN_00148238`); `FUN_001ac828` e família enviam UNPACK V3-16 mascarado e V4-8 pelo VIF0.

## Estado (resumo; números em `relatorio-performance.md`)
Passa por menu, vídeo de abertura, título e cutscenes com legenda, e renderiza a primeira cena 3D
(04/11). Na gameplay 3D: 28,3 vsync/s contra 50 (05/11, GS por hardware); o gargalo é a thread do
jogo (VU1, código guest e VU0, runtime do EE). Som ausente; memory card não testado; texto e
retrato da caixa de diálogo não apareciam em 04/11.

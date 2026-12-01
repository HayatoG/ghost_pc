# ghost_pc — Ghost in the Shell: Stand Alone Complex (PS2) → PC

> **Estudo de caso / Case study**
>
> **PT-BR:** este projeto é apenas um estudo de caso, uma pesquisa pessoal sobre recompilação estática e engenharia reversa, e não um produto. O desenvolvimento só continuará no meu tempo disponível, quando possível: sem prazos, sem garantia de conclusão e sem suporte.
>
> **EN:** this project is only a case study, personal research into static recompilation and reverse engineering, not a product. Development will only continue in my available time, when possible: no deadlines, no guarantee of completion and no support.

Port do jogo (PS2, versão Europa `SLES_530.20`) por recompilação estática. Repositório do jogo; a base genérica está em **ps2_recomp** (`HayatoG/ps2_recomp`), clonada na pasta que contém esta.

> **Público e sem conteúdo do jogo.** Nada de ISO, ELF, texturas, áudio ou vídeo: só código, patches, notas de engenharia reversa (endereços, nomes, formatos) e scripts. É preciso o **dump original** (`*.iso` nesta pasta); o launcher confere serial e sha256 do ELF de boot.

## Conteúdo
| Pasta/arquivo | O quê |
|---|---|
| `AGENTS.md` | Alvo, layout, estado e como rodar as ferramentas |
| `game.toml` | Configuração do launcher (serial, hash do ELF, arquivos a extrair, executável, região PAL) |
| `recomp/ghost.toml` | Configuração do recompilador `ps2_recomp` (nomes e endereços; caminhos relativos) |
| `docs/` | Notas de RE e de desempenho: módulos IOP, boot do IOP, contêiner `fpk`, `V3a` e `zim`, nomes de funções (`symbols*.csv`), GS, VU1, IOP, threads |
| `patches/` | Alterações ao PS2Recomp (runtime, recompilador, IOP), sobre um commit fixo; ver `patches/README.md` |
| `pad_scripts/` | Scripts de entrada do gamepad virtual |
| `tools/` | Ferramentas só deste jogo: relatório, regressão visual, sincronização dos patches, replay do GS |

## Como rodar

O launcher é o `ps2launch` (Rust), da base genérica. Ele não compila o port: o executável apontado em `game.toml` precisa existir (como construir: `patches/README.md`). A partir da raiz do repositório genérico:

```
cargo build --release --features gui --manifest-path launcher-rs\Cargo.toml
launcher-rs\target\release\ps2launch.exe verify --game ghost_pc
launcher-rs\target\release\ps2launch.exe run --game ghost_pc
launcher-rs\target\release\ps2launch-gui.exe --game ghost_pc
```

Com gamepad virtual e capturas: acrescente `--pad-script ghost_pc\pad_scripts\smoke.txt --shot-dir ghost_pc\logs\shots`. No renderizador padrão (`hw`) as capturas saem pretas sem `--hw-cpuframe`. Opções e variáveis `PS2X_*`: `../launcher-rs/README.md`.

## Estado (última verificação no jogo: 05/11/2026)

- Passa por boot, menu de idioma, vídeo de abertura, título e cutscenes com legenda, e chega à primeira cena 3D de gameplay.
- Na cena 3D, em 04/11, cenário, cores e personagem estavam parecidos com a referência do PCSX2; o texto e o retrato da caixa de diálogo **não apareciam** (causa não investigada).
- **Sem som.** Memory card não testado.
- **Gameplay 3D quase na velocidade original:** com vídeo a 60 Hz (`PS2X_VIDEO_HZ=60`) a cena fica em ~59,95 vsync/s (01/12), **30 quadros/s** com a velocidade do jogo ajustada ([`docs/frame-pacing.md`](docs/frame-pacing.md)). Desde 01/12 o `game.toml` liga 60 Hz por padrão (`PS2X_VIDEO_HZ=50` no ambiente volta ao PAL original, 25 quadros/s). Medido numa única cena; numa rota longa há um trecho que cai para 2 a 5 vsync/s (em investigação).

## Desempenho
Relatório completo (metodologia, antes/depois, build, CPU/RAM/GPU, pendências): [`docs/relatorio-performance.md`](docs/relatorio-performance.md). Dados e fontes: `docs/perf/data.json`. Gráficos regenerados por `powershell -NoProfile -File tools\make_report.ps1`.

![Gameplay 3D: vsync/s por configuração](docs/img/fps-gameplay.svg)

![vsync/s na cena 3D por vsync acumulado](docs/img/fps-serie-vsync.svg)

![Onde o tempo do host vai](docs/img/host-composicao.svg)

![Tempos de build](docs/img/build-tempos.svg)

Medição final (05/11, exe congelado, cena 3D, janela de vsync 7530-7640): **2,96 -> 28,3 vsync/s (~9,6x)**, com CPU serial 8,74, CPU em faixas 22,59, GS por hardware 28,33 (janela 7530-7620; serial 25,07). Comparando na mesma janela e pelo mesmo cálculo, o ganho é de ~9,3x. **Ainda ~1,8x abaixo do alvo de 50 vsync/s.** Uma corrida por configuração, CSV de 1 s e janela por interpolação (ressalvas no relatório). Editar um header comum: 12+ min -> 34,6 s.

![Uso de CPU](docs/img/uso-cpu.svg)

Itens ainda **[PENDENTE]**: menu de idioma com o build novo, custo do CRT, tocar 1 `.cpp` de gs, link do `build_dev`.

## Licença

GPL-3.0 (ver `LICENSE`), pois o runtime e os arquivos em `patches/` derivam do PS2Recomp. Direitos autorais do jogo ficam com os titulares; nada do jogo é versionado. Detalhes e checklist de publicação em `docs/LEGAL.md`.

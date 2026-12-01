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

Com gamepad virtual e capturas: acrescente `--pad-script ghost_pc\pad_scripts\smoke.txt --shot-dir ghost_pc\logs\shots`. No renderizador padrão (`hw`) as capturas saem da GPU (desde 01/12); `--hw-cpuframe` só para regressão. Opções e variáveis `PS2X_*`: `../launcher-rs/README.md`.

## Decorrer do projeto

Resumo cronológico. A história completa, com o porquê de cada decisão, está no `roteiro-video.md` da base genérica.

| Quando | O que aconteceu |
|---|---|
| Início | Dump identificado (`SLES_530.20`, PAL). Ghidra com a extensão do R5900: crt0 legível, 7 462 funções. Catálogo dos 9 módulos do IOP. |
| Formatos | Contêiner `fpk` comum a todos os `.BIN`, compressão `V3a` (LHA lh5) e texturas `zim` (10 445 decodificadas) documentados. |
| Estratégia | Recompilação estática com o PS2Recomp (base fixa, patches neste repositório). O primeiro link com LTCG falhou com `Stack overflow`; o perfil de medição desliga LTCG e logs. |
| Boot até a história | Heap do IOP, pools do runtime dentro da memória de vídeo, arredondamento de `cvt.w.s`, flags MAC do VU0, VF0 constante, DMA do scratchpad, `PMULTH`, `MAX` do VU e UNPACK do VIF0 corrigidos, um por vez. Vídeo de abertura, título, cutscenes com legenda. |
| 04/11/2026 | Primeira cena 3D de gameplay (caixa de diálogo funciona), a ~3 vsync/s. |
| 05/11 | VU1 nativo (~4x), GS por hardware em D3D11, filtro CRT, cache do disco na RAM, rebuild de 12 min para 35 s. Cena 3D a 28,3 vsync/s. |
| 30/11 | Retomada: docs corrigidos, base `e563698` fixada, `ghost.toml` versionado, janela rosa e build cego a cabeçalhos corrigidos. |
| 01/12 | Thread do VU1 corrigida (29,6 para 49,2 vsync/s). Ghidra: o jogo pede 2 vsyncs por quadro, então 50 Hz limita a 25 quadros/s. Com 60 Hz e o caminho NTSC do próprio jogo: **59,94 vsync/s = 30 quadros/s** na cena 3D, na velocidade certa. **60 Hz virou o padrão** do `game.toml`. |
| 01/12 | Rota longa de gameplay (`pad_scripts/gameplay_30fps.txt`) achou um trecho a 2-5 vsync/s perto do mar. Causa: o port aplicava ao `JR` do VU1 a regra do "VI antigo" que só vale para desvios condicionais (conferido no microVU do PCSX2); o microprograma pulava para a rotina errada, estragava uma constante e ficava em laço até o teto de ciclos ([`docs/vu1-native.md`](docs/vu1-native.md)). Corrigido: **rota longa no modo normal a 60,01 vsync/s = 30,00 quadros/s** de média, pior segundo 59,0. |
| 01/12 | Glitches visuais comparados com o PCSX2: as franjas verde/magenta em tudo que brilha vinham do UV dos sprites (truncado e amostrado no centro do pixel) numa matriz de cor que o jogo faz no fim do quadro; corrigido nos dois renderizadores ([`docs/visual-glitches.md`](docs/visual-glitches.md)). Contador de FPS na tela (`PS2X_OVERLAY`) e opções novas no launcher. |
| 01/12 | Halo dos holofotes no `hw` (mistura `Cd·Ad` calculada no shader). Água do cais com faixas coloridas, árvores faltando e geometria solta no céu: o VIF1 inventava uma tag GIF ao continuar comandos `DIRECT` cortados entre blocos de DMA; corrigido, com o parser GIF com estado como padrão. Referência: PCSX2 com renderizador de software. Capturas do `hw` agora saem da GPU. |

## Estado (última verificação no jogo: 01/12/2026)

- Passa por boot, menu de idioma, vídeo de abertura, título e cutscenes com legenda, e chega à primeira cena 3D de gameplay.
- Na cena 3D (01/12), cenário, cores, personagem e caixa de diálogo (com texto) batem com a referência do PCSX2 depois da correção das franjas coloridas. O halo dos holofotes no `hw` e a água do cais (faixas coloridas, árvores faltando) foram corrigidos no mesmo dia. Diferença conhecida: uma linha escura curta em algumas cenas de corte, presente também na CPU ([`docs/visual-glitches.md`](docs/visual-glitches.md)).
- **Sem som.** Memory card não testado.
- **Gameplay 3D quase na velocidade original:** com vídeo a 60 Hz (`PS2X_VIDEO_HZ=60`) a cena fica em ~59,95 vsync/s (01/12), **30 quadros/s** com a velocidade do jogo ajustada ([`docs/frame-pacing.md`](docs/frame-pacing.md)). Desde 01/12 o `game.toml` liga 60 Hz por padrão (`PS2X_VIDEO_HZ=50` no ambiente volta ao PAL original, 25 quadros/s). Medido também numa rota longa de gameplay (~200 s, várias áreas): média de 30,00 quadros/s, pior segundo 29,5, depois da correção do `JR` do VU1. Vídeos pré-gravados a 60 Hz ainda não conferidos.

## Desempenho
Relatório completo (metodologia, antes/depois, build, CPU/RAM/GPU, pendências): [`docs/relatorio-performance.md`](docs/relatorio-performance.md). Dados e fontes: `docs/perf/data.json`. Gráficos regenerados por `powershell -NoProfile -File tools\make_report.ps1`.

![Gameplay 3D: vsync/s por configuração](docs/img/fps-gameplay.svg)

![vsync/s na cena 3D por vsync acumulado](docs/img/fps-serie-vsync.svg)

![Onde o tempo do host vai](docs/img/host-composicao.svg)

![Tempos de build](docs/img/build-tempos.svg)

Medição final (05/11, exe congelado, cena 3D, janela de vsync 7530-7640): **2,96 -> 28,3 vsync/s (~9,6x)**, com CPU serial 8,74, CPU em faixas 22,59, GS por hardware 28,33 (janela 7530-7620; serial 25,07). Comparando na mesma janela e pelo mesmo cálculo, o ganho é de ~9,3x. **Ainda ~1,8x abaixo do alvo de 50 vsync/s.** Uma corrida por configuração, CSV de 1 s e janela por interpolação (ressalvas no relatório). Editar um header comum: 12+ min -> 34,6 s.

![Uso de CPU](docs/img/uso-cpu.svg)

Depois disso (01/12, cena 3D, mesma janela, `PS2X_THREADS=vu`): 49,2 vsync/s a 50 Hz e **59,94-59,95 vsync/s a 60 Hz** (30 quadros/s), seção 12 do relatório. Na rota longa (`pad_scripts/gameplay_30fps.txt`, janela 7742-19688, modo normal, limite de 60): 14,7 quadros/s antes da correção do `JR` do VU1 e **30,00 quadros/s** depois (pior segundo 59,0 vsync/s).

Itens ainda **[PENDENTE]**: menu de idioma com o build novo, custo do CRT, tocar 1 `.cpp` de gs, link do `build_dev`.

## Licença

GPL-3.0 (ver `LICENSE`), pois o runtime e os arquivos em `patches/` derivam do PS2Recomp. Direitos autorais do jogo ficam com os titulares; nada do jogo é versionado. Detalhes e checklist de publicação em `docs/LEGAL.md`.

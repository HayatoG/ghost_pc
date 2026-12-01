# ghost_pc — Ghost in the Shell: Stand Alone Complex (PS2, Europa)

> **Estudo de caso / Case study:** o projeto é só um estudo de caso, desenvolvido no tempo disponível do autor, quando possível. Manter o aviso bilíngue (PT-BR/EN) no topo do `README.md` e dos docs principais. / The project is only a case study, developed in the author's available time, when possible. Keep the bilingual notice at the top of `README.md` and the main docs.

Tudo que é **específico deste jogo** mora aqui. Ferramentas e regras genéricas ficam na raiz (`../AGENTS.md`, `../tools/`, `../docs/`) e valem também neste diretório. Leia a raiz primeiro.

## Alvo

| Item | Valor |
|---|---|
| Desenvolvedora (PS2) | Cavia |
| Imagem (dump do usuário) | `Ghost in the Shell - Stand Alone Complex (Europe) (En,Fr,De,Es,It).iso` (~4,6 GB, DVD) — fica aqui, **não versionada** |
| Executável de boot | `SLES_530.20` (3 742 404 bytes, LBA 850001), sha256 `9ddec62618d6770261ae87cb53eec04552d8f67ba794e3c5e8689b7523e258f7` |
| Vídeo | PAL |
| SDK | Sony 2.8.0 (`IOPRP280.IMG`, strings `PsIIlib* 2800`) |
| Arquivos do disco | `MODULES/` (IRX + IOPRP280.IMG), `MOV00EU.BIN`, `MOV01EU.BIN`, `MOV02EU.BIN`, `MOV00EUS.BIN` (vídeo), `RTDEN2EU.BIN`, `BGM.BIN` (áudio), `IMAGE.BIN` (gráficos), `DUMMY.BIN` |
| Projeto Ghidra (ReVa) | `/SLES_530.20`, linguagem `r5900:LE:32:default` |

## Layout

```
ghost_pc/
├─ AGENTS.md          # este arquivo
├─ *.iso              # dump — NÃO versionado
├─ work/              # extraído do dump (ELF, IRX…) — NÃO versionado
├─ logs/              # logs das ferramentas — conteúdo NÃO versionado
├─ docs/              # notas de RE e de desempenho deste jogo
├─ patches/           # alterações ao PS2Recomp sobre um commit fixo (patches/README.md)
├─ recomp/            # ghost.toml versionado (nomes e endereços; caminhos relativos)
├─ pad_scripts/       # scripts do gamepad virtual
├─ tools/             # ferramentas só deste jogo
├─ src/               # código decompilado/reescrito e camada de port deste jogo
└─ launcher/          # launcher deste jogo
```

`mc0/`, `mc1/` (saves), `shots/`, `artwork/` e `launcher.cfg` são locais e ficam fora do git.

## Launcher (regra 5)

`game.toml` (neste diretório) descreve o jogo para o launcher genérico da raiz: serial, sha256 do ELF de boot, arquivos a extrair e o executável do port (`[run]`). O launcher em uso é o **`ps2launch` (Rust)**; o `launcher/ps2launcher.py` fica como protótipo. Comandos (da raiz do repo):

```
launcher-rs\target\release\ps2launch.exe verify  --game ghost_pc   # exige o dump original (serial + hash)
launcher-rs\target\release\ps2launch.exe extract --game ghost_pc   # SYSTEM.CNF, SLES_530.20, MODULES, .BIN -> work/
launcher-rs\target\release\ps2launch.exe run     --game ghost_pc   # verify + extract + inicia o port
launcher-rs\target\release\ps2launch-gui.exe     --game ghost_pc   # janela
```

Logs em `logs/launcher_<data>.log` e `logs/run_<data>.log`.

### Opcoes de execucao

`launcher-rs/` (`ps2launch` CLI, `ps2launch-gui`) le `launcher.cfg` e exporta variaveis `PS2X_*` ao runtime. Precedencia: **linha de comando > ambiente do processo > `launcher.cfg` > `game.toml`**. Padrao (perfil `recommended`): `hw`, escala 1, CRT desligado, cache automatico; `deck` = `cpu-thread`; `original` = `cpu` serial. Renderizadores: `hw` (GPU em thread, o mais rapido), `cpu-thread`, `cpu`; avancado `d3d11`, `hw-serial`, `cpu-bands`. Opcoes (tabela completa em `launcher-rs/README.md`): `--renderer` (`PS2X_GS`), `--internal-scale 1..8` (`PS2X_GS_SCALE`, so hw), `--crt [off|suave|medio|forte]` + `--crt-strength 0..100` (`PS2X_POSTFX_CRT`/`_STRENGTH`), `--vfs-cache-mb N` (`PS2X_VFS_CACHE_MB`, 0 desliga, ausente = automatico), `--bands N|auto|off` (`PS2X_GS_BANDS`, so cpu-thread/cpu-bands, nunca com hw), `--queue-kb N` (`PS2X_GS_QUEUE_KB`), `--vsync` (efeito confirmado em hw/hw-serial/d3d11), `--hw-cpuframe` (`PS2X_GS_HW_CPUFRAME=1`, capturas, lento, so hw), `--threads off|vu|vu-verify|iop` (`PS2X_THREADS`, experimental, so exportado se != off), `--hw-workers N` (`PS2X_GS_HW_WORKERS`, so hw; 0 desliga), `--fps`/`--fps-limit`, `--widescreen` (`PS2X_WIDESCREEN`, planejado, sem efeito). Se o `hw` nao iniciar o runtime loga `[gs-hw] ... using cpu`; o launcher avisa e o CLI tenta `cpu-thread` se o hw fechar com erro nos primeiros 20 s. O launcher registra RAM/VRAM no log e avisa (sem bloquear) em escala > 2 ou cache grande com pouca memoria. A aba Imagem da janela expoe tudo isso.

## Como rodar as ferramentas da raiz

Rode **a partir de `ghost_pc/`** para que `work/` e `logs/` sejam relativos ao jogo:

```
cd ghost_pc
python -I ../tools/extract_iso.py "<iso>" work MODULES SYSTEM.CNF SLES_530.20
python -I ../tools/iop_modules.py work/MODULES --json logs/iop_modules.json
```

## Estado (atualizado em 01/12/2026)

- [x] ELF extraído, importado e analisado (7462 funções na primeira análise; 9238 na exportação atual do `ghost.toml`, com as criadas por varredura). crt0 em `0x00100008`; `FUN_001943e0` = provável `main`.
- [x] Módulos IOP catalogados (`docs/iop-modules.md`); os 9 IRX reais são carregados pelo `ps2xIOP`.
- [x] Nomes do SDK: 168 funções em `docs/symbols.csv` (alta/média/baixa confiança), mais `symbols_fio.csv`, `symbols_iop.csv` e `symbols_sdk2.csv`.
- [x] Contêiner `fpk` (magic `fpk\0`), `V3a` e `zim` documentados (`docs/fpk-format.md`, `docs/v3a-zim-format.md`).
- [x] Estratégia: **recompilação estática com PS2Recomp** (base fixa e patches em `patches/`).
- [x] O port passa por boot, menu de idioma, vídeo de abertura, título e cutscenes com legenda, e renderiza a primeira cena 3D de gameplay (04/11).
- [x] Desempenho: GS por hardware (`PS2X_GS=hw`), VU1 nativo (padrão), cache do disco na RAM, filtro CRT, escala interna. Cena 3D com `PS2X_VIDEO_HZ=60`: **59,95 vsync/s = 30 quadros/s** na velocidade certa (01/12, seção 12 de `docs/relatorio-performance.md` e `docs/frame-pacing.md`); eram 49,2 antes da seção 12, 29,2 sem a thread do VU1 (padrão no `game.toml`) e 2,96 no começo. Meta do usuário: **30 quadros/s no jogo**.
- [ ] **Desempenho:** meta de 30 quadros/s atingida na cena 3D medida a 60 Hz. 60 Hz é o padrão do `game.toml` desde 01/12 (decisão do usuário). Rota longa (`pad_scripts/gameplay_30fps.txt`, ~200 s) no modo normal: 30,00 quadros/s de média, pior segundo 29,5, depois de corrigir o `JR` do VU1 (`docs/vu1-native.md`). Meta atual: **60 quadros/s reais** (`PS2X_GAME_FPS=60`): média 48,7, mínimo 37 na rota longa, depois da colisão nativa (`docs/native-collision.md`) e do executor de VU0 enxuto (`docs/vu1-native.md`). Falta: achar o gargalo seguinte, conferir vídeos pré-gravados a 60 Hz, medir outras cenas.
- [x] Glitches visuais (01/12, `docs/visual-glitches.md`): franjas verde/magenta (UV de sprite), halo fraco do holofote no `hw` (mistura `Cd·Ad` no shader) e água/árvores do cais (VIF1 `DIRECT` + GIF com estado, agora padrão) corrigidos; caixa de diálogo com texto aparece. Menus que "reiniciavam a animação" (cadeia de DMA cortada em 4096 tags) corrigidos. Oráculo do fluxo GS desde então: md5 `f786d815…` (8400 linhas, `profile_scene3d.txt`). A linha escura curta das cenas de corte é conteúdo do vídeo MPEG (GS conferido).
- [ ] Upscaling (`PS2X_GS_SCALE`): leitura de alvos na resolução interna corrigida (01/12, `docs/gs-hw-backend.md` seção 9); falta avaliar no jogo em 2x e 4x.
- [ ] **Som** ausente. Memory card não testado.
- [ ] Base do PS2Recomp: avaliar o `ccc1655` do upstream (o patch atual não aplica nele).
- Atenção: um agente atribuiu a engine à "Sega/Production I.G."; **não confirmado** (a pesquisa aponta a Cavia como desenvolvedora). Namespaces vistos nas strings: `abes` (cena, partículas, câmera) e `Stacom` (jogo).

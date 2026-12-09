# ghost_pc (branch `rea/do-zero`) — Ghost in the Shell: Stand Alone Complex (PS2) → PC

> **Estudo de caso / Case study**
>
> **PT-BR:** este projeto é apenas um estudo de caso, uma pesquisa pessoal sobre recompilação estática e engenharia reversa, e não um produto. O desenvolvimento só continuará no meu tempo disponível, quando possível: sem prazos, sem garantia de conclusão e sem suporte.
>
> **EN:** this project is only a case study, personal research into static recompilation and reverse engineering, not a product. Development will only continue in my available time, when possible: no deadlines, no guarantee of completion and no support.

Recompilação refeita do zero seguindo o padrão de [akitaonrails/rea-research](https://github.com/akitaonrails/rea-research): lógica do jogo levantada mecanicamente, oráculos independentes antes de declarar qualquer paridade. O trabalho anterior continua na `main`; daqui só veio a identidade do dump.

Nada do jogo é versionado. É preciso o seu dump original (Europa, `SLES_530.20`).

```
python -I tools/make.py setup --source <caminho da ISO>   # valida o dump e fixa o PS2Recomp
python -I tools/make.py lifter                             # compila o recompilador
python -I tools/make.py inventory                          # funções (GHIDRA_INSTALL_DIR)
python -I tools/make.py gen                                # levanta para generated/
python -I tools/make.py diff                               # oráculo diferencial
python -I tools/make.py build                              # compila o port
python -I tools/make.py run                                # executa e captura a janela em logs/
python -I tools/make.py run --pad tests/pads/explore_cross.pad   # roteiro de botões por tick de vsync
python -I tools/make.py verify --samples 2000 --from-tick 0              # funções do jogo x PCSX2 (GHOST_PCSX2, GHOST_BIOS)
python -I tools/make.py frame --seconds 35                 # primeiro quadro x PCSX2
python -I tools/make.py check                              # gates
```

Os oráculos do PCSX2 usam `GHOST_PCSX2` (pasta do emulador, copiada para `work/`) e `GHOST_BIOS` (a sua BIOS).

Estado e fila: `docs/STATUS.md`, `docs/QUEUE.md`. Regras: `AGENTS.md`. Licença: GPL-3.0 (usa o PS2Recomp).

# Patches sobre o PS2Recomp

O PS2Recomp (GPL-3.0) fica em `third_party/` (fora do git). Nossas mudanças são mantidas aqui, reaplicáveis, para que a árvore de build (`work/ps2recomp_game/`, descartável) possa ser recriada.

## Commit base (fixo)

| Item | Valor |
|---|---|
| Repositório | `https://github.com/ran-j/PS2Recomp` |
| **Commit** | **`e5636981a1c9de368f6b71e819c3dc188dfedbf4`** (23/10/2026, "GIF: treat FLG=3 like IMAGE everywhere a GIFtag is parsed (#384)") |

O patch só vale sobre esse commit (conferido em 30/11/2026: `git apply --check` passa na base e `git apply -R --check` passa na árvore de build). No `ccc1655f4fe015b1615eb1a5d63e15acf6d69561` (24/11/2026) ele **não aplica**: na conferência de 30/11, 29 dos 57 arquivos alterados na época também tinham mudado lá. Atualizar a base é uma tarefa própria.

Para obter exatamente essa base, a partir da raiz do repositório genérico, numa máquina sem `third_party\PS2Recomp`:

```
git init third_party\PS2Recomp
git -C third_party\PS2Recomp remote add origin https://github.com/ran-j/PS2Recomp.git
git -C third_party\PS2Recomp fetch --depth 1 origin e5636981a1c9de368f6b71e819c3dc188dfedbf4
git -C third_party\PS2Recomp checkout FETCH_HEAD
```

## O que há aqui

`ps2xRuntime-modified.patch` altera 58 arquivos existentes (runtime, `ps2xRecomp`, `ps2xIOP`, CMake). Em `ps2xRuntime/` estão os arquivos novos:

| Arquivos novos (em `ps2xRuntime/`) | O que é |
|---|---|
| `include/ps2_virtual_pad.h`, `src/lib/ps2_virtual_pad.cpp`, `tests/vpad_test.cpp` | Gamepad virtual por script e teste do parser |
| `include/ps2_frame_stats.h`, `src/lib/ps2_frame_stats.cpp`, `include/ps2_video_clock.h` | Medidor de FPS e relógio de vídeo por região |
| `include/ps2_runner_prelude.h`, `ps2_runner_light_on.h`, `ps2_r5900_context.h`, `include/runtime/ps2_memory_map.h`, `tools/check_runner_prelude.py` | **Prelude leve do runner**: o código gerado inclui `ps2_runner_prelude.h` (classe `PS2Runtime` enxuta + `R5900Context`) em vez de `ps2_runtime.h`; editar GS/VU1/áudio/pad/runtime deixa de refazer os ~1300 lotes do runner. **Ao adicionar um método de `PS2Runtime` que o gerador chame, declare-o no prelude** (`check_runner_prelude` confere). Detalhes: `../docs/build-speedup.md` |
| `include/runtime/gs/gs_backend_factory.h`, `gs_thread_backend.h`, `gs_command_queue.h`, `gs_banded_backend.h`, `gs_feature_stats.h`, `gs_stream_hash.h` e os `.cpp` em `src/lib/gs/` | Escolha do backend por `PS2X_GS`, GS em thread, rasterizador em faixas, contadores e hash do fluxo |
| `include/runtime/gs/gs_hw_backend.h`, `gs_rhi_hw.h`, `src/lib/gs/gs_hw_backend.cpp`, `gs_rhi_hw_d3d11.cpp`, `gs_hw_shaders.h` | **GS por hardware** D3D11 (`../docs/gs-hw-backend.md`) |
| `include/runtime/gs/gs_gpu_backend.h`, `gs_rhi.h`, `src/lib/gs/gs_gpu_backend.cpp`, `gs_rhi_d3d11.cpp`, `gs_gpu_shaders.h` | Backend D3D11 anterior (ROV, `PS2X_GS=d3d11`, `../docs/gs-gpu-stage2.md`) |
| `src/lib/vu/ps2_vu1_native.cpp`, `ps2_vu1_access.h`, `include/ps2_vu_thread.h` | Executor nativo do VU1 (`../docs/vu1-native.md`) e thread do VU1 experimental (`../docs/threading-design.md`) |
| `include/ps2_host_window.h` | Janela única: quando o GS apresenta numa janela própria (`hw`), a janela do host fica escondida e o teclado e o fechar vêm da janela do jogo |
| `include/ps2_postfx_crt.h`, `ps2_postfx_crt_shaders.h`, `src/lib/ps2_postfx_crt.cpp`, `shaders/gs_postfx_crt.hlsl` | Filtro CRT na apresentação (`../docs/postfx-crt.md`) |
| `include/runtime/ps2_vfs_cache.h` | Cache dos arquivos do disco na RAM do host (`../docs/vfs-ram-cache.md`) |
| `include/ps2_irq_stats.h`, `ps2_thread_stats.h`, `ps2_guest_clock.h`, `ps2_sampling_profiler.h`, `src/lib/ps2_sampling_profiler.cpp`, `src/lib/Kernel/Stubs/GameLog.h` | Contadores, relógio só do guest, profiler por amostragem, log do jogo |
| `tests/gs_policy_test.cpp`, `postfx_crt_test.cpp`, `vfs_cache_test.cpp`, `vu0_mac_test.cpp`, `tests/vu1_replay/` | Testes offline (só código; gravações `.rec` não entram) |
| `src/lib/ghost_overrides.cpp` | **Overrides por endereço específicos deste jogo** (ver abaixo) |

`gs_gpu_integration.txt` é a nota histórica de como o backend D3D11 foi ligado.

**Gerado por `../tools/sync_patches.ps1`** (não edite o `.patch` nem os arquivos novos à mão): ele refaz o `ps2xRuntime-modified.patch` (arquivos existentes no `third_party/PS2Recomp` contra `work/ps2recomp_game`), copia os arquivos novos de código (exclui `src/runner`, `ps2_recompiled_*`, binários, `.rec`/`.png`), confere `git apply --check` e grava `logs/sync_patches_*.log`.

### Notas sobre algumas mudanças

- `ghost_overrides.cpp`, aplicado por `PS2_REGISTER_GAME_OVERRIDE`, liga funções internas do SDK que não têm HLE (`fioInit`, `fioIoctl`, `_sceCdSCmd`, `_sceCdNCmd`) a handlers genéricos (`ret0`/`ret1`). **Por que aqui e não no TOML do recompilador?** Acrescentar um stub no TOML muda `ps2_recompiled_stubs.h`, que todo arquivo gerado inclui: rebuild completo (~14 min). Um override é um arquivo só (~1 min). Para um novo "muro": uma linha em `kOverrides`. Com `PS2X_VIDEO_HZ=60`, o mesmo arquivo faz o jogo usar o caminho de 60 Hz dele para o passo de tempo (`docs/frame-pacing.md`).
- `CMakeLists.txt` reserva **256 MB de pilha** (`/STACK`, opção `PS2X_STACK_RESERVE_MB`): cada chamada do guest é uma chamada C++ aninhada, e a pilha padrão de 1 MB estourava (`0xC00000FD`).
- `Kernel/EeScheduler.cpp`: o período do vblank vem de `PS2X_VIDEO_HZ`, em vez de fixo em 60 Hz.

## Variáveis de ambiente do runtime

### Execução e medição
| Variável | Efeito |
|---|---|
| `PS2X_TARGET_FPS` | Limite de apresentação do host. Padrão 60; `0` = ilimitado |
| `PS2X_VIDEO_HZ` | Vblank emulado: `60` (padrão) ou `50` (PAL). O launcher define pela região do `game.toml`; `[run.env]` do `game.toml` e o ambiente do usuário vencem. A 60 Hz este jogo roda a 30 quadros/s na velocidade certa; o `game.toml` liga 60 por padrão desde 01/12 |
| `PS2X_PAD_SCRIPT` | Script do pad virtual (formato em `ps2_virtual_pad.h`; exemplos em `../pad_scripts/`) |
| `PS2X_PAD_CLOCK` | O que o `<frame>` do script conta: `guest` (padrão) = vsyncs emulados; `host` = quadros do host. Scripts antigos foram escritos para `host`; `bench_menu_guest.txt` é a versão `guest` |
| `PS2X_FPS_LOG` | CSV `t_s,fps,avg_ms,max_ms,guest_vsync_hz`, uma linha por segundo. O resumo `[perf] ... realtime_pct=` sai no stdout ao encerrar (100% = velocidade real) |
| `PS2X_SHOT_DIR` | Pasta dos PNG do comando `shot` do pad virtual |
| `PS2X_MISSING_LOG` | Acrescenta cada alvo de desvio sem função gerada (`0xALVO tipo source=0xORIGEM`). Alimenta `tools/ghidra/CreateFunctionsAt.java` |
| `PS2X_HEARTBEAT` | Uma linha por segundo `[hb]` (onde o jogo está) e `[hb-irq]` (contadores de interrupção) |
| `PS2X_TIMER_RES_MS` | Pede resolução de timer do Windows (opt-in; sem ganho medido) |

### GS e imagem
| Variável | Efeito |
|---|---|
| `PS2X_GS` | `cpu`/`cpu-serial` (padrão do runtime), `cpu-thread` (alias `cpu-mt`, com faixas), `cpu-bands`, `d3d11`, `hw` (alias `hw-thread`), `hw-serial`. O launcher usa `hw` por padrão. Detalhes em `gs_backend_factory.cpp` |
| `PS2X_GS_SCALE` | Resolução interna do `hw`: 1..8 |
| `PS2X_GS_HW_CPUFRAME` | `N`: a cada N apresentações o `hw` devolve também o quadro na CPU (`1` = sempre; necessário para capturas; lento) |
| `PS2X_GS_HW_WORKERS`, `PS2X_GS_HW_VERBOSE` | Threads de trabalho do `hw` (`0` desliga); estatísticas |
| `PS2X_GS_VSYNC`, `PS2X_GS_FILTER=linear`, `PS2X_GS_DEBUG`, `PS2X_GS_WINDOW=0` | Vsync, filtro de apresentação, camada de depuração D3D11, esconder a janela (`hw` e `d3d11`) |
| `PS2X_HOST_WINDOW` | `1` mantém a janela do host visível ao lado da janela do jogo no `hw` (depuração). Padrão: só a janela do jogo |
| `PS2X_GS_QUEUE_KB` | Capacidade da fila de comandos da thread do GS (KB) |
| `PS2X_GS_BANDS`, `PS2X_GS_BAND_ROWS`, `PS2X_GS_BANDS_VERIFY` | Faixas do rasterizador de CPU; `VERIFY` `1` compara com a referência no Present, `2` a cada draw |
| `PS2X_GS_GPU_*` | Depuração do backend `d3d11` (`DRAW`, `VERIFY`, `MAXBATCH`, `MASK`, `HAZARD_LOG`, `DOUBLE_Z`, `FMA`) |
| `PS2X_GS_GIF_STATE` | `1` liga o parser de GIF com estado (muda comportamento) |
| `PS2X_POSTFX_CRT`, `PS2X_POSTFX_CRT_STRENGTH`, `_LINES`, `_MASK` | Filtro CRT na janela |

### VU1, IOP, threads e disco
| Variável | Efeito |
|---|---|
| `PS2X_VU1_NATIVE` | Executor nativo do VU1, **ligado por padrão**; `0` volta ao interpretador |
| `PS2X_THREADS` | `vu` (padrão deste jogo no `game.toml`: VU1 em thread, cena 3D de ~15 para ~25 quadros/s), `vu-verify`, `iop` (experimental) |
| `PS2X_VU_VSYNC_SYNC` | Só com `PS2X_THREADS=vu`: por padrão a thread VU1 pode ficar um vsync atrás do EE; `full` faz o EE esperar o anel vazio em todo VBlank (`docs/threading-design.md` 10.7.6) |
| `PS2X_VU_THREAD_LOCKSTEP`, `PS2X_VU_THREAD_RING_MB` | Depuração e anel da thread do VU1 |
| `PS2X_IOP_IDLE_FASTPATH` | Atalho de ocioso do IOP, ligado por padrão; `0` desliga |
| `PS2X_VFS_CACHE_MB` (`_BLOCK_KB`, `_LOG`, `_SKIP`), `PS2X_VFS_PRELOAD_MB` | Cache do disco na RAM (`0` desliga) |
| `PS2X_GUEST_CLOCK_ONLY`, `PS2X_THREAD_STATS` | Relógio só do guest e contadores por thread (determinismo) |

### Diagnóstico e gravação
`PS2X_GS_RECORD` (`_VSYNC`, `_PRESENTS`), `PS2X_GS_STREAM_HASH`, `PS2X_GS_FEATURES`, `PS2X_GS_DUMP_VSYNC`, `PS2X_GS_DUMP_OUT`, `PS2X_GS_TRACE_PX` (`_OUT`), `PS2X_VU1_RECORD` (`_VSYNC`, `_COUNT`), `PS2X_MEMWATCH`, `PS2X_PEEK`, `PS2X_RPC_WATCH`, `PS2X_SEMA_TRACE`, `PS2X_MPEG_TRACE`, `PS2X_GAME_LOG`, `PS2X_GUEST_PROFILE` (`_OUT`), `PS2X_PROFILE_SECONDS`/`_DELAY`/`_OUT`.

## Recompilador e `ghost.toml`

O patch também cobre `ps2xRecomp` (VF0 constante, MMI, FPU, VU, `guest_prefixes`) e `ps2xIOP` (`HeapBase`, escalonador). Para gerar o C++, aplique o patch em `third_party/PS2Recomp/ps2xRecomp`, compile o `ps2_recomp`, rode e restaure a base com `git checkout -- ps2xRecomp`.

A configuração versionada é [`../recomp/ghost.toml`](../recomp/ghost.toml), com caminhos relativos a `ghost_pc/recomp/` (rode o `ps2_recomp` com essa pasta como diretório corrente). `guest_prefixes` faz essas funções rodarem do código do jogo em vez de stubs.

`tools/recomp_cycle.ps1` ainda trabalha sobre `work/recomp/ghost.toml`, que o Ghidra reescreve a cada exportação: **a exportação perde `guest_prefixes`** (chave nossa, que o exportador não conhece). Depois de um ciclo com exportação, compare com a versão em `recomp/`, restaure `guest_prefixes` e atualize a versionada.

O patch não inclui `ps2xRuntime/src/runner`, que é C++ gerado a partir do jogo.

## Como reaplicar numa árvore nova

A partir da raiz do repositório genérico, com `third_party/PS2Recomp` no commit base:

```
robocopy third_party\PS2Recomp ghost_pc\work\ps2recomp_game /E /XD .git out android vita ps2xStudio ps2xTest
git apply --directory=ghost_pc/work/ps2recomp_game ghost_pc/patches/ps2xRuntime-modified.patch
robocopy ghost_pc\patches\ps2xRuntime ghost_pc\work\ps2recomp_game\ps2xRuntime /E /XF *.md
```

(`robocopy` retorna 1–3 em sucesso.) Depois, copie o C++ gerado com `python -I tools\sync_recomp_output.py` (ver `../docs/ps2recomp-spike.md`).

## Build

Configurar com o CMake e o ninja **do Visual Studio** (nunca o ninja do WinGet), a partir de `cmd.exe` com o `vcvars64` (pelo PowerShell o rastreio de headers quebra), sempre com `-DFETCHCONTENT_FULLY_DISCONNECTED=ON` se as dependências já foram baixadas. Compilar com `tools\build.ps1` da raiz. Detalhes e armadilhas: `../docs/build-speedup.md`.

| Árvore | Opções | Para quê |
|---|---|---|
| `out/build_perf` | `-DPS2X_ENABLE_LTCG=OFF -DPS2X_ENABLE_AGRESSIVE_LOGS=OFF -DPS2X_ENABLE_RUNTIME_LOGS=OFF` | Rodar, medir FPS e otimizar |
| `out/build_dev` | idem, mais `-DPS2X_RUNNER_OPT=dev` (runner em `/Od`) | Iterar; nunca para medir FPS |
| `out/build` | logs agressivos e LTCG ligados | **Falhou no link** (`Stack overflow` no LTCG após ~1 h de CPU) |

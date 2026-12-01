# Relatório de desempenho: antes e depois

> **Estudo de caso / Case study.** PT-BR: projeto de estudo pessoal; o desenvolvimento só continua no meu tempo disponível, quando possível (sem prazos nem garantia de conclusão). EN: personal case study; development only continues in my available time, when possible (no deadlines, no guarantee of completion). Ver/see `README.md`.

Medição final de 05/11/2026. Os números e as fontes de cada gráfico estão em [`perf/data.json`](perf/data.json); os gráficos são regenerados por `tools\make_report.ps1` (ver o fim deste arquivo). Nenhum byte, imagem ou captura do jogo entra aqui: só números, nomes e código nossos. O que ainda não foi medido segue marcado **[PENDENTE]**.

## 1. Resumo executivo

A cena 3D de gameplay foi de **2,96 para 28,3 vsync/s: cerca de 9,6x** (28,33 / 2,96 = 9,57; janela 7530-7620 no `hw`, a corrida terminou antes de 7640). Esses dois números não usam a mesma janela nem o mesmo cálculo; recalculando os dois na janela 7530-7620 pela mesma interpolação, dá **3,06 para 28,31 vsync/s (~9,3x)** (tabela abaixo). Mesmo assim, **ainda estamos cerca de 1,8x abaixo do alvo de 50 vsync/s** (57% do alvo). A meta não foi atingida.

Medição final (`final3`, 05/11 06:08-06:19, exe construído depois de todas as rodadas; substitui a anterior de 22,95): mesmo executável congelado (`work/final_exe`, md5 em `logs/perf/final_exe.md5`), mesmo pad script `regress_scene3d.txt`, máquina quase parada, janela de vsync acumulado 7530-7640, `tools/perf_run.ps1`, uma corrida por configuração.

| Configuração | vsync/s na janela | Carga do sistema ao iniciar | CPU médio (núcleos) | RAM de pico | GPU médio |
|---|---:|---:|---:|---:|---:|
| Baseline (antes de tudo, 04/11) | 2,96 | n/d | n/d (sem medição de CPU/RAM) | n/d | n/d |
| CPU serial | 8,74 | 0% | 1,24 | 228 MB | 3,9% |
| CPU em faixas (8 trabalhadores) | 22,59 | 2% | 2,07 | 290 MB | 5,6% |
| **GS por hardware (thread própria)** | **28,33** (janela 7530-7620) | 0% | 1,15 | 334 MB | 12,3% |
| GS por hardware serial | 25,07 | 3% | 1,12 | 327 MB | 12,8% |

Progressão: 2,96 -> 8,74 (CPU serial) -> 22,59 (faixas) -> 25,07 (hardware serial) -> 28,33 (hardware com thread própria). Cada número é uma corrida só (ruído de ±10%). O `hw` não tem valor na janela inteira porque a corrida terminou antes do vsync 7640; 28,33 é a média em 7530-7620. Experimentos sem ganho: `timeBeginPeriod(1)` (opt-in `PS2X_TIMER_RES_MS`) e thread do VU1 (`PS2X_THREADS=vu`, 4,3 vsync/s).

Mesma janela para todas (7530-7620, recalculada em 30/11 a partir dos CSV):

| Baseline | CPU serial | CPU em faixas | GS hardware serial | GS hardware (thread) |
|---:|---:|---:|---:|---:|
| 3,06 | 8,84 | 22,71 | 25,35 | 28,31 |

| Outras métricas | Antes | Depois | Estado |
|---|---:|---:|---|
| Tempo de parede do mesmo script de pad | 289,3 s | 159,1 a 175,7 s | medido |
| Menu de idioma, Hz (regime estável) | ~40,5 | **[PENDENTE]** | baseline do estágio anterior |
| Build: editar um header comum | 12+ min (720 s) | 34,6 s (42 passos, 0 unidades do runner) | medido |
| Build: rebuild completo | ~12,5 min | ~12,5 min uma vez (custo único ao aplicar o prelude) | medido |
| Build: tocar 1 `.cpp` de gs | 14,6 s | **[PENDENTE]** | não remedido |
| Build `build_dev` (/Od): link | n/d | **[PENDENTE]** | o link falhou na hora da medição; preencher |
| RAM por `cl.exe` | 2,4 GB | 0,5 GB (só árvore `/Od` de desenvolvimento) | medido |
| CRT (pós-processamento) | n/d | custo **[PENDENTE]** | `postfx-crt.md` |

![Gameplay 3D por configuração](img/fps-gameplay.svg)

*Gráfico `fps-gameplay`: vsync/s na janela de gameplay para cada configuração; a linha tracejada é o alvo de 50 Hz.*

> **Atualização de 01/12:** com a thread do VU1 corrigida a cena mede **49,2 vsync/s (~24,6 de 25 quadros/s)**, seção 11. Os números acima são de 05/11 (a seção 10 mostra a base de 30/11).

## 2. Metodologia

- **Máquina:** Ryzen 7 5700X3D (8 núcleos, 16 threads lógicas), 31,9 GB de RAM, Windows 11, MSVC 14.44.
- **Cena:** script de pad `pad_scripts/regress_scene3d.txt` (mesmos botões de `scene3d.txt`, com 6 capturas; relógio do guest), que vai do boot à cena 3D e termina com `quit` por volta do vsync 7720.
- **Métrica principal:** `guest_vsync_hz` do CSV por segundo do `PS2X_FPS_LOG` (colunas `t_s,fps,avg_ms,max_ms,guest_vsync_hz`). O vsync acumulado é a soma de `guest_vsync_hz x dt`; a taxa da **janela 7530-7640** é `110 / (t no vsync 7640 - t no vsync 7530)`, com interpolação linear dentro do segundo. Alinhar pelo vsync acumulado (e não pelo relógio) compara a mesma cena em todas as corridas.
- **Fontes dos dados:** `logs/perf/final3_*.summary.json`, `final3_*.fps.csv` e `final3_*.cpu.csv` (corridas finais de 05/11), `logs/final/baseline_cpu.csv` (baseline), `docs/gameplay-profile-2026-11-04.md` e `docs/gameplay-profile-hw2-2026-11-05.md` (perfis do host), `build-speedup.md`, `vu1-optimization.md`, `vu1-native.md`, `gs-raster-cpu.md`, `gs-threading.md`, `gs-gpu-stage2.md`, `gs-gpu-measurements.md`, `vfs-ram-cache.md`.
- **Ferramentas:** `tools/perf_run.ps1` (amostra CPU total e por thread, RAM e GPU a cada 1 s e grava o resumo), `tools/report_charts.py` (SVG), `ghost_pc/tools/make_report.ps1`.

### Ressalvas de medição

1. **Uma corrida por configuração.** Não há repetição estatística. A variação entre janelas de 10 s no baseline foi de 2,6 a 3,0 e o ruído estimado entre corridas é de ±10%; diferenças dessa ordem (por exemplo 25,07 contra 28,33) não são conclusivas.
2. **Resolução de 1 s do CSV.** `guest_vsync_hz` é gravado uma vez por segundo; a janela de 110 vsync dura 5 a 15 s e a taxa vem de **interpolação linear** do instante em que o vsync acumulado cruza 7530 e 7640. O erro de borda é de ordem 1 s sobre a duração da janela, ou seja, até alguns por cento nas corridas rápidas.
3. **Carga do sistema.** 0%, 2%, 0% e 3% de CPU do sistema ao iniciar (`loadavg_hint_pct`), na ordem CPU serial, faixas, hardware e hardware serial.
4. **Baseline congelado.** 2,96 vsync/s foi medido em 04/11 com a ferramenta antiga, sem CPU/RAM/GPU, e não foi repetido com o exe congelado; o perfil do host de 04/11 e o build de 12 min também são anteriores. O menu a ~40,5 Hz é de um estágio anterior (`gs-optimization.md`).
5. **Amostra negativa corrigida.** Rodadas anteriores a `final3` gravavam uma última amostra negativa no `cpu.csv` (o tempo de CPU do processo que encerra "volta"), o que subestimava o `cpu_cores_mean` dos `summary.json`. `perf_run.ps1` foi corrigido antes da `final3`, cujos CSV não têm amostra negativa.
6. **Como ler CPU em modo de faixas.** O CPU do processo (soma de todas as threads) é a mesma medida em todas as configurações, então 2,07 núcleos para as faixas inclui os 8 trabalhadores. Mas é média da corrida inteira, **incluindo a abertura e as cenas leves**, em janelas de 1 s; os trabalhadores só trabalham nos quadros pesados. O pico por amostra foi 4,51 núcleos (faixas) contra 1,86 (CPU serial) e 2,45 (hardware); picos de menos de 1 s entre amostras não aparecem. As quatro threads mais quentes por amostra estão no CSV.
7. **Razões de harness não se multiplicam.** VU1 nativo (~4x) e rasterizador (2,04x) foram medidos isolados (harness e replay); no jogo o ganho total é limitado pelo que sobra (lei de Amdahl).
8. **Primeiros segundos.** A abertura do CSV (primeira linha) tem picos de carga de arquivos; não entram na janela.

## 3. FPS

![vsync/s por segundo, corrida inteira](img/fps-serie-tempo.svg)

*Gráfico `fps-serie-tempo`: linhas de `guest_vsync_hz` por segundo de parede, uma por corrida. Até a cena 3D todas ficam perto de 50 (limite do jogo); no fim a queda marca a gameplay 3D. As corridas novas terminam antes (161 a 179 s contra 289 s) porque a cena 3D passa mais rápido.*

![vsync/s na cena 3D](img/fps-serie-vsync.svg)

*Gráfico `fps-serie-vsync`: o mesmo dado com o eixo X em vsync acumulado, recortado em 7300-7720; a faixa cinza é a janela de medição 7530-7640. A queda acontece no mesmo ponto do jogo (~vsync 7520) em todas as corridas; o baseline fica em 2-4 e as quatro configurações finais, na média da janela, entre cerca de 9 e 28.*

![Antes e depois por cena](img/fps-cenas.svg)

*Gráfico `fps-cenas`: antes/depois por cena. O menu "depois" está **[PENDENTE]**.*

![Tempo para executar o mesmo script](img/tempo-script.svg)

*Gráfico `tempo-script`: tempo de parede para o mesmo script de pad (cerca de 7715 vsync): 289,3 s para 159,1 a 175,7 s (1,6x a 1,8x). Como o relógio do guest é fixo, esse tempo só cai nas fases pesadas, e o fim ainda corre abaixo de 50 vsync/s.*

## 4. Build

![Tempos de build](img/build-tempos.svg)

*Gráfico `build-tempos`: escala **logarítmica** (cada divisão é 10x). Azul o antes, laranja o depois; barras tracejadas ainda não medidas (tocar 1 `.cpp` de gs).*

![Pico de RAM por compilador](img/build-ram.svg)

*Gráfico `build-ram`: pico de memória por `cl.exe` no build de desempenho (2,4 GB) e na árvore `/Od` de desenvolvimento (0,5 GB).*

Causa do problema antigo: o PCH incluía `ps2_runtime.h`, e o ninja o tratava como dependência das 1307 unidades unity; editar qualquer um dos 22 headers do fechamento (46 665 linhas) refazia tudo. O "prelude leve" reduz o fechamento para 11 headers: editar `ps2_vu1.h` ou `gs_frontend.h` passa a tocar 0 unidades do runner (**34,6 s** medidos, 42 passos, contra 12+ min). Aplicar o prelude exigiu **um** rebuild completo (~12,5 min), que é custo único. O link da árvore `build_dev` (/Od) falhou na hora da medição, então o tempo dessa árvore está **[PENDENTE]**. Detalhes e riscos em `build-speedup.md`. A árvore `/Od` serve só para iterar, **nunca para medir FPS**.

## 5. Desempenho por componente (perfil do host)

![Composição do tempo do host](img/host-composicao.svg)

*Gráfico `host-composicao`: amostras do perfilador na thread do jogo. "Antes" (04/11, renderer CPU): rasterizador 52,1%, VU1 31,7%, IOP 5,3%, guest 2,5%, outros 8,4%. "Depois" (perfil 2, 05/11, renderer hw, `gameplay-profile-hw2-2026-11-05.md`) só tem quatro categorias publicadas: VU1 23%, guest+VU0 17,1%, runtime EE 11,5%, espera ociosa 10,1%; as categorias não detalhadas aparecem em branco. Os dois perfis são de renderers diferentes: não são comparação 1:1.*

![Detalhe do rasterizador](img/host-rasterizador.svg)

*Gráfico `host-rasterizador` (antes): `DrawSprite` 25,5%, `DrawTriangle` 17,2%, VRAM/textura 8,1%, resto do GS 1,2% (soma 52,1%), contra VU1, IOP, guest e tempo fora do módulo.*

Observação do perfilador: ele amostra só a thread do jogo, então as porcentagens são da thread do jogo. No perfil 2, o rasterizador saiu da thread do jogo (GS por hardware em thread própria) e o que sobra é VU1 (23%), código guest e VU0 (17,1%) e o runtime do EE (11,5%); 10,1% é espera ociosa, ou seja, há folga para o próximo gargalo, que é o custo do guest/VU em si.

![Ganhos por mudança](img/ganhos-por-mudanca.svg)

*Gráfico `ganhos-por-mudanca`: razão medida de cada mudança, separando testes isolados (harness/replay) de corridas inteiras (vsync/s). Os testes foram feitos em momentos diferentes, com bases diferentes: as barras não se multiplicam. O cache de VFS não trouxe ganho.*

## 6. Uso de CPU, RAM e GPU

![Uso de CPU](img/uso-cpu.svg)

*Gráfico `uso-cpu`: núcleos usados pelo processo por segundo, a partir de `logs/perf/final3_*.cpu.csv`; 1,0 é um núcleo cheio de 16 lógicos. As faixas (laranja) sobem a 3-4 núcleos nos quadros pesados.*

![Resumo de recursos](img/uso-ram-gpu.svg)

*Gráfico `uso-ram-gpu`: média de núcleos por configuração.*

| Configuração | Núcleos médios | Pico (núcleos) | % de 16 threads | RAM de pico | GPU médio |
|---|---:|---:|---:|---:|---:|
| CPU serial | 1,24 | 1,86 | 7,7% | 228 MB | 3,9% |
| CPU em faixas | 2,07 | 4,51 | 12,9% | 290 MB | 5,6% |
| GS hardware (thread) | 1,15 | 2,45 | 7,2% | 334 MB | 12,3% |
| GS hardware serial | 1,12 | 2,05 | 7,0% | 327 MB | 12,8% |

Leitura: o port usa pouco da máquina (no máximo ~13% das 16 threads em média). O gargalo é a thread do jogo (EE, VU1, escalonadores): a thread mais quente ficou em média a 70-75% de um núcleo no CPU serial e no hardware (nas faixas, 44%, com o trabalho espalhado); mais núcleos só ajudam onde o trabalho é paralelizável (faixas do rasterizador, GS em thread). No GS por hardware a GPU sobe de 4% para 12-13%, sem pressionar a placa.

Como medir: `tools/perf_run.ps1` roda o port com `PS2X_FPS_LOG`, amostra a cada 1 s o tempo de CPU do processo e de cada thread (as 4 mais quentes), working set e pico, e GPU via contadores `GPU Engine` do Windows (filtrados pelo PID; usa o maior tipo de engine). Gera `<tag>.cpu.csv`, `<tag>.fps.csv` e `<tag>.summary.json`.

Exemplo:

```
cd ghost_pc
powershell -NoProfile -File ..\tools\perf_run.ps1 -Tag final_cpu -TimeoutSec 400 `
  -Exe work\final_exe\ps2EntryRunner.exe -ExeArgs work\SLES_530.20 `
  -PadScript pad_scripts\regress_scene3d.txt `
  -Env @{PS2X_GS='cpu'; PS2X_TARGET_FPS='0'; PS2X_VIDEO_HZ='50'; PS2X_HEARTBEAT='1'}
```

Com `powershell -File` use `-Env "PS2X_GS=cpu;PS2X_TARGET_FPS=0"` (texto) no lugar da hashtable. Ajuste as tags em `perf/data.json` (`uso-cpu`) ao trocar de rodada.

## 7. O que cada mudança contribuiu

| Mudança | Efeito medido | Onde |
|---|---|---|
| Interpretador VU1 otimizado | 3,0-3,3x no harness; chamada vazia 8,8x | `vu1-optimization.md` |
| VU1 nativo | ~4x no harness (113 -> ~28 ns/ciclo); hoje ~6,1 us por chamada, ~25 ns/ciclo | `vu1-native.md` |
| Rasterizador de GS em CPU (SIMD, blend, escrita) | 2,04x no replay | `gs-raster-cpu.md` |
| Faixas de CPU (8 trabalhadores) | 11,4 -> 18,8 vsync/s | `gs-threading.md` |
| Fila `cpu-thread` (histerese, lote, 32 MiB) | esperas do produtor 400 mil -> 280 por 10 s; vsync da corrida 26,4 -> 33,2 | `gs-threading.md` |
| GS por hardware: lotes e readbacks | 12,2 -> 18,8 vsync/s | `gs-gpu-measurements.md` |
| GS por hardware em thread própria | 18,8 -> ~21-22 (indicativo) | `gs-gpu-stage2.md` |
| Escalonador do EE sem sono em tempo real quando atrasado | 18,7 -> 22,3 (indicativo) | commit `7771f1e` |
| Escalonador do IOP | 22% -> ~5% da thread do jogo | perfil do host |
| Cache de VFS na RAM | **sem ganho** (180,9 s contra 179,4 s) | `vfs-ram-cache.md` |
| CRT (pós-processamento) | custo **[PENDENTE]** | `postfx-crt.md` |
| Prelude leve do runner | editar header 12+ min -> 34,6 s | `build-speedup.md` |

Atribuir o ganho de 2,96 para 28,33 a cada mudança exige medir uma por vez; hoje só há as razões isoladas acima, medidas em momentos diferentes e com bases diferentes.

## 8. Limitações e riscos

- A meta (50 vsync/s na gameplay 3D) **não foi atingida**: o melhor caso medido (28,3) está cerca de 1,8x abaixo.
- Uma corrida por configuração, sem repetição estatística; janela por interpolação sobre CSV de 1 s (seção 2, ressalvas 1 e 2).
- Hardware com thread (28,3) e hardware serial (25,1) diferem por pouco mais que o ruído; precisam de repetição.
- A thread do VU1 (`PS2X_THREADS=vu`) é correta mas lenta (4,3 vsync/s), com espera de ~168 ms por vsync de causa desconhecida.
- `cpu-thread` aumenta a latência de `Present` (0,3-0,9 s na gameplay) com a fila de 32 MiB.
- A medição de GPU depende dos contadores do Windows e pode vir vazia em alguns drivers.
- A árvore `/Od` e o prelude leve têm riscos descritos em `build-speedup.md` (ODR benigno guardado por script, assembly idêntico só verificado em amostra).

## 9. Próximos passos

1. Repetir cada configuração (3 corridas) para ter média e dispersão, e distinguir hardware serial de hardware com thread.
2. Atacar o que o perfil 2 mostra: VU1 (23%), guest+VU0 (17,1%) e runtime do EE (11,5%) na thread do jogo, na ordem de [`pcsx2-comparison.md`](pcsx2-comparison.md) (começando pelo ETW na espera de ~168 ms).
3. Medir o menu de idioma, o custo do CRT e o tempo de tocar 1 `.cpp` de gs; preencher o link do `build_dev`.
4. Repetir o perfil do host com o mesmo renderer do "antes" para uma comparação 1:1.

## 10. Medições de 30/11/2026 (janela única e limite do loop do host)

Mesma cena 3D, `PS2X_GS=hw`, janela de vsync 7530-7640, pad script `perf_scene3d.txt`, Discord e Edge fechados (o overlay da NVIDIA se reabre sozinho e ficou ligado). Duas corridas por configuração, alternadas.

| Configuração | Corridas (vsync/s) | Média | Quadros de jogo/s | CPU média (núcleos) |
|---|---|---:|---:|---:|
| Executável de 05/11, loop do host sem limite | 22,65 / 22,38 | 22,5 | ~11,3 | 1,15 |
| Janela única, loop do host sem limite | 25,57 / 26,50 | 26,0 | ~13,0 | 0,93 |
| **Janela única, limite de 60 no loop do host (padrão do launcher)** | **29,46 / 28,95** | **29,2** | **~14,6** | 0,36 |

- **Vsync não é quadro.** Nesta cena o jogo desenha **um quadro a cada 2 vsyncs** (hash do fluxo GS: 50 quadros em 110 vsyncs). A velocidade original PAL é 50 vsync/s = **25 quadros/s**.
- **O ambiente mudou desde 05/11.** O executável que deu 28,3 naquele dia deu 21,4 a 22,7 hoje, com ou sem Discord e Edge abertos (21,5 e 21,4 com eles). A causa é desconhecida; comparações entre dias não valem sem repetir a base.
- **Janela única:** +16% sobre o executável de 05/11 sem limite (+21% na série com os apps abertos). A janela do host escondida deixou de disputar a GPU a cada troca de buffer.
- **As medições antigas usavam `PS2X_TARGET_FPS=0`**, que não é o que o jogador usa: o launcher define 60 (`game.toml`). Sem limite, o loop do host rodava a milhares de voltas por segundo e custava desempenho do jogo. A partir de hoje a referência é 60.
- CPU média é da corrida inteira, que inclui trechos à velocidade máxima.

## 11. Medições de 01/12/2026 (thread do VU1 corrigida)

Mesma cena, janela de vsync 7530-7640, limite de 60 no loop do host, Discord e Edge fechados, duas corridas por configuração. Causa e correção em [`threading-design.md`](threading-design.md) 10.7.5.

| Configuração (vídeo a 50 Hz) | Corridas (vsync/s) | Quadros de jogo/s |
|---|---|---:|
| `PS2X_THREADS` desligado | 29,50 / 29,79 | ~14,8 |
| **`PS2X_THREADS=vu` corrigido** | **49,16 / 49,17** | **~24,6** |

| Folga, `vu` corrigido | Corridas (vsync/s) | Leitura |
|---|---|---|
| Vídeo a 60 Hz | 48,5 / 49,5 | o teto da cena nesta máquina é ~49; não há folga acima de 50 |
| Vídeo a 120 Hz | não vale | o jogo ainda não tinha carregado a mesma carga na janela (contadores da VU1 ~3x menores) |

- Imagem verificada pelo hash do fluxo GS, desligado contra `vu`: idêntico até o vsync 7620 (`35004f17...`, igual à referência de 05/11) e até o vsync 8400 (`9546272c...`).
- Uma única cena medida. Os 30 quadros/s pedidos exigem ~60 vsync/s (cerca de 22 % mais rápido que hoje) **e** mudar o ritmo do jogo: vídeo a 60 Hz (o jogo anda 20 % mais rápido) ou um patch na taxa de quadros do próprio jogo.

## 12. 01/12/2026: a cena chega a 60 vsync/s (30 quadros por segundo)

Mesma cena e janela, `PS2X_THREADS=vu`, vídeo a 60 Hz (`PS2X_VIDEO_HZ=60`), limite de 60 no loop do host, duas corridas por etapa. Cada etapa foi medida sobre a anterior.

| Etapa | Corridas (vsync/s) | Quadros de jogo/s |
|---|---|---:|
| Ponto de partida (cópia do UNPACK corrigida) | 48,5 / 49,5 | ~24,5 |
| Menos alocação e menos mutex na thread do jogo | 54,97 / 53,99 | ~27 |
| + flags do VU0 preguiçosas e caminho rápido de RDRAM (rebuild completo, 640 s) | 56,91 / 56,24 | ~28,3 |
| **+ um vsync de folga para a thread do VU1** | **59,95 / 59,96** | **~30 (no limitador)** |

O que cada uma mudou:

- **Alocação e mutex:** o perfil mostrava `malloc`, `memmove` e `_Mtx_lock` vindos do buffer da cadeia DMA (um `vector` novo por cadeia) e do escalonador (trava e `deque` nova a cada ponto de verificação). Agora o buffer é reaproveitado e o escalonador só trava quando há evento ou prazo vencido (`ps2_memory.cpp`, `EeScheduler.cpp`).
- **Código gerado:** `tools/lazy_vu0_mac.py --apply` removeu 8543 de 13891 atualizações do registrador de flags do VU0 que ninguém lia, e as macros `READ*`/`WRITE*` ganharam um caminho direto para a RDRAM (`docs/guest-codegen-opt.md`). O `tools/recomp_cycle.ps1` aplica o passe do MAC em toda recompilação.
- **Sincronismo:** o EE deixou de esvaziar a fila do VU1 em todo VBlank ([`threading-design.md`](threading-design.md) 10.7.6).

Verificação:

- Oráculo do fluxo GS (8400 vsyncs) idêntico em todas as etapas: md5 `9546272cf3a3984213e77b168ca81dc3`.
- Cadência: 400 quadros desenhados em 800 vsyncs da cena, todos os intervalos de 2.
- O ritmo do próprio jogo está em [`frame-pacing.md`](frame-pacing.md): a 50 Hz o teto é 25 quadros/s; 30 exige vídeo a 60 Hz.
- Uma única cena medida. A 59,95 vsync/s não se sabe quanta folga resta.
- A velocidade do jogo a 60 Hz foi corrigida depois (`frame-pacing.md`, "Ajuste aplicado no port"): com o ajuste, 59,94 / 59,95 vsync/s.

## Como regenerar

```
powershell -NoProfile -File ghost_pc\tools\make_report.ps1
```

Edite os números em `docs/perf/data.json` (campo `values`/`value`; use `null` para pendente), rode o comando e os SVG em `docs/img/` são reescritos e validados (XML e texto). O formato do JSON está documentado no cabeçalho de `tools/report_charts.py`. Log: `logs/make_report.log` e `logs/report_charts.log`.

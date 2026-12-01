# VU1 nativo: executor traduzido de micro-programas (05/11/2026)

Continuação de `vu1-optimization.md`. **Ligado por padrão** para VU1 e VU0; `PS2X_VU1_NATIVE=0` volta para o
interpretador. Os fontes ficam em `work/ps2recomp_game` (fora do git): o líder precisa levar para `patches/`. Código:
`ps2xRuntime/src/lib/vu/ps2_vu1_native.cpp` (novo), `ps2_vu1_access.h` (novo: a struct `VU1InterpreterAccess`
saiu de `ps2_vu1_core.cpp` para ser compartilhada), gancho de 4 linhas no início de `VU1Interpreter::run` e em
`resetScheduler`. **O `ps2_vu1.h` não mudou** (usa o `friend` e os 16 KB opacos `m_extension`).

## Decisão e porquê

O usuário abandonou o critério "byte-idêntico" para o caminho rápido e pediu o desenho do microVU (tradução
dos micro-programas, sem modelo de pipeline ciclo a ciclo). Mesmo assim, o estágio 1 saiu **bit a bit idêntico,
inclusive no contador de ciclos**, sem custar velocidade. O motivo:

- O interpretador **para (stall) todo leitor de um registrador VF/VI/ACC pendente** até o valor ficar pronto. Então
  a fila de escrita atrasada só muda o resultado nos poucos casos que o próprio interpretador trata à parte:
  1. a instrução lower lê o destino da upper do mesmo par **antes** da escrita (shadow);
  2. um branch logo depois de uma op inteira (IADD, IADDIU, LQI…) lê o VI **antigo** (backup do branch);
  3. o VI é truncado para 16 bits no commit.
  Esses três ficam explícitos no executor; o resto escreve o resultado **na hora**, sem fila.
- O tempo é determinístico (sem cache, em ordem, PATH1 não tem contrapressão). Então dá para pular direto ao
  ciclo de prontidão de cada par, em vez de andar ciclo a ciclo.
- Quem lê **sem stall** é só: MAC/status/clip (FMxx, FSxx, FCxx), Q (ops upper `*q`) e P (MFP). Esses continuam
  nas filas (flags num FIFO próprio; FDIV/EFU nas estruturas do interpretador) e são "commitados" de forma
  preguiçosa, na ordem exata em que o interpretador faria (um ciclo de prontidão por vez; empate: flags, FDIV,
  EFU).
- PATH1 (XGKICK) lê a memória aos poucos (1 qword a cada 2 ciclos). O executor avança o PATH1 **sob demanda**,
  ciclo a ciclo com o próprio `progressXgkick`, imediatamente antes de qualquer store (que poderia mudar o que
  ele lê) e quando precisa saber quando termina (outro XGKICK ou fim do programa). Stores são gravados na
  emissão: no interpretador eles ficam visíveis no limite do ciclo seguinte, antes do próximo par e do PATH1,
  o que dá o mesmo resultado.

Alternativas descartadas por ora: (a) "closure compilation" do interpretador com as filas mantidas (ganho
limitado: o custo era justamente das filas); (b) JIT x86-64 direto (estágio 2): maior risco e mais tempo; só
compensa depois de ver o perfil do estágio 1 no jogo; (c) simular o PATH1 com uma cópia instantânea no
XGKICK, como os emuladores fazem com frequência: muda dados se o programa escreve no buffer durante a
transferência. A recuperação sob demanda é exata e barata.

## Como funciona

- **Tradução por par**, preguiçosa, com cache por instância (2048 pares, ~300 KB no heap, ponteiro em
  `m_extension`). A validade segue a geração do código (`markVU1CodeModified`). Desde 05/11 05:35, quando a
  geração muda, cada bloco de 512 bytes é comparado uma vez com uma cópia-sombra no primeiro uso, e só os pares de
  blocos alterados são retraduzidos (ver "Rodada de 05/11 (05:27–06:25)"): um MPG com bytes iguais não invalida nada.
- Cada `NPair` guarda o `DecodedInstructionPair` do interpretador (leituras com stall e latências, a mesma
  fonte de verdade) mais o tipo de handler e os operandos já extraídos.
- **Upper**: ADD/SUB/MUL/MADD/MSUB (bc, q, i, vetor, para VF e ACC), MAX/MINI (comparação de bits crus),
  ITOF/FTOI, ABS, OPMULA/OPMSUB e CLIP rodam em SSE/FMA nas 4 lanes. As flags têm um **caminho rápido
  vetorial** com o mesmo argumento do `fmacResultFlags`: resultado normal → só o sinal; zero exato → Z.
  Novidade: o zero de MADD/MSUB é exato quando `produto == ∓acc` em double (o produto float×float é exato em
  double). Antes 8,7 % das ops FMAC caíam no caminho exato; agora quase só denormal/FLT_MAX caem. O caminho
  exato chama o código original do interpretador (`fmacResultFlags`), fora de linha.
- **Lower**: loads/stores, IADD*/ISUB*/IAND/IOR, todos os branches e jumps, MOVE/MR32/MTIR/MFIR, ILW,
  FC*/FM*/FCGET/FSSET/FCSET, XTOP/XITOP e XGKICK são nativos. DIV/SQRT/RSQRT, EFU, FSEQ/FSAND/FSOR, ILWR,
  RNEXT/RGET/RINIT/RXOR e MFP chamam o `execLower` do interpretador, que escreve na hora e enfileira Q/P nas
  filas dele.
- **Stall**: checagem rápida pelo máximo por registrador (todas as latências de escrita VF são 4). Só se
  houver pendência, ou para FDIV/EFU/PATH1, usa o cálculo exato por lane do interpretador. Desde 01/12/2026 é um anel
  com as escritas VF dos 3 últimos pares mais uma tabela de VI (ver "VU0 na thread do jogo e executor mais enxuto").
- **Fim do programa**: o tempo final é `max(ciclo, última escrita pendente, fim do PATH1, último commit)`,
  como no `flushPipelines`.

## Validação

`tests/vu1_replay` (`build.bat` agora inclui `ps2_vu1_native.cpp`; rodar com `PS2X_VU1_NATIVE=1`), contra o
interpretador original congelado (`ref/`). Compara, por chamada, o hash do `VU1State` inteiro (com `cycles`), da
memória de dados e de **todos os pacotes GIF**:

| Conjunto | Chamadas | Resultado |
|---|---|---|
| `rec_gameplay` (vsync 7560–7562, inclui VU0) | 6 000 | idêntico |
| `rec_7563` (vsync 7564–7568, inclui VU0) | 9 000 | idêntico |
| `synth`, `synth2`–`4`, `big21`, `big22` (sintéticos) | ~50 000 | idêntico |
| `synth_n1`, `synth_n2` (sementes novas 777 e 4242) | 40 000 | idêntico |

Script: `work/vu1_bench/nat/validate.sh`. Com `PS2X_VU1_NATIVE=0`, o interpretador continua idêntico à
referência.

Regressão de imagem (`tools/regress.ps1`, rasterizador de CPU, tolerância zero) com o exe integrado (build de
01:05, cópia em `work/vu1_bench/exe_nat`, `PS2X_VU1_NATIVE=1`): **menu idêntico (md5)** e **scene3d com os 6
quadros idênticos (md5)**, de q07300 a q07700. Atenção: o menu não executa nenhum micro-programa (o log
`[VU] micro-program executor` nem aparece), então a prova vem do scene3d.

**Padrão desde 01:18**: o executor nativo fica ligado sem variável. O scene3d foi repetido com o exe padrão
(01:18, `work/vu1_bench/exe_def`, sem variável; o log confirma `native`): os 6 quadros saíram idênticos. `PS2X_VU1_NATIVE=0` volta para o
interpretador. No stderr sai uma linha `[VU] micro-program executor: native|interpreter` na primeira chamada.

Divergências conhecidas (nenhuma aparece nos dados): só em chamadas que o interpretador **não termina**
(orçamento de 65 536 ciclos esgotado, ou opcode reservado). Nesses casos, os resultados que ainda estariam na
fila já estão nos registradores, e um erro de tag no PATH1 é detectado quando o PATH1 é alcançado, não no ciclo
exato. O trace de pares do `PS2X_GS_DUMP_VSYNC` (`[vu1-pair]`) não é emitido no modo nativo.

## Resultados

Uma medida no harness (`rec_gameplay`, 30 passadas, máquina carregada por outros agentes, sob o amostrador):
**~28 ns por ciclo de VU** no executor nativo. Para comparar, a mesma medida com o interpretador atual deu
~113 ns por ciclo na mesma sessão. No jogo (uma medida: amostrador da thread do jogo, `scene3d.txt`,
`PS2X_PROFILE_DELAY=135`, 40 s, máquina com outros agentes rodando; `logs/vu1_native_prof_full.txt`): todo o
código de VU somou **5,9 % das amostras do módulo** (o executor nativo mais os restos do interpretador). Em
`vu1-optimization.md` eram 19,7 % (33,7 % no original), mas a janela não é a mesma: com o jogo mais rápido, o
atraso de 245 s passou do fim do script, e a janela de 135 s inclui trechos de carga (IOP 22 %). A medida
final, com a máquina parada, fica com o líder.

Perfil do executor no harness: laço `run` ~23 %, flags/armazenamento FMAC ~14 %, commit preguiçoso ~13 %,
lower ~11 %, marcação de escritas ~8 %. Ficou plano: o próximo salto é o estágio 2.

## Estágio 2a: entradas de MAC/status que ninguém lê

A entrada de flags do par k é descartada (e os bits sticky dela, `current | extraSticky`, vão para a próxima
entrada) quando, em linha reta, o par k+1 enfileira a própria entrada e nenhum par de k+1 a k+4 lê MAC/status.
Esses são os únicos pares que podem ser emitidos dentro de `[ready(k), ready(k+1))`: um stall só os atrasa.
Também é preciso que nenhum branch em k..k+2 mude quais pares são esses, que não haja FSSET em k ou k+1 (ele
derruba a escrita de status do mesmo ciclo) e que k não tenha bit D/T. Na execução, k não pode ser delay slot
nem o último par (`branchPending`, `ebit`, `haltAfterDelaySlot`). A tradução guarda as palavras dos 4 pares
seguintes, de que a decisão depende, e as revalida quando o código muda. Isso cortou o commit de flags pela
metade no perfil do harness, com resultado idêntico em todos os conjuntos. Equivale ao `flagSet` do microVU,
mas sem eliminar o cálculo das flags (os bits sticky ainda são necessários).

## Estágio 2b (não feito): o que vem a seguir

1. **Flags sem cálculo**: um acumulador de sticky por bloco e flags calculadas só nos pares observados.
2. **Blocos**: agrupar os pares até o branch/E-bit e resolver os stalls estaticamente, com o estado do
   pipeline na entrada como parte da chave (o `microRegInfo` do microVU).
3. **Emissor x86-64** dos blocos (VirtualAlloc executável, xmm fixos por bloco), mantendo os handlers atuais
   como fallback.

## Rodada de 05/11 (03:59–04:15): medida para o estágio 2b, sem mudança de código

Prazo curto (16 min): só houve tempo para medir e decidir o próximo passo. Nenhum arquivo de código foi alterado.

Medida (harness, `rec_gameplay`, 10 passadas, 3 repetições, exe do estágio 2a de 01:10, máquina com outros
agentes): **25,0–25,8 ns por ciclo**; 6 000 chamadas e 1 470 304 ciclos de VU por passada, ou seja **~245 ciclos
por chamada** e **~6,1 µs por chamada**. A gravação cobre 3 vsyncs, então são ~2 000 chamadas por vsync e
**~12 ms por vsync**, o que bate com os ~11,3 ms do perfil do jogo (`gameplay-profile-hw2-2026-11-05.md`).

Leitura: os micro-programas do jogo são curtos (~245 ciclos). Isso muda a prioridade do estágio 2b:
1. **Custo fixo por chamada e revalidação após MPG** (candidato a): a cache é invalidada por *geração global*
   do microcódigo (`getVU1CodeGeneration`). Com ~340 MPGs por quadro, quase toda chamada encontra geração nova
   e revalida cada par executado (comparação de 8 bytes + `memcmp` de 32 bytes do lookahead). Com ~100 pares
   distintos por chamada, a estimativa é ~1 µs de 6,1 µs (não medido ainda). Correção proposta: a memória
   registrar a faixa suja de cada MPG (geração por bloco de 512 bytes, por exemplo) e o executor revalidar só
   os blocos cujo número mudou. Exige mexer em `PS2Memory` (fora do escopo desta rodada).
2. Também por chamada: `fegetround`/`fesetround` (dezenas de ns) e o `syncTo` do começo; pequenos frente a 6 µs.
3. Depois, o laço por par (estágio 2b itens 1–3 acima). Com programas de ~245 ciclos, um JIT só compensa com
   cache de blocos traduzidos chaveada pelo conteúdo (hash do bloco), porque o código muda a cada quadro.

Próximo passo concreto: instrumentar no harness o tempo de `fetch` com geração nova contra geração igual
(rodar `rec_gameplay` com a geração congelada) para medir o item 1 antes de implementá-lo.

## Rodada de 05/11 (05:27–06:25): o suspeito da revalidação foi medido e NÃO é o gargalo

Objetivo: custo por chamada abaixo da metade (~6,1 µs → <3 µs). **Não alcançado.** O que foi feito, na ordem:

**1. Medida do suspeito (harness).** A gravação só guarda o código quando os bytes mudam (`VuCallRecorder`), mas o
jogo faz MPG ~340 vezes por quadro, quase sempre com bytes iguais, e cada MPG incrementa a geração global. O harness
ganhou `PS2X_REPLAY_MPG_EVERY=N` (e `PS2X_REPLAY_MPG_BYTES`, padrão 512): antes de cada N-ésima chamada simula um MPG que
regrava os mesmos bytes num endereço rotativo e incrementa a geração, como o VIF faz (`writeVuCode` no
`fake/runtime/ps2_memory.h`). Também imprime `us/call`. Com `N=1` (pior caso: geração nova em **toda** chamada) contra
`N=0`, `rec_gameplay`, 30 passadas, 4 pares intercalados: **+0,06 a +0,45 µs por chamada (média ~0,28 µs, ~4 %)**.
Contagem (build com `PS2X_VU1_NATIVE_STATS`): **216 pares por chamada**, ~30 ns por par, 6 675 traduções em 6 000
chamadas (as recargas idênticas já não retraduziam nada). Na gravação real há 126 trocas de código de verdade em 3 vsyncs
(~2,4 blocos de 512 bytes cada); as outras recargas do jogo são idênticas.

Perfil do harness (antes; amostrador, 150 passadas): `run` 30 %, `execLower` 12 %, `finishFmac` 10,5 %, `syncSlow`
7,5 %, `upperFmac` 7,5 %, `markWrites` 7,4 %, `execUpper` 6 %, `resetScheduler` 1,6 %, `translate` 0,65 %. Ou seja:
**o custo está no laço por par (216 pares × ~30 ns), não na revalidação nem no setup.** A estimativa anterior
("~1 µs dos 6,1") estava errada por um fator de ~4 no pior caso; no jogo (geração nova em ~1 de cada 6 chamadas, se
340 MPGs/quadro e 2 000 chamadas/vsync) a revalidação custava algo como 0,05 µs por chamada.

**2. Geração por bloco (feito, só em `ps2_vu1_native.cpp`).** Não foi preciso mexer em `PS2Memory` nem no VIF (que é
de outro agente): o cache guarda uma **cópia-sombra** da memória de código. Quando a geração muda, cada bloco de 512
bytes é comparado com a sombra **uma vez, no primeiro uso** (`checkBlock`); só um bloco cujos bytes mudaram ganha época
nova. Um par continua válido enquanto o carimbo dele bate com a época do bloco (e do bloco seguinte, para os 4 últimos
pares do bloco, cujo lookahead da eliminação de flags entra nele). O caminho rápido do `fetch` é o mesmo de antes (um
carimbo por geração); a revalidação saiu do laço (`revalidate`, fora de linha). Um MPG com bytes idênticos, portanto,
não invalida nada. Resultado no pior caso (`N=1`): `revalidate` 2 % do perfil; entre `N=0` e `N=1` a diferença ficou
dentro do ruído (mediana 6,77 contra 6,78 µs). O cache por hash de conteúdo entre uploads não foi feito: as recargas
são idênticas (já cobertas pela sombra) e as trocas reais retraduzem só ~2,4 blocos.

**3. Setup por chamada e commit de flags.** Tentativa: trocar `fegetround`/`fesetround` por `_mm_getcsr`/`_mm_setcsr`.
Um primeiro A/B (3 pares) sugeriu −1,5 %, mas com ordem rotativa e 9 rodadas por variante a versão MXCSR ficou **~5 %
mais lenta** (mediana 8,96 contra 7,84 µs, mesma carga): o MSVC parece otimizar pior o laço inteiro do `run` em volta
desses intrínsecos. **Revertido** (fica o `fesetround`, com comentário). Feito e mantido: caminho rápido no `syncTo`
quando só há entradas de MAC/status/clip pendentes (sem FDIV, EFU nem sobras do interpretador): commita as entradas
prontas do FIFO em ordem, sem a chamada fora de linha `syncSlow` nem o salvar/restaurar `m_cycle` (equivalente: nesse
caso cada commit por ciclo só mexe nas flags, na ordem do FIFO). `resetScheduler` (1,6 %) e as cópias de estado
ficaram: zerar só as filas usadas exigiria provar que o interpretador nunca lê entradas com máscara zerada.

**Números (harness, `rec_gameplay`, `N=0`, máquina muito carregada por builds e jogos de outros agentes; prioridade
alta, núcleo fixo, ordem rotativa, 9 rodadas):** original 7,17 / 7,52 µs (mín./mediana), final (bloco + `syncTo` +
`fesetround`) 7,33 / 7,84 µs. **Sem ganho mensurável; a diferença (±4 %) está dentro do ruído de layout de código e
da carga**, que variou ±30 % entre rodadas. ns/ciclo: 25–36 conforme a carga.

**Validação.** Replay contra o interpretador original congelado (`ref/`): os 10 conjuntos (`rec_gameplay`, `rec_7563`,
`synth`, `synth2`–`4`, `big21`, `big22`, `synth_n1`, `synth_n2`) **idênticos** em estado, memória de dados e pacotes
GIF, cada um com `PS2X_REPLAY_MPG_EVERY` = 0, 1 e 3 (30 rodadas). As trocas reais de código parciais (126 em
`rec_gameplay`, 2 000 em `synth_n1`, 600 em `big21`, comparando bloco a bloco) exercitam a invalidação de bloco
alterado; os MPGs simulados exercitam o caso de bytes iguais. Jogo, exe final de 05:46:10 (`work/vu1_bench/exe_blk2`,
que também contém o que outros agentes tinham no disco; a variante MXCSR de 05:37, `exe_blk`, passou nos mesmos testes):
regress **menu idêntico** (md5 `84891ae3`), **scene3d 6/6 idênticos**, oráculo de determinismo
(`PS2X_GUEST_CLOCK_ONLY=1` + `PS2X_GS_STREAM_HASH`, `determinism_scene3d.txt`) **idêntico: md5 `35004f17…`, 7 620
linhas**. vsync/s na janela 7530–7640 (`PS2X_GS=hw`, `hwthread_measure.sh`, com outros 6 processos do jogo rodando
na máquina): **22,98** (a variante MXCSR, com 4 outros: 19,16). Não serve como A/B: a carga dominou. O amostrador no
jogo não foi rodado de novo nesta rodada (sem tempo; o harness já mostrou que a revalidação não pesa).

**Conclusão para o próximo passo.** Para cortar o custo pela metade é preciso atacar os ~30 ns por par: o estágio 2b
de verdade (blocos até o branch/E-bit com stalls resolvidos na tradução e o `syncSlow`/`markWrites` por bloco, flags
calculadas só onde são observadas) ou um emissor x86-64. Com 216 pares por chamada e o código quase sempre idêntico,
um cache de blocos traduzidos chaveado pelo conteúdo (agora barato de validar pela sombra) é o caminho.

## O que estudei do microVU (PCSX2, GPL-3.0+), regra 8

Estudo do desenho de memória, mais uma leitura (somente leitura) de
`https://raw.githubusercontent.com/PCSX2/pcsx2/master/pcsx2/x86/microVU_Analyze.inl` (SPDX `GPL-3.0+`, PCSX2 Dev
Team). **Nenhum trecho foi copiado**; o código é próprio e segue o interpretador deste projeto. Ideias aproveitadas e onde elas estão:
- análise estática de stalls por instrução (`analyzeReg*`/`mVUstall`): aqui, a checagem por registrador mais o
  cálculo exato por lane;
- instâncias de flags e eliminação das não observadas (`flagSet`, `mFLAG`/`sFLAG`): aqui, o FIFO de flags (a
  eliminação fica para o estágio 2);
- Q/P com latência pendente (`analyzeQreg`/`analyzePreg`) e XGKICK com ciclos de transferência
  (`mVUanalyzeXGkick`);
- leitura do VI do branch olhando instruções anteriores (`analyzeBranchVI`): aqui, o backup do branch do
  interpretador.

O PS2Recomp também é GPL-3, então não há conflito de licença.

## JR/JALR não usam o backup do VI (01/12/2026)

**Sintoma:** na rota longa (`pad_scripts/gameplay_30fps.txt`, perto do mar) o jogo caía para 2-5 vsync/s. A
thread do VU1 gastava ~280 ms por vsync: centenas de chamadas do programa `0x1000` (e depois do `0x0020`)
batiam no teto de 65 536 ciclos.

**Como foi achado:**
1. `PS2X_PROFILE_THREAD=vu` (amostrador na thread do VU1): o tempo estava em `Native::run`, não no GS.
2. `PS2X_VU1_RECORD` + `tests/vu1_replay`: num trecho de 2 vsyncs, 290 chamadas do `0x1000` presas no teto,
   contra no máximo 3 394 ciclos num trecho normal. O laço em `0x0420`-`0x0448` só sai quando
   `vi10 & vi13 != 0`, e `vi13` (máscara `0x8000`) vem do qword 912 da memória de dados.
3. `PS2X_VU1_WATCH_QW=912` (vigia no UNPACK do VIF e em volta de cada chamada): o VIF sempre grava o valor
   certo; a **primeira** corrupção é feita pelo próprio `0x1000`, que grava vértices no qword 912.
4. Rastreio da primeira chamada presa (cópia do interpretador com trace, fora do repositório): o microcódigo
   faz `IADDIU vi1, vi0, 0xc9` e logo depois `JR vi1`. O port aplicava ao `JR` a regra do VI antigo e pulava
   para `0x400` (valor anterior de `vi1`), uma rotina que percorre lixo como lista. Na chamada boa o mesmo
   programa vai para `0xc9 × 8 = 0x648`.

**Regra correta:** no microVU do PCSX2, `analyzeBranchVI` (o valor do VI de antes da instrução inteira) só é
chamado por `mVUanalyzeCondBranch1/2` (IBEQ, IBNE, IBLTZ, IBGTZ, IBLEZ, IBGEZ); `mVUanalyzeJump` (JR/JALR)
lê o valor atual. Corrigido no interpretador (`readJumpVi`) e no executor nativo (`L_JR`/`L_JALR`).

**Verificado fora do jogo:** na gravação da primeira chamada ruim, a chamada passa de 65 536 ciclos sem
pacote GIF para 1 707 ciclos com pacote; interpretador e nativo continuam idênticos entre si. O `ref/` do
harness (interpretador congelado) mantém o comportamento antigo, então diverge nessas chamadas por desenho.

## VU0 na thread do jogo e executor mais enxuto (01/12/2026)

**Pergunta.** No modo 60 quadros (`PS2X_GAME_FPS=60`, `PS2X_VIDEO_HZ=60`, `PS2X_THREADS=vu`, `PS2X_GS=hw`) a
jogabilidade fica em 47,5 img/s, e o amostrador da thread do jogo mostra ~33 % em `VU1InterpreterAccess::Native::run`,
mesmo com o VU1 numa thread própria. Quem chama o executor na thread do jogo?

**Resposta: micro-programas de VU0, não de VU1** (leitura de código mais harness, sem rodar o jogo):
- O EE executa `VCALLMS 0x0`. O código recompilado chama `runtime->executeVU0Microprogram(rdram, ctx, 0x0)` nas
  funções FUN_001a7ef0, FUN_001ab924, FUN_001abfb4, FUN_001ac594 e FUN_001acb38, e nos pontos de entrada
  0x1a7f9c, 0x1a8004, 0x1aba10, 0x1aba38, 0x1ac0a0, 0x1ac0c8, 0x1ac680, 0x1ac6a8, 0x1acbe4 e 0x1acc4c. Há ainda um
  `VCALLMSR vi27` em FUN_0029fef8 (`vu0StartMicroProgram`).
- `executeVU0Microprogram` (`ps2_runtime.cpp`) roda o `m_vu0` **de forma síncrona na thread do jogo**: copia o
  contexto VU0 do EE para o estado, executa até o E-bit e copia de volta. O `m_vu0` é da mesma classe
  `VU1Interpreter`, só que como unidade VU0, então usa o mesmo executor nativo. `PS2X_THREADS=vu` só leva MSCAL/MSCNT
  do **VU1** para a thread do VU (handler `MsgCall`).
- Volume: a gravação `rec_gameplay` (vsync 7560–7562) tem **138 chamadas de VU0**, e `rec_7563` (7564–7568) tem 276.
  Isso dá 138 por quadro do jogo. Cada chamada leva ~2 112 ciclos de VU e ~2 045 pares (um laço). São 4 versões do
  código, todas começando no pc 0. Pelo disassembly (`tools/vu_disasm.py`), parecem transformação de vértices (LQ,
  MADD em laço, SQI; skinning, provavelmente).
- Custo antes: 51–55 µs por chamada no harness, ou seja **~7,1–7,6 ms por quadro do jogo**. Isso bate com os ~33 % de
  um quadro de ~21 ms (47,5 img/s).

**O que mudou no executor** (`ps2_vu1_native.cpp`, vale para VU0 e VU1; **nenhuma variável nova no runtime**):
1. **Stall sem tabelas por lane.** O interpretador mantém `m_vfReady[32][4]`, `m_viReady` e `m_accReady`, e o nativo
   marcava essas tabelas a cada par (`markPairWrites`). Agora o nativo usa um **anel com as máscaras de lanes VF
   escritas pelos 3 últimos pares**, com o ciclo de emissão de cada um, mais uma tabela de prontidão por VI.
   - Por que dá o mesmo resultado: toda escrita VF do decodificador tem latência 4 (FMAC, LQ/LQI/LQD, MOVE/MR32/MFIR,
     RNEXT/RGET, MFP), e cada par sai pelo menos 1 ciclo depois do anterior. Então, no ciclo c, só escritas
     emitidas em c−3..c−1 podem estar pendentes, e elas vêm dos 3 últimos pares.
   - Com uma latência só, a escrita mais nova de uma lane é também a que fica pronta por último. A tabela do
     interpretador guarda justamente a última escrita. Logo, o ciclo pronto é a emissão + 4 do par mais novo, entre os
     3, que escreveu uma lane lida: são 3 `ptest`, sem desvio.
   - VI (latência 1, ou 4 em ILW/ILWR; no máximo 2 leituras e 1 escrita por par) fica numa tabela por registrador em
     que a última escrita sobrescreve, como no interpretador. "Sem VI" usa duas posições falsas separadas, uma para
     leitura e outra para escrita. Assim o store de um par não colide com o load do par seguinte (colisão de
     store/load custava um flush de ordem de memória).
   - O ACC é encaminhado em 1 ciclo, então está sempre pronto no par seguinte.
   - As tabelas do interpretador são preenchidas a partir do anel no fim de cada `run` (`materializeTables`). Se o
     interpretador rodou na mesma instância, o próximo `run` nativo segue as tabelas dele até a última escrita
     pendente ficar pronta (`tableHorizon`, `adoptTables`).
   - Se o decodificador mudar, `checkHazardModel` avisa uma vez no stderr, e o `static_assert(kFmacLatency == 4)`
     quebra o build.
2. **Handlers de upper especializados** por template (op × tipo do operando × destino ACC × entrada de flags
   eliminada), escolhidos na tradução: sai o `switch` por par. No Windows x64 um `__m128` passado a uma função não
   inline vai pela memória; dentro do template os valores ficam em registradores. As operações SSE/FMA são as mesmas
   de antes.
3. **Caminho enxuto no `run`** para pares "simples": sem branch, sem bit I/E/D/T, sem shadow do destino upper, sem
   espera de FDIV/EFU/PATH1, não reservados, **fora de delay slot** (verificado na execução) e com ciclo ≥
   `tableHorizon`. Para esses pares, os passos omitidos seriam no-ops. O backup de VI do branch só é gravado quando o
   próximo par é um branch condicional, que é o único leitor (JR/JALR não usam, ver a seção anterior). Cerca de 79 %
   dos pares passam por aqui (VU0: 224 021 de 282 238; VU1: 797 918 de 1 012 306).
4. **Cortes menores**:
   - `pushFlag` não zera os campos que o produtor escreve.
   - O commit testa primeiro a entrada MAC+status, que é a mais comum.
   - Os bits de lane do dest são calculados na tradução.
   - O tempo final do programa vem do anel (`writeReady`), não de um máximo mantido a cada par.
   - **Sticky do produto** de MADD/MSUB/OPMSUB por soma de expoentes. Os operandos já chegam normalizados (zero ou
     normal; `norm4`/`normalizeOperand`). Então o produto é zero ⇔ um expoente é 0, e o sinal é o XOR dos sinais.
   - Com expoentes enviesados el e er, um produto não nulo fica em [2^(el+er−254), 2^(el+er−252)). Não há overflow
     (> FLT_MAX) se el+er ≤ 379, nem underflow (< FLT_MIN) se el+er ≥ 128. Só fora dessa faixa o produto ainda é
     calculado em double, como antes.

**Validação (harness, fora do jogo).** Nos 10 conjuntos (`rec_gameplay`, `rec_7563`, `synth`, `synth2`–`4`,
`big21`, `big22`, `synth_n1`, `synth_n2`), o nativo novo:
- saiu idêntico ao nativo anterior com `PS2X_REPLAY_MPG_EVERY` = 0, 1 e 3 (30 de 30);
- saiu **idêntico ao interpretador** (`PS2X_VU1_NATIVE=0`, mesmo exe).

A comparação usa o hash por chamada do `VU1State` inteiro (com `cycles`), da memória de dados e dos pacotes GIF. Build
oficial (`tools/build.ps1`, 10:02) sem erro nem aviso no arquivo.

Para repetir, em `work/vu1_bench`, com o exe do `tests/vu1_replay/build.bat`:
`PS2X_VU1_NATIVE=0 <exe> <conjunto>.bin int.txt 1`, depois `<exe> <conjunto>.bin nat.txt 1` e `cmp int.txt nat.txt`.

**Falta (sessão principal, que roda o jogo):** oráculo do stream do GS. Com `PS2X_GS_STREAM_HASH`,
`pad_scripts/profile_scene3d.txt` e o env `PS2X_GS=hw;PS2X_TARGET_FPS=0;PS2X_VIDEO_HZ=60;PS2X_THREADS=vu;PS2X_GUEST_CLOCK_ONLY=1`,
o md5 tem de continuar `f4e6cffd993a215d2508ecc295bf2de5`.

**Tempo no harness** (`rec_gameplay`; antigo × novo intercalados, 4 rodadas cada, máquina com outros agentes):

| Unidade | Antes (µs/chamada) | Depois (µs/chamada) | Ganho |
|---|---|---|---|
| VU0 (thread do jogo), `PS2X_REPLAY_UNIT=0` | 54,8 | 35,9 (melhor 33,8) | −34 % |
| VU1 (thread do VU), `PS2X_REPLAY_UNIT=1` | 5,15 | 3,78 | −27 % |

Estimativa, **não medida no jogo**: 138 × ~19 µs ≈ **2,6 ms a menos por quadro do jogo** na thread do jogo. O VU0
passaria de ~33 % para ~23 % de um quadro de 21 ms. Se nada mais limitar, isso dá de 47,5 para ~54 img/s. Falta
~1,8 ms por quadro para chegar a 60.

Perfil do VU0 no harness depois da mudança: `run` 63 % (lower, flags e hazards inline), handlers FMAC ~19 %,
`execLower` 6,5 %, `storeWords` 2,5 %, `syncSlow` 1,2 %. Ablações: sem executar a upper FMAC, 27 µs; sem flags
nenhuma (só para medir), ~30 µs.

**Testado e descartado** (idênticos, mas sem ganho):
- *stall estático por par*: o atraso calculado na tradução quando os 3 pares anteriores na memória foram os últimos
  executados. Deu 33,5 contra 33,4 µs, porque o teste do anel já é barato.
- *commit de flags preguiçoso*: só antes de um leitor de MAC/clip/Q. Deu +2 µs por chamada.

**Ferramentas novas:**
- `PS2X_REPLAY_UNIT=0|1` no `tests/vu1_replay`: só as chamadas de uma unidade, também para tempo.
- `tools/vu_disasm.py` (genérica, na raiz): desmonta um blob de microcódigo ou o código de uma unidade numa gravação do
  `PS2X_VU1_RECORD` (`--rec --unit 0 --call N`).

**Proposta (não implementada): VU0 em outra thread.** O `VCALLMS` passaria a postar a chamada e voltar na hora. Toda
instrução COP2 seguinte do EE teria de esperar o fim antes de rodar: QMFC2/CFC2/CTC2/QMTC2, macro-ops VU0, o próximo
`VCALLMS`, acessos do EE à memória do VU0 e o VIF0.
- O resultado não muda se as cercas forem completas.
- O ganho depende de quanta instrução independente o EE tem entre o `VCALLMS` e o primeiro acesso COP2, e isso não foi
  medido. Num laço de skinning o EE costuma ler o resultado (ou disparar o próximo lote) logo em seguida, então a
  sobreposição pode ser pequena.
- Risco: uma cerca faltando vira uma corrida, não determinística e difícil de achar.

**Próximas ideias**, em ordem de retorno esperado:
1. **AOT dos 4 programas de VU0**: o código é fixo e conhecido, com stalls resolvidos na tradução e laço em C++
   gerado. É o que tira o grosso dos ~16 ns por par que restam.
2. Flags por bloco: acumular sticky e calcular MAC/status só nos pares observados. Isso vale até ~18 %, pela ablação.
3. Emissor x86-64 (estágio 2b) para o VU1.

## Riscos

- O caminho rápido das flags depende do arredondamento para zero no MXCSR (o `run` ativa) e de FTZ/DAZ
  desligados, como no interpretador.
- O FIFO de flags supõe latência igual (4) para todas as entradas. Isso vale hoje: se alguém mudar
  `kFmacLatency` por tipo de entrada, a ordem de commit precisa voltar a ser por ciclo.
- O cálculo de stall (anel dos 3 últimos pares, 01/12) supõe latência 4 em toda escrita VF, no máximo 2 leituras e
  1 escrita de VI por par e latência de VI ≤ 4. Isso vale para a tabela atual do decodificador. Se mudar,
  `checkHazardModel` avisa uma vez no stderr (`[vu1-native] AVISO: modelo de hazards...`) e o `static_assert` de
  `kFmacLatency` quebra o build. O aviso não corrige nada: nesse caso é preciso voltar às tabelas por lane.
- Misturar interpretador e nativo na mesma instância é tratado (as filas restantes do interpretador são
  commitadas; desde 01/12 as tabelas de prontidão também passam de um para o outro), mas não foi exercitado.

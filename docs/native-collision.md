# Colisão em C++ "localizado": `FUN_001bf940` e `FUN_001bf590` (01/12/2026)

> **Estudo de caso / Case study.** PT-BR: projeto de estudo pessoal; o desenvolvimento só continua no meu tempo disponível, quando possível (sem prazos nem garantia de conclusão). EN: personal case study; development only continues in my available time, when possible (no deadlines, no guarantee of completion). Ver/see `README.md`.

Objetivo: tirar custo das duas funções do jogo mais caras na thread do jogo no modo de 60 quadros/s
(`logs/perf/prof60_ee.txt`: `FUN_001bf940` 12,37 % e `FUN_001bf590` 12,31 % das amostras, tempo próprio), sem
mudar nenhum bit do resultado. Nada de bytes do jogo aqui: só endereços, deslocamentos, nomes nossos e números.

## 1. O que as funções fazem (lido do C++ gerado e do Ghidra)

| Função | Faixa | O que faz (interpretação nossa) |
|---|---|---|
| `FUN_001bf940` | 0x1bf940-0x1bff78 | Varredura de um segmento/esfera contra objetos de colisão. `a0` = estado do teste (+0x00 ponto inicial, +0x10 direção, +0x38 comprimento; saídas em +0x40, +0x50, +0x60 acertou, +0x64 distância, +0x6C, +0x70 objeto), `a1` = nº de objetos, `a2` = lista de objetos (+0x80 matriz 4x4, +0xC0 raiz da árvore). Para cada objeto: leva o segmento ao espaço do objeto (`vmulax/vmadd`), chama `FUN_001bf590` na raiz, e percorre os triângulos coletados (teste de esfera do triângulo, plano, ponto de interseção com `vdiv`, três testes de aresta por produto vetorial). Guarda o acerto mais próximo. Chamada por `FUN_00189780` (2x), `FUN_0011cae0` e `FUN_002f73d8`. |
| `FUN_001bf590` | 0x1bf590-0x1bf7ac | Percorre a árvore de esferas (recursiva). Nó: +0x00 esfera (centro, raio), +0x10 nº de triângulos, +0x14 vetor de triângulos (registro de 0x50 bytes: esfera, plano, 3 vértices), +0x18 nº de filhos, +0x1C... ponteiros dos filhos. Se o segmento passa perto da esfera (teste por flags MAC, `cfc2 $vi17`), põe os triângulos da folha numa lista encadeada por "balde" de distância (até 256 baldes em `*(gp-0x4138)`, nós de 8 bytes no scratchpad a partir de `*(gp-0x4134)`, transbordando para 0x3A1E30) e desce nos filhos. Também chamada por `FUN_001bf7ac` (variante). |

A suspeita antiga ("rotinas de colisão") está confirmada.

## 2. Por que eram caras no código gerado

Medido no assembly do MSVC (mesmas flags do runner) e num banco de testes isolado (seção 5):

1. **Todo registrador do guest passa pela memória de `R5900Context`.** Cada instrução grava `ctx->pc`, lê os
   operandos de `ctx->r[]`/`ctx->vu0_vf[]` e grava o resultado de volta; as cadeias de operações do VU0 viram
   cadeias de store→load (latência de encaminhamento a cada passo). Os desvios ainda gravam `in_delay_slot` e
   `branch_pc`.
2. **Funções gigantes estouram o orçamento de inline do MSVC**: no `FUN_001bf940` original há 60 chamadas fora de
   linha a `Ps2ExtractEpi64` e 48 a `Ps2SetGprLow64` (os dois aparecem sozinhos no perfil: 1,46 % e 1,76 %). Cada
   `ld`/`sd`/`daddu` paga uma chamada.
3. **Recursão e retorno passam pelo escalonador.** O gerador transforma o `jal` recursivo de `FUN_001bf590` em
   `goto`, mas cada `jr $ra` interno sai da função com `ctx->pc` = endereço de retorno; a pilha do host desenrola até
   o `EeScheduler`, que cobra 8 ciclos (`checkpointDue`), processa eventos e entra de novo pelo `switch` do rótulo
   (0x1bf784, 0x1bfb3c). Ou seja, uma volta no escalonador por nó visitado. Isso faz parte da semântica atual
   (contagem de ciclos, pontos de interrupção) e **foi mantido** (seção 6).
4. Cada iteração de laço chama `eeCheckpointDue` (conta ciclos, timers, IOP): também mantido, pela mesma razão.

O que **não** é custo grande: a aritmética do VU0 já é SSE inline e o MAC já é preguiçoso
(`guest-vu0-macro-opt.md`, `guest-codegen-opt.md`).

## 3. A solução: cópias "localizadas" do próprio código gerado

Em vez de reescrever 1 400 linhas à mão, uma ferramenta genérica reescreve o C++ gerado:
`tools/localize_guest_functions.py` (raiz). Para cada função listada em `recomp/localize.txt`:

- registradores usados viram variáveis locais (`n_r16_lo/hi`, `n_vf4`, `n_f0`, `L_vu0_acc`...), carregados de `ctx`
  na entrada; leituras nunca voltam a `ctx`;
- **toda escrita de registrador vai na hora para `ctx` ("write-through")**; só `pc`, `branch_pc` e `in_delay_slot`
  (escritos a cada instrução e quase nunca lidos) ficam nos locais e são gravados em cada saída e antes de chamar o
  runtime. (A primeira versão, que devolvia tudo só nas saídas, ganhou só ~25 %: cada laço tem uma saída de
  checkpoint, então o MSVC mantinha todos os registradores vivos e derramava tudo na pilha.);
- memória, checkpoints e chamadas passam por um objeto `env`: `Ps2NativeLiveEnv` (runtime real: o caminho rápido de
  RDRAM é a mesma primeira condição das macros `READn/WRITEn`, escrito por extenso para ser inline; o resto chama a
  própria macro) ou `Ps2NativeShadowEnv` (verificação, seção 4);
- `dispatchGuestBranch` e `SignalException`: grava os locais write-back, chama o runtime, recarrega todos os locais.

As **expressões são as do gerador, sem mudança**, então o resultado é idêntico por construção: mesmos
registradores, memória, flags MAC, mesma sequência de `eeCheckpointDue`/`dispatchGuestBranch` (contagem de ciclos e
pontos de preempção iguais), mesmas saídas para o escalonador e mesmos rótulos de retomada. A ferramenta **para com
erro** se encontrar qualquer construção que não conhece (outro campo de `ctx`, chamada ao runtime nova, escrita em
`$zero`, escrita num registrador numa forma não prevista, alvo de chamada variável).

`ghost_overrides.cpp` troca na tabela de funções **todas** as entradas que apontam para a função gerada (a entrada
e os rótulos de retomada que o escalonador despacha) pela cópia. Os 27 fragmentos `entry_001bf6xx`/`entry_001bfxxx`
(blocos que o escalonador usa depois de uma preempção nas mesmas faixas) também viram cópias.

Por que não reescrever "de verdade" (sem as voltas no escalonador)? Para eliminar as voltas sem mudar a contagem de
ciclos seria preciso emular o escalonador por dentro (processar eventos antes de cobrar os 8 ciclos), o que exige
uma API nova no `EeScheduler` (ver se há evento pendente sem cobrar ciclos) e um desenrolar por exceção no fim de
`FUN_001bf940`. Fica como próximo passo possível (seção 8); a versão atual não muda nada que o escalonador veja.

## 4. Variáveis de ambiente

| Variável | Efeito |
|---|---|
| (nenhuma) | cópias ligadas (padrão) |
| `PS2X_GHOST_NATIVE=0` | desliga: roda o código gerado original |
| `PS2X_GHOST_NATIVE_VERIFY=1` | **o jogo roda o original**; antes de cada "segmento" (cada entrada do escalonador numa dessas funções), a cópia roda numa sombra (contexto copiado, RDRAM copy-on-write em páginas de 4 KiB, scratchpad privado, checkpoints sem efeito) e o resultado é comparado: registradores (GPR 128 bits, VF, ACC, Q, MAC, FPR, `fcr31`, `pc`, `branch_pc`), as páginas que a cópia escreveu e o scratchpad. Imprime a primeira diferença de cada segmento divergente (`[ghost_native] VERIFY DIVERGENCE ...`, até 10) e um resumo em 1, 1 000, 10 000 e a cada 100 000 segmentos |
| `PS2X_GHOST_NATIVE_VERIFY=full` | igual, mas compara **toda** a RDRAM (cópia de 32 MiB por segmento: lento) |
| `PS2X_GHOST_NATIVE_VERIFY_EVERY=N` | verifica 1 segmento em N (os outros só rodam o original) |

Segmentos em que o original saiu num checkpoint/dispatch devido (preempção) contam como "preempted (skipped)": a
sombra nunca preempta. Ponto cego do modo padrão: uma página que o original escreveu e a cópia nem tocou (o modo
`full` cobre). Escritas de outras threads na RDRAM durante o segmento apareceriam como divergência falsa no `full`.

Como a sombra não cobra ciclos nem toca o estado do jogo, uma corrida com `VERIFY=1` deve dar o **mesmo** hash do
fluxo GS que o original.

## 5. Validação feita (banco isolado, fora do jogo)

Banco no scratchpad da sessão (não versionado): compila os 29 fontes gerados originais e o `.inc` com as **mesmas
flags do runner** (`/O2 /Ob2 /fp:fast /arch:AVX2 /GS-`), um `PS2Runtime` de mentira (memória, scratchpad, checkpoints
sorteados, `dispatchGuestBranch` com a mesma lógica do real) e um laço que imita o escalonador. Cenas sintéticas:
árvores de esferas aleatórias, triângulos (alguns degenerados), 1-3 objetos com matriz, ponteiro do scratchpad
perto do fim (testa o transbordo para 0x3A1E30), e valores especiais (±0, subnormais, ±máximo).

| Teste | Resultado |
|---|---|
| Original x cópia, rodando até o fim, preempção sorteada em 0 %, 2 % e 20 % dos checkpoints (testa saídas, retomadas e os fragmentos) | **2 000/2 000 casos idênticos**: contexto inteiro (`memcmp` de `R5900Context`), 32 MiB de RDRAM, scratchpad, nº de checkpoints, ciclos cobrados e nº de dispatches |
| Ambiente-sombra (o do modo de verificação) x original, primeiro segmento | idêntico nos mesmos 2 000 casos |
| Com NaN/±Inf injetados nos dados, `/fp:fast` (como o runner) | 1 caso em 400 diverge (o fluxo segue outro caminho numa comparação com NaN): ver seção 7 |
| Com NaN/±Inf injetados, os dois lados compilados com `/fp:precise` | **1 500/1 500 idênticos**: a divergência acima é só a escolha do compilador para NaN sob `/fp:fast`, não um erro da tradução |
| Tempo por chamada de `FUN_001bf940` (cena de 3 objetos, ~390 triângulos, sem preempção) | original **11,1-11,6 µs**, cópia **5,7-6,1 µs** (**-48 %, 1,9x**) |

No jogo (a sessão principal roda; esta sessão não pode):

1. Oráculo do fluxo GS: `PS2X_GS_STREAM_HASH` com `pad_scripts/profile_scene3d.txt` deve continuar md5
   `f4e6cffd993a215d2508ecc295bf2de5` (8400 linhas), com as cópias ligadas (padrão).
2. `PS2X_GHOST_NATIVE_VERIFY=1` na rota `pad_scripts/gameplay_30fps.txt`: esperado `0 divergences` nas linhas de
   resumo. Se ficar lento demais, `PS2X_GHOST_NATIVE_VERIFY_EVERY=10`.
3. Log de início: `[ghost_native] FUN_001bf590_0x1bf590: N slots ...` e `native copies installed: 29 functions`.
4. Perfil `perf_run`/amostrador no modo de 60 quadros/s e `resolve_profile.py`: os símbolos passam a ser
   `ghost_native::FUN_001bf940_0x1bf940<Ps2NativeLiveEnv>` (dentro de `ghost_overrides.cpp.obj`).

## 6. Ganho estimado

Pelo banco, o tempo próprio das duas funções cai ~48 %. No perfil `prof60_ee` elas somam 24,7 % (mais parte de
`Ps2SetGprLow64`/`Ps2ExtractEpi64`, 3,2 %, que somem delas): ganho esperado de **~12 % das amostras da thread do jogo**.
Se essa thread for o gargalo, 47,5 imagens/s viram até ~54 (limite otimista: o custo das voltas no escalonador e dos
checkpoints continua igual). **[NÃO MEDIDO no jogo]**

## 7. Limitações conhecidas

- **NaN com `/fp:fast`.** O gerado e a cópia são compilados com `/fp:fast`; uma comparação com NaN não tem resposta
  fixa (o compilador escolhe a forma do `comiss`/`!(a < b)` por contexto, então o mesmo C++ em outro lugar pode
  responder diferente). Confirmado no banco: com `/fp:precise` nos dois lados a diferença some. O PS2 não tem NaN, e
  as operações do VU0/FPU geradas saturam nos caminhos lentos, então só apareceria se os dados do jogo tivessem esse
  padrão de bits e fossem comparados direto. O modo de verificação mostraria (e o próprio código gerado já não é
  determinístico entre builds nesse caso).
- Exceções de endereço (acesso inválido) levantadas dentro de `Load*/Store*` do runtime veriam `ctx->pc` da última
  saída no `EPC` (o original grava o `pc` a cada instrução). Só em erro fatal do guest.
- O caminho rápido de escrita das macros chama `ps2TraceGuestWrite`, hoje uma função vazia; a cópia não chama. Se esse
  gancho voltar a fazer algo, incluí-lo em `Ps2NativeLiveEnv` (comentário no cabeçalho).
- O contador de chamadas do perfilador de guest (`PS2X_GUEST_PROFILE`) e o histórico de despacho (`pushDispatchPc`)
  continuam iguais (mesmas chamadas ao runtime).
- O `.inc` é derivado do código gerado: **tem de ser refeito a cada recompilação** (`tools/recomp_cycle.ps1` agora
  faz isso; à mão: comando abaixo). O `.inc` guarda o sha256 do fonte de cada função e o log de início mostra os 12
  primeiros dígitos.

## 8. Observação lateral (não alterada, a confirmar)

Em `FUN_001bf590` (e no mesmo teste dentro de `FUN_001bf940`, 0x1bfbb4-0x1bfbd0), o primeiro teste da esfera faz
`vsub.xy $vf0` (0x1bf5f8), depois `vaddx.z` (0x1bf600) e lê o MAC com `cfc2 $vi17` + `andi 0xCC` (0x1bf60c). O código
gerado guarda o MAC da **última** instrução (o `vaddx.z`, só componente z), então `0xCC` (x/y) é sempre 0 e esse
primeiro teste ("aceita cedo") nunca dispara; só o segundo teste decide. O `vnop` entre as instruções sugere que o
código original conta com a latência do pipeline do VU0 (o `cfc2` veria as flags do `vsub`). Se o PCSX2 também usa
flags imediatas em modo macro, o comportamento é o mesmo do emulador; se não, pode ser uma diferença de colisão
(aceitar menos nós). Não mexi: a regra aqui é ficar bit a bit igual ao gerado.

## 9. Arquivos e comandos

- `tools/localize_guest_functions.py` (novo, genérico; log em `<jogo>/logs/localize_guest_functions.log`).
- `tools/recomp_cycle.ps1`: etapa "Copias localizadas" depois de sincronizar o C++ gerado.
- `ghost_pc/recomp/localize.txt` (novo): saída, namespace e as 29 funções.
- `ps2xRuntime/include/ps2_native_localized.h` (novo, genérico): macros de GPR em locais, MAC local,
  `Ps2NativeLiveEnv`, `Ps2NativeShadowEnv`, `Ps2LocalizedFunctionInfo`.
- `ps2xRuntime/include/ps2_native_localized_install.h` (novo, genérico, visão completa do `PS2Runtime`): instalação na
  tabela, modo de verificação e variáveis de ambiente.
- `ps2xRuntime/src/lib/ghost_overrides.cpp`: inclui o `.inc` se existir (`__has_include`) e chama a instalação.
- `ps2xRuntime/src/runner/ghost_native_collision.inc` (**gerado, não versionado**; ~3 900 linhas).

Os três arquivos do runtime ficam em `work/ps2recomp_game` (fora do git): levar para `patches/` com
`tools/sync_patches.ps1` (o `.inc` fica de fora: `src/runner` é excluído). Regenerar à mão (de `ghost_pc/`):

```
python -I ../tools/localize_guest_functions.py --runner work/ps2recomp_game/ps2xRuntime/src/runner --spec recomp/localize.txt
powershell -NoProfile -ExecutionPolicy Bypass -File ..\tools\build.ps1
```

Só `ghost_overrides.cpp` recompila (fora do PCH e dos lotes unity) e o executável é religado.

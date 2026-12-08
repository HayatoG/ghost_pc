# AGENTS.md — ghost_pc, recompilação do zero (branch `rea/do-zero`)

> **Estudo de caso / Case study:** projeto de estudo, desenvolvido no tempo disponível do autor. / Personal case study, developed in the author's available time.

Vale para todo agente neste repositório; `CLAUDE.md` aponta para cá. Padrão adaptado, com palavras próprias, de [akitaonrails/rea-research](https://github.com/akitaonrails/rea-research) (commit `46ac5dc`). Skill: `rea-game-recomp`.

**Antes de começar:** ler `docs/STATUS.md`, `docs/QUEUE.md`, o começo de `docs/PARKING.md` e `docs/binary-manifest.json`.

## Regras do dono (prevalecem sobre o padrão)
- Commits e PRs sem atribuição a IA. `git fetch` antes de trabalhar e de publicar. Push, tag ou release só quando o dono pedir.
- Job pesado (build, análise completa): conferir outras sessões e pedir a vez; "ociosa" não é "livre".
- Nunca usar o modelo Fable. Logs em `logs/`, texto com data e nível.
- Do trabalho da `main` só entra a identidade do dump: nenhum código, patch, ferramenta, símbolo ou nota.

## 0. Arquitetura (Gate 0, aprovado pelo dono em 08/12/2026)
**Tier 2: recompilação estática** (EE R5900 + VU0/VU1) com o PS2Recomp original, fixado em `docs/lifter.lock.json`, e runtime HLE. Trocar de tier ou de base exige o dono.

## 1. Direitos autorais e segurança
1. Nenhum byte do jogo no git: ISO, ELF, IRX, assets, C++ levantado (`generated/`).
2. O dump é lido onde está (`--source` ou `GHOST_ISO`) e conferido por SHA-256; build desconhecido é recusado mostrando o hash observado.
3. Fora deste repositório, só leitura.
4. Taint: nada de código GPL de emuladores (PCSX2 etc.) copiado para cá. Quem ler o fonte deles escreve uma especificação em prosa em `docs/specs/` e outra passada implementa.
   - **Exceção aceita pelo dono:** o PS2Recomp é GPL-3.0 e é ligado ao executável. O repositório é GPL-3.0 e o executável com código do jogo não é distribuído.
5. Commitar localmente a cada gate verde; publicar só a pedido.

## 2. Onde o agente trabalha
Infraestrutura em volta do binário: lifter e ABI, HLE do SO/IOP, GS e SPU2, extratores com teste de ida e volta (`pack(extract(x)) == x`), oráculos diferenciais. A lógica do jogo nunca é reescrita.

### Oito proibições
1. Resumir assembly em prosa e programar a partir do resumo.
2. Editar `generated/` à mão. Ganchos só por script idempotente que confere palavra de instrução e contagem exata e falha se divergir.
3. Citar endereço sobre constante inventada. Procedência é faixa `[início..fim]` conferida com oráculo.
4. Marcar rotina como 1:1 com ramos ou final faltando.
5. Confiar no pseudocódigo sem conferir sinal, flags, deslocamentos e ponto fixo no disassembly.
6. Delta, relógio ou RNG do host na simulação. O guest anda no tick original (PAL, 50 Hz).
7. Remendo por fase ou captura de tela no lugar da rotina geral.
8. Teste tautológico. Valor esperado vem de execução independente do binário ou do hardware.

### Leis do recomp
- Unidades levantadas com ponto flutuante estrito (`/fp:strict`) e sem premissa de aliasing estrito; denormal, NaN e ponto fixo do R5900/VU tratados explicitamente.
- Toda melhoria (widescreen, FPS, escala) atrás de chave A/B; desligada, o estado do guest é idêntico à referência.
- Um só agente integra; subagentes pesquisam ou propõem. Nunca afrouxar gate nem trocar hash para esconder divergência.

## 3. REA e ReVa
Microscópio e registro de evidência, não conversor em lote. Triagem primeiro (`inspect_*`), depois `open_binary`/ReVa, resumo antes de detalhe (`analyze_function`, `xrefs`, `read_bytes`, `trace_native_values`). Desconhecido vai para `record_unknown` ou `docs/STATUS.md`, nunca para stub silencioso. Falha de provedor: `rea doctor` e avisar o dono.

## 4. Disciplina de execução
1. `docs/QUEUE.md` é a única fonte de "o que fazer": trabalhar no primeiro item aberto; não reordenar; novos itens no fim.
2. Pista ou dúvida vira uma linha em `docs/PARKING.md`; só mexer se travar o gate atual.
3. Antes de investigar: "qual gate da fila isto destrava?".
4. 3 commits ou ~3 h sem commit sem o gate andar: registrar o desconhecido, deixar um teste que falha nomeando a lacuna, marcar "bloqueado" e passar ao próximo.
5. Commit é ponto de controle, não parada. Pergunta do dono vai para `docs/QUESTIONS.md` e o trabalho segue no próximo item possível.
6. `STATUS.md` com no máximo 120 linhas; registros longos em `docs/records/NNN-*.md`.

## 5. Marcos
Não declarar M(k+1) com M(k) vermelho. Não pedir QA manual do que um oráculo verifica.
- **M0** hashes fixados, `.gitignore`, lifter fixado, comando único, oráculo independente.
- **M1** 100% das funções levantadas; conformidade de instrução e FPU/VU com 0 divergências (fuzz com `0`, `-0`, extremos, NaN, denormais, deslocamentos de borda).
- **M2** lockstep `--verify N` de registradores e RAM em abertura, attract e entradas roteirizadas, 0 divergências não contadas.
- **M3** áudio e pixel em 1× contra referência.
- **M4** controles, saves, ciclo de vida. **M5** melhorias opcionais com A/B.

Receitas de oráculo: fuzzer por instrução; lockstep por bloco; dados autoverificáveis do disco; rasterizador de referência contra o backend.

## 6. Antes de cada commit de marco
`python -I tools/make.py check` verde na árvore atual, build sem avisos nos alvos alterados, gates diferenciais aplicáveis, e `STATUS.md` com números **medidos**. `SKIP` é "não verificado".

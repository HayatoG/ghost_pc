# QUEUE — fatia vertical, em ordem

Proposta do agente sob o `/goal` do dono (08/12/2026); o dono pode reordenar. Cada item fecha por um gate.

- [x] Q0. M0 sem oráculo: branch, manifesto, lifter fixado, `make.py check`. **Gate:** `setup` + `check` com 0 falhas contra a ISO.
- [x] Q1. Compilar as ferramentas do lifter original (analisador e recompilador, sem runtime). **Gate:** binários gerados, log guardado.
- [x] Q2. Inventário de funções do ELF, do zero. **Gate:** contagem e bytes de `.text` cobertos/não cobertos medidos.
- [x] Q3. `make.py gen`: levantar o ELF para `generated/`. **Gate:** 0 bytes não nulos de `.text` fora de um corpo de função; relatório de funções levantadas e instruções não suportadas; duas execuções idênticas.
- [x] Q4. Oráculo de instrução (inteiros MIPS III) contra referência independente. **Gate:** vetores com bordas, divergências contadas.
- [x] Q5. Oráculo para FPU, MMI e VU0 macro do R5900. **Gate:** vetores contra o PCSX2, divergências contadas (ver `STATUS.md`).
- [x] Q5b. Corrigir no lifter as MMI divergentes, primeiro as que o jogo usa, por alteração ancorada numa cópia (o `third_party` fica limpo), e relevantar. **Gate:** `test_ee_mmi.py` sem divergência nas usadas pelo jogo.
- [x] Q6. Compilar o código levantado e o runtime com `/fp:strict`. **Gate:** log sem `/fp:fast`, link concluído.
- [x] Q6b. Threads do guest em arredondamento para zero (FPU), por alteração ancorada no runtime, sem afetar o host onde não deve. **Gate:** `test_ee_fpu.py` com o modo do runtime sem divergência normal de 1 ULP.
- [x] Q7. Boot headless até o primeiro quadro, com todo alvo ausente e syscall sem HLE contados. **Gate:** relatório da execução. (Feito com janela, não headless.)
- [x] Q5c. O lifter gravava no `VF00` constante do VU0 (163 pontos no jogo), fora do que o Q5 testava. **Gate:** `test_ee_vu0.py` com 0 casos de `vf0` alterado.
- [ ] Q7b (parcial: faixa normal sem diferença; 57 casos especiais sem referência forte). Flags MAC/status do VU0: o jogo as lê (`CFC2`) e o lifter não as calcula. **Gate:** `test_ee_vu0.py` sem diferença de flags nas operações usadas.
- [x] Q8 (por função, decisão Q-B; `make.py verify`; lockstep entre threads fora do escopo). `--verify N` lockstep na abertura. **Gate:** 0 divergências não contadas.
- [x] Q9. Primeiro quadro 1× comparado com referência. **Gate:** métrica registrada (`make.py frame`; há diferenças, ver `STATUS.md`).
- [ ] Q10. Repetir Q7–Q9 expandindo: menu, título, primeira fase, depois áudio, controles e saves. (Em andamento: primeira missão alcançada por `NEW GAME`; faltam controle na missão, comparação com referência, áudio e saves.)
- [x] Q11. (Adiantado enquanto Q8 aguarda a Q-B.) Oráculo de desvios, saltos, delay slot e likely (fora do escopo do Q4). **Gate:** vetores contra o PCSX2, divergências contadas.

# QUESTIONS — decisões do dono

## Abertas
- **Q-B** (08/12/2026): contra o que fazer o lockstep do Q8?
  - **(1) Por função (recomendado):** gravar no port o estado de entrada de funções reais do jogo e reexecutar o código original no PCSX2 interpretador, comparando registradores e memória. Usa a infraestrutura pronta; não cobre funções com syscall ou hardware, nem a ordem entre threads.
  - **(2) Quadro a quadro contra o jogo no PCSX2:** compara a RAM em pontos de sincronismo via PINE. Cobre o jogo inteiro; o IOP e o tempo diferem do HLE, o PINE não pausa a execução e achar os pontos de sincronismo é pesquisa sem prazo conhecido.
  - **(3) Interpretador R5900 nosso dentro do port:** lockstep instrução a instrução e rápido; a referência deixa de ser independente (mesmo autor da semântica).

## Decididas
- **Q-A** (08/12/2026; o dono delegou a escolha): referência para 64 bits, FPU, MMI e VU é o PCSX2 em interpretador, usado como caixa-preta (sem ler o fonte). Um PS2 real continua sendo a referência mais forte, se um dia houver.

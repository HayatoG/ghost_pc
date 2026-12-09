# QUESTIONS — decisões do dono

- **Q-C** (09/12/2026): `VRNEXT` com destino `vf0`. O PCSX2 **não avança** o `R` nesse caso; o port avança. O jogo usa
  `cfc2 $vi20` seguido de `vrnext.x $vf0` (`0x10E194`, `0x10E198`), o que só tem efeito se o hardware avança. Sem
  hardware para medir, o port segue a leitura do código do jogo; o oráculo acusa a diferença (`vrget.b` em
  `test_ee_vu0.py`). Manter assim, ou seguir o PCSX2?

## Decididas
- **Q-A** (08/12/2026; o dono delegou a escolha): referência para 64 bits, FPU, MMI e VU é o PCSX2 em interpretador, usado como caixa-preta (sem ler o fonte). Um PS2 real continua sendo a referência mais forte, se um dia houver.
- **Q-B** (08/12/2026, escolha do dono): lockstep do Q8 **por função**: estado de entrada capturado no port, código original reexecutado no PCSX2. Descartadas: quadro a quadro contra o jogo no PCSX2 e interpretador próprio.

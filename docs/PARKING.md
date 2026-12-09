# PARKING — pistas fora da fila (uma linha: endereço/arquivo + motivo)

- `.DVP.overlay.*`: microprogramas de VU presentes no ELF; candidatos a recompilação AOT do VU1 (depois do Q8).
- Divisão por zero e `INT_MIN/-1`: o R5900 define o resultado, o MIPS padrão não; precisa da referência de Q-A.
- Ghidra relata erros dos loaders REL/RSO (extensão de outro console instalada); sem efeito no ELF.
- `unknownbrackets/ps2autotests` (`tests/cpu/ee_fpu`): saídas capturadas em PS2 real, citadas pelo lifter; referência mais forte para os especiais da FPU (conferir licença antes de usar).
- `Pad.cpp`: o runtime dá o controle 2 como conectado quando o jogo o abre; no PCSX2 padrão ele está desconectado.
- `Pad.cpp` `scePadInfoMode` caso 3 (`CUROFFS`) devolve 0 também em modo analógico; não medido, o jogo não consulta.
- `build_runtime.stage` recria `work/runtime-src` e força rebuild completo (~18 min); preservar arquivos iguais daria build incremental.
- Execução ficou em ~20 ticks/s de média no caminho do `NEW GAME` (50 Hz é o alvo); desempenho não investigado.

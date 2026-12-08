"""Q10: roteiro de botoes preso ao tick de vsync do guest (50 Hz), sem relogio do host.

Fonte (versionavel), uma linha por toque: `<tick> <duracao> <BOTAO>[+<BOTAO>]`; `#` comenta.
Compilado para o port (src/verify/ghost_pad.h): `<inicio> <fim exclusivo> <mascara>` em decimal.
"""
from __future__ import annotations

from pathlib import Path

# Bits do campo de botoes do libpad (ativo em nivel baixo no guest; aqui, 1 = apertado).
BUTTONS = {name: 1 << bit for bit, name in enumerate(
    ("SELECT", "L3", "R3", "START", "UP", "RIGHT", "DOWN", "LEFT",
     "L2", "R2", "L1", "R1", "TRIANGLE", "CIRCLE", "CROSS", "SQUARE"))}


def parse(text: str) -> list[tuple[int, int, int]]:
    """(inicio, fim, mascara) em ordem; toques sobrepostos sao recusados."""
    presses = []
    for number, line in enumerate(text.splitlines(), 1):
        fields = line.split("#")[0].split()
        if not fields:
            continue
        try:
            start, length, names = int(fields[0]), int(fields[1]), fields[2].split("+")
            mask = 0
            for name in names:
                mask |= BUTTONS[name]
        except (ValueError, KeyError, IndexError):
            raise ValueError(f"linha {number} invalida: {line!r}") from None
        if len(fields) != 3 or start < 0 or length <= 0:
            raise ValueError(f"linha {number} invalida: {line!r}")
        if presses and start < presses[-1][1]:
            raise ValueError(f"linha {number}: sobrepoe ou volta no tempo")
        presses.append((start, start + length, mask))
    return presses


def compile_script(source: Path, target: Path) -> Path:
    presses = parse(source.read_text(encoding="utf-8"))
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text("".join(f"{a} {b} {m}\n" for a, b, m in presses), encoding="ascii")
    return target

"""Liga ao runtime as funcoes do SDK que o analisador do proprio PS2Recomp reconhece por assinatura.

So' a fronteira com o IOP e os perifericos: ali o runtime precisa responder no lugar do hardware. Matematica,
libc, VU0, DMA, GS e MPEG continuam sendo o codigo levantado do jogo. Nomes reconhecidos em mais de um
endereco sao ambiguos e ficam de fora."""
from __future__ import annotations

import collections
import csv
import re
import tomllib

BOUNDARY = re.compile(r"^(i?sce(Sif|Cd|Pad|Mc|Sd|Fs)[A-Z0-9]\w*|sce(Open|Close|Lseek|Read|Write|Ioctl))$")


# Funcoes que o analisador nao reconhece, identificadas a' mao no binario fixado por sha256. Cada uma com a
# evidencia; sem ela nao entra.
MANUAL = [
    # involucro que chama o _sceSifLoadModule reconhecido (0x002D6A58) com fno=0 e um modres local: e' o
    # sceSifLoadModule(caminho, tamanho, argumentos) publico. Sem ele o jogo espera o LOADFILE da BIOS.
    "sceSifLoadModule@0x002D6C80",
]


def runtime_calls(call_list: str) -> set[str]:
    return set(re.findall(r"\bX\((\w+)\)", call_list))


def function_starts(functions_csv: str) -> set[int]:
    return {int(row["Start"], 16) for row in csv.DictReader(functions_csv.splitlines())}


def select(analyzer_toml: str, implemented: set[str], starts: set[int], taken: set[int]) -> list[str]:
    found = [entry.split("@") for entry in tomllib.loads(analyzer_toml)["general"]["stubs"] if "@" in entry]
    names = collections.Counter(name for name, _ in found)
    return [f"{name}@{address}" for name, address in found
            if BOUNDARY.match(name) and name in implemented and names[name] == 1
            and int(address, 16) in starts and int(address, 16) not in taken]


def manual(implemented: set[str], starts: set[int], taken: set[int]) -> list[str]:
    """As entradas de MANUAL, conferidas: o runtime tem o nome, o endereco inicia funcao e esta' livre."""
    for entry in MANUAL:
        name, address = entry.split("@")
        if name not in implemented or int(address, 16) not in starts or int(address, 16) in taken:
            raise ValueError(f"stub manual invalido para este inventario: {entry}")
    return list(MANUAL)


def merge(config: str, extra: list[str]) -> str:
    """Acrescenta entradas no inicio do unico array `stubs = [` do TOML exportado."""
    anchor = "\nstubs = [\n"
    if config.count(anchor) != 1:
        raise ValueError(f"esperava 1 array de stubs, achei {config.count(anchor)}")
    return config.replace(anchor, anchor + "".join(f'  "{entry}",\n' for entry in extra))


def taken_addresses(config: str) -> set[int]:
    return {int(entry.split("@")[1], 16) for entry in tomllib.loads(config)["general"]["stubs"] if "@" in entry}

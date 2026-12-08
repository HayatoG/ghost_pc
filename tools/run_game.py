"""Q7: extrai o disco do dump do usuario para work/disc e executa o port por tempo limitado, com log."""
from __future__ import annotations

import hashlib
import re
import subprocess
from pathlib import Path

import dump
import window_shot


def extract_disc(source: Path, manifest: dict, target: Path) -> int:
    """Extrai os arquivos do manifesto que faltam ou tem tamanho errado; confere o sha256 do que grava."""
    written = 0
    with source.open("rb") as iso:
        files = dump.index(iso)
        for entry in manifest["files"]:
            path = target / entry["name"]
            if path.is_file() and path.stat().st_size == entry["size"]:
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            digest = hashlib.sha256()
            partial = path.with_name(path.name + ".part")
            with partial.open("wb") as out:
                for block in dump.chunks(iso, *files[entry["name"]]):
                    digest.update(block)
                    out.write(block)
            if digest.hexdigest() != entry["sha256"]:
                partial.unlink()
                raise ValueError(f"{entry['name']}: sha256 diferente do manifesto")
            partial.replace(path)
            written += 1
    return written


def summarize(text: str) -> dict:
    """Contagens do log do runtime. O runtime so' detalha as primeiras falhas de alvo ausente."""
    return {
        "lines": text.count("\n"),
        "missing_function_lines": len(re.findall(r"(?i)missing[ -]?(function|target)", text)),
        "unknown_syscall_ids": sorted(set(re.findall(r"Unknown syscallId=(0x[0-9a-fA-F]+)", text))),
        "unimplemented_lines": len(re.findall(r"(?i)unimplemented|unhandled", text)),
        "error_lines": len(re.findall(r"(?im)^.*\berror\b.*$", text)),
    }


def stop(process: subprocess.Popen) -> bool:
    """Pede o fechamento da janela (o runtime entao descarrega o stdout em buffer); mata se nao atender.
    Devolve True se o processo saiu sozinho."""
    subprocess.run(["taskkill", "/PID", str(process.pid)], capture_output=True)
    try:
        process.wait(timeout=10)
        return True
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
        return False


def launch(exe: Path, disc: Path, serial: str, seconds: float, log_path: Path) -> dict:
    with log_path.open("wb") as stream:
        process = subprocess.Popen([str(exe), str(disc / serial)], cwd=disc,
                                   stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT)
        try:
            state = {"exit_code": process.wait(timeout=seconds), "running_at_deadline": False}
        except subprocess.TimeoutExpired:
            window_shot.hide_debug_panel(process.pid)
            shot = window_shot.capture(process.pid, log_path.with_suffix(".png"))
            closed = stop(process)
            state = {"exit_code": process.returncode, "running_at_deadline": True, "closed_cleanly": closed,
                     "frame": shot}
    return {**state, **summarize(log_path.read_text(encoding="utf-8", errors="replace"))}


def run(root: Path, source: Path, manifest: dict, seconds: float, log_path: Path) -> dict:
    exe = root / "build/runtime/ps2xRuntime/ps2EntryRunner.exe"
    if not exe.is_file():
        raise RuntimeError("executavel ausente: rode `make.py build`")
    disc = root / "work/disc"
    extracted = extract_disc(source, manifest, disc)
    report = launch(exe, disc, manifest["serial"], seconds, log_path)
    return {"extracted_files": extracted, "seconds": seconds, **report}

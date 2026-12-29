"""Atomic reader/writer for NTBridge handoff.ini and last_run.ini."""

from __future__ import annotations

import os
import secrets
import time
from pathlib import Path

from .models import HandoffPayload, RunResult


def _sanitize(value: str) -> str:
    return value.replace("\r", " ").replace("\n", " ").strip()


def _parse_kv_file(path: Path) -> dict[str, str]:
    data: dict[str, str] = {}
    text = path.read_text(encoding="utf-8-sig")
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or line.startswith(";") or line.startswith("["):
            continue
        if "=" not in line:
            continue
        k, v = line.split("=", 1)
        data[k.strip().lower()] = v.strip()
    return data


def format_handoff(payload: HandoffPayload) -> str:
    now = int(time.time())
    created = payload.created_at or now
    expires = payload.expires_at if payload.expires_at > 0 else created + 300
    nonce = payload.nonce or secrets.token_hex(8)
    lines = [
        "[handoff]",
        f"version={payload.version}",
        f"id={_sanitize(payload.id)}",
        f"name={_sanitize(payload.name)}",
        f"launcher={_sanitize(payload.launcher)}",
        f"target={_sanitize(payload.target)}",
        f"args={_sanitize(payload.args)}",
        f"workdir={_sanitize(payload.workdir)}",
        f"watch_process={_sanitize(payload.watch_process)}",
        f"launch_timeout_sec={int(payload.launch_timeout_sec)}",
        f"countdown_sec={int(payload.countdown_sec)}",
        f"return_to_linux={1 if payload.return_to_linux else 0}",
        f"created_at={int(created)}",
        f"expires_at={int(expires)}",
        f"nonce={_sanitize(nonce)}",
    ]
    return "\n".join(lines) + "\n"


def write_handoff(handoff_dir: Path, payload: HandoffPayload) -> Path:
    handoff_dir.mkdir(parents=True, exist_ok=True)
    target = handoff_dir / "handoff.ini"
    tmp = handoff_dir / "handoff.ini.tmp"
    content = format_handoff(payload)

    with open(tmp, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(content)
        fh.flush()
        os.fsync(fh.fileno())
    os.replace(tmp, target)
    return target


def read_handoff(handoff_dir_or_file: Path) -> HandoffPayload | None:
    path = handoff_dir_or_file / "handoff.ini" if handoff_dir_or_file.is_dir() else handoff_dir_or_file
    if not path.is_file():
        return None
    kv = _parse_kv_file(path)
    if not kv.get("id") or not kv.get("launcher"):
        return None
    return HandoffPayload(
        version=int(kv.get("version", "1") or "1"),
        id=kv.get("id", ""),
        name=kv.get("name", kv.get("id", "")),
        launcher=kv.get("launcher", ""),
        target=kv.get("target", ""),
        args=kv.get("args", ""),
        workdir=kv.get("workdir", ""),
        watch_process=kv.get("watch_process", ""),
        launch_timeout_sec=int(kv.get("launch_timeout_sec", "120") or "120"),
        countdown_sec=int(kv.get("countdown_sec", "5") or "5"),
        return_to_linux=kv.get("return_to_linux", "1") not in ("0", "false", "no", "off"),
        created_at=int(kv.get("created_at", "0") or "0"),
        expires_at=int(kv.get("expires_at", "0") or "0"),
        nonce=kv.get("nonce", ""),
    )


def read_last_run(handoff_dir: Path) -> RunResult | None:
    path = handoff_dir / "last_run.ini"
    if not path.is_file():
        return None
    kv = _parse_kv_file(path)
    return RunResult(
        status=kv.get("status", "unknown"),
        id=kv.get("id", ""),
        name=kv.get("name", ""),
        duration_sec=int(kv.get("duration_sec", "0") or "0"),
        exit_code=int(kv.get("exit_code", "0") or "0"),
        finished_at=int(kv.get("finished_at", "0") or "0"),
        message=kv.get("message", ""),
    )


def clear_handoff(handoff_dir: Path) -> bool:
    removed = False
    for name in ("handoff.ini", "handoff.ini.tmp"):
        p = handoff_dir / name
        if p.exists():
            p.unlink()
            removed = True
    return removed

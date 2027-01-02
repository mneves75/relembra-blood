#!/usr/bin/env python3
"""Runs the released binary on throwaway synthetic stores and writes what the page replays.

    python3 -I site/tools/record.py /path/to/relembra-darwin-arm64 site/data

search.json   scores of real searches; the page's ranking is tested against them
handoff.json  a long random walk over the handoff commands; the page's slot is tested against it
erasure.json  every page of a real SQLite file before and after retract and redact
engines.json  one session on SQLite and the same one on PostgreSQL (needs pg_config)

IDs, revisions, times and the host name are replaced before anything is written.
"""
import hashlib
import json
from pathlib import Path
import random
import re
import sqlite3
import subprocess
import sys
import tempfile
from urllib.parse import quote

BINARY = Path(sys.argv[1]).resolve()
OUT = Path(sys.argv[2]).resolve()
PUBLISHED = "c242e7b08a383e92339efd40210e64a2ef6cc0b5bf69e5c1f0a943eade28e247"

MEMORIES = {
    "pt": [
        "Os testes precisam de TZ=UTC para passar",
        "Configurações de produção ficam em config/prod.toml",
        "Deploy de sexta precisa de duas aprovações",
        "A API de pagamentos aceita 40 pedidos por segundo",
        "Café da manhã da equipe: quinta, às nove",
        "Migrações rodam antes do deploy, nunca depois",
        "O cache de produção expira em dez minutos",
    ],
    "en": [
        "Tests need TZ=UTC to pass",
        "Production settings live in config/prod.toml",
        "Friday deploys need two approvals",
        "The payments API accepts 40 requests per second",
        "Team breakfast at the café: Thursday, nine sharp",
        "Migrations run before the deploy, never after",
        "The production cache expires in ten minutes",
    ],
}
QUERIES = {
    "pt": ["configuracao producao", "deploys", "migração", "CAFÉ", "cafe", "aprovação de sexta", "de", "producao cache deploy",
           "tz utc", "pedidos segundo segundo", "xyz", "config prod toml", "testes", "em", "nove quinta", "para passar a api"],
    "en": ["migration", "deploying", "cafe", "production settings", "the", "approval friday", "requests per second",
           "tz utc", "xyz", "caches expire", "need", "prod.toml", "to pass the tests", "nine thursday"],
}


class Store:
    """One private store and the environment a trusted launcher would give it."""

    def __init__(self, root, name, **extra):
        self.home = root / name
        self.env = {"PATH": "/usr/bin:/bin", "HOME": str(root), "RELEMBRA_HOME": str(self.home), "RELEMBRA_SCOPE": "demo", **extra}
        self.root = root

    def __call__(self, *args, stdin=None):
        p = subprocess.run([str(BINARY), *args, "--json"], cwd=self.root, env=self.env, input=stdin, text=True, capture_output=True, timeout=20)
        reply = json.loads(p.stdout)
        assert (p.returncode == 0) == reply["ok"], (args, p)
        return reply


def write(name, value, **options):
    text = json.dumps(value, ensure_ascii=False, **options)
    for private in (".local", str(Path.home()), Path.home().name, "/tmp/", str(BINARY.parent)):
        assert private not in text, (name, private)
    (OUT / name).write_text(text + "\n")
    print(f"{name}: {len(text)} bytes")


def search(root):
    out = {}
    for lang, memories in MEMORIES.items():
        s = Store(root, f"search-{lang}")
        s("init")
        ids = [s("note", text)["data"]["memory"]["id"] for text in memories]
        runs = []
        for q in QUERIES[lang]:
            hits = s("find", q, "--limit", "20")["data"]["results"]
            runs.append({"query": q, "hits": [{"memory": ids.index(h["memory"]["id"]), "score": h["score"]} for h in hits]})
        out[lang] = {"memories": memories, "searches": runs}
    write("search.json", out, indent=1)


def handoff(root):
    """Random commands from two bots, each with a revision that is current, stale or missing."""
    rng = random.Random(75)
    s = Store(root, "handoff", RELEMBRA_HANDOFF_KEY="bot_7a")
    s("init")
    known, steps = [], []

    def number(revision):
        if revision not in known:
            known.append(revision)
        return known.index(revision) + 1

    for step in range(160):
        op = rng.choice(["save", "save", "resume", "take", "take", "done"])
        bot = rng.choice(["a", "b"])
        rev = rng.choice([0] + [len(known)] * 5 + [max(1, len(known) - 1)] * 2) if known else 0
        if op in ("take", "done") and rev == 0:
            continue
        args = ["handoff", op]
        text = f"checkpoint {step}"
        if op == "save":
            args.append(text)
        if op in ("save", "take"):
            args += ["--agent", f"bot-{bot}"]
        if rev and op != "resume":
            args += ["--rev", known[rev - 1]]
        reply = s(*args)
        row = {"op": op, "bot": bot, "rev": 0 if op == "resume" else rev, "text": text if op == "save" else ""}
        if reply["ok"]:
            d = reply["data"]
            h = d.get("handoff", d)
            row |= {"ok": True, "state": h["state"], "newRev": number(h["revision"]) if "revision" in h else 0,
                    "agent": h.get("agent", "").replace("bot-", ""), "saved": h.get("text", "")}
        else:
            row |= {"ok": False, "code": reply["error"]["code"]}
        steps.append(row)
    write("handoff.json", {"steps": steps}, separators=(",", ":"))


SECRET = "Cliente Exemplo mora na Rua Inventada, 100"


def raster(path, needles):
    """Two bits per four bytes: 0 empty, 1 sparse, 2 dense, 3 part of the erased text."""
    data = path.read_bytes()
    marked = bytearray(len(data))
    found = 0
    lower = data.lower()
    for needle in needles:
        at = lower.find(needle)
        while at >= 0:
            found += needle == needles[0]
            marked[at:at + len(needle)] = b"\1" * len(needle)
            at = lower.find(needle, at + 1)
    cells = []
    for i in range(0, len(data), 4):
        used = sum(b != 0 for b in data[i:i + 4])
        cells.append(3 if any(marked[i:i + 4]) else 0 if used == 0 else 1 if used < 3 else 2)
    # Runs: a letter for the value, then its length in base 36 when longer than one.
    digits = "0123456789abcdefghijklmnopqrstuvwxyz"
    runs, i = [], 0
    while i < len(cells):
        j = i
        while j < len(cells) and cells[j] == cells[i]:
            j += 1
        n, text = j - i, ""
        while n > 1 or (text and n):
            text = digits[n % 36] + text
            n //= 36
        runs.append("WXYZ"[cells[i]] + text)
        i = j
    return {"pages": len(data) // 4096, "copies": found, "marked": sum(marked), "cells": "".join(runs)}


def erasure(root):
    s = Store(root, "erasure")
    s("init")
    for text in MEMORIES["pt"][:4]:
        s("note", text)
    db = s.home / "relembra.db"
    words = ["cliente", "exemplo", "exempl", "mora", "inventada", "inventad", "rua"]
    needles = [SECRET.lower().encode()] + [w.encode() for w in words]

    def settle():
        """Folds the write-ahead log into the file, as the next idle checkpoint would."""
        c = sqlite3.connect(db)
        c.execute("PRAGMA wal_checkpoint(TRUNCATE)")
        c.close()

    states = []
    memory = s("note", SECRET)["data"]["memory"]["id"]
    for name, action in [("note", None), ("retract", "retract"), ("redact", "redact")]:
        if action:
            s(action, memory)
        side = sum(p.read_bytes().lower().count(needles[0]) for p in s.home.iterdir() if p.is_file() and p.name.startswith("relembra.db-")) if action == "redact" else 0
        settle()
        zoom = s("zoom", memory)["data"]["memory"]
        states.append({
            "name": name, "hits": len(s("find", "cliente inventada")["data"]["results"]), "status": zoom["status"],
            "text": zoom.get("revision", {}).get("text", ""), "sideCopies": side, "integrity": s("check")["data"].get("integrity", "ok"),
            **raster(db, needles),
        })
    assert states[0]["copies"] > 0 and states[2]["copies"] == 0 and states[2]["marked"] == 0, [(x["copies"], x["marked"]) for x in states]
    write("erasure.json", {"text": SECRET, "pageSize": 4096, "states": states}, separators=(",", ":"))


SESSION = [
    ("init",),
    ("note", "Café em Recife: reunião às quintas"),
    ("note", "Deploys precisam de TZ=UTC"),
    ("find", "cafe reuniao"),
    ("zoom", "@1"),
    ("retract", "@2"),
    ("recall",),
    ("redact", "@1"),
    ("find", "cafe"),
    ("check",),
]


def tidy(value, ids):
    """The reply without what differs between any two runs."""
    text = json.dumps(value, ensure_ascii=False)
    for i, one in enumerate(ids):
        text = text.replace(one, f"@{i + 1}")
    text = re.sub(r'"(notedAt|at|revisedAt|exportedAt)": \d{13}', r'"\1": 0', text)
    text = re.sub(r'"host": "[^"]*"', '"host": "host"', text)
    text = re.sub(r'"opId": "[^"]*"', '"opId": "op"', text)
    reply = json.loads(text)
    reply.pop("hooks", None)  # names the binary's own path
    return reply


def session(s):
    ids, rows = [], []
    for args in SESSION:
        reply = s(*[ids[int(a[1:]) - 1] if a.startswith("@") else a for a in args])
        assert reply["ok"], (args, reply)
        if args[0] == "note":
            ids.append(reply["data"]["memory"]["id"])
        rows.append({"command": "relembra " + " ".join(f'"{a}"' if " " in a else a for a in args), "reply": tidy(reply["data"], ids)})
    return rows


def engines(root):
    lite = session(Store(root, "lite"))
    pg_bin = subprocess.check_output(["pg_config", "--bindir"], text=True).strip()
    env = {"PATH": f"{pg_bin}:/bin:/usr/bin", "HOME": str(root), "LC_ALL": "C"}
    cluster = root / "pg"

    def pg(*args):
        return subprocess.run([str(a) for a in args], env=env, cwd=root, check=True, text=True, timeout=40, stdout=subprocess.PIPE).stdout.strip()

    pg("initdb", "-D", cluster, "--no-locale", "-E", "UTF8", "-A", "trust", "-U", "rbadmin", "--no-sync")
    with (cluster / "postgresql.conf").open("a") as f:
        f.write(f"\nlisten_addresses = ''\nunix_socket_directories = '{root}'\n")
    pg("pg_ctl", "-D", cluster, "-l", root / "pg.log", "-w", "start")
    try:
        pg("psql", "-XAt", "-v", "ON_ERROR_STOP=1", "-h", root, "-U", "rbadmin", "-d", "postgres", "-c",
           "CREATE ROLE rbtest LOGIN; GRANT CREATE ON DATABASE postgres TO rbtest")
        version = pg("psql", "-XAt", "-h", root, "-U", "rbtest", "-d", "postgres", "-c", "SHOW server_version")
        post = session(Store(root, "post", RELEMBRA_BACKEND="postgres",
                             RELEMBRA_POSTGRES_URL="postgresql://rbtest@/postgres?host=" + quote(str(root), safe="")))
    finally:
        pg("pg_ctl", "-D", cluster, "-m", "immediate", "-w", "stop")
    rows = []
    for a, b in zip(lite, post):
        same = a["reply"] == b["reply"]
        differs = sorted(k for k in set(a["reply"]) | set(b["reply"]) if a["reply"].get(k) != b["reply"].get(k))
        rows.append({"command": a["command"], "same": same, "differs": differs, "sqlite": a["reply"], "postgres": b["reply"]})
    text = json.dumps(rows, ensure_ascii=False).replace(str(root), "/demo")
    write("engines.json", {"postgresVersion": version.split()[0], "steps": json.loads(text)}, indent=1)


if __name__ == "__main__":
    if hashlib.sha256(BINARY.read_bytes()).hexdigest() != PUBLISHED:
        raise SystemExit("expected the v0.6.0 macOS arm64 binary")
    OUT.mkdir(parents=True, exist_ok=True)
    # A short path: PostgreSQL limits the length of a socket's name.
    with tempfile.TemporaryDirectory(prefix="rbsite-", dir="/tmp") as folder:
        for job in (search, handoff, erasure, engines):
            job(Path(folder).resolve())

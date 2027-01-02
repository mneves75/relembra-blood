#!/usr/bin/env python3
"""Test the built Blood binary against a fresh PostgreSQL cluster. Never use an existing DSN."""
import concurrent.futures
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from urllib.parse import quote

BINARY = Path(os.environ.get("RELEMBRA_BINARY", Path(__file__).resolve().parents[1] / "bin/relembra")).resolve()
PG_BIN = Path(subprocess.check_output(["pg_config", "--bindir"], text=True).strip())


def exercise(root):
    cluster = root / "data"
    # Socket only, inside a private directory. No host passwords, service files or inherited PG settings.
    pg_env = {"PATH": f"{PG_BIN}:/bin:/usr/bin", "HOME": str(root), "LC_ALL": "C"}
    def pg(*args):
        return subprocess.run(args, env=pg_env, cwd=root, check=True, text=True, timeout=40,
                              stdout=subprocess.PIPE).stdout.strip()

    def sql(statement, user="rbtest"):
        return pg("psql", "-XAt", "-v", "ON_ERROR_STOP=1", "-h", root, "-U", user, "-d", "postgres", "-c", statement)

    pg("initdb", "-D", cluster, "--no-locale", "-E", "UTF8", "-A", "trust", "-U", "rbadmin", "--no-sync")
    with (cluster / "postgresql.conf").open("a") as config:
        config.write("\nlisten_addresses = ''\nunix_socket_directories = '" + str(root).replace("'", "''") + "'\n")
    pg("pg_ctl", "-D", cluster, "-l", root / "server.log", "-w", "start")
    try:
        sql("CREATE ROLE rbtest LOGIN; GRANT CREATE ON DATABASE postgres TO rbtest", "rbadmin")
        store = root / "store"
        # No node, bun, psql or helper executable on the CLI's PATH.
        env = {"PATH": str(root / "empty"), "HOME": str(root), "RELEMBRA_HOME": str(store),
               "RELEMBRA_SCOPE": "demo", "RELEMBRA_BACKEND": "postgres",
               "RELEMBRA_POSTGRES_URL": "postgresql://rbtest@/postgres?host=" + quote(str(root), safe="")}
        def run(*args, settings=None, stdin=None):
            return subprocess.run([BINARY, *args], cwd=root, env={**env, **(settings or {})}, input=stdin,
                                  text=True, capture_output=True, timeout=20)

        def cli(*args, settings=None, error=None):
            proc = run(*args, "--json", settings=settings)
            assert "postgresql://" not in proc.stdout + proc.stderr
            reply = json.loads(proc.stdout)
            assert (proc.returncode == 0) == reply["ok"] == (error is None), (args, reply, proc.stderr)
            if error:
                assert reply["error"]["code"] == error, (args, reply)
            return reply.get("data")

        def mcp(*calls, settings=None):
            meta = {"io.modelcontextprotocol/protocolVersion": "2026-07-28",
                    "io.modelcontextprotocol/clientCapabilities": {}}
            frames = "".join(json.dumps({"jsonrpc": "2.0", "id": i, "method": "tools/call",
                                        "params": {"name": name, "arguments": args, "_meta": meta}}) + "\n"
                             for i, (name, args) in enumerate(calls))
            process = run("mcp", settings=settings, stdin=frames)
            assert process.returncode == 0, process.stderr
            replies = [json.loads(line) for line in process.stdout.splitlines()]
            assert len(replies) == len(calls) and "postgresql://" not in process.stdout + process.stderr
            return replies

        def schema(name):
            return {"RELEMBRA_POSTGRES_SCHEMA": name}

        # A URL alone must never enable the network backend.
        default_env = {k: v for k, v in env.items() if k != "RELEMBRA_BACKEND"}
        default_env["RELEMBRA_HOME"] = str(root / "default")
        # Check the loader as well as the destination. An eager libpq link would
        # break the default CLI on a machine without the PostgreSQL client.
        trace = {"DYLD_PRINT_LIBRARIES": "1"} if sys.platform == "darwin" else {"LD_DEBUG": "libs"}
        local_init = subprocess.run([BINARY, "init", "--json"], cwd=root, env={**default_env, **trace},
                                    text=True, check=True, capture_output=True, timeout=20)
        assert json.loads(local_init.stdout)["data"]["store"] == str(root / "default/relembra.db")
        assert "libpq." not in local_init.stderr
        assert "libpq." in run("doctor", "--json", settings=trace).stderr
        assert sql("SELECT count(*) FROM pg_namespace WHERE nspname='relembra'") == "0"

        cli("init", settings={"RELEMBRA_BACKEND": "pg_typo"}, error="invalid-argument")
        cli("init", settings={"RELEMBRA_POSTGRES_URL": ""}, error="invalid-argument")
        for name in ["", "pg_temp", "x.y", '"quoted"', "test-" + "s"*64]:
            cli("init", settings=schema(name), error="invalid-argument")
        bad_url = {"RELEMBRA_POSTGRES_URL": "postgresql:///dummy_canary?host=%2Fmissing-socket"}
        for action in ["init", "check", "doctor", "note"]:
            bad = run(action, *(["example"] if action == "note" else []), "--json", settings=bad_url)
            assert bad.returncode and json.loads(bad.stdout)["error"]["code"] == "postgres-connect"
            assert "dummy_canary" not in bad.stdout + bad.stderr
        assert run("mcp", settings=bad_url).returncode != 0
        assert not store.exists()
        assert cli("doctor")["store"]["exists"] is False
        cli("note", "not initialized", error="no-store")
        first_init = cli("init")
        assert first_init["store"] == "postgres" and first_init["created"]
        assert sql("SELECT max(version) FROM relembra.schema_version") == "4"
        assert cli("init")["created"] is False
        assert cli("doctor")["store"]["schemaVersion"] == 4
        assert cli("init", settings=schema("broken_ops"))["created"]
        cli("note", "Original", "--op-id", "op", settings=schema("broken_ops"))
        sql("UPDATE broken_ops.ops SET memory_id='unavailable' WHERE op_id='op'")
        cli("note", "Original", "--op-id", "op", settings=schema("broken_ops"), error="integrity")
        assert sql("SELECT count(*) FROM broken_ops.events") == "1"
        print("PASS explicit selection, no fallback, sanitized errors, schema 4")
        first = cli("note", "Café em Recife", "--op-id", "native-01")
        mid = first["memory"]["id"]
        assert sql("SELECT id FROM relembra.memories") == mid
        assert cli("note", "Café em Recife", "--op-id", "native-01")["memory"]["id"] == mid
        cli("note", "Other text", "--op-id", "native-01", error="op-conflict")
        assert cli("find", "cafe")["results"][0]["memory"]["id"] == mid
        assert cli("check")["schemaVersion"] == 4
        assert cli("zoom", mid)["memory"]["id"] == mid
        assert mid in json.dumps(cli("wake")) and mid in json.dumps(cli("brief", "cafe"))
        assert cli("recall")["memories"][0]["id"] == mid
        assert cli("pending")["memories"][0]["id"] == mid
        other = {"RELEMBRA_SCOPE": "other"}
        cli("zoom", mid, settings=other, error="not-found")
        assert not cli("find", "Recife", settings=other)["results"]
        assert mid in json.dumps(cli("find", "Recife", settings={**other, "RELEMBRA_GLOBAL_SCOPE": "demo"}))
        assert cli("init", settings=schema("select"))["created"]
        assert not cli("recall", settings=schema("select"))["memories"]
        assert not store.exists()
        print("PASS native CLI operations, replay, scopes, schema isolation, no local store")

        postings = schema("posting_batch")
        cli("init", settings=postings)
        cli("note", "Cafés café cafés the", settings=postings)
        rows = sql("SELECT form,term,count_all,count_kept FROM posting_batch.term_postings ORDER BY form,term")
        assert rows.splitlines() == ["0|cafe|1|1", "0|cafes|2|2", "0|the|1|0", "1|cafe|3|3", "1|the|1|0"]
        sql("ALTER TABLE posting_batch.term_postings ADD CONSTRAINT reject_stems CHECK (form=0) NOT VALID")
        cli("note", "rejected stem", settings=postings, error="store")
        assert sql("SELECT count(*) FROM posting_batch.events") == "1"
        assert sql("SELECT form,term,count_all,count_kept FROM posting_batch.term_postings ORDER BY form,term") == rows
        assert cli("check", settings=postings)["schemaVersion"] == 4
        print("PASS exact and stem counts, stop words and rollback on a rejected posting")

        call = ("note", {"text": "Caderno azul", "idempotencyKey": "id-02"})
        one, two, search, refused = mcp(call, call, ("find", {"query": "azul"}), ("note", {"text": "no", "scope": "other"}))
        mcp_id = one["result"]["structuredContent"]["memoryId"]
        assert two["result"]["structuredContent"]["memoryId"] == mcp_id
        assert mcp_id in json.dumps(search) and "error" in refused
        assert cli("zoom", mcp_id)["memory"]["revision"]["text"] == "Caderno azul"
        assert mid in json.dumps(mcp(("find", {"query": "Recife"})))
        assert int(sql("SELECT count(*) FROM relembra.exposures")) >= 2
        cfg = cli("mcp-config", "--env-vars", settings=schema("select"))
        supplied = cfg["config"]["mcpServers"]["relembra"]["env"]
        assert supplied["RELEMBRA_BACKEND"] == "postgres" and supplied["RELEMBRA_POSTGRES_SCHEMA"] == "select"
        assert "RELEMBRA_POSTGRES_URL" not in supplied
        hook = first_init["hooks"]["claudeCode"]["hooks"]["SessionStart"][0]["hooks"][0]["command"]
        hook_out = subprocess.check_output(["/bin/sh", "-c", hook], cwd=root, env=env, text=True)
        assert "Caderno azul" in hook_out
        print("PASS native MCP writes and reads, exposure records, generated host configuration")

        # Persistent MCP session must see external CLI writes/redactions immediately and recover from refusals.
        proc = subprocess.Popen([BINARY, "mcp"], cwd=root, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
        try:
            def live_mcp(req_id, name, args):
                meta = {"io.modelcontextprotocol/protocolVersion": "2026-07-28",
                        "io.modelcontextprotocol/clientCapabilities": {}}
                frame = json.dumps({"jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                                    "params": {"name": name, "arguments": args, "_meta": meta}})
                proc.stdin.write(frame + "\n")
                proc.stdin.flush()
                return json.loads(proc.stdout.readline())

            assert "Caderno azul" in json.dumps(live_mcp(1, "find", {"query": "azul"}))
            ref = live_mcp(2, "note", {"text": "blocked", "trust": "owner"})
            assert "error" in ref or ref.get("result", {}).get("isError")
            ext = cli("note", "Lanterna verde pg_live_99")
            ext_id = ext["memory"]["id"]
            seen_ext = live_mcp(3, "find", {"query": "pg_live_99"})
            assert ext_id in json.dumps(seen_ext), seen_ext
            # Repeat find on the already-exposed memory stays healthy and sees subsequent redaction.
            assert ext_id in json.dumps(live_mcp(4, "find", {"query": "pg_live_99"}))
            cli("redact", ext_id)
            after_red = live_mcp(5, "find", {"query": "pg_live_99"})
            assert not after_red["result"].get("isError"), after_red
            after_text = after_red["result"]["content"][0]["text"]
            assert after_text.startswith("<find>") and ext_id not in after_text and "Lanterna" not in after_text
            after_ok = live_mcp(6, "note", {"text": "Ainda ativo pg_after_red"})
            assert after_ok["result"]["structuredContent"]["memoryId"]
        finally:
            proc.stdin.close()
            assert proc.wait(timeout=10) == 0, proc.stderr.read()
        print("PASS persistent MCP sees external PostgreSQL writes/redactions and recovers from refusals")

        quote_text = "D'água ?1 $2 frescor"
        qid = cli("note", quote_text)["memory"]["id"]
        assert cli("zoom", qid)["memory"]["revision"]["text"] == quote_text
        sid = cli("summarize", "Diário da viagem", "--of", mid + "@1")["memory"]["id"]
        assert mid not in json.dumps(cli("pending"))
        cli("note", quote_text)
        assert cli("audit")["overlapLeads"]
        replacement = cli("supersede", qid, "Vento novo")["memory"]["id"]
        assert cli("zoom", qid)["memory"]["status"] == "superseded"
        cli("retract", replacement)
        assert not cli("find", "Vento")["results"]
        page = cli("export", "--limit", "2")
        assert page["hasMore"] and len(page["events"]) == 2
        assert cli("export", "--after", page["nextCursor"], "--limit", "2")["events"][0]["seq"] > page["events"][-1]["seq"]
        assert sid in json.dumps(cli("redact", mid))
        assert "Recife" not in json.dumps(cli("export"), ensure_ascii=False)
        assert int(sql("SELECT count(*) FROM relembra.erasure_pending")) > 0
        assert cli("check")["erasurePending"]["work"] > 0
        assert not store.exists()
        print("PASS summaries, audit, supersede, retract, redaction, pending erasure and export paging")

        # The PostgreSQL path uses JSONB source expansion and locale-independent ID ordering.
        bound = schema("brief_bound")
        cli("init", settings=bound)
        src = cli("note", "orion " + "x"*220, settings=bound)["memory"]["id"]
        summary = cli("summarize", "aggregate", "--of", src + "@1", settings=bound)["memory"]["id"]
        for _ in range(2):
            cli("note", "orion", settings=bound)
        sql(f"UPDATE brief_bound.memories SET revised_at=9000000000000000 WHERE id='{summary}'")
        cli("brief", "orion", "--budget", "145", settings=bound, error="internal")
        # PostgreSQL converts bigint without SQLite's range exception. Only the
        # query that needs this revision should fail to render.
        cli("note", "jupiter", settings=bound)
        sql(f"UPDATE brief_bound.memories SET revised_at=9007199254740992 WHERE id='{summary}'")
        failed, recovered = mcp(("brief", {"topic": "orion", "budget": 145}),
                                ("brief", {"topic": "jupiter"}), settings=bound)
        assert failed["error"]["data"]["code"] == "internal"
        assert "jupiter" in recovered["result"]["content"][0]["text"]
        sql(f"UPDATE brief_bound.memories SET revised_at=noted_at WHERE id='{summary}'")
        assert cli("brief", "orion", "--budget", "145", settings=bound)["memoryIds"] == []
        carriers = ["client-\U0001f600", "client-\ue000"]
        for carrier in carriers:
            sql(f"INSERT INTO brief_bound.exposures (carrier_id,memory_id,carrier_kind,first_seen) "
                f"VALUES ('{carrier}','{src}','agent',1)")
        cli("redact", src, settings=bound)
        outbox = sql(f"SELECT carriers FROM brief_bound.erasure_outbox WHERE memory_id='{src}'")
        assert [row["id"] for row in json.loads(outbox)] == carriers
        print("PASS bounded brief summary validation and Unicode erasure order")

        # PostgreSQL ranks only joined documents. An orphaned posting must
        # leave "orion" with the same one occurrence in the same note as "lyra".
        ranking = schema("ranking_gap")
        cli("init", settings=ranking)
        orphan = cli("note", "orion", settings=ranking)["memory"]["id"]
        cli("note", "orion lyra", settings=ranking)
        cli("note", "vega", settings=ranking)
        expected = cli("find", "lyra", settings=ranking)["results"]
        assert len(expected) == 1 and len(cli("find", "orion", settings=ranking)["results"]) == 2
        sql(f"UPDATE ranking_gap.term_docs SET position=-position WHERE memory_id='{orphan}'")
        actual = cli("find", "orion", settings=ranking)["results"]
        assert actual == expected, (actual, expected)
        print("PASS PostgreSQL document frequency excludes orphaned postings")

        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            def create(i):
                return cli("init", settings=schema("multi"))["created"]
            assert sum(pool.map(create, range(6))) == 1
            def write(i):
                return cli("note", f"Shared item {i % 5}", "--op-id", f"concurrent-{i % 5}",
                           settings=schema("multi"))["memory"]["id"]
            assert len(set(pool.map(write, range(15)))) == 5
        assert sql("SELECT count(*) || ':' || max(seq) FROM multi.events") == "5:5"
        assert cli("check", settings=schema("multi"))["memories"] == 5
        print("PASS concurrent migration, serialized writers and duplicate op IDs")

        export = root / "records.jsonl"
        export.write_text(run("export", settings=schema("multi")).stdout)
        assert cli("init", settings=schema("again"))["created"]
        assert cli("import", str(export), settings=schema("again"))["imported"] == 5
        assert cli("import", str(export), settings=schema("again"))["skipped"] == 5
        assert cli("find", "Shared", settings=schema("again"))["results"]
        assert not store.exists()
        local = {"RELEMBRA_BACKEND": "sqlite"}
        assert cli("init", settings=local)["store"] != "postgres"
        assert cli("import", str(export), settings=local)["imported"] == 5
        sqlite_out = root / "local.jsonl"
        sqlite_out.write_text(run("export", settings=local).stdout)
        assert cli("import", str(sqlite_out), settings=schema("select"))["imported"] == 5
        assert cli("check", settings=schema("select"))["memories"] == 5
        assert cli("check", settings=local)["schemaVersion"] == 6
        print("PASS JSONL PostgreSQL and SQLite in both directions")

        sql("CREATE SCHEMA foreign_owner; GRANT USAGE,CREATE ON SCHEMA foreign_owner TO rbtest", "rbadmin")
        cli("init", settings=schema("foreign_owner"), error="schema-ownership")
        sql("CREATE SCHEMA newer; CREATE TABLE newer.schema_version(version integer); INSERT INTO newer.schema_version VALUES (5)")
        cli("init", settings=schema("newer"), error="schema-too-new")
        assert sql("SELECT count(*) FROM pg_tables WHERE schemaname='newer'") == "1"
        sql("CREATE SCHEMA partial; CREATE TABLE partial.events (id int)")
        cli("init", settings=schema("partial"), error="store")
        assert sql("SELECT count(*) FROM pg_tables WHERE schemaname='partial'") == "1"
        print("PASS ownership, future version and transactional migration rollback")

        # Simulate the older PostgreSQL schema without editing the reference schema.
        sql("CREATE SCHEMA legacy; " + "; ".join(
            f"CREATE TABLE legacy.{table} (LIKE relembra.{table} INCLUDING ALL)"
            for table in ("schema_version", "store_lock", "events", "memories", "ops", "fences",
                          "tombstones", "erasure_outbox", "import_checkpoints", "term_scopes",
                          "term_docs", "term_postings")) +
            "; ALTER TABLE legacy.memories ALTER COLUMN revision_number TYPE integer;"
            " INSERT INTO legacy.store_lock VALUES (1); INSERT INTO legacy.schema_version VALUES (1,1),(2,2);"
            """ INSERT INTO legacy.erasure_outbox VALUES (1,'gone','[{"id":"fixture","kind":"mcp"}]')""")
        assert cli("init", settings=schema("legacy"))["created"] is False
        assert sql("SELECT carrier_id FROM legacy.erasure_pending") == "fixture"
        assert sql("SELECT data_type FROM information_schema.columns WHERE table_schema='legacy'"
                   " AND table_name='memories' AND column_name='revision_number'") == "bigint"
        assert cli("check", settings=schema("legacy"))["erasurePending"]["work"] == 1
        print("PASS upgrade from version 2, pending carrier backfill and bigint revisions")

        # Force a database-side failure after event allocation. All writes must roll back.
        sql("ALTER TABLE multi.term_docs ADD CONSTRAINT forced CHECK (false) NOT VALID")
        cli("note", "rollback check", settings=schema("multi"), error="store")
        assert sql("SELECT count(*) FROM multi.events") == "5"
        assert not cli("find", "rollback", settings=schema("multi"))["results"]
        sql("ALTER TABLE multi.term_docs DROP CONSTRAINT forced")
        sql("ALTER TABLE multi.term_scopes RENAME TO unavailable")
        failed_read = run("find", "Shared", "--json", settings=schema("multi"))
        cli("check", settings=schema("multi"), error="store")
        sql("ALTER TABLE multi.unavailable RENAME TO term_scopes")
        sql("UPDATE multi.term_scopes SET memories=memories+1")
        cli("check", settings=schema("multi"), error="integrity")
        sql("UPDATE multi.term_scopes SET memories=memories-1; UPDATE multi.term_docs SET scope='wrong'")
        cli("check", settings=schema("multi"), error="integrity")
        history = [json.loads(row) for row in export.read_text().splitlines()[:2]]
        event = history[1]
        event["revision"]["number"] = 9007199254740991
        event["revision"]["at"] = 12345
        wide = root / "wide.jsonl"
        wide.write_text("".join(json.dumps(row) + "\n" for row in history))
        result = run("import", str(wide), "--json", settings=schema("legacy"))
        assert failed_read.returncode != 0 and json.loads(failed_read.stdout)["error"]["code"] == "store"
        assert result.returncode == 0, result.stdout
        record = cli("zoom", event["memoryId"], settings=schema("legacy"))["memory"]
        assert record["revision"]["number"] == 9007199254740991 and record["notedAt"] == 12345
        assert 'rev="9007199254740991"' in cli("wake", settings=schema("legacy"))["text"]
        assert cli("sweep", "--max-age-days", "5", settings=schema("legacy"))["redacted"] == [event["memoryId"]]
        print("PASS rollback, failure propagation, exact revision range and retention")

        # Set a hostile default isolation level on the private test role. The store
        # starts its own write transactions at READ COMMITTED after every open.
        sql("ALTER ROLE rbtest SET default_transaction_isolation TO 'repeatable read'", "rbadmin")
        with subprocess.Popen([PG_BIN / "psql", "-XqAt", "-v", "ON_ERROR_STOP=1",
                               "-h", root, "-U", "rbtest", "-d", "postgres"],
                              cwd=root, env=pg_env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              text=True) as locker:
            try:
                locker.stdin.write("BEGIN; SELECT id FROM relembra.store_lock FOR UPDATE;\n")
                locker.stdin.flush()
                assert locker.stdout.readline().strip() == "1"
                cli("note", "busy candidate", "--op-id", "lock-test", error="store-busy")
                assert not cli("find", "candidate")["results"]
            finally:
                locker.stdin.close()
                locker.wait(timeout=10)
        cli("note", "busy candidate", "--op-id", "lock-test")
        assert len(cli("find", "candidate")["results"]) == 1
        sql("CREATE SCHEMA other_relation; GRANT USAGE, CREATE ON SCHEMA other_relation TO rbadmin")
        sql("CREATE TABLE other_relation.stopped(id integer)", "rbadmin")
        cli("init", settings=schema("other_relation"), error="schema-ownership")
        sql("CREATE SCHEMA bad_view; CREATE VIEW bad_view.schema_version AS SELECT 4 AS version")
        cli("init", settings=schema("bad_view"), error="schema-ownership")
        assert cli("init", settings=schema("no_lock"))["created"]
        sql("DELETE FROM no_lock.store_lock")
        cli("note", "no lock row", settings=schema("no_lock"), error="integrity")
        assert sql("SELECT count(*) FROM no_lock.events") == "0"
        print("PASS lock timeout and recovery, foreign relation, version view and missing lock row")

        bot = {"RELEMBRA_HANDOFF_KEY": "native-test", "RELEMBRA_HOME": str(root / "bot")}
        saved = cli("handoff", "save", "Check the import", settings=bot)
        assert mcp(("handoff_resume", {}), settings=bot)[0]["result"]["structuredContent"]["revision"] == saved["revision"]
        cli("handoff", "done", "--rev", saved["revision"], settings=bot)
        assert (root / "bot/handoffs/active.db").exists()
        assert sql("SELECT count(*) FROM pg_tables WHERE schemaname='relembra' AND tablename LIKE 'handoff%'") == "0"
        print("PASS handoff remains local and separate from PostgreSQL memories")
    finally:
        pg("pg_ctl", "-D", cluster, "-m", "fast", "-w", "stop")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="rbpg-", dir="/tmp") as tmp:
        exercise(Path(tmp))

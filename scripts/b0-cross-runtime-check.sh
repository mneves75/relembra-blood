#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BLOOD_BIN="$ROOT/bin/relembra"
TS_REPO="${TS_REPO:-${TS_ROOT:-$ROOT/../relembra}}"
TS_BIN="${TS_BIN:-$TS_REPO/bin/relembra}"
test -x "$TS_BIN" && test "$("$TS_BIN" --version)" = "relembra 1.0.0-beta.23" &&
    [[ "$("$TS_BIN" --help)" == *"relembra audit"* ]] || {
  echo "Set TS_BIN to the TypeScript CLI built from v1.0.0-beta.23 sources" >&2
  exit 1
}
SCOPE="b0/interop"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "=== 1. Bidirectional Schema 6 interop (Blood <-> TS) ==="
export RELEMBRA_HOME="$WORK/store"
export RELEMBRA_SCOPE="$SCOPE"
export RELEMBRA_BACKEND=sqlite

"$BLOOD_BIN" init --json | grep -q '"created":true'
"$BLOOD_BIN" check --json | grep -q '"schemaVersion":6'
MODE="$(stat -f '%Lp' "$RELEMBRA_HOME/relembra.db")"
test "$MODE" = "600" || { echo "FAIL: expected mode 600, got $MODE"; exit 1; }

# Write via Blood -> read via TS
B_ID=$("$BLOOD_BIN" note "BloodAlpha canary_blood_9918273645" --json | node -e "const d = JSON.parse(require('fs').readFileSync(0,'utf8')); if(!d.ok) process.exit(1); console.log(d.data.memory.id);")
TS_FIND=$("$TS_BIN" find "BloodAlpha" --json)
echo "$TS_FIND" | grep -q "$B_ID" || { echo "FAIL: TS did not find Blood note: $TS_FIND"; exit 1; }

# Write via TS -> read via Blood
T_ID=$("$TS_BIN" note "TsBeta canary_ts_5566778899" --json | node -e "const d = JSON.parse(require('fs').readFileSync(0,'utf8')); if(!d.ok) process.exit(1); console.log(d.data.memory.id);")
B_FIND=$("$BLOOD_BIN" find "TsBeta" --json)
echo "$B_FIND" | grep -q "$T_ID" || { echo "FAIL: Blood did not find TS note: $B_FIND"; exit 1; }

B_WAKE=$("$BLOOD_BIN" wake --json)
echo "$B_WAKE" | grep -q "$B_ID" || { echo "FAIL: Blood wake missing Blood note"; exit 1; }
echo "$B_WAKE" | grep -q "$T_ID" || { echo "FAIL: Blood wake missing TS note"; exit 1; }

echo "=== 2. Check memories_by_origin index, integrity & symlink refusal ==="
CHECK=$("$BLOOD_BIN" check --json)
echo "$CHECK" | grep -q '"integrity":"ok"' || { echo "FAIL: integrity check: $CHECK"; exit 1; }
IDX=$(sqlite3 "$RELEMBRA_HOME/relembra.db" "SELECT name FROM sqlite_master WHERE type='index' AND name='memories_by_origin';")
test "$IDX" = "memories_by_origin" || { echo "FAIL: memories_by_origin index missing: $IDX"; exit 1; }

mkdir -p "$WORK/linkhome"
ln -s "$RELEMBRA_HOME/relembra.db" "$WORK/linkhome/relembra.db"
if RELEMBRA_HOME="$WORK/linkhome" "$BLOOD_BIN" check --json | grep -q '"ok":true'; then
  echo "FAIL: symlink was not refused"
  exit 1
fi

echo "=== 3. Concurrent writer stress (Blood + TS) ==="
for i in $(seq 1 12); do
  "$BLOOD_BIN" note "BloodConcurrent item_$i sharedtoken" --json >/dev/null &
  "$TS_BIN" note "TsConcurrent item_$i sharedtoken" --json >/dev/null &
done
wait
CHECK2=$("$BLOOD_BIN" check --json)
echo "$CHECK2" | grep -q '"integrity":"ok"' || { echo "FAIL: integrity after concurrency: $CHECK2"; exit 1; }
COUNT=$(sqlite3 "$RELEMBRA_HOME/relembra.db" "SELECT count(*) FROM memories WHERE status='live';")
test "$COUNT" -ge 26 || { echo "FAIL: expected >= 26 live memories, got $COUNT"; exit 1; }
echo "Concurrent live count: $COUNT"

echo "=== 4. Kill-mid-write crash recovery ==="
for i in $(seq 1 15); do
  "$BLOOD_BIN" note "CrashWave_$i durable_check" --json >/dev/null 2>&1 &
  PID=$!
  sleep 0.002 || true
  kill -9 "$PID" 2>/dev/null || true
  wait "$PID" 2>/dev/null || true
done
CHECK3=$("$BLOOD_BIN" check --json)
echo "$CHECK3" | grep -q '"integrity":"ok"' || { echo "FAIL: integrity after kill-9 stress: $CHECK3"; exit 1; }
"$TS_BIN" check --json | grep -q '"ok":true' || { echo "FAIL: TS check failed after kill-9 stress"; exit 1; }

echo "=== 5. Erasure parity (zero canary bytes across .db, -wal, -shm) ==="
"$BLOOD_BIN" redact "$B_ID" --json | grep -q '"redacted"'
"$BLOOD_BIN" redact "$T_ID" --json | grep -q '"redacted"'
for f in "$RELEMBRA_HOME/relembra.db" "$RELEMBRA_HOME/relembra.db-wal" "$RELEMBRA_HOME/relembra.db-shm"; do
  if [ -f "$f" ]; then
    if LC_ALL=C grep -a -q "canary_blood_9918273645" "$f"; then
      echo "FAIL: Blood canary leaked in $f"
      exit 1
    fi
    if LC_ALL=C grep -a -q "canary_ts_5566778899" "$f"; then
      echo "FAIL: TS canary leaked in $f"
      exit 1
    fi
  fi
done
CHECK4=$("$BLOOD_BIN" check --json)
echo "$CHECK4" | grep -q '"integrity":"ok"' || { echo "FAIL: integrity after redact: $CHECK4"; exit 1; }
echo "$CHECK4" | grep -q '"walScrubPending":false' || { echo "FAIL: walScrubPending true: $CHECK4"; exit 1; }

echo "=== 6. Schema 3 -> 6 migration backfill ==="
mkdir -m 700 -p "$WORK/v3"
sqlite3 "$WORK/v3/relembra.db" <<'SQL'
CREATE TABLE schema_version (version INTEGER PRIMARY KEY, applied_at INTEGER NOT NULL) STRICT;
INSERT INTO schema_version VALUES (1, 1700000000000), (2, 1700000000000), (3, 1700000000000);
CREATE TABLE events (seq INTEGER PRIMARY KEY, kind TEXT NOT NULL, memory_id TEXT NOT NULL, scope TEXT NOT NULL, body TEXT NOT NULL) STRICT;
CREATE INDEX events_by_memory ON events (memory_id);
CREATE INDEX events_by_scope ON events (scope, seq);
CREATE TABLE memories (position INTEGER PRIMARY KEY, id TEXT NOT NULL UNIQUE, scope TEXT NOT NULL, seq INTEGER NOT NULL, pinned INTEGER NOT NULL, noted_at INTEGER NOT NULL, revision_number INTEGER NOT NULL, text TEXT NOT NULL, revised_at INTEGER NOT NULL, provenance TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'live', superseded_by TEXT, sources TEXT) STRICT;
CREATE INDEX memories_by_scope ON memories (scope, position);
CREATE TABLE tombstones (id TEXT PRIMARY KEY, scope TEXT NOT NULL, seq INTEGER NOT NULL) STRICT;
CREATE TABLE ops (principal_id TEXT NOT NULL, op_id TEXT NOT NULL, fingerprint TEXT, memory_id TEXT NOT NULL, at INTEGER NOT NULL, seq INTEGER NOT NULL, PRIMARY KEY (principal_id, op_id)) STRICT;
CREATE INDEX ops_by_memory ON ops (memory_id);
CREATE TABLE fences (key TEXT PRIMARY KEY, epoch INTEGER NOT NULL) STRICT;
CREATE TABLE erasure_outbox (seq INTEGER PRIMARY KEY, memory_id TEXT NOT NULL, carriers TEXT NOT NULL) STRICT;
CREATE TABLE wal_scrub (id INTEGER PRIMARY KEY CHECK (id = 1), redacted INTEGER NOT NULL, scrubbed INTEGER NOT NULL) STRICT;
INSERT INTO wal_scrub VALUES (1, 0, 0);
CREATE TABLE import_checkpoints (source TEXT PRIMARY KEY, bytes INTEGER NOT NULL, width INTEGER NOT NULL) STRICT;
INSERT INTO events VALUES (1, 'note', 'leg-v3-1', 'b0/interop', '{"format":1,"kind":"note","seq":1,"memoryId":"leg-v3-1","scope":"b0/interop","principalId":"u","pinned":false,"revision":{"number":1,"text":"LegacyV3Token zebra_v3_backfill_44","at":1700000000000,"provenance":{"agent":"a","harness":"h","model":"m","host":"local","trust":"agent","opId":"op-leg"}}}');
INSERT INTO memories VALUES (1, 'leg-v3-1', 'b0/interop', 1, 0, 1700000000000, 1, 'LegacyV3Token zebra_v3_backfill_44', 1700000000000, '{"agent":"a","harness":"h","model":"m","host":"local","trust":"agent","opId":"op-leg"}', 'live', NULL, NULL);
SQL
chmod 600 "$WORK/v3/relembra.db"
V3_FIND=$(RELEMBRA_HOME="$WORK/v3" "$BLOOD_BIN" find "zebra_v3_backfill_44" --json)
echo "$V3_FIND" | grep -q "leg-v3-1" || { echo "FAIL: Schema 3->6 backfill missed legacy row: $V3_FIND"; exit 1; }
V3_CHECK=$(RELEMBRA_HOME="$WORK/v3" "$BLOOD_BIN" check --json)
echo "$V3_CHECK" | grep -q '"schemaVersion":6' || { echo "FAIL: expected schemaVersion 6 after v3 migration: $V3_CHECK"; exit 1; }

echo "=== 7. Transitive derived summary retraction (TS summarize -> Blood supersede/retract) ==="
SRC_A=$("$TS_BIN" note "Primary source alpha_sum_101" --json | node -e "console.log(JSON.parse(require('fs').readFileSync(0,'utf8')).data.memory.id);")
SUM_A1=$("$TS_BIN" summarize "Derived summary hop1_sum_102" --of "${SRC_A}@1" --json | node -e "console.log(JSON.parse(require('fs').readFileSync(0,'utf8')).data.memory.id);")
SUM_A2=$("$TS_BIN" summarize "Derived summary hop2_sum_103" --of "${SUM_A1}@1" --json | node -e "console.log(JSON.parse(require('fs').readFileSync(0,'utf8')).data.memory.id);")
"$BLOOD_BIN" supersede "$SRC_A" "Replacement alpha_sum_new_104" --json >/dev/null
ST_A1=$(sqlite3 "$RELEMBRA_HOME/relembra.db" "SELECT status FROM memories WHERE id='$SUM_A1';")
ST_A2=$(sqlite3 "$RELEMBRA_HOME/relembra.db" "SELECT status FROM memories WHERE id='$SUM_A2';")
test "$ST_A1" = "retracted" && test "$ST_A2" = "retracted" || { echo "FAIL: expected both derived summaries retracted after supersede, got $ST_A1 / $ST_A2"; exit 1; }
! "$BLOOD_BIN" find "hop1_sum_102" --json | grep -q "$SUM_A1" || { echo "FAIL: Blood still returned retracted sum1"; exit 1; }
! "$TS_BIN" find "hop2_sum_103" --json | grep -q "$SUM_A2" || { echo "FAIL: TS still returned retracted sum2"; exit 1; }

SRC_B=$("$TS_BIN" note "Primary source beta_sum_201" --json | node -e "console.log(JSON.parse(require('fs').readFileSync(0,'utf8')).data.memory.id);")
SUM_B1=$("$TS_BIN" summarize "Derived summary beta_hop1_202" --of "${SRC_B}@1" --json | node -e "console.log(JSON.parse(require('fs').readFileSync(0,'utf8')).data.memory.id);")
"$BLOOD_BIN" retract "$SRC_B" --json >/dev/null
ST_B1=$(sqlite3 "$RELEMBRA_HOME/relembra.db" "SELECT status FROM memories WHERE id='$SUM_B1';")
test "$ST_B1" = "retracted" || { echo "FAIL: expected sumB1 retracted after retract, got $ST_B1"; exit 1; }

echo "=== 8. Idempotent opId replay, conflict refusal, TS fingerprint parity & redacted op ==="
REAL_UID="uid-$(id -u)"
HOST="$(hostname)"
OP_OUT1=$("$BLOOD_BIN" note "Idem check alpha 8812" --op-id op-idem-1 --agent blood --harness cli --model local --json)
ID1=$(echo "$OP_OUT1" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); if(!d.ok) process.exit(1); console.log(d.data.memory.id);")
AT1=$(echo "$OP_OUT1" | node -e "console.log(JSON.parse(require('fs').readFileSync(0,'utf8')).data.memory.notedAt);")
sleep 0.05
OP_OUT2=$("$BLOOD_BIN" note "Idem check alpha 8812" --op-id op-idem-1 --agent blood --harness cli --model local --json)
ID2=$(echo "$OP_OUT2" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); if(!d.ok) process.exit(1); console.log(d.data.memory.id);")
AT2=$(echo "$OP_OUT2" | node -e "console.log(JSON.parse(require('fs').readFileSync(0,'utf8')).data.memory.notedAt);")
test "$ID1" = "$ID2" || { echo "FAIL: opId replay returned different id: $ID1 vs $ID2"; exit 1; }
test "$AT1" = "$AT2" || { echo "FAIL: opId replay returned different notedAt: $AT1 vs $AT2"; exit 1; }
CNT_IDEM=$(sqlite3 "$RELEMBRA_HOME/relembra.db" "SELECT count(*) FROM memories WHERE text='Idem check alpha 8812';")
test "$CNT_IDEM" = "1" || { echo "FAIL: expected 1 row for opId replay, got $CNT_IDEM"; exit 1; }
if "$BLOOD_BIN" note "Different text 9912" --op-id op-idem-1 --agent blood --harness cli --model local --json >/dev/null 2>&1; then
  echo "FAIL: conflicting opId payload was accepted"
  exit 1
fi
BLOOD_FP=$(sqlite3 "$RELEMBRA_HOME/relembra.db" "SELECT fingerprint FROM ops WHERE principal_id='$REAL_UID' AND op_id='op-idem-1';")
TS_FP=$(cd "$TS_REPO" && bun -e "import { noteFingerprint } from './src/ops.ts'; console.log(noteFingerprint({ scope: '$SCOPE', principalId: '$REAL_UID', text: 'Idem check alpha 8812', pinned: false, provenance: { trust: 'agent', agent: 'blood', harness: 'cli', model: 'local', host: '$HOST', opId: 'op-idem-1' } }));")
test "$BLOOD_FP" = "$TS_FP" || { echo "FAIL: fingerprint mismatch blood=$BLOOD_FP ts=$TS_FP"; exit 1; }

SUP_OUT1=$("$BLOOD_BIN" supersede "$ID1" "Idem superseded alpha 8813" --op-id op-sup-1 --agent blood --harness cli --model local --json)
SUP_ID1=$(echo "$SUP_OUT1" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); if(!d.ok) process.exit(1); console.log(d.data.memory.id);")
SUP_OUT2=$("$BLOOD_BIN" supersede "$ID1" "Idem superseded alpha 8813" --op-id op-sup-1 --agent blood --harness cli --model local --json)
SUP_ID2=$(echo "$SUP_OUT2" | node -e "const d=JSON.parse(require('fs').readFileSync(0,'utf8')); if(!d.ok) process.exit(1); console.log(d.data.memory.id);")
test "$SUP_ID1" = "$SUP_ID2" || { echo "FAIL: supersede opId replay returned different id: $SUP_ID1 vs $SUP_ID2"; exit 1; }
if RELEMBRA_SCOPE="b0/wrong" "$BLOOD_BIN" supersede "$ID1" "Idem superseded alpha 8813" --op-id op-sup-1 --agent blood --harness cli --model local --json >/dev/null 2>&1; then
  echo "FAIL: supersede opId replay bypassed scope check"
  exit 1
fi
if "$BLOOD_BIN" supersede "$ID1" "Different supersede 8814" --op-id op-sup-1 --agent blood --harness cli --model local --json >/dev/null 2>&1; then
  echo "FAIL: conflicting supersede opId was accepted"
  exit 1
fi
"$BLOOD_BIN" redact "$ID1" --json >/dev/null
if "$BLOOD_BIN" note "Idem check alpha 8812" --op-id op-idem-1 --agent blood --harness cli --model local --json >/dev/null 2>&1; then
  echo "FAIL: redacted opId replay was accepted"
  exit 1
fi

echo "B0_CROSS_RUNTIME_PASS=true"

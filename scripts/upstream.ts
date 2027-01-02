// Run the public upstream contracts against the exact release candidate. The
// TypeScript suite pins the two binary identities and the expected backends.
import { execFileSync } from "node:child_process";
import { existsSync } from "node:fs";
import { resolve } from "node:path";
const ts = resolve(process.env.TS_ROOT ?? resolve(import.meta.dir, "../../relembra"));
const binary = resolve(import.meta.dir, "../bin/relembra");
if (!existsSync(resolve(ts, "test/blood.test.ts"))) {
  throw Error("TS_ROOT must point at the relembra checkout with the Blood Store contract");
}
const env = { ...process.env, RELEMBRA_BINARY: binary, RELEMBRA_REQUIRE_BINARY: "1",
  RELEMBRA_BLOOD_TEST_BINARY: binary, RELEMBRA_SKIP_POSTGRES: "0" };
const release = resolve(import.meta.dir, "upstream-version.ts");
// The reference tracks exercised commands in a module-level Set. Help flags
// must not leak into the command coverage check when file order changes.
execFileSync("bun", ["test", "--isolate", "--preload", release, "./test/cli"], { cwd: ts, env, stdio: "inherit" });
execFileSync("scripts/with-postgres.sh", ["bun", "test", "./test/blood.test.ts"],
  { cwd: ts, env, stdio: "inherit" });

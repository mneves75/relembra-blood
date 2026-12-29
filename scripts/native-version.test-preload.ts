// Only for the six upstream tests that assert executable identity. Keep the
// upstream help footer and every other compatibility check on the TS version.
import { mock } from "bun:test";
import { resolve } from "node:path";
const ts = resolve(process.env.TS_ROOT ?? resolve(import.meta.dir, "../../relembra"));
mock.module(resolve(ts, "src/version.ts"), () => ({ RELEMBRA_VERSION: "0.3.0" }));

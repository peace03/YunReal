import { createRequire } from "node:module";
import * as fs from "node:fs";
import * as path from "node:path";
import * as readline from "node:readline";
import { fileURLToPath } from "node:url";

const require = createRequire(import.meta.url);
const scriptDir = path.dirname(fileURLToPath(import.meta.url));
const esbuild = require(path.join(scriptDir, "node_modules", "esbuild"));

function mapMessage(msg, fallbackFile) {
    const loc = msg && msg.location ? msg.location : null;
    return {
        file: loc && loc.file ? String(loc.file) : String(fallbackFile || ""),
        line: loc && typeof loc.line === "number" ? loc.line : 0,
        column: loc && typeof loc.column === "number" ? loc.column : 0,
        text: msg && msg.text ? String(msg.text) : String(msg),
    };
}

// Absolute paths of project modules the bundle imported (for hot-reload dependency watching).
// metafile.inputs keys are relative to esbuild's working directory (process.cwd()).
function collectDeps(metafile, entry) {
    const entryAbs = path.resolve(entry).toLowerCase();
    const deps = [];
    for (const key of Object.keys((metafile && metafile.inputs) || {})) {
        if (key.startsWith("<") || key.includes("node_modules") || !/\.(ts|tsx|js)$/.test(key)) {
            continue;
        }
        const colon = key.indexOf(":");
        if (colon !== -1 && colon !== 1) {
            continue; // non-file namespace ("ns:path"); "C:" is a drive letter
        }
        const abs = path.resolve(process.cwd(), key);
        if (abs.toLowerCase() !== entryAbs) {
            deps.push(abs);
        }
    }
    return deps;
}

async function handleRequest(req) {
    const id = req && typeof req.id === "number" ? req.id : 0;
    const entry = req && typeof req.entry === "string" ? req.entry : "";
    const sdkDir = req && typeof req.sdkDir === "string" && req.sdkDir.length > 0 ? req.sdkDir : scriptDir;

    if (!entry) {
        return {
            id,
            ok: false,
            errors: [{ file: "", line: 0, column: 0, text: "Missing entry path" }],
        };
    }

    const alias = {};
    const sdkEntry = path.join(sdkDir, "src", "index.ts");
    if (fs.existsSync(sdkEntry)) {
        alias["@yunreal/sdk"] = sdkEntry;
    }

    try {
        // Feed the entry through stdin (resolveDir keeps relative imports working). Handing
        // esbuild an entry *path* makes it probe tsconfig/package.json up the directory tree,
        // which costs ~30 ms under deep or AV-scanned folders (e.g. %TEMP%) versus ~1.5 ms here.
        const result = await esbuild.build({
            stdin: {
                contents: fs.readFileSync(entry, "utf8"),
                loader: "ts",
                resolveDir: path.dirname(entry),
                sourcefile: entry,
            },
            bundle: true,
            write: false,
            format: "iife",
            globalName: "__yrModule",
            platform: "neutral",
            target: "es2020",
            logLevel: "silent",
            metafile: true,
            alias,
        });

        const code =
            result.outputFiles && result.outputFiles.length > 0 ? result.outputFiles[0].text : "";
        const warnings = (result.warnings || []).map((w) => mapMessage(w, entry));
        return { id, ok: true, code, warnings, deps: collectDeps(result.metafile, entry) };
    } catch (err) {
        const rawErrors = err && Array.isArray(err.errors) ? err.errors : [];
        const errors =
            rawErrors.length > 0
                ? rawErrors.map((e) => mapMessage(e, entry))
                : [{ file: entry, line: 0, column: 0, text: err ? String(err.message || err) : "esbuild failed" }];
        return { id, ok: false, errors };
    }
}

const rl = readline.createInterface({
    input: process.stdin,
    crlfDelay: Infinity,
});

// Signal readiness immediately so C++ parent knows the daemon is up.
process.stdout.write('{"ready":true}\n');

rl.on("line", async (line) => {
    const trimmed = line.trim();
    if (!trimmed) {
        return;
    }
    let req;
    try {
        req = JSON.parse(trimmed);
    } catch (err) {
        process.stdout.write(
            JSON.stringify({
                id: 0,
                ok: false,
                errors: [{ file: "", line: 0, column: 0, text: "Invalid JSON request: " + String(err) }],
            }) + "\n"
        );
        return;
    }
    if (req && req.shutdown) {
        process.exit(0);
    }
    const resp = await handleRequest(req);
    process.stdout.write(JSON.stringify(resp) + "\n");
});

rl.on("close", () => {
    process.exit(0);
});

#!/usr/bin/env node
/*
 * Runs the freestanding wasm32 HID parser regression test.
 * Usage: node tools/run_hid_report_wasm.js [build/hid_report_test.wasm]
 */
const fs = require("fs");
const path = require("path");

const wasmPath = process.argv[2] ||
    path.join(__dirname, "..", "build", "hid_report_test.wasm");

(async () => {
    const bytes = fs.readFileSync(wasmPath);
    const { instance } = await WebAssembly.instantiate(bytes, {});
    if (typeof instance.exports.run_tests !== "function") {
        throw new Error("wasm module does not export run_tests()");
    }
    const failures = instance.exports.run_tests();
    if (failures !== 0) {
        console.error(`HID parser test FAILED: ${failures} failure(s)`);
        process.exit(1);
    }
    console.log("HID parser test PASS (YICHIP 16-bit report + boot fallback)");
})().catch((e) => {
    console.error(e);
    process.exit(1);
});

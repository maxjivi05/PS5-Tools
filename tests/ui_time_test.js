"use strict";

const assert = require("assert");
const fs = require("fs");
const path = require("path");
const vm = require("vm");

process.env.TZ = "UTC";
const source = fs.readFileSync(path.join(__dirname, "..", "web", "js", "ui.js"), "utf8");
const table = JSON.parse(fs.readFileSync(path.join(__dirname, "..", "web", "i18n", "en.json"), "utf8"));
const now = 1766000000;
let onConsole = true;

const scope = vm.createContext({
  Element: class { replaceChildren() {} },
  Date: class extends Date {
    static now() { return now * 1000; }
  },
  I18N: { lang: "en" },
  document: { documentElement: { classList: { contains: () => onConsole } } },
  t: (key, args) => table[key].replace(/\{(\w+)\}/g, (_, k) => args[k])
});
const UI = vm.runInContext(source + "\nUI", scope);

const past = [[30, "Just now"], [600, "10 min ago"], [7200, "2 h ago"], [86400 * 3, "3 d ago"]];
const future = [[-600, "Soon"], [30, "Soon"], [600, "In 10 min"], [7200, "In 2 h"], [86400 * 7, "In 7 d"]];
past.forEach(([s, text]) => assert.strictEqual(UI.when(now - s), text));
future.forEach(([s, text]) => assert.strictEqual(UI.when(now + s, true), text));
assert.strictEqual(UI.when(0), "Never");
onConsole = false;
assert.strictEqual(UI.when(now - 600), new Date((now - 600) * 1000).toLocaleString("en"));
assert.strictEqual(UI.when(0, true), "Never");
console.log("ui time: %d checks passed", past.length + future.length + 3);

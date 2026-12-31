// Run from the G90 project with node tests/ota_web.js.
// Exercise the shipped handlers against a fake file picker and HTTP client.
const assert = require("node:assert/strict");
const vm = require("node:vm");
const page = require("node:fs").readFileSync("main/net/www/index.html", "utf8");
const section = (start, end) => {
  const a = page.indexOf(start), b = page.indexOf(end, a);
  assert(a > 0 && b > a);
  return page.slice(a, b);
};
const label = {style: {}}, file = {name: "test.g90", size: 10000};
let confirmed = false, sent, reboot, xhr, alerts = [];
const ctx = vm.createContext({
  document: {
    getElementById(id) { assert.equal(id,"tab5fw"); return label; },
    createElement(tag) {
      assert.equal(tag, "input");
      return {files:[file], click() { assert.equal(this.accept, ".g90"); this.onchange(); }};
    }
  },
  checkPageIsStale() {},
  alert(msg) { alerts.push(msg); },
  confirm() { return confirmed; },
  XMLHttpRequest: class {
    constructor() { xhr = this; this.upload = {}; this.headers = {}; }
    open(method,url) { assert.equal(method, "POST"); assert.equal(url, "/api/ota"); }
    setRequestHeader(k,v) { this.headers[k] = v; }
    send(body) { sent = body; }
  },
  async fetch(url, opts) {
    assert.equal(url, "/api/cmd");
    assert.equal(opts.headers["X-G90-OTA"], "1");
    reboot = JSON.parse(opts.body).action;
    return {json: async () => ({ok:true})};
  }
});
vm.runInContext(section("let statusInFlight", "async function tick()") +
                section("function otaInstall()", "// Randy N4OPI") +
                section("async function otaRestart()", "// ⛔ THIS PAGE") +
                section("function paintUpdateNotice(s)", "/* The band-plan knob moves"), ctx);
(async () => {
  const version = {running:"v2.5.1-G90.31",running_label:"v2.5.1-G90-r31",
                   latest:"v2.5.1-G90.32",target_label:"v2.5.1-G90-r32"};
  let cacheKey;
  ctx.checkPageIsStale = id => { cacheKey = id; };
  ctx.paintUpdateNotice({tab5_fw:version.running,update:version});
  assert.equal(cacheKey,version.running);
  assert.equal(label.textContent,version.running_label);
  ctx.paintUpdateNotice({update:{...version,available:true}});
  assert.equal(label.textContent,"Update v2.5.1-G90-r32");
  assert.equal(typeof label.onclick,"function");
  ctx.paintUpdateNotice({update:{...version,ota:"done",ota_github:true,ota_ver:version.latest}});
  assert.equal(label.textContent,"v2.5.1-G90-r32 - install on Tab5");
  assert.equal(label.onclick,null);
  ctx.paintUpdateNotice({update:{...version,ota:"done",ota_github:false,ota_ver:version.latest}});
  assert.equal(label.textContent,"v2.5.1-G90-r32 - tap to restart");
  assert.equal(typeof label.onclick,"function");
  const idle = {update: {running: "v2.4.0-G90.13"}};
  ctx.paintUpdateNotice({update:{available:true,latest:"v2.5.1-G90.28"}});
  assert.equal(label.textContent,"Update v2.5.1-G90.28");
  assert.equal(typeof label.onclick,"function");
  ctx.paintUpdateNotice({update:{ota:"done",ota_github:true,ota_ver:"v2.5.1-G90.28"}});
  assert.match(label.textContent,/install on Tab5/);
  assert.equal(label.onclick,null);
  assert.equal(reboot,undefined);
  ctx.paintUpdateNotice(idle);
  assert.equal(label.textContent, idle.update.running);
  label.onclick();
  assert.equal(sent, undefined);
  confirmed = true;
  label.onclick();
  assert.equal(sent, file);
  assert.equal(xhr.headers["X-G90-OTA"], "1");
  xhr.upload.onprogress({lengthComputable:true, total:10000, loaded:6000});
  ctx.paintUpdateNotice(idle);
  assert.match(label.textContent,/60%/);
  assert.equal(label.onclick,null);
  xhr.status = 400;
  xhr.responseText = "Invalid signature";
  await xhr.onloadend();
  assert.deepEqual(alerts, ["Invalid signature"]);
  ctx.paintUpdateNotice({update:{ota:"failed",ota_error:"Invalid signature"}});
  label.onclick();
  xhr.status = 200;
  xhr.responseText = '{"ok":true,"restart_required":true}';
  await xhr.onloadend();
  assert.match(label.textContent,/restart/);
  assert.equal(reboot,undefined);
  confirmed = false;
  await label.onclick();
  assert.equal(reboot,undefined);
  confirmed = true;
  await label.onclick();
  assert.equal(reboot,"ota_reboot");
  console.log("PASS  browser version label, file selection, cancel, progress, retry and separate restart");
})().catch(e => { console.error(e); process.exitCode = 1; });

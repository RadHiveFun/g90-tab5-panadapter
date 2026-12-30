/* Execute the production scheduler with a deterministic browser clock. */
const fs = require('node:fs'), vm = require('node:vm'), assert = require('node:assert/strict');
const page = fs.readFileSync(require('node:path').join(__dirname, '../main/net/www/index.html'), 'utf8');
const source = page.slice(page.indexOf('const STREAM_FRESH_MS ='), page.indexOf('function renderSpectrumFrame(buf) {'));
function fixture(rate=40) {
 let now=0,id=0;const callbacks=new Map(), rows=[],spectra=[],events={};
 const c=vm.createContext({document:{hidden:false,addEventListener:(k,f)=>events[k]=f},
  performance:{now:()=>now},requestAnimationFrame:f=>{callbacks.set(++id,f);return id},
  cancelAnimationFrame:i=>callbacks.delete(i),wfRowAcc:0,wfLastFrameAt:0,wfRowsPerS:rate,
  drawWaterfall:(b,n)=>rows.push({t:now,n,b}),
  FRAME_TYPE_SPECTRUM:1,FRAME_TYPE_TX_HOLD:5,HEADER_LEN:1,SPEC_W:1,
  lastSpecFrameAt:0,specEmaReseed:false,frameCount:0,lastFpsAt:0,fpsEl:{},
  renderSpectrumFrame:b=>{spectra.push(b);vm.runInContext('streamLatestPayload = '+JSON.stringify(b),c)}});
 vm.runInContext(source,c);
 return {c,rows,spectra,events,callbacks,
  at(t){now=t}, send(b){c.queueSpectrumFrame(b)},
  paint(t){now=t;const pending=[...callbacks.values()];callbacks.clear();pending.forEach(f=>f(t))}};
}
for(const rate of [0,1,3,10,20,30,40]) {
 const f=fixture(rate);
 for(let i=0;i<=600;i++) {const t=i*1000/60;f.at(t);if(i%6===0)f.send([i]);f.paint(t)}
 const total=f.rows.reduce((a,r)=>a+r.n,0);
 assert.ok(Math.abs(total-rate*10)<=1,`${rate} rows/s produced ${total}`);
 assert.ok(f.rows.every(r=>r.n===1),'60 Hz browser must not paint four-row bursts');
 assert.equal(f.spectra.length,101);
}
{
 const f=fixture();for(let i=0;i<100;i++)f.send(i);
 assert.equal(f.callbacks.size,1);f.paint(0);assert.deepEqual(f.spectra,[99]);
 for(let i=1;i<=90;i++)f.paint(i*1000/60);
 assert.ok(f.rows.every(r=>r.t<=250));assert.equal(f.callbacks.size,0);
 const old=f.rows.length;f.at(3000);f.send(100);f.paint(3000);
 assert.equal(f.rows.length,old,'no catch-up when fresh data resumes');
 f.paint(3025);assert.equal(f.rows.length,old+1);
 f.c.resetStreamPaint();assert.equal(f.callbacks.size,0);
 f.paint(3050);assert.equal(f.rows.length,old+1,'closed socket stops scrolling');
}
{
 const f=fixture();f.send(1);f.c.document.hidden=true;f.events.visibilitychange();
 f.at(10000);f.send(2);f.paint(10000);assert.equal(f.spectra.length,0);
 f.c.document.hidden=false;f.events.visibilitychange();f.paint(11000);assert.equal(f.spectra.length,0);
 f.at(11001);f.send(3);f.paint(11001);assert.deepEqual(f.spectra,[3]);
 f.c.wfRowsPerS=0;f.paint(11020);assert.equal(f.rows.length,0);assert.equal(f.callbacks.size,0);
}
{
 const f=fixture();
 f.c.handleSpectrumMessage([1,17]);f.paint(0);f.paint(30);
 const rows=f.rows.length;
 f.c.handleSpectrumMessage([1,18]);   // queued before the TX indication arrives
 for(let t=100;t<2500;t+=100){f.at(t);f.c.handleSpectrumMessage([5]);f.paint(t)}
 assert.deepEqual(f.spectra,[[1,17]]);
 assert.equal(f.rows.length,rows);
 assert.equal(f.callbacks.size,0);
 assert.equal(f.c.specEmaReseed,true);
 f.at(2500);f.c.handleSpectrumMessage([1,19]);f.paint(2500);
 assert.deepEqual(f.spectra,[[1,17],[1,19]]);
 assert.equal(f.rows.length,rows);
 f.paint(2526);assert.equal(f.rows.length,rows+1);
}
console.log('Browser pacing, TX hold, queued frames and RX resume passed');

// Run the production floor calculations, stopping before canvas drawing.
function fragment(start, end) {
 const a=page.indexOf(start), b=page.indexOf(end,a);
 assert.ok(a>=0 && b>a, start);
 return page.slice(a,b);
}
const floorCode=[
 fragment('const specFloor  =', '/* Flat-spectrum view'),
 fragment('const SPEC_SMOOTH_ALPHA', '/* ===== THE WIRE SCALE'),
 fragment('const WF_SMOOTH_TC_S', '/* The settings are in dB'),
 fragment('function median256(bytes)', '/* S-meter'),
 fragment('const specStage1 =', 'let specStage1Ready = false;'),
 'let specStage1Ready=false, lastFloorFrameAt=null;',
 fragment('let specEmaReseed = false;', '\nwfctx.fillStyle'),
 fragment('function drawSpectrumFlat(bytes)', '  const W = specPxW')+'}',
 fragment('function drawWaterfall(bytes', '  const blackCounts =')+'}',
 `function sample(level,move) {
   specEmaReseed=move;
   const bytes=new Uint8Array(SPEC_W).fill(level);
   drawSpectrumFlat(applyDeviceEma(bytes));
   drawWaterfall(bytes);
   return {flat:specFloor[0],wf:wfFloorGlobal};
 }`
].join('\n');
for(const isKx3Port of [true,false]) {
 let now=100;
 const c=vm.createContext({isKx3Port,performance:{now:()=>now},SPEC_W:16,specEmaAlpha:0.5});
 vm.runInContext(floorCode,c);
 const initial=c.sample(30,false);
 assert.equal(initial.flat,30);assert.equal(initial.wf,30);
 now+=100;
 const next=c.sample(130,false);
 if(isKx3Port) {
  assert.ok(next.flat>30 && next.flat<31 && next.wf>30 && next.wf<40);
  now+=499;
  assert.ok(c.sample(130,false).flat<32);
  now+=500;
  const resume=c.sample(100,false);
  assert.equal(resume.flat,100);assert.equal(resume.wf,100);
  now+=100;
  const moved=c.sample(70,true);
  assert.equal(moved.flat,70);assert.equal(moved.wf,70);
 } else {
  assert.equal(next.flat,80);
  assert.ok(next.wf>120);
 }
}
console.log('Browser KX3 floor continuity, gap and viewport reseed, QMX behavior passed');

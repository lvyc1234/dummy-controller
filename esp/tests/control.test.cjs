const vm=require('node:vm'),fs=require('node:fs'),assert=require('node:assert/strict');
function check(preview){
  const html=fs.readFileSync(require('node:path').join(__dirname,'../main/index.html'),'utf8');
  class Element{
    constructor(){Object.assign(this,{value:'',disabled:false,children:[],textContent:''})}
    append(...children){this.children.push(...children)}
    setAttribute(k,v){this[k]=v}
    click(){if(!this.disabled)this.onclick()}
  }
  let time=100000,confirmations=[],packets=[],alerts=[],ok=true,delay=0;
  const els={},ops={};
  for(const [,id] of html.matchAll(/ id="([^"]+)"/g))els[id]=new Element();
  for(const [,op] of html.matchAll(/ data-op="([^"]+)"/g))ops[op]=Object.assign(new Element(),{dataset:{op}});
  els.goHome=ops['!HOME'];els.goRest=ops['!RESET'];
  const doc={getElementById:id=>els[id],createElement:()=>new Element(),querySelectorAll:()=>Object.values(ops)};
  const ctx=vm.createContext({TextEncoder,document:doc,window:{addEventListener(){}},Date:{now:()=>time},queueMicrotask:f=>f(),setInterval(){},
    confirm:s=>{confirmations.push(s);time+=delay;return ok},alert:s=>alerts.push(s),record:s=>packets.push(s)});
  const run=s=>vm.runInContext(s,ctx);
  run(html.split('<script>')[1].split('</script>')[0]);
  if(!preview)run('ws={readyState:1,send:record}');
  else run('const original=ws.send;ws.send=s=>{record(s);original(s)}');
  const axis=run('axes'),j=axis[1].input;
  const manual=s=>{els.cmd.value=s;els.send.click()};
  const sync=()=>{
    els.read.click();
    if(!preview)run("parse('ok 0.00 -75.00 180.00 0.00 0.00 0.00')");
  };
  els.speed.value=10;
  for(const s of ['!DISABLE','!START']){
    ops[s].click();assert.equal(packets.at(-1),s+'\n');manual(s);assert.equal(packets.at(-1),s+'\n');
  }
  els.stop.click();assert.equal(packets.at(-1),'!STOP\n');
  assert.equal(confirmations.length,0);assert.equal(alerts.length,0);
  sync();assert.equal(+j.min,-75);assert.equal(+j.value,-73);assert.equal(axis[1].o.textContent,'-73°');
  assert.equal(axis[1].hint.textContent,'实测 -75°');
  assert.equal(run('base[1]'),-75);
  for(const x of [-75,-74.99,-74,-73.01,-73,-72.99,0,90]){
    j.value=x;j.oninput();
    assert.equal(+j.value,Math.max(-73,x));
    assert.equal(!!els.advice.textContent,x< -73);
  }
  if(preview)els.step.click();else {j.value=-74;j.oninput()}
  assert.equal(+j.value,-73);assert.match(els.advice.textContent,/-74°.*-73°/);
  axis[0].input.onpointerdown();assert.equal(els.advice.textContent,'');
  assert(axis.every(a=>!a.input.disabled));assert.equal(+j.max,90);
  let count=packets.length;
  for(const p of ['&','>'])manual(p+'0,-75.01,180,0,0,0,10');
  assert.equal(packets.length,count);assert.equal(confirmations.length,0);assert.match(els.advice.textContent,/J2/);
  axis[0].input.value=2;axis[0].input.oninput();
  assert.equal(packets.length,count);assert.match(els.correction.textContent,/J2 实测 -75° → 提交 -73°/);
  els.speed.value=101;els.move.click();assert.equal(packets.length,count);els.speed.value=10;
  els.move.click();assert.equal(packets.at(-1),'&2,-73,180,0,0,0,10\n');assert(els.move.disabled);
  assert.equal(packets.length,count+1);
  if(preview){
    sync();
  }else{
    els.read.click();run("parse('ok 0.00 -73.00 180.00 0.00 0.00 0.00')");
  }
  assert.equal(+j.min,-73);assert.equal(+j.value,-73);
  count=packets.length;manual('>0,-74,180,0,0,0');assert.equal(packets.length,count);
  if(!preview){
    els.read.click();run("parse('ok 0.00 -72.00 181.25 0.00 0.00 0.00')");
    assert.equal(+axis[2].input.max,181.25);assert.equal(+axis[2].input.value,180);manual('&0,-72,182,0,0,0');assert.equal(packets.length,count+1);
    manual('>0,-72,180,0,0,0');assert.equal(packets.at(-1),'>0,-72,180,0,0,0\n');
    run("parse('@rejected')");assert.match(els.sync.textContent,/拒绝/);
  }
  sync();time+=30001;count=packets.length;els.move.click();assert.equal(packets.length,count);assert(els.move.disabled);
  for(const s of ['!HOME','!RESET']){
    count=packets.length;ops[s].click();manual(s);
    assert.deepEqual(packets.slice(count),[s+'\n',s+'\n']);
  }
  count=packets.length;
  assert.equal(els.poseMode.checked,false);
  els.poseMode.checked=true;els.poseMode.onchange();assert.equal(packets.length,count);
  for(const speed of [1,10,27,100]){
    els.speed.value=speed;els.speed.oninput();assert.equal(packets.length,count);
    assert(els.poseInfo.textContent.includes('速度 '+speed+'。'));
    els.goHome.click();els.goRest.click();
    assert.deepEqual(packets.slice(count),['&0,0,90,0,0,0,'+speed+'\n','&0,-73,180,0,0,0,'+speed+'\n']);
    count+=2;
  }
  for(const speed of ['',0,-1,1.5,101]){
    els.speed.value=speed;els.speed.oninput();els.goHome.click();els.goRest.click();
    assert(els.goHome.disabled&&els.goRest.disabled);assert.equal(packets.length,count);
  }
  els.stop.click();manual('!HOME');assert.deepEqual(packets.slice(count),['!STOP\n','!HOME\n']);
  els.poseMode.checked=false;els.poseMode.onchange();els.goRest.click();assert.equal(packets.at(-1),'!RESET\n');
  assert.equal(confirmations.length,0);
  assert(!/\b(alert|confirm|prompt)\s*\(/.test(html));
  if(!preview){
    for(const s of ['a','张','机'.repeat(21)+'A','a'.repeat(64)]){ctx.testField=s;assert(run('fieldOK(testField)'))}
    for(const s of ['','机'.repeat(21)+'AB','a'.repeat(65),'\n','\r','a\u0000b']){ctx.testField=s;assert(!run('fieldOK(testField)'))}
    run('setUser("张")');assert.equal(els.editUser.value,'张');assert.equal(els.user.value,'张');
  }
  assert.equal(alerts.length,0);
  console.log(preview?'Offline preview passed':'Production UI with mock transport passed');
}
check(false);

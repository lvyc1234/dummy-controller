'use strict';
// Run only the installed page script, with an in-memory socket and clock.
const test=require('node:test'),assert=require('node:assert/strict'),vm=require('node:vm');
const html=require('node:fs').readFileSync(require('node:path').join(__dirname,'../main/index.html'),'utf8');
const script=html.split('<script>')[1].split('</script>')[0];
const original='50,-50,-50,-50,-50,-1',geared='50,-50,-50,-50,-50,-30';
const ready='@ready tx=0 rx=0 ttl=900 heap=78000',version='REF1 A 1.0.21 1.0.20 idle 0';
const unset='GEAR1 0 UNSET '+geared+' E119';
const commit='#GEAR 0 '+geared+' ISO 56E3';
const saved='GEAR1 1 REBOOT '+geared+' B34D';
function packet(s){
  let check=0xffff;
  for(const byte of Buffer.from(s)){
    check^=byte<<8;
    for(let i=0;i<8;i++)check=((check<<1)^(check&0x8000?0x1021:0))&65535
  }
  return s+' '+check.toString(16).toUpperCase().padStart(4,'0')
}
function fixture(){
  const el={},ops=[],sent=[],timeouts=[],events={};let t=200;
  function make(attrs=''){
    return {value:attrs.match(/ value="([^"]*)"/)?.[1]||'',checked:false,children:[],
      disabled:/\bdisabled\b/.test(attrs),hidden:/\bhidden\b/.test(attrs),
      setAttribute(k,v){this[k]=v},append(...kids){this.children.push(...kids)},
      click(){if(!this.disabled)this.onclick()}}
  }
  for(const [,attrs] of html.matchAll(/<\w+( [^>]+)>/g)){
    const id=attrs.match(/ id="([^"]+)"/)?.[1],op=attrs.match(/ data-op="([^"]+)"/)?.[1],item=make(attrs);
    if(id)el[id]=item;
    if(op){item.dataset={op};ops.push(item)}
  }
  const document={getElementById:k=>el[k],querySelectorAll:()=>ops,createElement:()=>make(),
    addEventListener(k,f){events[k]=f}};
  const ctx=vm.createContext({document,location:{hash:''},TextEncoder,window:{addEventListener(){}},
    Date:{now:()=>t},setInterval(){},clearInterval(){},setTimeout(fn,ms){timeouts.push({fn,at:t+ms})},
    socket:{readyState:1,bufferedAmount:0,send:s=>sent.push(s.trim()),close(){}}});
  const run=code=>vm.runInContext(code,ctx);
  run(script);run("ws=socket;sys={state:'idle',valid:true};showPage('sys',false);buttons()");
  el.gearCard.open=true;
  const parse=s=>{ctx.input=s;run('parse(input)')};
  const read=s=>{parse(ready);parse(version);parse(s)};
  const confirm=()=>{el.gearSafe.checked=true;el.gearSafe.onchange()};
  const pass=ms=>{t+=ms;for(const item of timeouts)if(item.at<=t)item.fn()};
  const hide=()=>{document.hidden=true;events.visibilitychange()};
  return {el,sent,run,parse,read,confirm,pass,hide,rows:run('gearRows')}
}
test('login requests the active configuration, old firmware keeps its normal controls',()=>{
  const p=fixture();p.parse(ready);p.parse(ready);p.parse('REF1 B 1.0.20 1.0.19 idle 0');
  assert.deepEqual(p.sent,['?REF']);assert(p.el.gearSave.disabled);
  p.el.goHome.click();assert.equal(p.sent.at(-1),'!HOME');
  p.run('send('+JSON.stringify(commit)+')');assert.equal(p.sent.at(-1),'!HOME');
  p.parse(version);assert.equal(p.sent.at(-1),'?GEAR');p.el.goHome.click();
  assert.equal(p.sent.at(-1),'?GEAR');p.parse(unset);
  assert.equal(p.rows[5].ratio.value,'30');assert.equal(p.rows[5].direction.value,'-1');
  assert(p.el.enableMotor.disabled&&!p.el.gearFields.disabled&&p.el.gearSave.disabled);
  p.el.goRest.click();p.el.stop.click();assert.deepEqual(p.sent,['?REF','!HOME','?GEAR','!STOP'])
});
test('UNSET needs explicit approval and a fresh disabled read before the only write and verified readback',()=>{
  const p=fixture();p.read(unset);p.confirm();
  assert(!p.el.gearSave.disabled);p.el.gearSave.click();p.el.gearSave.click();
  assert.deepEqual(p.sent,['?REF','?GEAR','?GEAR']);
  p.parse(unset);assert.equal(p.sent.at(-1),commit);
  p.el.gearSave.click();p.el.goRest.click();assert.equal(p.sent.at(-1),commit);
  p.parse(saved);assert.equal(p.sent.at(-1),'?GEAR');assert.doesNotMatch(p.el.gearMsg.textContent,/已回读/);
  p.parse(saved);p.pass(5500);
  assert.match(p.el.gearMsg.textContent,/已回读.*重启/);assert(p.el.gearSave.disabled&&p.el.enableMotor.disabled);
  assert.deepEqual(p.sent,['?REF','?GEAR','?GEAR',commit,'?GEAR']);
  p.el.gearRead.click();p.parse(packet('GEAR1 1 SAFE '+geared));
  assert(!p.el.enableMotor.disabled&&p.el.gearSave.disabled);
  assert.match(p.el.profile.textContent,/J6 30∶1 反向/);assert(!p.run('gearBlocked()'));
  assert.equal(p.el.toAssist,undefined);
});
test('the six editable rows are signed only on the wire, acknowledgement expires on editing',()=>{
  const p=fixture(),initial=packet('GEAR1 3 SAFE '+original);
  p.read(initial);assert(!p.run('gearBlocked()'));
  const desired=[-1,100,30,-49,50,1];
  desired.forEach((v,i)=>{
    const {ratio,direction}=p.rows[i];
    ratio.value=String(Math.abs(v));ratio.oninput();direction.value=String(Math.sign(v));direction.onchange();
    assert(p.el.gearSave.disabled);p.confirm()
  });
  assert.match(p.el.gearChanges.textContent,/J1.*J2.*J3.*J4.*J5.*J6/);
  p.el.gearSave.click();p.parse(initial);
  assert.equal(p.sent.at(-1),packet('#GEAR 3 '+desired.join(',')+' ISO'));
  const ack=packet('GEAR1 4 REBOOT '+desired.join(','));
  p.parse(ack);p.parse(ack);assert.match(p.el.gearMsg.textContent,/已回读/);
  assert(!p.el.gearSafe.checked&&p.el.gearSafe.disabled)
});
test('strict numbers, signs, revision and check values',()=>{
  const p=fixture();p.read(unset);
  for(const v of ['','0','001','101','-1','1e1','1.5','+1',' 2']){
    const x=p.rows[0].ratio;x.value=v;x.oninput();p.confirm();assert(p.el.gearSave.disabled,v)
  }
  for(const s of ['GEAR1 0 SAFE '+geared,'GEAR1 3 UNSET '+geared,'GEAR1 1 BAD '+geared,
    'GEAR1 4294967296 SAFE '+geared,'GEAR1 01 SAFE '+geared,'GEAR1 1 SAFE 1,1,1,1,1',
    ...['0','-0','-101','01','+1',' 1','1.0','1,2'].map(v=>'GEAR1 2 SAFE 1,2,3,4,5,'+v)]){
    p.el.gearRead.click();p.parse(packet(s));assert(p.el.gearSave.disabled&&p.el.enableMotor.disabled,s)
  }
  p.el.gearRead.click();p.parse(unset.replace('E119','E118'));
  assert(!p.run('gear'));assert(p.el.gearSave.disabled)
});
test('busy, stale, hidden and maintenance do not permit a delayed write',()=>{
  for(const state of ['0 BUSY','1 BUSY','1 FAULT','1 REBOOT']){
    const p=fixture();p.read(packet('GEAR1 '+state+' '+geared));
    assert(p.el.gearFields.disabled&&p.el.gearSave.disabled);
    assert.equal(p.el.enableMotor.disabled,state!=='1 BUSY')
  }
  for(const action of ['busy','stale','edit','maintenance','timeout','hide','stop','disable','crc']){
    const p=fixture();p.read(unset);p.confirm();p.el.gearSave.click();
    if(action==='busy')p.parse(packet('GEAR1 0 BUSY '+geared));
    if(action==='stale')p.parse(packet('GEAR1 1 SAFE '+original));
    if(action==='edit'){p.rows[1].ratio.value='40';p.rows[1].ratio.oninput()}
    if(action==='maintenance')p.run('maintaining=true');
    if(action==='timeout')p.pass(2200);
    if(action==='hide')p.hide();
    if(action==='stop')p.el.stop.click();
    if(action==='disable')p.el.disableMotor.click();
    if(action==='crc')p.parse(unset.replace('E119','FFFF'));
    p.parse(unset);assert(!p.sent.includes(commit),action);assert(p.el.gearSave.disabled)
  }
});
test('lost or mismatched ACK and readback never cause automatic retries or successful status',()=>{
  for(const failure of ['error GEAR STALE','@rejected','@uart_error','late','stale','mismatch','logout']){
    const p=fixture();p.read(unset);p.confirm();p.el.gearSave.click();p.parse(unset);
    if(failure==='stale'){p.parse(saved);p.parse(unset)}
    else if(failure==='mismatch')p.parse(packet('GEAR1 1 REBOOT '+original));
    else if(failure==='late')p.pass(2300);
    else if(failure==='logout')p.run('leave("offline")');
    else p.parse(failure);
    p.parse(saved);p.parse(saved);assert.doesNotMatch(p.el.gearMsg.textContent,/已回读/);
    assert.equal(p.sent.filter(x=>x===commit).length,1);assert(p.el.gearSave.disabled);
    assert(!p.sent.some(x=>x.startsWith('!')))
  }
});

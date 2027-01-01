// node --test tests/network-ui.test.cjs  (only Node built-ins, no device or network)
'use strict';
const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const html=fs.readFileSync(path.join(__dirname,'../main/index.html'),'utf8');
const script=html.split('<script>')[1].split('</script>')[0];
const event={preventDefault(){}};
const tick=()=>new Promise(resolve=>setImmediate(resolve));
const response=(body,status=200)=>({ok:status===200,status,text:async()=>body,json:async()=>body});
const auto={ip4:'',mask4:'',gateway4:'',dns4:'',ip6:'',gateway6:'',domain:''};
const fixed={ip4:'192.168.1.15',mask4:'255.255.255.0',gateway4:'192.168.1.1',
  dns4:'192.168.1.1',ip6:'fd12:3456::15',gateway6:'fe80::1',domain:'arm.local'};
const factoryMdns='dummy-1234ab.local';
function network(profile=auto,extra={}){
  return {...fixed,ip6:['fe80::15',fixed.ip6],id:'0011221234ab',factoryMdns,
    mdns:profile.domain.endsWith('.local')?profile.domain:factoryMdns,
    domain:profile.domain,discovery:true,fingerprint:'a'.repeat(64),spki:'b'.repeat(64),profile,...extra};
}
class Element{
  constructor(tag,attrs=''){
    this.tag=tag;this.disabled=/\bdisabled\b/.test(attrs);this.hidden=/\bhidden\b/.test(attrs);
    this.checked=false;this.value=attrs.match(/ value="([^"]*)"/)?.[1]||'';this.textContent='';
  }
  set textContent(s){this.children=[];this.text=String(s)}
  get textContent(){return this.text+this.children.map(c=>c.textContent).join('')}
  setAttribute(k,v){this[k]=v}
  append(...children){this.children.push(...children)}
  get links(){return this.tag==='a'?[this.href]:this.children.flatMap(c=>c.links)}
}
function page(port=''){
  const el={},ops=[],packets=[],requests=[],sockets=[],queue=[];
  for(const [,tag,attrs] of html.matchAll(/<(\w+)( [^>]+)>/g)){
    const id=attrs.match(/ id="([^"]+)"/)?.[1],op=attrs.match(/ data-op="([^"]+)"/)?.[1];
    const node=new Element(tag,attrs);
    if(id)el[id]=node;
    if(op){node.dataset={op};ops.push(node)}
  }
  class Socket{
    constructor(url){assert.equal(url,'wss://[fd12:3456::15]'+(port?':'+port:'')+'/ws');sockets.push(this)}
    open(){this.readyState=1;this.onopen()}
    close(){if(this.readyState===3)return;this.readyState=3;this.onclose()}
    send(s){assert.equal(this.readyState,1);packets.push(s)}
  }
  const fetch=(url,options)=>{
    requests.push({url,...options});
    if(url==='/login'||url==='/logout')return response('OK');
    return queue.shift();
  };
  const document={getElementById:id=>el[id],createElement:tag=>new Element(tag),querySelectorAll:()=>ops};
  vm.runInNewContext(script,{document,TextEncoder,AbortSignal,crypto:require('node:crypto').webcrypto,
    setTimeout:cb=>setImmediate(cb),window:{addEventListener(){}},
    location:{hostname:'[fd12:3456::15]',port,host:'[fd12:3456::15]'+(port?':'+port:'')},fetch,WebSocket:Socket,setInterval(){},clearInterval(){}});
  async function login(data=response(network())){
    el.user.value='test';el.pwd.value='password';queue.push(data);
    await el.login.onsubmit(event);
    const client=sockets.at(-1);client.open();await tick();return client;
  }
  function arm(){el.still.checked=true;el.still.onchange()}
  function submit(){return el.netForm.onsubmit(event)}
  return {el,packets,requests,queue,login,arm,submit,sockets};
}

const status={model:'DUMMY-V2-PICO-D4',version:'4.0.0',slot:'ota_0',boot:2,valid:true,
  capacity:1966080,flash:4194304,heap:251000,free:78000,minimum:49000,trial:0,state:'idle',previous:''};
test('Wi-Fi trial blocks motion until explicitly confirmed',async()=>{
  const {el,packets,queue,login,requests}=page();
  await login();queue.push(response({...status,trial:155,state:'trial'}));
  await el.refreshSys.onclick();assert(!el.trialBox.hidden);assert(el.serviceActions.hidden);
  el.goHome.onclick();assert.deepEqual(packets,['?status']);el.stop.onclick();assert.equal(packets.at(-1),'!STOP\n');
  queue.push(response('confirmed'),response(status));
  await el.confirmWifi.onclick();assert(el.trialBox.hidden);
  assert.equal(requests.at(-2).url,'/api/wifi/confirm');
});
test('Wi-Fi replacement requires safety and uses byte limits',async()=>{
  const {el,queue,login,requests}=page();
  await login();queue.push(response(status));await el.refreshSys.onclick();
  el.ssid.value='测试';el.wifiPass.value='test1234';await el.tryWifi.onclick();
  assert.equal(requests.length,3);
  el.safety.checked=true;el.ssid.value='测'.repeat(11);await el.tryWifi.onclick();assert.equal(requests.length,3);
  el.safety.checked=true;el.ssid.value='test';queue.push(response('switching'));await el.tryWifi.onclick();
  assert.equal(requests.at(-1).url,'/api/wifi/try');assert.equal(requests.at(-1).body,'test\ntest1234');
  assert.equal(el.wifiPass.value,'');assert.match(el.note.textContent,/3 分钟/);
});
if(process.env.DUMMY_SIGNED_IMAGE)test('WebCrypto, chunk boundaries, reboot and verified reconnect',async()=>{
  const {el,requests,queue,login,packets,sockets}=page();
  await login();queue.push(response(status));await el.refreshSys.onclick();
  const data=Uint8Array.from(fs.readFileSync(process.env.DUMMY_SIGNED_IMAGE));
  el.firmware.files=[{name:'update.bin',size:data.length,arrayBuffer:async()=>data.buffer}];
  data[250]^=1;el.safety.checked=true;await el.upgrade.onclick();
  assert.match(el.serviceMsg.textContent,/损坏/);assert.equal(requests.length,3);data[250]^=1;
  data[110]^=1;el.safety.checked=true;await el.upgrade.onclick();
  assert.match(el.serviceMsg.textContent,/签名/);assert.equal(requests.length,3);data[110]^=1;
  queue.push(response('ready'));
  for(let i=160;i<data.length;i+=4096)queue.push(response('ok'));
  const version=Buffer.from(data.slice(24,56)).toString().split('\0')[0];
  queue.push(response('restarting'),response('ok'),response({...status,version,slot:'ota_1',boot:3}));
  el.safety.checked=true;await el.upgrade.onclick();
  assert(el.serviceMsg.textContent.includes('已验证 '+version));
  assert.equal(sockets.length,2);assert.equal(el.progress.value,100);
  const parts=requests.filter(r=>r.url==='/api/ota/chunk');
  assert.equal(parts.length,Math.ceil((data.length-160)/4096));
  parts.forEach((p,i)=>{assert.equal(p.headers['X-Offset'],String(i*4096));assert.equal(p.headers['X-Arm-Safe'],'isolated')});
  assert(Buffer.concat(parts.map(p=>Buffer.from(p.body))).equals(Buffer.from(data.slice(160))));
  assert.deepEqual(packets,['?status']);
});

test('authenticated addresses, mDNS, certificate and unchanged movement controls',async()=>{
  const {el,packets,requests,login}=page();
  assert(el.panel.hidden&&el.netFields.disabled&&el.certInfo.hidden);
  await login(response(network(fixed,{heapFree:81920,heapMin:61440,nvsAvailable:251})));
  assert.match(el.addresses.textContent,/80\.0 KiB.*60\.0 KiB.*251/);
  assert.deepEqual(requests.map(r=>r.url),['/login','/api/network']);
  assert.deepEqual(el.addresses.links,['https://192.168.1.15/','https://[fd12:3456::15]/','https://arm.local/']);
  assert.match(el.addresses.textContent,/fe80::15/);assert(!el.addresses.textContent.includes(factoryMdns));
  assert.match(el.brief.textContent,/arm\.local.*mDNS 已启动/);
  assert(!el.certInfo.hidden);assert(el.digests.textContent.includes(network().fingerprint));
  assert(el.digests.textContent.includes(network().spki));assert.match(html,/href="\/api\/cert" download="[^"]+\.pem"/);
  assert(!el.static4.hidden&&!el.static6.hidden&&!el.netFields.disabled&&el.saveNet.disabled);
  assert.deepEqual(packets,['?status']);
  el.stop.onclick();el.goHome.onclick();el.poseMode.checked=true;el.poseMode.onchange();el.goRest.onclick();
  assert.deepEqual(packets.slice(1),['!STOP\n','!HOME\n','&0,-73,180,0,0,0,10\n']);
  await el.logout.onclick();
  assert(el.panel.hidden&&el.certInfo.hidden&&el.netFields.disabled);
  assert.equal(el.digests.textContent+el.addresses.textContent+el.domain.value,'');
});

test('failed discovery, DNS and IPv6-only access, refresh, stale sessions',async()=>{
  const {el,login,queue,requests,arm,submit}=page();
  let finish;
  const old=await login(new Promise(resolve=>finish=resolve));
  assert(el.refreshNet.disabled&&el.netFields.disabled);
  old.close();
  await login(response(network({...auto,domain:'arm.example.org'},{ip4:'',discovery:false})));
  finish(response(network(fixed)));await tick();
  assert.match(el.addresses.textContent,/mDNS 未启动/);
  assert.deepEqual(el.addresses.links,['https://[fd12:3456::15]/','https://arm.example.org/']);
  assert(el.static4.hidden&&el.static6.hidden);
  arm();queue.push(response('',401));await el.refreshNet.onclick();
  assert(el.netFields.disabled&&!el.refreshNet.disabled&&el.saveNet.disabled&&!el.still.checked);
  assert(el.certInfo.hidden);assert.equal(el.digests.textContent,'');
  arm();await submit();assert.equal(requests.at(-1).url,'/api/network');
  queue.push(response(network()));await el.refreshNet.onclick();
  assert(!el.netFields.disabled&&el.saveNet.disabled&&!el.still.checked);
  assert(el.addresses.links.includes('https://'+factoryMdns+'/'));
});

test('confirmation, hidden static values, unchanged result and retry after server rejection',async()=>{
  const {el,login,queue,requests,arm,submit}=page();
  const client=await login(response(network(fixed)));
  await submit();assert.match(el.netMsg.textContent,/停稳/);assert.equal(requests.length,2);
  el.mode4.value=el.mode6.value=el.domain.value='';
  el.mode4.onchange();el.mode6.onchange();assert(el.static4.hidden&&el.static6.hidden);
  arm();queue.push(response('unchanged\n'));await submit();
  assert.equal(requests.at(-1).body,'\n'.repeat(6));assert.equal(client.readyState,1);
  assert.match(el.netMsg.textContent,/未更改.*无需重启/);
  assert(!el.netFields.disabled&&!el.still.checked&&el.saveNet.disabled&&!el.panel.hidden);
  for(const [status,msg] of [[400,/格式/],[403,/来源/],[500,/写入/],[401,/过期/]]){
    arm();queue.push(response('failed',status));await submit();
    assert.match(el.netMsg.textContent,msg);assert(!el.netFields.disabled&&el.saveNet.disabled);
  }
});

test('invalid static addresses and domains never reach the bridge',async()=>{
  const {el,login,requests,arm,submit}=page();
  await login(response(network(fixed)));arm();
  const invalid={
    ip4:['','127.0.0.1','192.168.1.256','192.168.1.01','192.168.1.255','192.168.1.0','224.0.0.1'],
    mask4:['','255.1.255.0','0.0.0.0','255.255.255.254','255.255.255.255'],
    gateway4:['192.168.1.0','192.168.2.1','192.168.1.15','192.168.1.255'],
    dns4:['abc','127.0.0.1','255.255.255.255'],
    ip6:['','[]','::','::1','[fd00::1','fd00:::1','fd00::1::2','fd00:0:0:0:0:0:0::1',
      'fe80::123','ff02::1','::ffff:ab12','[fd00::1]:443','fd00::1/64','fd00::1%3'],
    gateway6:['[fe80::1%3]','[fd12:3456:0:0::15]','fd12:3456:0:1::1','[]','::1','ff02::1'],
    domain:['arm','a.b.local','arm.local.','https://arm.local','arm.local:443','-a.org','a-.org',
      '123.4.5.6','arm..org','a'.repeat(64)+'.org','b.'.repeat(64)+'org','arm\n.local']
  };
  for(const [key,values] of Object.entries(invalid))for(const value of values){
    el[key].value=value;el.netMsg.textContent='';await submit();
    assert.equal(requests.length,2,key+' = '+value);assert(el.netMsg.textContent);
    el[key].value=fixed[key];
  }
});

for(const earlyClose of [true,false])test('restart with WSS close '+(earlyClose?'before':'after')+' HTTP response',async()=>{
  const {el,login,requests,queue,arm,submit}=page();
  const client=await login(response(network(fixed)));
  el.ip6.value=' [2001:db8::10] ';el.gateway6.value='[fe80::1]';el.domain.value=' New-Arm.LOCAL ';arm();
  let finish;queue.push(new Promise(resolve=>finish=resolve));
  const pending=submit();
  assert(el.netFields.disabled&&el.refreshNet.disabled&&el.saveNet.disabled&&el.logout.disabled&&el.change.disabled);
  arm();await submit();await el.refreshNet.onclick();
  assert.equal(requests.length,3);assert.equal(requests[2].url,'/network');
  assert.equal(requests[2].method,'POST');assert.equal(requests[2].headers['Content-Type'],'text/plain');
  assert.equal(requests[2].body,'192.168.1.15\n255.255.255.0\n192.168.1.1\n192.168.1.1\n2001:db8::10\nfe80::1\nnew-arm.local');
  if(earlyClose){client.close();assert(el.panel.hidden&&el.signin.disabled);assert.match(el.note.textContent,/正在确认/)}
  finish(response('saved; device restarting'));await pending;client.onclose();
  assert(el.panel.hidden&&!el.login.hidden&&!el.signin.disabled);
  assert.match(el.note.textContent,/已保存.*正在重启/);assert(!el.still.checked&&el.saveNet.disabled);
  assert.deepEqual(el.links.links,['https://192.168.1.15/','https://[2001:db8::10]/','https://new-arm.local/']);
});

test('return to factory mDNS with a separate DNS name and an in-prefix IPv6 gateway',async()=>{
  const {el,login,requests,queue,arm,submit}=page();
  await login(response(network(fixed)));
  el.mode4.value='';el.domain.value='arm.example.org';el.gateway6.value='[FD12:3456:0:0:0:0:0:1]';
  arm();queue.push(response('saved'));await submit();
  assert.equal(requests.at(-1).body,'\n\n\n\nfd12:3456::15\nFD12:3456:0:0:0:0:0:1\narm.example.org');
  assert.deepEqual(el.links.links,['https://[fd12:3456::15]/','https://arm.example.org/','https://'+factoryMdns+'/']);
  await login();assert.deepEqual(el.links.links,[]);
});

test('uncertain write requires a fresh read and survives a later disconnect',async()=>{
  const {el,login,queue,requests,arm,submit}=page();
  const client=await login();arm();queue.push(Promise.reject(new Error('offline')));await submit();
  assert(el.netFields.disabled&&!el.refreshNet.disabled);assert.match(el.netMsg.textContent,/无法确认/);
  arm();await submit();assert.equal(requests.length,3);
  client.close();assert.match(el.note.textContent,/无法确认/);
  assert.deepEqual(el.links.links,[]);
});

const ports={http:7080,https:7443,httpReady:true,httpsReady:true,httpOn:true,httpsOn:true};
test('independent views, dual IPv6 URLs and control handover',async()=>{
  const {login,el,queue,sockets,packets}=page('7443');
  const client=await login(response(network(fixed,{ports})));
  assert(!el.control.hidden&&el.net.hidden&&el.sys.hidden);
  el.toNet.onclick();assert(!el.net.hidden&&el.control.hidden&&el.sys.hidden);
  assert(!el.actions.hidden&&!el.stop.hidden&&el.enableMotor.hidden&&el.disableMotor.hidden);
  assert(el.addresses.links.includes('https://[fd12:3456::15]:7443/'));
  assert(el.addresses.links.includes('https://[fd12:3456::15]/'));
  queue.push(response(status));el.toSys.onclick();await tick();
  assert(!el.sys.hidden&&el.net.hidden&&el.control.hidden);
  assert.match(el.versionHint.textContent,/4\.0/);
  el.toControl.onclick();assert.equal(sockets.length,1);assert.deepEqual(packets,['?status']);
  client.onclose({code:4001});assert(el.panel.hidden&&!el.login.hidden);
  assert.match(el.note.textContent,/其他控制端/);
});
test('separate port settings, validation, safety and restart destinations',async()=>{
  for(const enabled of [true,false]){
    const {login,el,queue,requests}=page('7443');
    await login(response(network(fixed,{ports})));el.toNet.onclick();
    await el.portForm.onsubmit(event);assert.equal(requests.length,2);
    el.portSafe.checked=true;el.portSafe.onchange();
    for(const invalid of ['443','80','0','65536','+3','010','7443']){
      el.httpPort.value=invalid;await el.portForm.onsubmit(event);assert.equal(requests.length,2);
    }
    el.httpPort.value='8080';el.httpsPort.value='8443';el.httpsOn.checked=enabled;
    queue.push(response('saved; device restarting'));await el.portForm.onsubmit(event);
    const req=requests.at(-1);assert.equal(req.url,'/ports');
    assert.equal(req.body,'1\n'+Number(enabled)+'\n8080\n8443');assert.equal(req.headers['X-Arm-Safe'],'isolated');
    assert.equal(el.links.links.length,enabled?2:1);
    if(enabled)assert.equal(el.links.links[1],'https://[fd12:3456::15]:8443/');
    assert.equal(el.links.links[0],'https://[fd12:3456::15]/');
  }
});
test('Wi-Fi trial goes directly to maintenance',async()=>{
  const {login,el,queue}=page();
  const done=login(response(network(auto,{trial:true,ports})));
  queue.push(response({...status,state:'trial',trial:90}));
  await done;assert(!el.sys.hidden&&el.control.hidden&&el.net.hidden);
  el.toControl.onclick();assert(el.control.hidden);
});

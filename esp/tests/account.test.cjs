const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const html=fs.readFileSync(require('node:path').join(__dirname,'../main/index.html'),'utf8');
const el=()=>({value:'',textContent:'',append(){},setAttribute(){}});
const ids=Object.fromEntries([...html.matchAll(/ id="([^"]+)"/g)].map(m=>[m[1],el()]));
let posted=[],memory=new Map();
const ctx=vm.createContext({document:{getElementById:id=>ids[id],createElement:el,querySelectorAll:()=>[]},
  TextEncoder,window:{addEventListener(){}},clearInterval(){},AbortSignal,
  localStorage:{getItem:k=>memory.get(k),setItem:(k,v)=>memory.set(k,v)},
  fetch:async(path,o)=>{posted.push([path,o.body]);return {ok:true}}});
vm.runInContext(html.split('<script>')[1].split('</script>')[0],ctx);
assert.equal(ids.user.value,'admin');
assert.equal(ids.pwd.value,'');
vm.runInContext('openSocket=()=>{}',ctx);
(async()=>{
  for(const [before,after,pass] of [['a','另一名',''],['张','张','a'],['Y','测'.repeat(21)+'A','x'.repeat(64)]]){
    ids.user.value=before;ids.pwd.value='p';
    await ids.login.onsubmit({preventDefault(){}});
    assert.deepEqual(posted.pop(),['/login',before+'\np']);
    assert.equal(ids.editUser.value,before);
    ids.editUser.value=after;ids.old.value='p';ids.next.value=pass;
    await ids.change.onclick();
    assert.deepEqual(posted.pop(),['/account','p\n'+after+'\n'+pass]);
    assert.equal(ids.user.value,after);assert.equal(ids.old.value,'');assert.equal(ids.next.value,'');
    assert.equal(memory.size,1);assert.equal(memory.get('dummy-user'),after);
  }
  ids.editUser.value='测'.repeat(22);ids.old.value='p';await ids.change.onclick();assert.equal(posted.length,0);
  ids.editUser.value='z';ids.next.value='x'.repeat(65);await ids.change.onclick();assert.equal(posted.length,0);
  console.log('Account prefill, update payloads, UTF-8 byte limits, password clearing passed');
})().catch(e=>{console.error(e);process.exitCode=1});

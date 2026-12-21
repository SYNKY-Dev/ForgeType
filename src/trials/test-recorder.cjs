const fs=require('node:fs'), vm=require('node:vm'), assert=require('node:assert/strict'), {resolveObjectURL}=require('node:buffer');
const html=fs.readFileSync(require('node:path').join(__dirname, process.argv[2]==='short'?'extra-60.html':'record.html'),'utf8'); const js=html.split('<script>')[1].split('</script>')[0];
const short=process.argv[2]==='short';
const items={};function id(k){assert.ok(html.includes('id="'+k+'"'));return items[k]??={style:{},value:"",
 focus(){doc.activeElement=this;this.onfocus?.()},blur(){doc.activeElement=null;this.onblur?.()},
 replaceChildren(){this.options=[]},add(option){this.options.push(option)}}}
const doc={getElementById:id,hidden:false,hasFocus:()=>true,addEventListener(){}};
let graph;
let stopped=0,opened=0,worklet;
class AudioContext{
 constructor(){
  this.state='running';this.sampleRate=48000;
  this.audioWorklet={addModule:async url=>{
   assert.ok(url.startsWith('data:text/javascript'));
   graph={currentFrame:48000,registerProcessor:(n,w)=>worklet=w,AudioWorkletProcessor:class{}};
   vm.runInNewContext(decodeURIComponent(url.slice(url.indexOf(',')+1)),graph);
  }};
 }
 get currentTime(){return graph.currentFrame/this.sampleRate}
 async resume(){} async close(){}
 createMediaStreamSource(){return {connect(node){return node},disconnect(){}}}
 createGain(){return {...this.createMediaStreamSource(),gain:{value:1}}}
}
const stream={getTracks:()=>[{stop(){stopped++}}],getAudioTracks:()=>[{getSettings:()=>({})}]};
const c={Option:class {constructor(label,value){this.value=value;this.label=label}}, AudioContext, AudioWorkletNode:class{constructor(){this.port={}} connect(node){return node}disconnect(){}}, navigator:{mediaDevices:{getUserMedia:async o=>{assert.equal(o.video,false);assert.equal(o.audio.noiseSuppression,false);if(opened===1)assert.equal(o.audio.deviceId.exact,'second');opened++;return stream},enumerateDevices:async()=>['first','second'].map(i=>({kind:'audioinput',deviceId:i,label:i}))}},document:{getElementById:id},window:{addEventListener(){}},Blob,URL,performance,crypto:require("crypto").webcrypto,clearInterval,setInterval};
c.document=doc;c.TextEncoder=TextEncoder;c.performance={now:()=>5000+graph.currentFrame/48};
vm.createContext(c);const run=s=>vm.runInContext(s,c);run(js);
function render(w,b){w.process([[b]]);graph.currentFrame+=b.length}
function down(props={}){
 id('typing').onkeydown({isTrusted:true,timeStamp:c.performance.now(),...props,
   get key(){throw Error('key contents accessed')},get code(){throw Error('physical key accessed')}});
}
(async()=>{
assert.equal(opened,0);
const probe=()=>{const w=new worklet(), tap=run("tap");w.port={postMessage:b=>tap.port.onmessage({data:b})};for(let i=0;i<64;i++)render(w,new Float32Array(128).fill(.25));return w};
await id('go').onclick();
const deliver=run('tap').port.onmessage;
const send=e=>deliver(short?e:{data:e});
const silent=new Float32Array(2048);
for(let k=0;k<200;k++)send({data:silent});
assert.ok(id('begin').disabled);
id('begin').onclick();assert.ok(!run('running'));
probe();assert.ok(!id('begin').disabled);
for(let k=0;k<100;k++)send({data:silent});
assert.ok(id('begin').disabled);
probe();assert.equal(run('running'),false);assert.equal(run('n'),0);assert.equal(id('begin').disabled,false);assert.equal(id('signal').style.width,'80%');
id('device').value='second';await id('device').onchange();assert.equal(stopped,1);assert.equal(id('device').value,'second');id('cancel').onclick();assert.equal(stopped,2);
await id('go').onclick();probe();id('begin').onclick();assert.equal(run('running'),true);const cutoff=process.argv[2]==='short'?4:12;
for(let k=0;k<Math.ceil(cutoff*48000/2048);k++)run(short?'receive(new Float32Array(2048))':'receive(new Float32Array(2048),startFrame+n)');
assert.ok(!run('running'));assert.match(id('error').textContent,/무음/);assert.equal(stopped,3);
await id('go').onclick();probe();id('begin').onclick();
if(!short){
 run('receive(new Float32Array(6*sr),startFrame)');graph.currentFrame+=6*48000;down();
 assert.equal(run('presses.length'),1);
}
id('stop').onclick();assert.equal(stopped,4);
if(!short){down();assert.equal(run('presses.length'),0);assert.equal(id('typing').value,'')}
await id('go').onclick();const w=probe();
if(!short){down();render(w,new Float32Array(128).fill(.25))}
id('begin').onclick();assert.equal(run('running'),true);
if(process.argv[2]==='short'){
const b=new Float32Array(128).fill(.002);
for(let i=0;i<22512;i++){w.process([[b]]);if(i===8000)assert.equal(run('phase'),1);if(i===16000)assert.equal(run('phase'),2)}
assert.equal(run("n===2880000&&!running"),true);assert.equal(stopped,5);
const wav=resolveObjectURL(id('wav').href);assert.equal(wav.size,5760044);console.log('PASS: 60s WAV, 3 stages, mic off');

return;
}
for(const [time,kind,i] of [[0,'idle',-1],[5,'type',0],[12,'rest',0],[77,'type',9],[85,'break',-1],[95,'type',10],[167,'type',19],[175,'end',-1]]){
 const state=run('state('+time+')');assert.equal(state[0],kind);assert.equal(state[3],i);
}
assert.equal(run('new Set(phrases).size'),20);
const type=new vm.Script("if(phase.startsWith('type'))$('typing').value=phase==='type4'?'다르게 입력':phrases[Number(phase.slice(4))];");
const b=new Float32Array(128).fill(.002);
const origin=graph.currentFrame;
const expected=[];
down();assert.equal(run('presses.length'),0);
for(let i=0;i<67516;i++){
 if(i%16===0)type.runInContext(c);
 if(i===2250){
  // A pulse at 6.000 s. Dispatch 512 frames later and keep the original timestamp.
  const pulse=b.slice();pulse[0]=.75;render(w,pulse);continue;
 }
 if(i===2254){
  down({isComposing:true,timeStamp:c.performance.now()-512/48});expected.push(288000);
  for(const flags of [{repeat:true},{ctrlKey:true},{altKey:true},{metaKey:true},{isTrusted:false}])down(flags);
  doc.hidden=true;down();doc.hidden=false;
  id('typing').blur();down();id('typing').focus();
  assert.equal(run('presses.length'),1);
  down({isComposing:true});expected.push(graph.currentFrame-origin);
  // DOM time advances within the same audio quantum. A fresh graph reading
  // per event used to put this key before the one dispatched above.
  const now=c.performance.now;
  c.performance.now=()=>now()+1.2;
  down({timeStamp:now()+1});expected.push(graph.currentFrame-origin+48);
  c.performance.now=now;
 }
 if(i===90*375){down();assert.equal(run('presses.length'),12)}
 if((i>=14*375&&i<85*375&&(i-14*375)%(8*375)===0)||(i>=96*375&&i<175*375&&(i-96*375)%(8*375)===0)){down();expected.push(graph.currentFrame-origin)}
 if(i===179*375)down(); // Last two seconds are quiet, no extra prompt.
 render(w,b);
}
assert.equal(run("n===8640000&&!running&&answers.length===20&&answers.every((v,i)=>i===4?v==='다르게 입력':v===phrases[i])"),true);assert.equal(stopped,5);
const wav=resolveObjectURL(id('wav').href);assert.equal(wav.size,17280044); const buf=Buffer.from(await wav.arrayBuffer());assert.equal(buf.readUInt32LE(24),48000); assert.equal(buf.readUInt16LE(22),1); assert.equal(buf.readUInt16LE(34),16); assert.equal(buf.readInt16LE(44),66);
const key=await resolveObjectURL(id('key').href).text();assert.equal(key.split('\r\n')[4],'A05  다르게 입력');assert.match(key,/B10  /);assert.equal(key.trim().split('\r\n').length,20);
down();assert.equal(run('presses.length'),22);
const csv=await resolveObjectURL(id('times').href).text();
const [header,...lines]=csv.trim().split('\r\n');
assert.equal(header,'section,press_index,wav_sample,wav_ms,section_ms');
assert.equal(lines.length,expected.length);
lines.forEach((s,i)=>{
 const [part,...values]=s.split(',');
 const [ordinal,sample,ms,elapsed]=values.map(Number),q=Math.max(i-2,0);
 assert.equal(part,(q<10?'A':'B')+String(q%10+1).padStart(2,'0'));assert.equal(ordinal,i<3?i+1:1);
 assert.equal(sample,expected[i]);assert.ok(Math.abs(sample/48-ms)<.001);
 assert.ok(Math.abs(ms-((q<10?5:95)+(q%10)*8)*1000-elapsed)<.001);
});
assert.equal(buf.readInt16LE(44+expected[0]*2),24575);
assert.match(id('quality').textContent,/A 10\/10개.*B 10\/10개/);
assert.match(id('quality').textContent,/끊긴/);
const zip=Buffer.from(await resolveObjectURL(id('bundle').href).arrayBuffer());
assert.equal(zip.readUInt32LE(zip.length-22),0x06054b50);
assert.equal(zip.readUInt16LE(zip.length-12),2);
let off=0;
for(const [name,bytes] of [['raw-05.wav',buf],['timing-05-private.csv',Buffer.from(csv)]]){
 assert.equal(zip.readUInt32LE(off),0x04034b50);
 assert.equal(zip.readUInt32LE(off+18),bytes.length);
 assert.equal(zip.readUInt32LE(off+14),require('node:zlib').crc32(bytes));
 assert.equal(zip.subarray(off+30,off+30+name.length).toString(),name);
 off+=30+name.length;assert.ok(zip.subarray(off,off+bytes.length).equals(bytes));off+=bytes.length;
}
assert.equal(zip.readUInt32LE(zip.length-6),off);
assert.ok(!zip.includes(Buffer.from('다르게 입력')));
for(const [idName,first] of [['ab',0],['ba',10]]){
 const bytes=Buffer.from(await resolveObjectURL(id(idName).href).arrayBuffer());
 assert.equal(bytes.readUInt16LE(bytes.length-12),3);
 let pos=0;
 for(const name of ['examples.wav','examples.txt','test.wav']){
  assert.equal(bytes.subarray(pos+30,pos+30+name.length).toString(),name);
  const size=bytes.readUInt32LE(pos+18),start=pos+30+name.length;
  const file=bytes.subarray(start,start+size);
  assert.equal(bytes.readUInt32LE(pos+14),require('node:zlib').crc32(file));
  if(name.endsWith('wav')){
   assert.equal(size,80*48000*2+44);
   const index=name==='examples.wav'?first:10-first;
   const begin=44+(index?95:5)*48000*2;
   assert.ok(file.subarray(44).equals(buf.subarray(begin,begin+size-44)));
  }else{
   const lines=file.toString().trim().split('\r\n');
   assert.equal(lines.length,10);
   lines.forEach((line,i)=>assert.equal(line.slice(4),run('answers['+(first+i)+']')));
  }
  pos=start+size;
 }
 assert.equal(pos,bytes.readUInt32LE(bytes.length-6));
}
// Exercise a discontinuity and the legacy double-buffer timing path.
await id('go').onclick();probe();id('begin').onclick();
run('receive(new Float32Array(2048),startFrame);receive(new Float32Array(2048),startFrame+n+128)');
assert.equal(run('running'),false);assert.match(id('error').textContent,/끊겨/);
const legacy={}, delivered=[];
run('initLevel')(legacy,p=>delivered.push(p.firstFrame));
legacy.onaudioprocess({inputBuffer:{getChannelData:()=>silent},playbackTime:1+4096/48000});
assert.deepEqual(delivered,[48000]);
console.log('PASS: synthetic AudioWorklet, preview exclusion, restart, 20 answers, 180s WAV, delayed IME event aligned with pulse, scope, repeat suppression, ZIP and separate answers.');
})().catch(e=>{console.error(e);process.exit(1)});

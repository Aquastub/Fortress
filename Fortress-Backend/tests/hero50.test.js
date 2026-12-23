const {test}=require('node:test');const assert=require('node:assert/strict');
const fs=require('node:fs'),os=require('node:os'),path=require('node:path');
const learn=require('../src/util/heroScreenshot50'),catalog=require('../src/util/heroPairCatalog.json');
const {availableClassMask}=require('../src/util/heroSlots47');
const v=require('../src/util/heroVariants');
const portraits=require('../../tools/hero50/portraits');
test('class recovery mask preserves unlock requirements and owned heroes',()=>{
 assert.equal(availableClassMask({}),0);
 assert.equal(availableClassMask({a:{templateId:'MyFortBuilding.building_militaryhq',attributes:{level:1}},b:{templateId:'MyFortBuilding.building_techlab',attributes:{level:0}},c:{templateId:'Hero.class_outlander'}}),9);
 assert.equal(availableClassMask(Object.fromEntries(['militaryhq','techlab','dojo','survivalbunker'].map((x,i)=>[i,{templateId:'MyFortBuilding.building_'+x,attributes:{level:5}}]))),15);
});
test('pictured roster learns only actual body/head pairs, including observed substitutions, without mutating profile',()=>{
 const ids=v.pool('Hero.class_outlander',2).filter(id=>catalog[id][0]==='F_SML_Scavenger');
 const first=ids[0], second=ids.find(id=>catalog[id][1]!==catalog[first][1]);assert.ok(first&&second);
 const hero=(name,id)=>({templateId:'Hero.class_outlander',attributes:{hero_name:name,ot65_variant:id}});
 const items={a:hero('Summer “Bees” Rodriguez',first),b:hero('unrelated',second)};
 const before=JSON.stringify(items),report=new Map([[first,{resolved:new Set([second])}]]);
 assert.deepEqual([...learn.observedPairs(items,report)],[catalog[second].join('|')]);
 const dir=fs.mkdtempSync(path.join(os.tmpdir(),'hero50-'));const f=path.join(dir,'pairs.txt');
 try{assert.deepEqual(learn.learn(items,report,f),[catalog[second].join('|')]);assert.deepEqual(learn.learn(items,report,f),[]);assert.equal(JSON.stringify(items),before);assert.ok(fs.readFileSync(f,'utf8').includes(catalog[second].join('|')));}finally{fs.rmSync(dir,{recursive:true,force:true});}
});
function fixture(header=20,flags=64){const start=400+header,b=Buffer.alloc(start+portraits.bytes+40);b.writeUInt32LE(0x9e2a83c1,0);b.write('PF_DXT5\0',100);b.writeUInt32LE(flags,400);b.writeInt32LE(portraits.bytes,404);b.writeInt32LE(portraits.bytes,408);b.fill(0x33,start,start+portraits.bytes);b.writeInt32LE(168,start+portraits.bytes);b.writeInt32LE(168,start+portraits.bytes+4);return {b,start};}
test('all eight class/gender portraits use bounded, format-verified payload replacement',()=>{
 const payload=fs.readFileSync(path.resolve(__dirname,'../../tools/hero50/unknown-portrait.bc3'));assert.equal(portraits.paths.length,8);assert.equal(new Set(portraits.paths).size,8);
 for(const h of [16,20]){const {b,start}=fixture(h);assert.equal(portraits.locateMip(b),start);const r=portraits.replace(b,payload);assert.equal(r.length,b.length);assert.deepEqual(r.subarray(0,start),b.subarray(0,start));assert.deepEqual(r.subarray(start+payload.length),b.subarray(start+payload.length));assert.deepEqual(r.subarray(start,start+payload.length),payload);}
 assert.throws(()=>portraits.replace(fixture(20,1).b,payload));const {b}=fixture();b.write('PF_DXT1\0',100);assert.throws(()=>portraits.replace(b,payload));
 const index={entries:portraits.paths.map(name=>({name}))};assert.equal(portraits.buildEntries({readEntry:()=>fixture().b},0,index).length,8);assert.throws(()=>portraits.buildEntries({readEntry:()=>fixture().b},0,{entries:index.entries.slice(1)}));
});

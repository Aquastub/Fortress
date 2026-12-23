const {test}=require('node:test');
const assert=require('node:assert/strict');
const v=require('../src/util/heroVariants');
const render=require('../src/util/heroRender45');
const pairs=require('../src/util/heroPairCatalog.json');
const accessories=require('../src/util/heroAccessories42.json');
const raw=require('../src/util/heroRaw43.json');
const meshes=require('../src/util/heroBodyMeshes45.json');
const create=require('../src/routes/mcp/client/CreateHero');
const t='Hero.class_commando';
const base='commando_1_MPR_M_Med_Soldier_Skinned_M_M_Head_01';
const soldier='commando_2_F_Med_Soldier_01_F_Med_Head1';
const empty=new Map();
const key=id=>v.recruitmentKey(id,empty);
const pair=id=>v.recruitmentPair(id,empty);
function pick(g,used,observations=empty){return v.pickUnused(t,g,used,()=>0,observations);}
test('male soldiers automatically advance to a new face after all three eligible body families are owned',()=>{
    const used=new Set();for(let i=0;i<3;i++)used.add(pick(1,used));
    const bodies=new Set([...used].map(v.modelFamily)), faces=new Set([...used].map(pair));
    assert.equal(bodies.size,3);const next=pick(1,used);assert.ok(next);
    assert.ok(bodies.has(v.modelFamily(next)));assert.ok(!faces.has(pair(next)));assert.ok(!accessories[next]);
});
test('female soldier recruitment does not fail after the first body/head',async()=>{
    const p={items:{first:{templateId:t,attributes:{gender:2,ot65_variant:soldier},quantity:1}},stats:{attributes:{}},markModified(){},async save(){this.saved=true;}};
    const req={body:{heroName:'Next soldier',gender:2,heroTemplateId:t},mcp:{profileChanges:[]}};
    await create.handle(req,{status(n){throw Error('unexpected status '+n);}},p);
    const id=Object.entries(p.items).find(([id])=>id!=='first')[1].attributes.ot65_variant;
    assert.ok(p.saved);assert.notEqual(key(id),key(soldier));assert.ok(accessories[id]);
});
test('known alternate-head fallback reserves its resolved head and skips the failed candidate and aliases',()=>{
    const base='commando_1_M_Med_Soldier_01_M_M_Head_01';
    const other=v.pool(t,1).find(id=>!accessories[id]&&!raw[id]&&v.modelFamily(id)===v.modelFamily(base)&&pairs[id][1]!==pairs[base][1]);
    assert.ok(other);
    const report=render.parse(`${base}|${other}|${meshes[pairs[base][0]]}`);
    // Occupy all appearances except the failed request, its aliases, and its resolved base.
    const used=new Set(v.pool(t,1).filter(id=>pair(id)!==pair(base)&&key(id)!==key(other)));
    used.add(base);
    assert.equal(pick(1,used,report),null);
    const withoutOwner=new Set([...used].filter(id=>id!==base));
    assert.equal(v.recruitmentKey(pick(1,withoutOwner,report),report),key(other));
});
test('an accessory that visibly falls back to default is skipped, including when its nominal ID is unused',()=>{
    const alias=v.pool(t,2).find(id=>accessories[id]&&key(id)!==key(soldier));
    const report=render.parse(`${alias}|${soldier}|${meshes[pairs[soldier][0]]}`);
    const used=new Set(v.pool(t,2).filter(id=>key(id)!==key(alias)));
    assert.equal(pick(2,used,report),null);
    assert.ok(pick(2,new Set([soldier]),report)!==alias);
});
test('confirmed distinct raw mesh opens an additional slot, but unknown or rejected raw mesh does not',()=>{
    const id='commando_2__raw43_SK_Female_Commando_Cine';
    const used=new Set(v.pool(t,2).filter(x=>!raw[x]));
    assert.equal(pick(2,used),null);
    const verified=render.parse(`${id}|${id}|${raw[id].mesh.split('.').pop()}`);
    assert.equal(pick(2,used,verified),id);
    used.add(id);assert.equal(pick(2,used,verified),null);
    const rejected=render.parse(`${id}|${soldier}|${meshes[pairs[soldier][0]]}`);
    assert.equal(pick(2,used,rejected),null);
});
test('unknown native fallback reserves the full actual family instead of treating guesses as unique',()=>{
    const other=v.pool(t,1).find(id=>!accessories[id]&&!raw[id]&&v.modelFamily(id)!==v.modelFamily(base));
    const report=render.parse(`${base}|native|${meshes[pairs[other][0]]}`);
    const used=new Set(v.pool(t,1).filter(id=>v.modelFamily(id)!==v.modelFamily(other)));used.add(base);
    assert.equal(pick(1,used,report),null);
});

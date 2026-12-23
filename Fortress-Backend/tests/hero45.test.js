const {test}=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const os=require('node:os');
const path=require('node:path');
const variants=require('../src/util/heroVariants');
const render=require('../src/util/heroRender45');
const pairs=require('../src/util/heroPairCatalog.json');
const raw=require('../src/util/heroRaw43.json');
const accessories=require('../src/util/heroAccessories42.json');
const bodyMeshes=require('../src/util/heroBodyMeshes45.json');
const template='Hero.class_commando';
const proto='commando_1_MPR_M_Med_Soldier_Skinned_M_M_Head_01';
const regular='commando_1_M_Med_Soldier_01_M_M_Head_01';
const naked='commando_1_MPR_M_Med_Soldier_Naked_M_M_Head_01';
const candidates=variants.pool(template,1);
test('all 24 authored body definitions have distinct mesh names from extracted packages',()=>{
    assert.equal(Object.keys(bodyMeshes).length,24);
    assert.equal(new Set(Object.values(bodyMeshes).map(s=>s.toLowerCase())).size,24);
    assert.ok(Object.values(pairs).every(([body])=>Object.hasOwn(bodyMeshes,body)));
});
test('proto Jonesy is skipped until every other body family has been offered',()=>{
    const family=variants.modelFamily(proto);
    const copies=candidates.filter(id=>variants.modelFamily(id)===family);
    assert.ok(copies.length>20);assert.ok(copies.some(id=>accessories[id]));
    assert.ok(new Set(copies.map(id=>pairs[id][1])).size>1);
    const used=new Set([proto]);
    for(let i=0;i<3;i++){
        const picked=variants.pickUnused(template,1,used,()=>0,new Map());
        assert.ok(picked);assert.notEqual(variants.modelFamily(picked),family);used.add(picked);
    }
    const next=variants.pickUnused(template,1,used,()=>0,new Map());assert.ok(next);assert.ok(!new Set([...used].map(id=>variants.recruitmentKey(id))).has(variants.recruitmentKey(next)));
    used.delete(proto);
    assert.equal(variants.modelFamily(variants.pickUnused(template,1,used,()=>0,new Map())),family);
});
test('actual rendered substitution reserves both the assigned and visible family; excludes known bad candidate',()=>{
    const report=render.parse(`${naked}|${regular}|${bodyMeshes.M_Med_Soldier_01}\n`);
    assert.ok(report.get(naked).mismatched);
    const occupied=render.occupied(new Set([naked]),report);
    assert.ok(occupied.has(variants.modelFamily(naked)));assert.ok(occupied.has(variants.modelFamily(regular)));
    assert.equal(render.eligible(regular,occupied,report),false);
    assert.equal(render.eligible(naked,new Set(),report),false);
    const alias=Object.keys(pairs).find(id=>id.startsWith(naked+'__a'));
    assert.ok(!candidates.includes(alias));
    assert.ok(alias);assert.equal(render.eligible(alias,new Set(),report),false);
    const picked=variants.pickUnused(template,1,new Set([naked]),()=>0,report);
    assert.ok(picked);assert.ok(!occupied.has(variants.modelFamily(picked)));
});
test('actual mesh mismatch is detected even if native reports the requested ID',()=>{
    const report=render.parse(`${naked}|${naked}|${bodyMeshes.M_Med_Soldier_01}`);
    assert.ok(report.get(naked).mismatched);
    assert.ok(render.occupied(new Set([naked]),report).has(variants.modelFamily(regular)));
});
test('raw candidate and fallback share a family; rejected raw candidate cannot be chosen',()=>{
    for(const [id,r] of Object.entries(raw)){
        const good=render.parse(`${id}|${id}|${r.mesh.split('.').pop()}`);
        assert.equal(good.get(id).mismatched,false);
        assert.equal(render.eligible(r.fallback,render.occupied(new Set([id]),good),good),false);
        const bad=render.parse(`${id}|${r.fallback}|${bodyMeshes[pairs[r.fallback][0]]}`);
        assert.ok(bad.get(id).mismatched);assert.equal(render.eligible(id,new Set(),bad),false);
        assert.equal(render.eligible(r.fallback,new Set(),bad),true);
        const hidden=render.parse(`${id}|${id}|${bodyMeshes[pairs[r.fallback][0]]}`);
        assert.ok(hidden.get(id).mismatched);
    }
});
test('actual report loads immediately, tolerates malformed lines and reserves native default',()=>{
    const tmp=fs.mkdtempSync(path.join(os.tmpdir(),'hero45-'));const f=path.join(tmp,'hero-render45.txt');
    try{
        assert.equal(render.read(f).size,0);
        fs.writeFileSync(f,`bad|line|here\n${naked}|native|${bodyMeshes.M_Med_Soldier_01}\n${proto}|${proto}|`);
        const report=render.read(f);assert.equal(report.size,1);assert.ok(report.get(naked).mismatched);
        assert.ok(render.occupied(new Set([naked]),report).has(variants.modelFamily(regular)));
        fs.appendFileSync(f,`${bodyMeshes.MPR_M_Med_Soldier_Skinned}\n`);
        assert.equal(render.read(f).get(proto).mismatched,false);
    }finally{fs.rmSync(tmp,{recursive:true,force:true});}
});
test('an accessory that falls back to its own body does not block the valid base',()=>{
    const alias=candidates.find(id=>id.startsWith(proto+'__a'));
    assert.ok(alias);
    const report=render.parse(`${alias}|${proto}|${bodyMeshes.MPR_M_Med_Soldier_Skinned}`);
    assert.equal(report.get(alias).mismatched,false);assert.equal(render.eligible(proto,new Set(),report),true);
    assert.equal(render.eligible(proto,render.occupied(new Set([alias]),report),report),false);
});
test('a cross-body fallback disables unverified aliases of that family, not a separately confirmed body',()=>{
    const other=Object.keys(pairs).find(id=>variants.modelFamily(id)===variants.modelFamily(naked)&&id!==naked&&!accessories[id]);
    assert.ok(other);
    const bad=render.parse(`${naked}|${regular}|${bodyMeshes.M_Med_Soldier_01}`);
    assert.equal(render.eligible(other,new Set(),bad),false);
    assert.ok(render.occupied(new Set([other]),bad).has(variants.modelFamily(regular)));
    const mixed=render.parse(`${naked}|${regular}|${bodyMeshes.M_Med_Soldier_01}\n${other}|${other}|${bodyMeshes.MPR_M_Med_Soldier_Naked}`);
    assert.equal(render.eligible(other,new Set(),mixed),true);
    assert.equal(render.occupied(new Set([other]),mixed).has(variants.modelFamily(regular)),false);
});

const {test}=require('node:test');const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path');
const variants=require('../src/util/heroVariants');
const pairs=require('../src/util/heroPairCatalog.json');const raw=require('../src/util/heroRaw43.json');
const audit=require('../../tools/hero43-raw-audit.json');
const create=require('../src/routes/mcp/client/CreateHero');
const groups=['commando','constructor','ninja','outlander'];
test('all 8 extracted raw mesh records have exact native paths, stable IDs and compatible authored fallback class/gender',()=>{
    const source=fs.readFileSync(path.resolve(__dirname,'../../src/gameserver/hero_variants.h'),'utf8');
    assert.equal(Object.keys(raw).length,8);
    for(const [id,r] of Object.entries(raw)){
        const [c,g]=id.split('_'),gender=+g;
        assert.equal(variants.pool('Hero.class_'+c,gender).includes(id),require('../src/util/heroVisual49').allowed(id));
        assert.ok(variants.valid('Hero.class_'+c,gender,id));
        assert.ok(variants.valid('Hero.class_'+c,gender,r.fallback));
        assert.ok(!variants.valid('Hero.class_'+c,3-gender,id));
        assert.deepEqual(pairs[id],pairs[r.fallback]);assert.equal(variants.bodyKey(id),r.mesh);
        assert.ok(source.includes(`{"${id}",`));assert.ok(source.includes(`L"${r.mesh}"`));
        const record=audit.candidates.find(x=>x.id===id);assert.ok(record?.sha256?.length===64);
    }
    assert.ok(audit.candidates.some(x=>x.package.includes('Marketing_Screenshots')&&!x.id));
    assert.ok(audit.phantom.strings.includes('FortHeroType'));assert.equal(variants.pool('Hero.class_phantom',2).length,0);
});
test('unverified raw candidates share the fallback appearance and cannot bypass its reservation',()=>{
    for(const [id,r] of Object.entries(raw)){
        const [c,g]=id.split('_'),t='Hero.class_'+c,gender=+g;
        assert.equal(variants.modelFamily(id),variants.modelFamily(r.fallback));
        if(!require('../src/util/heroVisual49').allowed(id))continue;
        const occupied=new Set(variants.pool(t,gender).filter(x=>variants.modelFamily(x)!==variants.modelFamily(id)));
        assert.equal(variants.modelFamily(variants.pickUnused(t,gender,occupied,()=>0)),variants.modelFamily(id));
        occupied.add(r.fallback);const next=variants.pickUnused(t,gender,occupied);assert.notEqual(next,id);if(next)assert.notEqual(variants.recruitmentKey(next),variants.recruitmentKey(id));
    }
});
test('raw disable removes new candidates from automatic selection, not from saved ID validation',()=>{
    const previous=process.env.OT65_RAW_HEROES;try{
        process.env.OT65_RAW_HEROES='0';let count=0;
        for(const c of groups)for(const g of [1,2]){const p=variants.pool('Hero.class_'+c,g);assert.ok(p.every(id=>!raw[id]));count+=p.length;}
        assert.equal(count,2351);
        for(const id of Object.keys(raw)){const [c,g]=id.split('_');assert.ok(variants.valid('Hero.class_'+c,+g,id));}
    }finally{if(previous===undefined)delete process.env.OT65_RAW_HEROES;else process.env.OT65_RAW_HEROES=previous;}
});
test('CreateHero reuses an authored appearance instead of forcing an unverified raw candidate when exhausted',async()=>{
    const template='Hero.class_commando',gender=2;
    const items=Object.fromEntries(variants.pool(template,gender).filter(id=>!raw[id]).map((id,i)=>[`existing${i}`,{templateId:template,attributes:{gender,ot65_variant:id}}]));
    const snapshot=structuredClone(items);const profile={items,stats:{attributes:{}},markModified(){},async save(){this.saved=true;}};
    const req={body:{heroName:'Alex',gender,heroTemplateId:template},mcp:{profileChanges:[]}};
    await create.handle(req,{status(n){throw Error('unexpected status '+n);}},profile);
    assert.ok(profile.saved);
    for(const [id,item] of Object.entries(snapshot))assert.deepEqual(profile.items[id],item);
    const added=Object.entries(profile.items).find(([id])=>!Object.hasOwn(snapshot,id))[1];
    assert.ok(variants.valid(template,gender,added.attributes.ot65_variant));
    assert.ok(!raw[added.attributes.ot65_variant]);
});

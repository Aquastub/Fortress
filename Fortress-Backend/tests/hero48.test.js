const {test}=require('node:test');
const assert=require('node:assert/strict');
const v=require('../src/util/heroVariants');
const pairs=require('../src/util/heroPairCatalog.json');
const accessories=require('../src/util/heroAccessories42.json');
const single=require('../src/util/heroSinglePiece48.json');
const raw=require('../src/util/heroRaw43.json');
const create=require('../src/routes/mcp/client/CreateHero');
test('all six authored single-piece bodies collapse head aliases and unverified head color-only variants',()=>{
    for(const body of single){
        const ids=Object.keys(pairs).filter(id=>pairs[id][0]===body&&!raw[id]&&(!accessories[id]||/^(HairColor_|[MF]_SkinColor_)/i.test(accessories[id])));
        assert.ok(ids.length>1,body);assert.equal(new Set(ids.map(v.appearanceKey)).size,1,body);
    }
});
test('single-piece prototype head aliases never consume separate face slots',()=>{
    const ids=v.pool('Hero.class_commando',1).filter(id=>pairs[id][0]==='MPR_M_Med_Soldier_Skinned'&&!raw[id]&&!accessories[id]);
    assert.ok(ids.length>1);assert.equal(new Set(ids.map(id=>v.recruitmentPair(id,new Map()))).size,1);
});
test('actual CreateHero handler commits 20 recruits to the same roster, past five',async()=>{
    const p={profileId:'profile0',items:{},stats:{attributes:{}},markModified(){},async save(){}};
    for(let i=0;i<20;i++)await create.handle({body:{heroName:'Test '+i,gender:1,heroTemplateId:'Hero.class_commando'},mcp:{profileChanges:[]}},{status(n){throw Error('HTTP '+n);}},p);
    const heroes=Object.values(p.items).filter(x=>/^Hero\./i.test(x.templateId));
    assert.equal(heroes.length,20);
    assert.equal(new Set(heroes.map(h=>v.recruitmentKey(h.attributes.ot65_variant,new Map()))).size,20);
});

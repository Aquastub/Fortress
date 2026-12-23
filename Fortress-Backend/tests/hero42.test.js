const {test}=require('node:test');const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path');
const v=require('../src/util/heroVariants');const pairs=require('../src/util/heroPairCatalog.json');
const raw=require('../src/util/heroRaw43.json');
const accessories=require('../src/util/heroAccessories42.json');const audit=require('../../tools/hero42-asset-audit.json');
const {makeUnlocked}=require('../../tools/create-unlocked-homebase42');const gd=require('../src/util/gameData');
const groups=['commando','constructor','ninja','outlander'];
test('all 24 authored bodies, 20 heads and 112 nonempty optional parts and 12 skin/hair swatches remain in the saved catalog, with active recruitment filtered for visual quality',()=>{
 const active=groups.flatMap(c=>[1,2].flatMap(g=>v.pool('Hero.class_'+c,g))).filter(id=>!raw[id]);
 const catalog=Object.keys(pairs).filter(id=>!raw[id]);
 const body=new Set(catalog.map(id=>pairs[id][0]));const head=new Set(catalog.map(id=>pairs[id][1]));
 const optional=new Set(catalog.map(id=>accessories[id]).filter(Boolean));
 assert.equal(body.size,24);assert.equal(head.size,20);assert.equal(optional.size,124);
 assert.equal(active.length,2351);
 assert.ok(active.every(require('../src/util/heroVisual49').allowed));
 const source=fs.readFileSync(path.resolve(__dirname,'../../src/gameserver/hero_variants.h'),'utf8');
 for(const id of active)assert.ok(source.includes(`{"${id}",`),id);
 assert.equal(audit.authoredParts.length,160);
});
test('real unused heads are selected by actual path, not fake legacy aliases',()=>{
 assert.deepEqual(pairs['ninja_1_M_Sml_Ninja_03_S_M_Head_99__actual42'],['M_Sml_Ninja_03','S_M_Head_99']);
 assert.deepEqual(pairs['ninja_2_F_S_Phantom_F_S_Head99__actual42'],['F_S_Phantom','F_S_Head99']);
});
test('each class/gender recruits every body family first, then additional appearances',()=>{
 for(const c of groups)for(const g of [1,2]){
  const t='Hero.class_'+c,all=v.pool(t,g),n=new Set(all.map(v.modelFamily)).size,used=new Set(),bodies=new Set();
  for(let i=0;i<n;i++){const id=v.pickUnused(t,g,used,()=>0);assert.ok(!bodies.has(v.modelFamily(id)));bodies.add(v.modelFamily(id));used.add(id);}
  const next=v.pickUnused(t,g,used,()=>0);assert.ok(next);assert.ok(!new Set([...used].map(x=>v.recruitmentKey(x))).has(v.recruitmentKey(next)));
 }
});
test('unlocked test save uses real levels, preserves existing identity and inventory and never mutates source',()=>{
 const source={_id:'local-test',accountId:'test',profileId:'profile0',rvn:5,commandRevision:5,items:{hero:{templateId:'Hero.class_commando',attributes:{gender:1},quantity:1}},stats:{attributes:{defaultHeroId:'hero',limbo_starter_striker_id:'keep'}}};
 const snapshot=structuredClone(source);const {save,visibleCount}=makeUnlocked(source);assert.deepEqual(source,snapshot);
 assert.equal(save._id,source._id);assert.equal(save.accountId,source.accountId);assert.deepEqual(save.items.hero,source.items.hero);
 assert.equal(save.stats.attributes.limbo_starter_striker_id,'keep');
 for(const d of gd.getAllItems('MyFortBuilding').filter(d=>!d.Properties?.bHideInUI&&d.Properties?.StaticGameplayEffectsByLevel?.length)){
  const i=Object.values(save.items).find(i=>i.templateId===d.templateId);assert.equal(i.attributes.level,d.Properties.StaticGameplayEffectsByLevel.length);assert.equal(i.attributes.buildingState,'Idle');
 }
 assert.ok(visibleCount>40);assert.equal(save.rvn,6);
});

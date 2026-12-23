const {test}=require('node:test');const assert=require('node:assert/strict');
const variants=require('../src/util/heroVariants');
const create=require('../src/routes/mcp/client/CreateHero');
test('all class/gender pools select each candidate with no cross-class variant',()=>{
 for(const c of ['commando','constructor','ninja','outlander'])for(const g of [1,2]){
  const t='Hero.class_'+c,p=variants.pool(t,g);assert.ok(p.length);
  for(let i=0;i<p.length;i++){assert.equal(variants.pick(t,g,()=>i),p[i]);assert.ok(variants.valid(t,g,p[i]));assert.ok(!variants.valid(t,3-g,p[i]));}
 }
 assert.equal(variants.pool('Hero.invalid',1).length,0);assert.equal(variants.pick('Hero.class_commando',99),null);
});
test('new recruit persists a stable class/gender variant in normal profile operation',async()=>{
 const p={items:{},stats:{attributes:{}},markModified(){},async save(){this.saved=true;}};
 const req={body:{heroName:'Test recruit',gender:1,heroTemplateId:'Hero.class_commando'},mcp:{profileChanges:[]}};
 const res={status(n){throw Error('unexpected status '+n);}};
 await create.handle(req,res,p);const hero=Object.values(p.items)[0];assert.ok(p.saved);assert.ok(variants.valid(hero.templateId,1,hero.attributes.ot65_variant));assert.equal(hero.attributes.gender,1);
 assert.equal(req.mcp.profileChanges.find(x=>x.changeType==='itemAdded').item.attributes.ot65_variant,hero.attributes.ot65_variant);
});
test('prototype recruitment variants are quarantined while legacy saved IDs remain resolvable',()=>{
 for(const c of ['commando','constructor','ninja','outlander'])for(const g of [1,2]){
  const p=variants.pool('Hero.class_'+c,g);assert.ok(p.length);assert.ok(p.every(v=>!require('../src/util/heroCompatibility.json').quarantined.includes(v)));
 }
 assert.ok(variants.valid('Hero.class_commando',1,'commando_1_M_M_Body_01_M_M_Head_05'));
 assert.ok(variants.valid('Hero.class_ninja',1,'ninja_1_M_Sml_Ninja_03_S_M_Head_99'));
});
test('all eight class/gender recruitment paths persist and return their matching variant, including Ninja',async()=>{
 for(const c of ['commando','constructor','ninja','outlander'])for(const g of [1,2]){
  const p={items:{},stats:{attributes:{}},markModified(){},async save(){this.saved=true;}};
  const req={body:{heroName:`Recruit-${c}-${g}`,gender:g,heroTemplateId:'Hero.class_'+c},mcp:{profileChanges:[]}};
  await create.handle(req,{status(n){throw Error('unexpected status '+n);}},p);
  const hero=Object.values(p.items)[0];assert.ok(p.saved);assert.equal(hero.attributes.gender,g);assert.ok(variants.pool('Hero.class_'+c,g).includes(hero.attributes.ot65_variant));
  assert.ok(req.mcp.profileChanges.some(x=>x.changeType==='itemAdded'&&x.item.attributes.ot65_variant===hero.attributes.ot65_variant));
 }
});
test('expanded male Ninja pool includes original Ectomorph Ninja and Karate bodies',()=>{
 const p=variants.pool('Hero.class_ninja',1);assert.ok(p.length>10);assert.ok(p.some(x=>x.includes('_M_S_Karate_')));assert.ok(p.some(x=>x.includes('_M_S_Ninja_')));
});

test('update27 quarantine removes bad combinations only from new recruitment, not saved IDs',()=>{
 const catalog=require('../src/util/heroVariants.json'),policy=require('../src/util/heroCompatibility.json');
 const active=new Set();for(const [c,gs] of Object.entries(catalog))for(const g of [1,2])for(const id of variants.pool('Hero.class_'+c,g))active.add(id);
 for(const id of policy.quarantined){assert.ok(!active.has(id));const [c,g]=id.split('_');assert.ok(variants.valid('Hero.class_'+c,+g,id));}
 assert.equal(policy.quarantined.length,9);
});
test('update28 conditional original candidates are available to their class and gender',()=>{
 const policy=require('../src/util/heroCompatibility.json');assert.equal(policy.conditionalPrototypes.length,22);
 for(const id of policy.conditionalPrototypes){const [c,g]=id.split('_');assert.ok(['constructor','ninja','outlander'].includes(c));assert.equal(variants.pool('Hero.class_'+c,+g).includes(id),require('../src/util/heroVisual49').allowed(id));assert.ok(!variants.valid('Hero.class_'+c,3-(+g),id));}
});

test('update55 restores actual male and female heads and outfits without enabling false legacy aliases',()=>{
 const policy=require('../src/util/heroCompatibility.json');
 assert.ok(variants.pool('Hero.class_ninja',1).length>10);
 assert.ok(variants.pool('Hero.class_outlander',2).includes('outlander_2_F_SML_Scavenger_F_S_Outlander_02_Head_01'));
 assert.ok(variants.pool('Hero.class_outlander',2).includes('outlander_2_F_S_PartyGown_F_S_Head11'));
 assert.ok(variants.pool('Hero.class_outlander',2).some(id=>id.startsWith('outlander_2_F_S_PartyGown_')));
 assert.ok(variants.valid('Hero.class_outlander',2,'outlander_2_F_S_PartyGown_F_S_Head11'));
 assert.ok(!variants.pool('Hero.class_ninja',1).includes('ninja_1_M_Sml_Ninja_03_S_M_Head_99')); assert.ok(variants.pool('Hero.class_ninja',1).includes('ninja_1_M_Sml_Ninja_03_S_M_Head_99__actual42')); assert.ok(variants.valid('Hero.class_ninja',1,'ninja_1_M_Sml_Ninja_03_S_M_Head_99__actual42'));
 assert.equal(new Set(policy.conditionalPrototypes).size,policy.conditionalPrototypes.length);
});

test('legacy pair exclusions are opt-in and never invalidate saved hero IDs',()=>{
 const {parsePairs,isExcluded}=require('../src/util/heroPairPolicy');
 const pairs=parsePairs('M_S_Clubkid|M_S_Head_07\n*|M_S_Head_04\nM_S_Clubkid|*\n');
 assert.equal(pairs.size,1);
 assert.ok(isExcluded('outlander_1_M_S_Clubkid_M_S_Head_07',pairs));
 assert.ok(!isExcluded('outlander_1_M_S_Clubkid_M_S_Head_04',pairs));
 assert.ok(!isExcluded('ninja_1_M_S_Karate_M_S_Head_07',pairs));
 assert.ok(variants.valid('Hero.class_outlander',1,'outlander_1_M_S_Clubkid_M_S_Head_07'));
 const fs=require('fs'),os=require('os'),path=require('path');const dir=fs.mkdtempSync(path.join(os.tmpdir(),'ot65-pairs-'));
 const file=path.join(dir,'pairs.txt'),previous=process.env.OT65_HERO_PAIR_EXCLUSIONS,opt=process.env.OT65_USE_LEGACY_HERO_EXCLUSIONS;
 try {fs.writeFileSync(file,'M_S_Clubkid|M_S_Head_07\n');process.env.OT65_HERO_PAIR_EXCLUSIONS=file;delete process.env.OT65_USE_LEGACY_HERO_EXCLUSIONS;
  assert.ok(variants.pool('Hero.class_outlander',1).includes('outlander_1_M_S_Clubkid_M_S_Head_07'));
  process.env.OT65_USE_LEGACY_HERO_EXCLUSIONS='1';
  assert.ok(!variants.pool('Hero.class_outlander',1).includes('outlander_1_M_S_Clubkid_M_S_Head_07'));
  assert.ok(variants.pool('Hero.class_outlander',1).includes('outlander_1_M_S_Clubkid_M_S_Head_04'));
  assert.ok(variants.pool('Hero.class_ninja',1).includes('ninja_1_M_S_Karate_M_S_Head_07'));
 } finally {if(previous===undefined)delete process.env.OT65_HERO_PAIR_EXCLUSIONS;else process.env.OT65_HERO_PAIR_EXCLUSIONS=previous;if(opt===undefined)delete process.env.OT65_USE_LEGACY_HERO_EXCLUSIONS;else process.env.OT65_USE_LEGACY_HERO_EXCLUSIONS=opt;fs.rmSync(dir,{recursive:true,force:true});}
});

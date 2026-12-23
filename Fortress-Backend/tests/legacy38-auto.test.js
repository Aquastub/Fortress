const {test}=require('node:test');const assert=require('node:assert/strict');
const v=require('../src/util/heroVariants');const pairs=require('../src/util/heroPairCatalog.json');
for(const cls of ['commando','constructor','ninja','outlander'])for(const g of [1,2])test(`${cls} ${g}: body family variety before additional unique appearances`,()=>{
 const t='Hero.class_'+cls,p=v.pool(t,g),b=new Set(p.map(v.modelFamily)),used=new Set(),seen=new Set();
 for(let i=0;i<new Set(p.map(v.modelFamily)).size;i++){const id=v.pickUnused(t,g,used,()=>0);assert.ok(p.includes(id));assert.ok(!used.has(id));if(i<b.size)assert.ok(!seen.has(v.modelFamily(id)));seen.add(v.modelFamily(id));used.add(id);}
 assert.equal(seen.size,b.size);const next=v.pickUnused(t,g,used,()=>0);assert.ok(next);assert.ok(!new Set([...used].map(id=>v.recruitmentKey(id))).has(v.recruitmentKey(next)));
});

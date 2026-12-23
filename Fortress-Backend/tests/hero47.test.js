const {test}=require('node:test');
const assert=require('node:assert/strict');
const v=require('../src/util/heroVariants');
const render=require('../src/util/heroRender45');
const raw=require('../src/util/heroRaw43.json');
const parts=require('../src/util/heroAccessories42.json');
const slots=require('../src/util/heroSlots47');
const query=require('../src/routes/mcp/client/QueryProfile');
const create=require('../src/routes/mcp/client/CreateHero');
const template='Hero.class_commando';
const hero=(id,g=2,t=template)=>({templateId:t,attributes:{gender:g,ot65_variant:id},quantity:1});
const profile=items=>({profileId:'profile0',items,stats:{attributes:{}},markModified(){},async save(){this.saved=(this.saved||0)+1;}});
const noError={status(n){throw Error('unexpected status '+n);}};
const req=()=>({body:{heroName:'New recruit',heroTemplateId:template,gender:2},query:{profileId:'profile0'},mcp:{profileChanges:[]}});
const key=id=>v.recruitmentKey(id,new Map());
for(const c of ['commando','constructor','ninja','outlander'])for(const g of [1,2])test(`${c}/${g}: recruit after every catalog appearance is occupied`,()=>{
    const t='Hero.class_'+c,all=v.pool(t,g),items=Object.fromEntries(all.map((id,i)=>[i,hero(id,g,t)]));
    assert.equal(v.pickUnused(t,g,v.rosterVariants(items),()=>0,new Map()),null);
    for(let i=0;i<20;i++){
        const id=v.pickRecruit(t,g,items,n=>i%n,new Map());
        assert.ok(v.valid(t,g,id));assert.ok(!raw[id]&&!parts[id]);items['new'+i]=hero(id,g,t);
    }
});
test('new available appearance always takes priority over repeats',()=>{
    const base=v.pool(template,1).filter(id=>!raw[id]&&!parts[id]);
    const items={a:hero(base[0],1),b:hero(base[0],1)};
    const next=v.pickRecruit(template,1,items,()=>0,new Map());
    assert.notEqual(key(next),key(base[0]));
});
test('all recorded appearance failures select native default instead of blocking or forcing risky mesh',()=>{
    const ids=v.pool(template,2);
    const observations=render.parse(ids.map(id=>`${id}|native|F_Med_Soldier_01`).join('\n'));
    assert.equal(v.pickRecruit(template,2,{},()=>0,observations),'default');
});
test('capacity tokens use original definition, preserve items, and refill incrementally',async()=>{
    const p=profile({existing:hero('commando_2_F_Med_Soldier_01_F_Med_Head1'),stock:{templateId:'Token.extraslot',quantity:1,attributes:{}}});
    const before=structuredClone(p.items.existing),request=req();
    await query.handle(request,noError,p);
    assert.equal(p.saved,1);assert.deepEqual(p.items.existing,before);
    assert.ok(slots.slotState(p.items).tokens>=129);
    assert.ok(request.mcp.profileChanges.some(c=>c.changeType==='itemQuantityChanged'&&c.itemId==='stock'));
    await query.handle(req(),noError,p);assert.equal(p.saved,1);
    assert.ok(slots.advertisedHeroSlots(p.items)>=slots.slotState(p.items).heroes+32);
});
test('large rosters receive additional original slots respecting 1000 token stack size',()=>{
    const p=profile(Object.fromEntries(Array.from({length:2200},(_,i)=>['h'+i,hero('commando_2_F_Med_Soldier_01_F_Med_Head1')])));
    assert.ok(slots.ensureHeroSlots(p,[]));
    const tokenItems=Object.values(p.items).filter(i=>i.templateId==='Token.extraslot');
    assert.ok(tokenItems.length>=3);assert.ok(tokenItems.every(i=>i.quantity<=1000));
    assert.ok(slots.slotState(p.items).tokens>=2328);assert.ok(!slots.ensureHeroSlots(p,[]));
});
test('capacity is not granted to theater profiles',()=>{
    const p=profile({});p.profileId='theater0';assert.equal(slots.ensureHeroSlots(p,[]),false);assert.deepEqual(p.items,{});
});
test('CreateHero succeeds past appearance exhaustion and advertises slot expansion in MCP',async()=>{
    const p=profile(Object.fromEntries(v.pool(template,2).map((id,i)=>['h'+i,hero(id)])));
    const original=slots.slotState(p.items).heroes;
    for(let i=0;i<40;i++)await create.handle(req(),noError,p);
    assert.equal(slots.slotState(p.items).heroes,original+40);
    assert.equal(p.saved,40);assert.ok(slots.slotState(p.items).tokens>=original+40+32);
});
